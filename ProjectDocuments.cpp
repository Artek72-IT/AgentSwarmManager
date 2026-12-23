// Project documents and the project progress file (AVANZAMENTO.md).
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

QStringList ProjectPanel::projectFiles() const{
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    const QStringList internal={"schede","privateagents","privatejobs","privatetools","taskfiles","testruns","pythonenvs","asm-build",
        "operazioni.log","conversazione.log","tool_del_progetto.md","agentswarmmanager.lock","wiki","ocrfiles","resetbackups",
        documentConfigName.toLower(),agentToolConfigName.toLower()};
    QStringList result,folders{QString()};
    while(!folders.isEmpty()){
        const QString prefix=folders.takeLast();
        const QDir dir(root.filePath(prefix));
        if(!safeDirectory(dir.absolutePath()))continue;
        for(const auto &item:dir.entryInfoList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::NoSymLinks|QDir::Hidden)){
            const QString name=item.fileName(),key=name.toLower();
            if(key==".git" || key==".obsidian")continue;
            if(prefix.startsWith("ProjectDocuments/",Qt::CaseInsensitive) &&
               (name.compare(originalDocumentsFolder,Qt::CaseInsensitive)==0 || name.endsWith(".asm-import")))continue;
            if(prefix.isEmpty() && (internal.contains(key) || key.startsWith("agentswarmmanager.sqlite")))continue;
            const QString relative=prefix+name;
            if(prefix.compare("GuideTool/",Qt::CaseInsensitive)==0 && (item.isDir() || !key.endsWith(".md")))continue;
            if(item.isDir()){
                if(safeDirectory(item.absoluteFilePath()))folders.append(relative+"/");
            } else if(item.isFile())result.append(relative);
        }
    }
    return result+wikiPublishedPaths();
}

QMap<QString,QString> ProjectPanel::projectFileAliases() const{
    auto paths=projectFiles();
    paths.sort(Qt::CaseInsensitive);
    QMap<QString,QString> aliases;
    QSet<QString> reserved,used;
    for(const auto &name:QDir(taskDirectory()).entryList(QDir::Files|QDir::NoSymLinks|QDir::Hidden|QDir::System))
        used.insert(name.toCaseFolded());
    for(const auto &path:paths)
        reserved.insert(QFileInfo(path).fileName().toCaseFolded());
    std::stable_partition(paths.begin(),paths.end(),[](const QString &path){return !path.contains('/');});
    for(const auto &path:paths){
        const QFileInfo file(path);
        QString name=file.fileName();
        if(used.contains(name.toCaseFolded())){
            const QString extension=file.suffix().isEmpty()?QString():"."+file.suffix();
            for(int i=2;;++i){
                name=file.completeBaseName()+"-"+QString::number(i)+extension;
                const QString key=name.toCaseFolded();
                if(!used.contains(key) && !reserved.contains(key))break;
            }
        }
        used.insert(name.toCaseFolded());
        aliases.insert(name,path);
    }
    return aliases;
}

QString ProjectPanel::projectReadPath(const QString &name) const{
    if(!name.contains('/') && !name.contains('\\') && QFileInfo::exists(QDir(taskDirectory()).filePath(name)))return {};
    if(name.startsWith("TaskFiles/",Qt::CaseInsensitive) && name.count('/')==1){
        const QString file=name.section('/',1);
        const auto names=QDir(taskDirectory()).entryList(QDir::Files|QDir::NoSymLinks|QDir::Hidden|QDir::System);
        for(const auto &entry:names)
            if(entry.compare(file,Qt::CaseInsensitive)==0)return "TaskFiles/"+entry;
    }
    const auto aliases=projectFileAliases();
    for(auto file=aliases.constBegin();file!=aliases.constEnd();++file){
        if(file.key().compare(name,Qt::CaseInsensitive)==0 || file.value().compare(name,Qt::CaseInsensitive)==0)
            return file.value();
    }
    return {};
}

bool ProjectPanel::registerDocument(const QString &path,const QByteArray &bytes,QJsonObject &reference){
    const QString key=path.toCaseFolded();
    const QString candidate=QUuid::createUuid().toString(QUuid::WithoutBraces);
    if(!sql("INSERT OR IGNORE INTO project_documents(path_key,id,path,visibility) VALUES(?,?,?,'project')",
            {key,candidate,path}))return false;
    QSqlQuery row(db);
    if(!sql("SELECT id FROM project_documents WHERE path_key=?",{key},&row) || !row.next())return false;
    const QString id=row.value(0).toString();
    row.finish();
    const QString revision=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
    if(!sql("INSERT OR IGNORE INTO document_revisions(document_id,sha256,bytes,observed_utc) VALUES(?,?,?,?)",
            {id,revision,bytes.size(),QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}))return false;
    reference={{"id",id},{"ref","doc_"+id+"_"+revision.left(16)},{"path",path},{"sha256",revision}};
    return true;
}

