#include "McpFiles.h"
#include <QRegularExpression>

namespace McpFiles{

namespace{

const QStringList readRoots{"TaskFiles","ProjectDocuments","WebAddons","Flusso","Wiki","Schede"};

bool validSegment(const QString &segment){
    // Letters of any alphabet, digits, spaces and . _ - ( ) & , ' + : Wiki note titles use them ("Merck & Co., Inc.md").
    static const QRegularExpression format(R"(\A[\p{L}\p{N}][\p{L}\p{N} _.()&,'+-]{0,99}\z)");
    static const QRegularExpression reserved(R"(\A(?:CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])(?:\..*)?\z)",QRegularExpression::CaseInsensitiveOption);
    return format.match(segment).hasMatch() && !segment.endsWith('.') && !segment.endsWith(' ') &&
        !reserved.match(segment).hasMatch() && !segment.contains("..");
}

// Split and check a relative path; empty list when invalid.
QStringList segments(QString path,QString &normalized){
    path.replace('\\','/');
    normalized=path;
    if(path.isEmpty() || path.startsWith('/') || path.contains(':') || path.size()>400)return {};
    const auto parts=path.split('/');
    if(parts.size()>8)return {};
    for(const auto &part:parts)if(!validSegment(part))return {};
    return parts;
}

QString extension(const QString &name){
    const int dot=name.lastIndexOf('.');
    return dot<0?QString():name.mid(dot+1).toLower();
}

}

QString check(const QString &path,Access access,QString &normalized){
    const auto parts=segments(path,normalized);
    if(parts.isEmpty())return "Use a relative path of letters, digits, spaces and . _ - ( ) & , ' + without .. or a drive.";
    if(parts.size()<2)return "Name a file inside a project folder, for example ProjectDocuments/notes.md.";
    const QString root=parts.first(),ext=extension(parts.last());
    if(access==Access::Read){
        static const QStringList text{"md","txt","csv","tsv","json","log","html","htm","js","css","svg","xml","py","cpp","h","hpp"};
        if(!readRoots.contains(root))return "Readable folders: "+readRoots.join(", ")+".";
        if(!text.contains(ext))return "Only text files can be read: ."+text.join(", .")+".";
        return {};
    }
    if(root=="ProjectDocuments"){
        static const QStringList documents{"md","txt","csv","tsv","json"};
        if(!documents.contains(ext))return "Project documents can be .md, .txt, .csv, .tsv or .json.";
        return {};
    }
    if(root=="WebAddons"){
        static const QRegularExpression addonName(R"(\A[A-Za-z0-9_-]{1,64}\z)");
        static const QStringList page{"html","js","css","json","svg","md","txt","csv"};
        if(parts.size()<3 || !addonName.match(parts.at(1)).hasMatch())
            return "Write add-on files as WebAddons/<name>/<file>, the name made of letters, digits, _ and -.";
        if(!page.contains(ext))return "Add-on files can be .html, .js, .css, .json, .svg, .md, .txt or .csv.";
        return {};
    }
    return "Writable folders: ProjectDocuments and WebAddons/<name>.";
}

QString checkFolder(const QString &folder,QString &normalized){
    const auto parts=segments(folder,normalized);
    if(parts.isEmpty() || !readRoots.contains(parts.first()))return "List one of "+readRoots.join(", ")+" or a folder inside it.";
    return {};
}

}
