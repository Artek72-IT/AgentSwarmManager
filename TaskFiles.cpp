// Task files: reading and writing TaskFiles, enabled document formats, agent tool options, tool file manifests.
#include "AgentRoles.h"
#include "TaskToolsShared.h"
#include "ProjectPanel.h"
#include "ReadTools.h"
#include "TestHooks.h"
#include "AgentContents.h"
#include "ExperimentChecks.h"
#include "ToolIndex.h"
#include "ProcessJob.h"
#include "Toolchain.h"
#include <QPdfWriter>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextDocumentWriter>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>
#include <windows.h>
#include <optional>

using namespace TaskToolsShared;

// Resolve manifest aliases through Manager and serialize the authorized file contents into the tool's stdin payload.
// staged receives the same contents keyed by plain filename, for the copy in the tool's working folder.
bool ProjectPanel::toolFileManifest(const QJsonObject &files,QByteArray &input,QJsonObject &resolved,QString &error,QJsonObject *hashes,
                                    QJsonObject *staged){
    if(files.size()>16){error="The manifest accepts up to 16 files.";return false;}
    static const QRegularExpression key(R"(\A[A-Za-z][A-Za-z0-9_-]{0,63}\z)");
    QJsonObject contents,names;
    QSet<QString> stagedNames{QStringLiteral("tool.exe")};
    for(auto file=files.constBegin();file!=files.constEnd();++file){
        if(!key.match(file.key()).hasMatch()){
            error="Invalid manifest key. Start with a letter, then use letters, digits, hyphens or underscores (up to 64 characters).";
            return false;
        }
        const QString name=file.value().toString();
        if(name.isEmpty() || name!=name.trimmed() || name.contains(QChar::Null) || name.contains('\n') || name.contains('\r') ||
           name.compare("TOOL_DEL_PROGETTO.md",Qt::CaseInsensitive)==0){
            error="Invalid filename for key "+file.key()+". Use only project filenames in files. To send an inline manifest, omit files and pass the serialized JSON in input.";
            return false;
        }
        const QString projectPath=projectReadPath(name);
        QString value,reason;
        if(!taskFile(projectPath.isEmpty()?name:projectPath,value,false,reason,!projectPath.isEmpty())){
            error="Input "+file.key()+" ("+name+"): "+reason;
            return false;
        }
        contents.insert(file.key(),value);
        resolved.insert(file.key(),projectPath.isEmpty()?name:projectPath);
        // Two inputs with the same plain name: only the first is copied; both stay on stdin.
        const QString plain=QFileInfo(projectPath.isEmpty()?name:projectPath).fileName();
        if(staged && validArtifactName(plain) && !stagedNames.contains(plain.toCaseFolded())){
            stagedNames.insert(plain.toCaseFolded());
            staged->insert(plain,value);
            names.insert(file.key(),plain);
        }
        if(hashes)hashes->insert(file.key(),sha256(value.toUtf8()));
    }
    QJsonObject manifest{{"files",contents}};
    if(staged)manifest.insert("names",names);
    input=QJsonDocument(manifest).toJson(QJsonDocument::Compact);
    if(input.size()>1024*1024){error="The JSON manifest exceeds 1 MiB.";return false;}
    return true;
}