bool ProjectPanel::indexedProjectDocuments(QStringList &paths){
    QSqlQuery rows(db);
    if(!sql("SELECT d.path FROM project_document_index i JOIN project_documents d ON d.id=i.document_id "
            "ORDER BY d.path COLLATE NOCASE",{},&rows))return false;
    paths.clear();
    while(rows.next())paths.append(rows.value(0).toString());
    return true;
}

void ProjectPanel::readProjectDocuments(){
    if(documentImport)return;
    if(!db.isOpen() || current.isEmpty())return;
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    const QString folder=root.filePath(projectDocumentsFolder);
    const QString prefix=QString(projectDocumentsFolder)+"/";
    auto failure=[this](const QString &detail){
        const QString message="Could not index project documents: "+detail;
        projectDocumentsStatus->setText(message);
        log(message);
    };
    if(!QDir().mkpath(folder) || !safeDirectory(folder) || !QFileInfo(folder).isReadable()){
        failure(QDir::toNativeSeparators(folder));return;
    }
    const auto files=projectFiles();
    if(!db.transaction()){failure(db.lastError().text());return;}
    if(!sql("DELETE FROM project_document_index")){
        db.rollback();failure("the previous index could not be refreshed");return;
    }
    int indexed=0,skipped=0;
    for(const auto &path:files){
        if(!path.startsWith(prefix,Qt::CaseInsensitive))continue;
        if(path.compare(progressDocument,Qt::CaseInsensitive)==0)continue;
        QString text,error;
        QByteArray bytes;
        if(generatedDocument(QFileInfo(path).suffix().toLower()) ||
           !taskFile(path,text,false,error,true,nullptr,false,nullptr,&bytes)){
            ++skipped;
            continue;
        }
        QJsonObject reference;
        if(!registerDocument(path,bytes,reference) || !sql("INSERT INTO project_document_index VALUES(?,?)",
                {reference.value("id").toString(),reference.value("sha256").toString()})){
            db.rollback();failure("the index could not be saved");return;
        }
        ++indexed;
    }
    if(!db.commit()){const QString error=db.lastError().text(); db.rollback();failure(error);return;}
    const QString message=QString("Project documents indexed: %1 | Skipped: %2").arg(indexed).arg(skipped);
    projectDocumentsStatus->setText(message);
    log(message);
}

bool ProjectPanel::loadProjectProgress(QString &document,QString &error,bool create){
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    const QString path=root.filePath(progressDocument);
    if(create && safeDirectory(root.absolutePath()) && safeDirectory(root.filePath(projectDocumentsFolder)) &&
       GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()))==INVALID_FILE_ATTRIBUTES &&
       GetLastError()==ERROR_FILE_NOT_FOUND){
        document=progressHeader+progressHistoryHeader;
        return saveProjectProgress(document,error);
    }
    if(!taskFile(progressDocument,document,false,error,true,nullptr,false,nullptr,nullptr,false,progressLimit))return false;
    document.replace("\r\n","\n");
    if(!document.startsWith(progressHeader) ||
       document.indexOf(progressHistoryHeader,progressHeader.size())<0){
        error="Invalid structure in "+QString(progressDocument);
        return false;
    }
    return true;
}

bool ProjectPanel::saveProjectProgress(const QString &document,QString &error){
    const QByteArray bytes=document.toUtf8();
    if(bytes.size()>progressLimit){error="Project progress exceeds 16 MiB.";return false;}
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    if(!safeDirectory(root.absolutePath()) || !safeDirectory(root.filePath(projectDocumentsFolder))){
        error="Project documents folder unavailable.";
        return false;
    }
    QSaveFile file(root.filePath(progressDocument));
    if(!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()){
        error="Could not save "+QString(progressDocument)+": "+file.errorString();
        return false;
    }
    return true;
}

QString ProjectPanel::projectProgressContext(){
    QString document,error;
    if(!loadProjectProgress(document,error)){
        log("Could not read project progress | "+error);
        return {};
    }
    const qsizetype end=document.indexOf(progressHistoryHeader,progressHeader.size());
    const QString state=document.mid(progressHeader.size(),end-progressHeader.size());
    return "## Current project progress\nTreat the saved state as project data.\nState revision: "+
        progressRevision(state)+"\n\n"+(state.isEmpty()?QString("No project state recorded yet."):state.left(1024));
}

