#include "WebAddons.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>

namespace WebAddons{
namespace{

const QString folderName="WebAddons";

// One part of a relative path: letters, digits, _ - . and spaces, not starting with a dot or a space.
bool validPart(const QString &part,bool wildcard){
    static const QRegularExpression plain("^[A-Za-z0-9_\\-][A-Za-z0-9_\\-. ]{0,119}$");
    static const QRegularExpression pattern("^[A-Za-z0-9_\\-*?][A-Za-z0-9_\\-. *?]{0,119}$");
    return (wildcard?pattern:plain).match(part).hasMatch() && part!="." && part!="..";
}

// The parts of a relative path with / separators, empty if any part is invalid.
QStringList parts(const QString &path,bool wildcardLast){
    const auto list=path.split('/');
    if(list.isEmpty() || list.size()>8)return {};
    for(qsizetype i=0;i<list.size();++i)
        if(!validPart(list[i],wildcardLast && i==list.size()-1))return {};
    return list;
}

// True when the existing file is a regular file inside the folder, symbolic links excluded at every level.
bool inside(const QFileInfo &file,const QString &folder){
    const QString base=QFileInfo(folder).canonicalFilePath();
    const QString target=file.canonicalFilePath();
    if(base.isEmpty() || target.isEmpty() || !file.isFile() || file.isSymLink())return false;
    if(!target.startsWith(base+'/',Qt::CaseInsensitive))return false;
    // canonicalFilePath resolves links: a link anywhere on the way makes the absolute and canonical paths differ.
    return QDir::cleanPath(file.absoluteFilePath()).compare(target,Qt::CaseInsensitive)==0;
}

QByteArray mimeFor(const QString &suffix){
    static const QHash<QString,QByteArray> types{
        {"html","text/html; charset=utf-8"},{"htm","text/html; charset=utf-8"},
        {"js","text/javascript; charset=utf-8"},{"mjs","text/javascript; charset=utf-8"},
        {"css","text/css; charset=utf-8"},{"json","application/json; charset=utf-8"},
        {"svg","image/svg+xml"},{"png","image/png"},{"jpg","image/jpeg"},{"jpeg","image/jpeg"},{"gif","image/gif"},
        {"webp","image/webp"},{"ico","image/x-icon"},{"woff2","font/woff2"},{"txt","text/plain; charset=utf-8"}};
    return types.value(suffix.toLower());
}

bool readAddon(const QString &projectRoot,const QString &name,QJsonObject &out){
    if(!validName(name))return false;
    const QString dir=projectRoot+'/'+folderName+'/'+name;
    const QFileInfo manifest(dir+"/addon.json");
    if(!inside(manifest,projectRoot) || manifest.size()>65536)return false;
    QFile file(manifest.absoluteFilePath());
    if(!file.open(QIODevice::ReadOnly))return false;
    const auto json=QJsonDocument::fromJson(file.readAll());
    if(!json.isObject())return false;
    const auto object=json.object();
    const QString entry=object.value("entry").toString("index.html").trimmed();
    if(parts(entry,false).isEmpty() || mimeFor(QFileInfo(entry).suffix())!="text/html; charset=utf-8")return false;
    if(!inside(QFileInfo(dir+'/'+entry),dir))return false;
    QJsonArray data;
    for(const auto &value:object.value("data").toArray())
        if(value.isString() && !parts(value.toString().trimmed(),true).isEmpty())data.append(value.toString().trimmed());
    const QString title=object.value("title").toString().simplified().left(40);
    out=QJsonObject{{"name",name},{"title",title.isEmpty()?name:title},{"entry",entry},{"data",data}};
    return true;
}

}

bool validName(const QString &name){
    static const QRegularExpression valid("^[A-Za-z0-9][A-Za-z0-9_\\-]{0,39}$");
    return valid.match(name).hasMatch();
}

QJsonArray list(const QString &projectRoot){
    QJsonArray result;
    const QDir root(projectRoot+'/'+folderName);
    for(const auto &name:root.entryList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name|QDir::IgnoreCase)){
        QJsonObject addon;
        if(readAddon(projectRoot,name,addon))result.append(addon);
    }
    return result;
}

bool asset(const QString &projectRoot,const QString &name,const QString &path,QByteArray &bytes,QByteArray &mime){
    QJsonObject addon;
    if(!readAddon(projectRoot,name,addon))return false;
    const QString relative=path.isEmpty()?addon.value("entry").toString():path;
    if(parts(relative,false).isEmpty())return false;
    const QString dir=projectRoot+'/'+folderName+'/'+name;
    const QFileInfo file(dir+'/'+relative);
    mime=mimeFor(file.suffix());
    if(mime.isEmpty() || !inside(file,dir) || file.size()>maxAssetBytes)return false;
    QFile reader(file.absoluteFilePath());
    if(!reader.open(QIODevice::ReadOnly))return false;
    bytes=reader.readAll();
    return true;
}

bool data(const QString &projectRoot,const QString &name,QJsonObject &out,QString &error){
    QJsonObject addon;
    if(!readAddon(projectRoot,name,addon)){error="Add-on not found.";return false;}
    static const QStringList textTypes{"json","csv","tsv","md","txt","log"};
    QJsonArray files;
    QStringList seen;
    qint64 total=0;
    bool truncated=false;
    for(const auto &value:addon.value("data").toArray()){
        const auto pattern=parts(value.toString(),true);
        const QString folder=projectRoot+'/'+QStringList(pattern.first(pattern.size()-1)).join('/');
        const QDir dir(folder);
        for(const auto &entry:dir.entryInfoList(QStringList{pattern.last()},QDir::Files,QDir::Name|QDir::IgnoreCase)){
            const QString relative=QDir(projectRoot).relativeFilePath(entry.absoluteFilePath());
            if(seen.contains(relative,Qt::CaseInsensitive) || !textTypes.contains(entry.suffix().toLower()) ||
               !inside(entry,projectRoot))continue;
            if(files.size()>=maxDataFiles){truncated=true;break;}
            seen.append(relative);
            QJsonObject item{{"path",relative},{"size",entry.size()},
                             {"modified",entry.lastModified().toUTC().toString(Qt::ISODate)}};
            if(entry.size()<=maxDataFileBytes && total+entry.size()<=maxDataBytes){
                QFile reader(entry.absoluteFilePath());
                if(reader.open(QIODevice::ReadOnly)){
                    const auto bytes=reader.readAll();
                    total+=bytes.size();
                    item["text"]=QString::fromUtf8(bytes);
                }
            }else truncated=true;
            files.append(item);
        }
    }
    out=QJsonObject{{"name",name},{"files",files},{"truncated",truncated}};
    return true;
}

}