// Save into TaskFiles the files a tool created in its working folder: plain names, enabled text formats, at most 16.
// Inputs copied by the Manager are ignored. A name already in use gets a numbered name, as with write_file.
void ProjectPanel::collectToolFiles(const QString &folder,const QSet<QString> &ignored,const QString &actor,const QString &id,
                                    const QString &tool,QStringList &saved,QStringList &skipped,QStringList *requested){
    const auto entries=QDir(folder).entryInfoList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System,QDir::Name);
    const auto formats=taskDocumentExtensions();
    int accepted=0;
    for(const auto &item:entries){
        const QString name=item.fileName();
        if(ignored.contains(name.toCaseFolded()))continue;
        if(item.isDir() && !item.isSymLink()){skipped.append(name+" (folders are not collected)");continue;}
        const QString extension="."+item.suffix().toLower();
        if(!validArtifactName(name)){skipped.append(name+" (invalid name)");continue;}
        if(AgentContents::isSourceFile(name)){skipped.append(name+" (source files go through review)");continue;}
        if(generatedDocument(item.suffix().toLower()) || !formats.contains(extension)){
            skipped.append(name+" (format not enabled for text files)");continue;
        }
        if(accepted>=16){skipped.append(name+" (more than 16 files)");continue;}
        QByteArray bytes;
        if(item.size()>limit || !artifactBytes(item.absoluteFilePath(),bytes) || bytes.size()>limit){
            skipped.append(name+" (not a regular file or over 64 KiB)");continue;
        }
        if(!validText(bytes)){skipped.append(name+" (not UTF-8 text)");continue;}
        QString text=QString::fromUtf8(bytes),actual,error;
        if(!taskFile(name,text,true,error,false,&actual,true)){skipped.append(name+" ("+error+")");continue;}
        const bool replaced=lastTaskFileReplaced;
        ++accepted;
        if(requested)requested->append(name);
        captureApiOutput(actual,name);
        timeline(replaced?"file.replaced":"file.created",actor,id,{{"requested",name},{"actual",actual},{"tool",tool}});
        saved.append(replaced?actual+" (replaces the version written earlier in this task"+
                         (actual==name?QString(")"):"; "+name+" belongs to an earlier task)"):
                     actual==name?actual:actual+" (requested "+name+", already in use by an earlier task)");
    }
}

QStringList ProjectPanel::webDocumentExtensions(){
    return {".html",".htm",".css"};
}

QStringList ProjectPanel::additionalDocumentExtensions(){
    return {".md",".tsv",".xml",".yaml",".yml",".docx",".odt",".pdf"};
}

QStringList ProjectPanel::supportedDocumentExtensions(){
    return QStringList{".txt",".csv",".json"}+webDocumentExtensions()+additionalDocumentExtensions();
}

bool ProjectPanel::loadProjectDocumentExtensions(QJsonArray &formats, QString &error){
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    const QString path=QDir(root).filePath(documentConfigName);
    const auto supported=supportedDocumentExtensions();
    QFile file(path);
    if(!file.exists()){
        formats=QJsonArray::fromStringList(supported);
        const auto json=QJsonDocument(QJsonObject{{"estensioni",formats}}).toJson();
        QSaveFile output(path);
        if(output.open(QIODevice::WriteOnly) && output.write(json)==json.size() && output.commit())return true;
        error="Could not create "+documentConfigName;
        return false;
    }
    if(!file.open(QIODevice::ReadOnly) || file.size()>limit){
        error="Could not read "+documentConfigName;
        return false;
    }
    const auto config=QJsonDocument::fromJson(file.read(limit+1)).object().value("estensioni");
    if(file.error()!=QFile::NoError || !config.isArray()){
        error=documentConfigName+" must contain a JSON array named estensioni.";
        return false;
    }
    QStringList enabled;
    for(const auto &entry:config.toArray()){
        const QString extension=entry.toString().trimmed().toLower();
        if(!supported.contains(extension)){
            error="Unsupported extension in "+documentConfigName+": "+extension+
                ". Available formats: "+supported.join(", ");
            return false;
        }
        enabled.append(extension);
    }
    enabled.removeDuplicates();
    formats=QJsonArray::fromStringList(enabled);
    return true;
}

QStringList ProjectPanel::taskDocumentExtensions() const{
    if(!snapshot.contains("documentExtensions"))return supportedDocumentExtensions();
    QStringList formats;
    for(const auto &extension:snapshot.value("documentExtensions").toArray())
        formats.append(extension.toString());
    return formats;
}