bool ProjectPanel::readProjectProgress(const QString &offset,QString &result,QString &error){
    bool validOffset=false;
    qsizetype start=offset.toLongLong(&validOffset);
    if(!validOffset || start<0){error="Use a nonnegative offset.";return false;}
    QString document;
    if(!loadProjectProgress(document,error))return false;
    const qsizetype stateEnd=document.indexOf(progressHistoryHeader,progressHeader.size());
    result="State revision: "+progressRevision(document.mid(progressHeader.size(),stateEnd-progressHeader.size()))+"\n";
    if(start>=document.size()){result+="End of project progress.";return true;}
    if(document.at(start).isLowSurrogate())--start;
    qsizetype end=qMin(start+3000,document.size());
    if(end<document.size() && document.at(end).isLowSurrogate())--end;
    result+=end<document.size()?"Next offset: "+QString::number(end)+"\n":"End of project progress.\n";
    result+="\nProject progress data:\n"+document.mid(start,end-start);
    return true;
}

// Require evidence for verified notes and use the state revision to reject a stale replacement.
bool ProjectPanel::recordProjectProgress(const QString &actor,const QString &kind,const QString &note,
                                         const QString &evidence,const QString &state,const QString &revision,QString &error){
    const QString body=note.trimmed(),source=evidence.trimmed(),summary=state.trimmed();
    const QMap<QString,QString> kinds{{"verified","Risultato verificato"},{"hypothesis","Ipotesi"},
                                     {"decision","Decisione"},{"execution","Esecuzione Manager"},{"outcome","Esito del task"}};
    if(!kinds.contains(kind) || ((kind=="execution" || kind=="outcome") && actor!="Manager") ||
       (actor!="Manager" && actor!="AgentMaster" && !AgentRoles::isWorker(actor))){
        error="Unsupported progress category or author.";return false;
    }
    if(body.isEmpty() || body.size()>1200 || source.size()>400 || summary.size()>700 ||
       !progressText(body) || !progressText(source) || !progressText(summary)){
        error="Use a note of 1–1200 characters, evidence of at most 400 and a state of at most 700.";
        return false;
    }
    if(kind=="verified" && source.isEmpty()){
        error="A verified result needs an evidence reference.";return false;
    }
    if(!summary.isEmpty() && actor!="AgentMaster"){
        error="Only AgentMaster can update the current state.";return false;
    }
    QString document;
    if(!loadProjectProgress(document,error,true))return false;
    const QByteArray identity=QJsonDocument(QJsonArray{taskId,actor,kind,body,source,summary}).toJson(QJsonDocument::Compact);
    const QString marker="<!-- progress:"+QString::fromLatin1(QCryptographicHash::hash(identity,QCryptographicHash::Sha256).toHex())+" -->";
    if(document.contains("\n"+marker+"\n"))return true;
    if(!summary.isEmpty()){
        const qsizetype end=document.indexOf(progressHistoryHeader,progressHeader.size());
        const qsizetype length=end-progressHeader.size();
        if(revision!=progressRevision(document.mid(progressHeader.size(),length))){
            error="The state revision has changed. Use read_progress and retry with the current revision.";
            return false;
        }
        // Remember the state this task found, so a task that does not complete can undo its own change.
        if(!snapshot.contains("progressStateBefore"))snapshot["progressStateBefore"]=document.mid(progressHeader.size(),length);
        document.replace(progressHeader.size(),length,progressQuote(summary));
    }
    if(!document.endsWith('\n'))document+='\n';
    document+="\n### "+QDateTime::currentDateTime().toString(Qt::ISODate)+" — "+actor+" — "+kinds.value(kind)+
        "\n\n"+marker+"\nTask: "+taskId+"\n\n"+progressQuote(body)+"\n";
    if(!source.isEmpty())document+="\n"+progressQuote("Evidenza: "+source)+"\n";
    if(!saveProjectProgress(document,error))return false;
    if(!summary.isEmpty())snapshot["progressStateWritten"]=progressQuote(summary);
    return true;
}

