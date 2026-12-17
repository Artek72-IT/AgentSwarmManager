#include "AgentRoles.h"
#include "ProjectPanel.h"
#include <windows.h>
#include <wincrypt.h>

static bool validAgent(const QString &id){
    static const QRegularExpression pattern("\\A(?:AgentMaster|AgentInspector|AgentWorker(?:[2-9]|[1-9][0-9]+)?|AgentWiki|CondenserAgent|FlowChartAgent|AgentCoder[1-9][0-9]*)\\z");
    return pattern.match(id).hasMatch();
}

// Read the active editable Markdown when available. Older protected agent profiles can be materialized as editable Markdown.
bool ProjectPanel::privateText(QString id, QString &text, bool write){
    if(!validAgent(id)){log("Invalid agent ID");return false;}
    QDir root(QFileInfo(db.databaseName()).absolutePath());
    const QString dir=root.filePath("PrivateAgents");
    const QString path=dir+"/"+id+".md";
    if(!write && QFileInfo::exists(path)){
        QFile f(path);
        if(f.open(QIODevice::ReadOnly)){
            QStringDecoder decoder(QStringDecoder::Utf8,QStringConverter::Flag::Stateless);
            text=decoder.decode(f.readAll());
            if(f.error()==QFile::NoError && !decoder.hasError())return true;
        }
        log("Could not read Markdown | "+id);return false;
    }
    if(!write && !protectedFile(id,path+".dpapi",text,false))return false;
    QSaveFile f(path);
    auto bytes=text.toUtf8();
    if(QDir().mkpath(dir) && f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size() && f.commit())return true;
    log("Could not write Markdown | "+id);return false;
}

// Keep an assignment submitted from the dashboard in AgentMaster's "## Project assignment" section,
// so the project keeps the request and the Manager window can run it again.
bool ProjectPanel::saveMasterAssignment(const QString &task,QString &error){
    if(current=="AgentMaster" && md->document()->isModified()){
        error="AgentMaster Markdown has unsaved changes in Manager.";return false;
    }
    QString text;
    if(!privateText("AgentMaster",text,false)){error="Could not read AgentMaster Markdown.";return false;}
    static const QRegularExpression section(R"((?m)^## Project assignment[ \t]*\r?$[\s\S]*?(?=^#{1,2}[ \t]|\z))");
    const QString replacement="## Project assignment\n\n"+task.trimmed()+"\n\n";
    const auto match=section.match(text);
    if(match.hasMatch())text.replace(match.capturedStart(),match.capturedLength(),replacement);
    else{
        if(!text.endsWith('\n'))text+='\n';
        text+="\n"+replacement;
    }
    if(!privateText("AgentMaster",text,true)){error="Could not save AgentMaster Markdown.";return false;}
    initialPromptCache.remove("AgentMaster");
    if(current=="AgentMaster")select(current);
    return true;
}

bool ProjectPanel::storeJob(QString id,QString &text,bool write){
    if(QUuid(id).isNull())return false;
    QString path=QFileInfo(db.databaseName()).absolutePath()+"/PrivateJobs/"+id+".dpapi";
    return protectedFile("job/"+id,path,text,write);
}

// DPAPI protects task checkpoints and protocol material. The purpose string binds each payload to its intended use.
bool ProjectPanel::protectedFile(QString id,QString path,QString &text,bool write){
    QByteArray input;
    if(write) input=text.toUtf8();
    else {
        QFile f(path);
        if(!f.open(QIODevice::ReadOnly)){log("Could not read the encrypted task | "+id);return false;}
        input=f.readAll();
        if(f.error()!=QFile::NoError || input.isEmpty()) {log("Incomplete read | "+id);return false;}
    }
    QByteArray context=("AgentSwarmManager/v1/"+id).toUtf8();
    const QByteArray marker("ASM-DP2\n");
    const bool version2=write || input.startsWith(marker);
    if(!write && version2) input.remove(0,marker.size());
    if(version2) context+=QByteArray::fromHex("0734CCE325EE14FF0F0C733D460BC0F068A61ECF6FBAAF4FC8080F523B43D0AB");
    DATA_BLOB entropy{DWORD(context.size()),reinterpret_cast<BYTE*>(context.data())};
    DATA_BLOB in{DWORD(input.size()),reinterpret_cast<BYTE*>(input.data())},out{};
    BOOL ok=write ? CryptProtectData(&in,L"AgentSwarmManager",&entropy,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out)
                  : CryptUnprotectData(&in,nullptr,&entropy,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out);
    if(write && !input.isEmpty()) SecureZeroMemory(input.data(),input.size());
    if(!ok){log("Windows data protection unavailable | "+id+" | "+QString::number(GetLastError()));return false;}
    if(write){
        QSaveFile f(path);
        ok=QDir().mkpath(QFileInfo(path).absolutePath()) && f.open(QIODevice::WriteOnly) &&
           f.write(marker)==marker.size() && f.write(reinterpret_cast<const char*>(out.pbData),out.cbData)==out.cbData && f.commit();
    } else text=QString::fromUtf8(reinterpret_cast<const char*>(out.pbData),out.cbData);
    if(out.pbData){SecureZeroMemory(out.pbData,out.cbData);LocalFree(out.pbData);}
    if(!ok) log("Could not write the encrypted task | "+id);
    return ok;
}



bool ProjectPanel::initializeAgent(const QString &id){
    if(!validAgent(id))return false;
    const QString role=AgentRoles::role(id);
    const QString templatePath=QDir(QCoreApplication::applicationDirPath()).filePath("tamplates/"+role+".default.md");
    QFile file(templatePath);
    if(!file.open(QIODevice::ReadOnly)){
        log("Agent template unavailable | "+QDir::toNativeSeparators(templatePath));
        return false;
    }
    QString initial=QString::fromUtf8(file.readAll());
    if(file.error()!=QFile::NoError || initial.trimmed().isEmpty()){
        log("Agent template empty or unreadable | "+QDir::toNativeSeparators(templatePath));
        return false;
    }
    return privateText(id,initial,true);
}