bool ProjectPanel::loadAgentToolOptions(QJsonObject &options,QString &error){
    const QString path=QDir(QFileInfo(db.databaseName()).absolutePath()).filePath(agentToolConfigName);
    const bool create=!QFileInfo::exists(path);
    const QString source=create
        ?QDir(QCoreApplication::applicationDirPath()).filePath("templates/"+agentToolConfigName):path;
    QFile file(source);
    if(!file.open(QIODevice::ReadOnly) || file.size()>limit){
        error="Could not read "+QDir::toNativeSeparators(source);
        return false;
    }
    const QByteArray json=file.read(limit+1);
    const auto parsed=QJsonDocument::fromJson(json);
    if(file.error()!=QFile::NoError || !parsed.isObject()){
        error=agentToolConfigName+" must contain a JSON object.";
        return false;
    }
    auto config=parsed.object();
    const bool progressConfigured=config.value("comandi_disponibili").toArray().contains("record_progress");
    const auto reference=config.take("comandi_disponibili").toArray();
    const bool legacyWiki=!reference.contains("read_wiki") && !reference.contains("search_wiki");
    const bool legacyScript=!reference.contains("invia_script");
    config.remove("ToolAgent");   // role replaced by FlowChartAgent, whose only commands are fixed (submit_flow, report_blocked)
    static const QRegularExpression agents(R"(\A(?:AgentMaster|AgentInspector|AgentWorker(?:[2-9]|[1-9][0-9]+)?|AgentWiki|CondenserAgent|FlowChartAgent|AgentCoder(?:[1-9][0-9]*)?)\z)");
    static const QRegularExpression commands(R"(\A[a-z][a-z0-9_]*\z)");
    for(auto it=config.begin();it!=config.end();++it){
        if(!agents.match(it.key()).hasMatch() || !it.value().isArray()){
            error="Invalid entry in "+agentToolConfigName+": "+it.key()+". Use an agent name and a list of commands.";
            return false;
        }
        for(const auto &command:it.value().toArray()){
            const QString name=command.toString();
            if(name.startsWith("cmd_") || !commands.match(name).hasMatch()){
                error="Use the command name without its alias for "+it.key()+" in "+agentToolConfigName+".";
                return false;
            }
        }
    }
    if(create){
        QSaveFile output(path);
        if(!output.open(QIODevice::WriteOnly) || output.write(json)!=json.size() || !output.commit()){
            error="Could not create "+agentToolConfigName;
            return false;
        }
    }
    config["_progressConfigured"]=progressConfigured;
    config["_legacyWikiConsult"]=legacyWiki;
    config["_legacyScriptLaunch"]=legacyScript;
    options=config;
    return true;
}