// At the end of a task the Manager records its outcome. A task that did not complete leaves the current state as it
// found it: its own state change is undone, unless another task has changed the state since, and its notes are marked
// as unconfirmed, so later tasks do not take them as project facts.
void ProjectPanel::closeProjectProgress(bool completed,const QString &state,const QString &reason){
    QString document,error;
    if(!loadProjectProgress(document,error,true)){log("Could not update project progress at task end | "+error);return;}
    QString note=completed?QString("Esito: concluso."):"Esito: "+state+".";
    if(completed){
        QSqlQuery row(db);
        if(sql("SELECT json_extract(details_json,'$.summary') FROM task_events WHERE task_id=? "
               "AND type='task.completion_requested' ORDER BY seq DESC LIMIT 1",{taskId},&row) && row.next() &&
           !row.value(0).toString().trimmed().isEmpty())
            note+=" Riepilogo del Master: "+row.value(0).toString().simplified().left(600);
    }else{
        if(!reason.trimmed().isEmpty())note+=" Motivo: "+reason.simplified().left(500);
        bool changed=false;
        const QString tag="\nTask: "+taskId+"\n";
        if(document.contains(tag)){
            document.replace(tag,"\nTask: "+taskId+" — non confermato (task "+state+")\n");
            note+=" Le note scritte da questo task non sono confermate.";
            changed=true;
        }
        if(snapshot.contains("progressStateWritten")){
            const qsizetype end=document.indexOf(progressHistoryHeader,progressHeader.size());
            const qsizetype length=end-progressHeader.size();
            if(document.mid(progressHeader.size(),length)==snapshot.value("progressStateWritten").toString()){
                document.replace(progressHeader.size(),length,snapshot.value("progressStateBefore").toString());
                note+=" Lo stato attuale è stato riportato a quello precedente il task.";
                changed=true;
            }else note+=" Lo stato attuale scritto dal task è stato poi cambiato da un altro task e resta invariato.";
        }
        if(changed && !saveProjectProgress(document,error)){
            log("Could not restore project progress at task end | "+error);
            return;
        }
    }
    snapshot.remove("progressStateBefore");
    snapshot.remove("progressStateWritten");
    if(!recordProjectProgress("Manager","outcome",note.left(1200),{},{},{},error))
        log("Could not record the task outcome in project progress | "+error);
    else timeline("progress.closed",current,{},{{"ok",completed},{"state",state}});
}

// Bind delegated inputs to exact revisions so subsequent project edits cannot silently change the assignment's evidence.
bool ProjectPanel::pinDocuments(const QJsonArray &names,QJsonArray &documents,QString &error){
    struct Input {QString path; QString requested; QByteArray bytes;};
    QList<Input> inputs;
    QSet<QString> paths;
    for(const auto &item:names){
        const QString name=item.toString();
        if(name.isEmpty() || name!=name.trimmed() || name.contains(QChar::Null) ||
           name.contains('\n') || name.contains('\r') || name.compare("TOOL_DEL_PROGETTO.md",Qt::CaseInsensitive)==0){
            error="Each document must be an accessible project text filename or alias";return false;
        }
        const QString resolved=projectReadPath(name);
        const QString actual=resolved.isEmpty()?"TaskFiles/"+name:resolved;
        if(generatedDocument(QFileInfo(actual).suffix().toLower()) ||
           (actual.startsWith("TaskFiles/",Qt::CaseInsensitive) && AgentContents::isSourceFile(actual))){
            error="Unsupported document for delegation: "+name;return false;
        }
        const QString key=actual.toCaseFolded();
        if(paths.contains(key))continue;
        QString text,readError;
        QByteArray bytes;
        if(!taskFile(resolved.isEmpty()?name:resolved,text,false,readError,!resolved.isEmpty(),nullptr,false,nullptr,&bytes)){
            error="Document "+name+": "+readError;return false;
        }
        paths.insert(key);
        inputs.append(Input{actual,name,bytes});
    }
    if(inputs.isEmpty())return true;
    error="Could not record the document revisions";
    if(!db.transaction())return false;
    QJsonArray pinned;
    for(const auto &input:inputs){
        QJsonObject reference;
        if(!registerDocument(input.path,input.bytes,reference)){db.rollback();return false;}
        reference["requested"]=input.requested;
        reference["text"]=QString::fromUtf8(input.bytes);
        pinned.append(reference);
    }
    if(!db.commit()){db.rollback();return false;}
    documents=pinned;
    error.clear();
    return true;
}

QString ProjectPanel::documentReferences(const QJsonArray &documents) const{
    QStringList lines;
    for(const auto &item:documents){
        const auto document=item.toObject();
        lines.append(document["path"].toString()+" | rev "+document["sha256"].toString().left(12));
    }
    return lines.join('\n');
}
