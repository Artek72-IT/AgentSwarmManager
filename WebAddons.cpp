#include "WebAddons.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrl>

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

const QRegularExpression keyPattern("^[A-Za-z][A-Za-z0-9_]{0,39}$");

// One declared option, normalised; false if the declaration is invalid (the action is then left out).
bool readOption(const QJsonObject &spec,QJsonObject &out){
    const QString type=spec.value("type").toString();
    out=QJsonObject{{"type",type},{"label",spec.value("label").toString().simplified().left(60)}};
    if(type=="choice"){
        QJsonArray values;
        for(const auto &v:spec.value("values").toArray()){
            if(!v.isString() || v.toString().size()>100 || values.size()>=200)return false;
            values.append(v);
        }
        if(values.isEmpty())return false;
        out["values"]=values;
        if(spec.contains("default") && !values.contains(spec.value("default")))return false;
    }else if(type=="integer"){
        const double min=spec.value("min").toDouble(0),max=spec.value("max").toDouble(1000000);
        if(min!=qRound64(min) || max!=qRound64(max) || min>max || qAbs(min)>1e9 || qAbs(max)>1e9)return false;
        out["min"]=qint64(min);out["max"]=qint64(max);
        if(spec.contains("default")){
            const double d=spec.value("default").toDouble(min-1);
            if(d!=qRound64(d) || d<min || d>max)return false;
        }
    }else if(type=="text"){
        const int max=spec.value("max").toInt(100);
        if(max<1 || max>200)return false;
        out["max"]=max;
        if(spec.contains("pattern")){
            const QRegularExpression pattern(QRegularExpression::anchoredPattern(spec.value("pattern").toString()));
            if(!pattern.isValid() || spec.value("pattern").toString().size()>200)return false;
            out["pattern"]=spec.value("pattern").toString();
        }
        if(spec.contains("default") && (!spec.value("default").isString() || spec.value("default").toString().size()>max))return false;
    }else if(type=="boolean"){
        if(spec.contains("default") && !spec.value("default").isBool())return false;
    }else return false;
    if(spec.contains("default"))out["default"]=spec.value("default");
    return true;
}

// The declared actions, normalised; invalid declarations are left out.
QJsonObject readActions(const QJsonObject &manifest){
    QJsonObject actions;
    const auto declared=manifest.value("actions").toObject();
    for(auto it=declared.constBegin();it!=declared.constEnd() && actions.size()<10;++it){
        const auto spec=it.value().toObject();
        const QString tool=spec.value("tool").toString();
        if(!keyPattern.match(it.key()).hasMatch() || !validName(tool))continue;
        QJsonObject input;
        bool valid=true;
        const auto fixed=spec.value("input").toObject();
        for(auto f=fixed.constBegin();f!=fixed.constEnd();++f){
            if(!keyPattern.match(f.key()).hasMatch() || f.value().isObject() || f.value().isArray() ||
               f.value().toString().size()>200){valid=false;break;}
            input[f.key()]=f.value();
        }
        QJsonObject options;
        const auto declaredOptions=spec.value("options").toObject();
        if(declaredOptions.size()>20)valid=false;
        for(auto o=declaredOptions.constBegin();valid && o!=declaredOptions.constEnd();++o){
            QJsonObject option;
            if(!keyPattern.match(o.key()).hasMatch() || input.contains(o.key()) || !readOption(o.value().toObject(),option))valid=false;
            else options[o.key()]=option;
        }
        if(!valid || !input.value("command").isString())continue;
        const QString title=spec.value("title").toString().simplified().left(60);
        actions[it.key()]=QJsonObject{{"title",title.isEmpty()?it.key():title},{"tool",tool},{"input",input},{"options",options}};
    }
    return actions;
}

// The external sites the page may open in a new browser tab ("links": ["https://poeplanner.com/"]): https only, no user
// name or password, at most 10. Each is kept as its origin and path, so it works as a prefix: the dashboard opens a link
// the page asks for only if it starts with one of them.
QJsonArray readLinks(const QJsonObject &manifest){
    QJsonArray links;
    for(const auto &value:manifest.value("links").toArray()){
        if(links.size()>=10)break;
        const QString text=value.toString().trimmed();
        const QUrl url(text,QUrl::StrictMode);
        if(text.size()>200 || !url.isValid() || url.scheme()!="https" || url.host().isEmpty() || !url.userInfo().isEmpty() ||
           url.hasQuery() || url.hasFragment())continue;
        const QString path=url.path().isEmpty()?QString("/"):url.path();
        links.append("https://"+url.host().toLower()+(url.port()>0?":"+QString::number(url.port()):QString())+path);
    }
    return links;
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
    out=QJsonObject{{"name",name},{"title",title.isEmpty()?name:title},{"entry",entry},{"data",data},
                    {"actions",readActions(object)},{"links",readLinks(object)}};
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

bool resolveAction(const QString &projectRoot,const QString &name,const QString &action,const QJsonObject &options,
                   QJsonObject &resolved,QString &error){
    QJsonObject addon;
    if(!readAddon(projectRoot,name,addon)){error="Add-on not found.";return false;}
    const auto spec=addon.value("actions").toObject().value(action).toObject();
    if(spec.isEmpty()){error="The add-on does not declare the action "+action.left(40)+".";return false;}
    const auto declared=spec.value("options").toObject();
    for(auto it=options.constBegin();it!=options.constEnd();++it)
        if(!declared.contains(it.key())){error="Unknown option: "+it.key().left(40)+".";return false;}
    QJsonObject input=spec.value("input").toObject();
    for(auto it=declared.constBegin();it!=declared.constEnd();++it){
        const auto option=it.value().toObject();
        const QString type=option.value("type").toString();
        QJsonValue value=options.contains(it.key())?options.value(it.key()):option.value("default");
        if(value.isUndefined() || value.isNull())continue;
        const QString what="Option "+it.key()+": ";
        if(type=="choice"){
            if(!option.value("values").toArray().contains(value)){error=what+"not one of the allowed values.";return false;}
        }else if(type=="integer"){
            const double v=value.toDouble(qQNaN());
            if(!value.isDouble() || v!=qRound64(v) || v<option.value("min").toDouble() || v>option.value("max").toDouble()){
                error=what+"an integer from "+QString::number(option.value("min").toInteger())+" to "+
                      QString::number(option.value("max").toInteger())+" is required.";return false;
            }
            value=qint64(v);
        }else if(type=="text"){
            const QString text=value.toString();
            static const QRegularExpression control("[\\p{Cc}]");
            if(!value.isString() || text.size()>option.value("max").toInt() || text.contains(control)){error=what+"invalid text.";return false;}
            if(option.contains("pattern") && !text.isEmpty() &&
               !QRegularExpression(QRegularExpression::anchoredPattern(option.value("pattern").toString())).match(text).hasMatch()){
                error=what+"the text does not match the allowed format.";return false;
            }
        }else if(type=="boolean"){
            if(!value.isBool()){error=what+"true or false is required.";return false;}
        }
        input[it.key()]=value;
    }
    resolved=QJsonObject{{"action",action},{"title",spec.value("title")},{"tool",spec.value("tool")},{"input",input}};
    return true;
}

}