// Use the task's permission snapshot, including compatibility rules for older project configurations.
bool ProjectPanel::agentToolAllowed(const QString &actor,const QString &command) const{
    const auto config=snapshot.value("agentToolOptions").toObject();
    if(command=="invia_script"){
        if(actor!="AgentMaster")return false;
        const auto permissions=config.value(actor);
        const auto allowed=permissions.toArray();
        return !permissions.isArray() || allowed.contains(command) ||
            (config.value("_legacyScriptLaunch").toBool(true) && allowed.contains("run_tool"));
    }
    if(actor=="AgentWiki" && (command=="recall" || command=="read_progress"))return true;
    // delegate_parallel follows delegate_task: whoever may delegate may delegate in parallel.
    if(command=="delegate_parallel")return actor=="AgentMaster" && agentToolAllowed(actor,"delegate_task");
    // estimate (DecisionModels.cpp) is opt-in: only for the Master, and only when TOOL_AGENTI.json lists it.
    if(command=="estimate")return actor=="AgentMaster" && config.value(actor).toArray().contains(command);
    // decide (DecisionModels.cpp) is opt-in too: TOOL_AGENTI.json lists it and DECISIONI.json has a profile for the agent.
    if(command=="decide"){
        if(!config.value(actor).toArray().contains(command))return false;
        for(const auto &profile:snapshot.value("decisionProfiles").toArray())
            if(profile.toObject().value("agents").toArray().contains(actor))return true;
        return false;
    }
    // The project cards (ProjectCards.cpp) are for the Master and the Workers whose list names them; who writes them reads them.
    if(command=="read_card" || command=="write_card"){
        if(actor!="AgentMaster" && !AgentRoles::isWorker(actor))return false;
        const auto allowed=config.value(config.contains(actor)?actor:AgentRoles::role(actor)).toArray();
        return allowed.contains("write_card") || allowed.contains(command);
    }
    // FlowChartAgent only writes the flow: everything it needs is in its request.
    if(actor=="FlowChartAgent" || command=="submit_flow")
        return actor=="FlowChartAgent" && (command=="submit_flow" || command=="report_blocked");
    // While the project flow runs, the Master closes nodes with node_done and the Manager ends the task.
    if(command=="node_done")return actor=="AgentMaster" && flowRunning();
    if(command=="finish_task" && actor=="AgentMaster" && flowRunning())return false;
    // Step mode was removed (stage T7): an older TOOL_AGENTI.json may still list its commands.
    if(command=="submit_plan" || command=="complete_step" || command=="revise_plan")return false;
    // AgentWiki's web research (WikiResearch.cpp): its own operations and the published Wiki, not the source notes.
    static const QStringList researchCommands{"web_search","fetch_url","read_web_page","publish_topic","finish_research"};
    const bool research=actor=="AgentWiki" && snapshot.contains("wikiResearch");
    if(researchCommands.contains(command))return research;
    if(research && (command=="read_wiki" || command=="search_wiki"))return true;
    if(command=="read_wiki_source" || command=="publish_wiki"){
        if(actor!="AgentWiki" || research)return false;
        const auto wiki=config.value(actor);
        return wiki.isUndefined() || wiki.toArray().contains(command);
    }
    if(command=="read_wiki" || command=="search_wiki"){
        if(actor!="AgentMaster" && !AgentRoles::isWorker(actor))return false;
        const auto permissions=config.value(config.contains(actor)?actor:AgentRoles::role(actor));
        if(!permissions.isArray())return true;
        const auto allowed=permissions.toArray();
        if(allowed.contains("read_wiki") || allowed.contains("search_wiki"))return allowed.contains(command);
        return config.value("_legacyWikiConsult").toBool(true) && allowed.contains("read_file");
    }
    if(command=="record_progress" || command=="read_progress"){
        if(actor!="AgentMaster" && !AgentRoles::isWorker(actor))return false;
        if(!config.value("_progressConfigured").toBool())return true;
    }
    auto allowed=config.value(actor);
    if(allowed.isUndefined() && AgentRoles::role(actor)!=actor)
        allowed=config.value(AgentRoles::role(actor));
    if(allowed.isArray())return allowed.toArray().contains(command);
    return actor!="AgentMaster" || (command!="list_tools" && command!="tool_guide");
}

