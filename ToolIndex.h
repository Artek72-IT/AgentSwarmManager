#pragma once
#include <QtCore>

inline QString toolGuideMarkdown(QString text){
    static const QRegularExpression binaryLink(
        R"(\[Eseguibile compilato\]\(\.\./\.\./asm-build/[0-9a-f-]{36}/tool\.exe\))",
        QRegularExpression::CaseInsensitiveOption);
    return text.replace(binaryLink,"Compiled executable");
}

inline QString toolGuidePurpose(const QString &guide){
    static const QRegularExpression heading(R"(^#{1,6}\s+(.+?)\s*#*\s*$)");
    QString purpose;
    bool inPurpose=false,found=false,fenced=false;
    for(const auto &line:guide.split('\n')){
        const QString text=line.trimmed();
        if(text.startsWith("```") || text.startsWith("~~~")){
            if(inPurpose)return {};
            fenced=!fenced;
            continue;
        }
        if(fenced || text.isEmpty())continue;
        const auto section=heading.match(text);
        if(section.hasMatch()){
            const QString title=section.captured(1);
            inPurpose=title.compare("Purpose",Qt::CaseInsensitive)==0 ||
                title.compare("Scopo",Qt::CaseInsensitive)==0;
            if(inPurpose && found)return {};
            found=found || inPurpose;
        }else if(inPurpose){
            if(!purpose.isEmpty())return {};
            purpose=text.simplified();
        }
    }
    return purpose;
}

inline QString projectToolIndex(const QString &rootPath, const QJsonArray &tested, const QJsonArray &privates={}){
    Q_UNUSED(rootPath);
    if(tested.isEmpty() && privates.isEmpty())return "No tools available. Do not request the catalog again.";
    QStringList scripts,binaries;
    for(const auto &entry:tested){
        const QString name=entry.toObject()["file"].toString();
        if(name.endsWith(".exe",Qt::CaseInsensitive))binaries.append(name);
        else scripts.append(name);
    }
    scripts.sort(Qt::CaseInsensitive);binaries.sort(Qt::CaseInsensitive);
    QString body="# Project tools\n\n## Available Python scripts\n\n";
    body+=scripts.isEmpty()?"None.":scripts.join("\n");
    if(!binaries.isEmpty())body+="\n\n## Available executables\n\n"+binaries.join("\n");
    if(!privates.isEmpty()){
        body+="\n\n## Private tools\n\nInstalled by the user: run them with run_tool as their guide says (tool_guide). "
              "Their files are not accessible.\n";
        for(const auto &entry:privates){
            const auto tool=entry.toObject();
            const QString purpose=toolGuidePurpose(tool["guide"].toString());
            body+="\n"+tool["file"].toString()+(purpose.isEmpty()?QString():" - "+purpose);
        }
    }
    body+="\n";
    return body;
}

inline bool writeToolIndex(const QString &rootPath,const QJsonArray &tested,const QJsonArray &privates={}){
    QSaveFile file(QDir(rootPath).filePath("TOOL_DEL_PROGETTO.md"));
    QByteArray data=projectToolIndex(rootPath,tested,privates).toUtf8();
    return file.open(QIODevice::WriteOnly) && file.write(data)==data.size() && file.commit();
}