bool ProjectPanel::taskFile(QString name,QString &text,bool write,QString &error,bool projectInput,
                            QString *createdName,bool allowDocuments,const QString *expected,QByteArray *raw,bool draft,int maxTextBytes){
    static const QRegularExpression simple(R"(\A[A-Za-z0-9_-][A-Za-z0-9_.-]{0,95}\.[A-Za-z0-9]+\z)");
    static const QRegularExpression reserved(R"(\A(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])\.)",QRegularExpression::CaseInsensitiveOption);
    static const QStringList standard={"txt","csv","json","py","cpp","h","hpp"};
    error="Invalid filename or task folder";
    const bool indexName=name.compare("TOOL_DEL_PROGETTO.md",Qt::CaseInsensitive)==0;
    const bool index=!write && !projectInput && indexName;
    if((projectInput && write) || (!projectInput && QUuid(taskId).isNull()) ||
       (!index && !projectInput && !simple.match(name).hasMatch()) || reserved.match(name).hasMatch())return false;
    const QString extension=QFileInfo(name).suffix().toLower();
    if((write && indexName) || (!projectInput && !index && !standard.contains(extension) &&
       !webDocumentExtensions().contains("."+extension) &&
       !((!write || allowDocuments) && additionalDocumentExtensions().contains("."+extension)))){
        error="Format not allowed for this operation";
        return false;
    }
    const QString base=QFileInfo(db.databaseName()).absolutePath();
    QString path=base;
    QStringList directories{base};
    if(projectInput){
        auto parts=name.split('/');
        name=parts.takeLast();
        for(const auto &part:parts){path+="/"+part;directories.append(path);}
    } else if(draft){
        path=base+"/asm-build/"+taskId+"/drafts";
        directories<<base+"/asm-build"<<base+"/asm-build/"+taskId<<path;
    } else if(!index){
        path=taskDirectory();
        directories<<path;
    }
    if(!safeDirectory(base))return false;
    // Pin both directories against rename/replacement until the file is closed.
    std::vector<std::unique_ptr<void,decltype(&CloseHandle)>> pins;
    for(const auto &dir:directories){
        if(!QDir().exists(dir) && (projectInput || (!QDir().mkdir(dir) && !QDir().exists(dir))))return false;
        auto handle=CreateFileW(reinterpret_cast<LPCWSTR>(dir.utf16()),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
                    nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(handle==INVALID_HANDLE_VALUE)return false;
        pins.emplace_back(handle,CloseHandle);
        if(!safeDirectory(dir))return false;
    }
    QByteArray bytes;
    if(write){
        bytes=text.toUtf8();error="Invalid text or size over 64 KiB";
        if(bytes.size()>limit || !validText(bytes))return false;
        if(generatedDocument(extension)){
            error="Document generation failed";
            if(!renderDocument(extension,text,bytes))return false;
        }
    }
    QString file=path+"/"+name;
    error=write?"Could not create file: access denied or filesystem error":"File missing or unreadable";
    HANDLE h;
    const int dot=name.lastIndexOf('.');
    QString candidate=name;
    const bool create=write && !expected;
    // A task may regenerate a file it created itself in TaskFiles; files from earlier tasks keep their content
    // and the new version gets a numbered name.
    const bool ownedFile=create && !draft && !projectInput && !index && !AgentContents::isSourceFile(name);
    // When the requested name belongs to an earlier task, this task's file has a numbered name: a later write
    // of the same requested name goes to that file, not to yet another number.
    const QString ownedKey=name.toCaseFolded();
    const auto owned=snapshot.value("ownedTaskFiles").toObject();
    // Flow mode: an output declared by the open flow node belongs to the flow and keeps its name in every task,
    // replacing the version an earlier task left (docs/FlowChartAgent_Progetto.md, "File prodotti dal flusso").
    const bool flowOutput=ownedFile && flowOwnsOutput(name);
    if(ownedFile){
        const QString previous=snapshot.value("taskFileNames").toObject().value(ownedKey).toString();
        if(flowOutput)candidate=name;
        else if(!previous.isEmpty() && owned.contains(previous.toCaseFolded()))candidate=previous;
    }
    bool replaced=false;
    lastTaskFileReplaced=false;
    for(int suffix=0;;){
        file=path+"/"+candidate;
        h=CreateFileW(reinterpret_cast<LPCWSTR>(file.utf16()),create?(GENERIC_WRITE|DELETE):GENERIC_READ,
                         create?0:expected?(FILE_SHARE_READ|FILE_SHARE_DELETE):FILE_SHARE_READ,
                         nullptr,create?CREATE_NEW:OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(h!=INVALID_HANDLE_VALUE)break;
        const auto cause=GetLastError();
        if(!create || (cause!=ERROR_FILE_EXISTS && cause!=ERROR_ALREADY_EXISTS))return false;
        if(ownedFile && (owned.contains(candidate.toCaseFolded()) || (flowOutput && candidate==name))){
            h=CreateFileW(reinterpret_cast<LPCWSTR>(file.utf16()),GENERIC_WRITE|DELETE,0,
                          nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if(h!=INVALID_HANDLE_VALUE){replaced=true;break;}
        }
        QString tail="_"+QString::number(++suffix);
        candidate=name.left(qMin(dot,96-int(tail.size())))+tail+name.mid(dot);
    }
    std::unique_ptr<void,decltype(&CloseHandle)> guard(h,CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(h,&info) || GetFileType(h)!=FILE_TYPE_DISK || info.nNumberOfLinks!=1 ||
       (info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)))return false;
    if(replaced && !SetEndOfFile(h))return false;
    // From here the file belongs to this task, also after a stop before the next checkpoint (roadmap P1).
    if(ownedFile && !sql("INSERT OR REPLACE INTO task_files(task_id,requested,actual) VALUES(?,?,?)",{taskId,ownedKey,candidate})){
        if(!replaced){FILE_DISPOSITION_INFO dispose{TRUE};SetFileInformationByHandle(h,FileDispositionInfo,&dispose,sizeof(dispose));}
        error="Could not record the file for this task";
        return false;
    }
    DWORD count=0;
    if(expected){
        error="File missing, non-text or over 64 KiB";
        if(info.nFileSizeHigh || info.nFileSizeLow>limit)return false;
        QByteArray original(info.nFileSizeLow,Qt::Uninitialized);
        if(!ReadFile(h,original.data(),original.size(),&count,nullptr) || count!=DWORD(original.size()) ||
           !validText(original))return false;
        const auto previous=expected->toUtf8();
        const qsizetype first=original.indexOf(previous);
        if(previous.isEmpty() || first<0 || original.indexOf(previous,first+1)>=0){
            error="The original snippet must occur exactly once.";
            return false;
        }
        original.replace(first,previous.size(),bytes);
        if(original.size()>limit){error="The edited file exceeds 64 KiB.";return false;}
        QSaveFile replacement(file);
        error="Could not save the edit atomically";
        if(!replacement.open(QIODevice::WriteOnly) || replacement.write(original)!=original.size())return false;
        // Windows requires the current file handle to be closed before QSaveFile commits.
        guard.reset();
        return replacement.commit();
    }
    if(write){
        if(WriteFile(h,bytes.constData(),bytes.size(),&count,nullptr) && count==DWORD(bytes.size()) && FlushFileBuffers(h)){
            if(createdName)*createdName=candidate;
            if(ownedFile){
                auto files=owned;
                files[candidate.toCaseFolded()]=candidate;
                snapshot["ownedTaskFiles"]=files;
                auto requested=snapshot.value("taskFileNames").toObject();
                requested[ownedKey]=candidate;
                snapshot["taskFileNames"]=requested;
            }
            lastTaskFileReplaced=replaced;
            return true;
        }
        if(!replaced){FILE_DISPOSITION_INFO dispose{TRUE};SetFileInformationByHandle(h,FileDispositionInfo,&dispose,sizeof(dispose));}
        return false;
    }
    const bool binary=raw && generatedDocument(extension);
    const DWORD readLimit=binary?4*1024*1024:maxTextBytes>0?maxTextBytes:limit;
    error=binary?"Document exceeds 4 MiB":maxTextBytes>0?
        QString("File is not UTF-8 text or exceeds %1 bytes").arg(readLimit):"File is not text or exceeds 64 KiB";
    if(info.nFileSizeHigh || info.nFileSizeLow>readLimit)return false;
    bytes.resize(info.nFileSizeLow);
    if(!ReadFile(h,bytes.data(),bytes.size(),&count,nullptr) || count!=DWORD(bytes.size()) || (!binary && !validText(bytes)))return false;
    if(raw)*raw=bytes;
    if(!binary)text=QString::fromUtf8(bytes);
    return true;
}
