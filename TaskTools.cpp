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

namespace {
using ExperimentChecks::validArtifactName;
bool artifactBytes(const QString &path,QByteArray &bytes);
bool saveArtifact(const QString &path,const QByteArray &bytes);
QString sha256(const QByteArray &bytes){
    return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}
constexpr int limit=65536;
constexpr DWORD progressLimit=16*1024*1024;
const QString progressHeader="# Avanzamento del progetto\n\n## Stato attuale\n\n";
const QString progressHistoryHeader="\n\n## Aggiornamenti\n";
const QString documentConfigName="FORMATI_PROGETTO.json";
const QString agentToolConfigName="TOOL_AGENTI.json";
bool generatedDocument(const QString &extension){
    return extension=="pdf" || extension=="docx" || extension=="odt";
}
// The Master tends to reread the progress file to "update" it: point it at record_progress instead.
QString progressHint(const QString &name){
    if(QFileInfo(QString(name).replace('\\','/')).fileName().compare("AVANZAMENTO.md",Qt::CaseInsensitive)!=0)return {};
    return " This is the project progress, kept by the Manager. To update it, call record_progress once; "
           "do not read this file again.";
}

bool safeDirectory(const QString &path){
    auto attr=GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    return attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_DIRECTORY) && !(attr&FILE_ATTRIBUTE_REPARSE_POINT);
}
bool validText(const QByteArray &data){
    QStringDecoder decoder(QStringDecoder::Utf8,QStringConverter::Flag::Stateless);
    QString value=decoder.decode(data);
    return !decoder.hasError() && !value.contains(QChar::Null);
}

QString progressRevision(const QString &state){
    return QString::fromLatin1(QCryptographicHash::hash(state.toUtf8(),QCryptographicHash::Sha256).toHex());
}

QString progressQuote(QString text){
    text.replace('\n',"\n> ");
    return "> "+text;
}

bool progressText(const QString &text){
    return std::all_of(text.constBegin(),text.constEnd(),[](QChar ch){
        return ch.category()!=QChar::Other_Control || ch=='\n' || ch=='\t';
    });
}

bool renderDocument(const QString &extension, const QString &text, QByteArray &bytes){
    QBuffer buffer;
    if(!buffer.open(QIODevice::WriteOnly))return false;
    if(extension=="docx"){
        const QString ns="http://schemas.openxmlformats.org/wordprocessingml/2006/main";
        QByteArray document;
        QXmlStreamWriter xml(&document);
        xml.writeStartDocument();
        xml.writeStartElement(ns,"document");
        xml.writeDefaultNamespace(ns);
        xml.writeStartElement(ns,"body");
        QString normalized=text;
        normalized.replace("\r\n","\n").replace('\r','\n');
        for(const auto &line:normalized.split('\n')){
            xml.writeStartElement(ns,"p");
            xml.writeStartElement(ns,"r");
            xml.writeStartElement(ns,"t");
            xml.writeAttribute("xml:space","preserve");
            xml.writeCharacters(line);
            xml.writeEndElement();
            xml.writeEndElement();
            xml.writeEndElement();
        }
        xml.writeEndDocument();
        if(xml.hasError())return false;

        QZipWriter zip(&buffer);
        zip.addFile("[Content_Types].xml",
            "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
            "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
            "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
            "</Types>");
        zip.addFile("_rels/.rels",
            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
            "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>"
            "</Relationships>");
        zip.addFile("word/document.xml",document);
        zip.close();
        if(zip.status()!=QZipWriter::NoError)return false;
    }else{
        QTextDocument document;
        document.setPlainText(text);
        if(extension=="pdf"){
            QPdfWriter writer(&buffer);
            document.print(&writer);
        }else{
            QTextDocumentWriter writer(&buffer,"odf");
            if(!writer.write(&document))return false;
        }
    }
    bytes=buffer.data();
    return !bytes.isEmpty() && (extension!="pdf" || (bytes.startsWith("%PDF-") && bytes.trimmed().endsWith("%%EOF")));
}
}

QString ProjectPanel::taskDirectory() const{
    return QFileInfo(db.databaseName()).absolutePath()+"/TaskFiles";
}

bool ProjectPanel::saveApiTaskMarkdown(const QString &id,const QString &name,const QString &text){
    return saveApiTaskFile(id,name,text.toUtf8());
}

bool ProjectPanel::saveApiTaskFile(const QString &id,const QString &name,const QByteArray &bytes){
    if(QUuid(id).isNull() || (name.startsWith("Artifacts/")?
        !validArtifactName(name.mid(10)):!validArtifactName(name)))return false;
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    const QString runs=root.filePath("TestRuns");
    const QString run=QDir(runs).filePath(id);
    if(!safeDirectory(root.absolutePath()) || !QDir().mkpath(runs) || !safeDirectory(runs) ||
       !QDir().mkpath(run) || !safeDirectory(run))return false;
    const QString path=QDir(run).filePath(name);
    const QString directory=QFileInfo(path).absolutePath();
    if(!QDir().mkpath(directory) || !safeDirectory(directory))return false;
    if(QFileInfo(path).isSymLink())return false;
    return saveArtifact(path,bytes);
}

// Record test inputs and configuration fingerprints at submission for later comparison with the execution trace.
bool ProjectPanel::recordApiExperiment(const QString &id,const QJsonObject &data,int tokenBudget){
    QJsonArray agents,documents;
    const auto profiles=data.value("profiles").toObject();
    for(auto it=profiles.begin();it!=profiles.end();++it){
        const auto p=it.value().toObject();
        agents.append(QJsonObject{{"id",it.key()},{"provider",p.value("provider")},{"model",p.value("model")},
            {"reasoning",p.value("effort")},{"max_output_tokens",p.value("maxOutputTokens")},
            {"cloud_turn_memory",p.value("cloudTurnMemory")},{"prompt_cache_affinity",p.value("promptCacheAffinity")},
            {"markdown_sha256",sha256(p.value("md").toString().toUtf8())}});
    }
    QSqlQuery rows(db);
    if(!sql("SELECT d.path,i.sha256,r.bytes FROM project_document_index i "
            "JOIN project_documents d ON d.id=i.document_id JOIN document_revisions r "
            "ON r.document_id=i.document_id AND r.sha256=i.sha256 ORDER BY d.path",{},&rows))return false;
    while(rows.next())documents.append(QJsonObject{{"path",rows.value(0).toString()},
        {"sha256",rows.value(1).toString()},{"bytes",rows.value(2).toLongLong()}});
    rows.finish();
    QJsonObject settings;
    for(const auto key:{"localOnly","port","reviewThreshold","reviewLimit","masterLimit","useCondenser",
                        "useFlow","flowApproval","condenserTriggerTokens","condenserSummaryTokens","reviewHtml",
                        "useMarkdownMemory","pauseManagerRequests","apiLocalModel","agentToolOptions","decisionConfiguration"})
        if(data.contains(key))settings[key]=data.value(key);
    const auto checks=data.value("apiChecks").toArray();
    const QJsonObject manifest{{"schema_version",1},{"task_id",id},
        {"queued_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"assignment_sha256",sha256(data.value("apiAssignment").toString().toUtf8())},
        {"cloud_token_budget",tokenBudget},{"agents",agents},{"settings",settings},
        {"indexed_documents",documents},{"approved_tools_at_queue",testedTools()},{"checks",checks}};
    const QString checkJson=QString::fromUtf8(QJsonDocument(checks).toJson(QJsonDocument::Compact));
    return sql("INSERT INTO api_experiments(task_id,checks_json) VALUES(?,?)",{id,checkJson}) &&
        saveApiTaskFile(id,"Manifest.json",QJsonDocument(manifest).toJson());
}

void ProjectPanel::captureApiOutput(const QString &name,const QString &requested){
    if(!snapshot.contains("apiAssignment") || !validArtifactName(name))return;
    QString requestedName=requested;
    if(requested.isEmpty()){
        QSqlQuery row(db);
        if(!sql("SELECT requested FROM api_test_artifacts WHERE task_id=? AND name=?",{taskId,name},&row) || !row.next())return;
        requestedName=row.value(0).toString();
        row.finish();
        if(!sql("DELETE FROM api_test_artifacts WHERE task_id=? AND name=?",{taskId,name}))return;
    }
    QString text,error;
    QByteArray bytes;
    if(!taskFile(name,text,false,error,false,nullptr,false,nullptr,&bytes) ||
       !saveApiTaskFile(taskId,"Artifacts/"+name,bytes) ||
       !sql("INSERT OR REPLACE INTO api_test_artifacts VALUES(?,?,?,?,?)",
            {taskId,name,requestedName,sha256(bytes),bytes.size()}))
        log("Could not archive experiment output | "+taskId+" | "+name);
}

bool ProjectPanel::apiArtifacts(const QString &id,QJsonArray &artifacts){
    QSqlQuery rows(db);
    if(!sql("SELECT name,requested,sha256,bytes FROM api_test_artifacts WHERE task_id=? ORDER BY name",{id},&rows))
        return false;
    while(rows.next())artifacts.append(QJsonObject{{"file",rows.value(0).toString()},
        {"requested",rows.value(1).toString()},{"sha256",rows.value(2).toString()},
        {"bytes",rows.value(3).toLongLong()},{"path","TestRuns/"+id+"/Artifacts/"+rows.value(0).toString()}});
    return true;
}

bool ProjectPanel::saveApiExecution(const QString &id,const QJsonArray &artifacts){
    QSqlQuery rows(db);
    if(!sql("SELECT type,actor,operation_id,elapsed_ms,details_json FROM task_events WHERE task_id=? "
            "AND type IN ('api.started','api.finished','file.revision_read','tool.execution_input','tool.revision_used',"
            "'decision.route','decision.prefetch','decision.wiki') ORDER BY seq",{id},&rows))
        return false;
    QJsonArray observations;
    while(rows.next())observations.append(QJsonObject{{"event",rows.value(0).toString()},
        {"actor",rows.value(1).toString()},{"operation_id",rows.value(2).toString()},
        {"elapsed_ms",rows.value(3).toLongLong()},
        {"details",QJsonDocument::fromJson(rows.value(4).toByteArray()).object()}});
    return saveApiTaskFile(id,"Execution.json",QJsonDocument(QJsonObject{
        {"task_id",id},{"observations",observations},{"artifacts",artifacts}}).toJson());
}

bool ProjectPanel::apiTaskProgress(const QString &id,const QString &state,QJsonObject &progress){
    QSqlQuery row(db);
    if(!sql("SELECT seq,utc,elapsed_ms,type,actor,details_json FROM task_events WHERE task_id=? "
            "AND type IN ('task.queued','task.started','task.resumed','task.delegated','task.cancel_requested',"
            "'task.canceled','task.blocked','task.finished','api.started','api.finished','tool.started','tool.finished',"
            "'review.requested','review.approved','review.revision_requested','build.started','build.finished',"
            "'web.started','web.finished','manager.request_paused','manager.request_continued','decision.started','decision.route') "
            "ORDER BY seq DESC LIMIT 1",{id},&row))return false;
    QString event,actor;
    QJsonObject detail;
    if(row.next()){
        event=row.value(3).toString();
        actor=row.value(4).toString();
        detail=QJsonDocument::fromJson(row.value(5).toByteArray()).object();
        QJsonObject last{{"seq",row.value(0).toLongLong()},{"utc",row.value(1).toString()},
            {"elapsed_ms",row.value(2).toLongLong()},{"type",event},{"actor",actor}};
        for(const auto key:{"provider","model","action","recipient"})
            if(detail.value(key).isString())last[key]=detail.value(key).toString().left(256);
        progress["last_event"]=last;
    }else progress["last_event"]=QJsonValue::Null;

    QString phase=state;
    const auto worker=active.value(id);
    if(state=="queued"){
        progress["waiting_reason"]=documentImport?"document_import":"scheduler_queue";
        actor.clear();
    }else if(state=="paused"){
        phase="awaiting_approval";
        progress["waiting_reason"]="manager_approval_required";
        if(worker)actor=worker->pausedActor;
    }else if(state=="running"){
        static const QHash<QString,QString> phases{
            {"api.started","model_response"},{"api.finished","processing_response"},{"task.delegated","handoff"},
            {"tool.started","tool_execution"},{"tool.finished","processing_result"},{"review.requested","review"},
            {"review.approved","processing_review"},{"review.revision_requested","handoff"},
            {"build.started","building"},{"build.finished","processing_result"},{"web.started","fetching_document"},
            {"web.finished","processing_result"},{"manager.request_continued","processing_command"},
            {"decision.started","local_decision"},{"decision.route","processing_result"}};
        phase=worker && worker->cancelled?"canceling":phases.value(event,"starting");
        if(event=="api.started" && actor=="AgentInspector" && phase=="model_response")phase="review";
        if(event=="task.delegated" || event=="review.revision_requested" || event=="review.requested")
            actor=detail.value("recipient").toString(event=="review.requested"?QString("AgentInspector"):actor);
        if(actor.isEmpty() && worker)actor=worker->current;
    }else actor.clear();
    progress["phase"]=phase;
    progress["active_agent"]=actor.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(actor);
    if(worker && worker->taskClock.isValid())progress["elapsed_ms"]=worker->taskClock.elapsed();
    return true;
}

// anyTask also reads tasks queued from the Manager window, for the local dashboard; the API contract stays limited to API tasks.
bool ProjectPanel::apiTaskStatus(const QString &id,QJsonObject &result,bool anyTask){
    result={};
    QSqlQuery row(db);
    if(!sql("SELECT state,"
            "(SELECT json_extract(details_json,'$.summary') FROM task_events WHERE task_id=jobs.id "
            "AND type='task.completion_requested' ORDER BY seq DESC LIMIT 1),"
            "(SELECT json_extract(details_json,'$.reason') FROM task_events WHERE task_id=jobs.id "
            "AND type='task.finished' ORDER BY seq DESC LIMIT 1),"
            "(SELECT elapsed_ms FROM task_events WHERE task_id=jobs.id AND type='task.finished' ORDER BY seq DESC LIMIT 1),"
            "(SELECT COALESCE(SUM(used),0) FROM runs WHERE task_id=jobs.id),"
            "api_experiments.checks_json,api_experiments.verification_json,api_test_runs.task_id IS NOT NULL "
            "FROM jobs LEFT JOIN api_test_runs ON api_test_runs.task_id=jobs.id "
            "LEFT JOIN api_experiments ON api_experiments.task_id=jobs.id "
            "WHERE jobs.id=? AND (api_test_runs.task_id IS NOT NULL OR ?)",{id,anyTask},&row))return false;
    if(!row.next())return true;
    const bool apiTask=row.value(7).toBool();
    const QString state=row.value(0).toString();
    const auto worker=active.value(id);
    const bool paused=worker && worker->pausedRequest;
    const bool terminal=state!="in coda" && state!="attivo";
    const QString folder="TestRuns/"+id+"/";
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    result={{"id",id},{"state",paused?"paused":displayTaskState(state).toLower()},
        {"terminal",terminal},{"task_url","/api/v1/tasks/"+id},{"task_file",folder+"Task.md"},
        {"tokens_used",row.value(4).toLongLong()}};
    if(anyTask)result["origin"]=apiTask?"api":"manager";
    if(!apiTask){result.remove("task_url");result.remove("task_file");}
    const bool experimental=!row.isNull(5);
    if(experimental)result["manifest_file"]=folder+"Manifest.json";
    QJsonObject progress;
    if(!apiTaskProgress(id,result.value("state").toString(),progress))return false;
    result["progress"]=progress;
    if(!terminal)return true;
    QString reason=row.value(2).toString();
    if(reason.isEmpty() && state=="interrotto")reason="Manager stopped before the task finished.";
    if(reason.isEmpty() && state=="fallito")reason="The scheduler could not finish this task.";
    result["summary"]=state=="concluso"?row.value(1).toString():QString();
    result["reason"]=reason;
    result["elapsed_ms"]=row.value(3).toLongLong();
    const auto verification=state=="concluso"?QJsonDocument::fromJson(row.value(6).toByteArray()).object():QJsonObject{};
    const bool pendingVerification=experimental && state=="concluso" && verification.isEmpty();
    result["verdict"]=verification.value("verdict").toString("unverified");
    result["checks"]=verification.value("checks").toArray();
    if(state!="concluso")result["verification_reason"]="The task did not complete successfully.";
    else if(result["verdict"]=="unverified")result["verification_reason"]=pendingVerification?
        "Verification is not yet available.":"No acceptance checks were supplied.";
    row.finish();
    if(!sql("SELECT elapsed_ms,details_json FROM task_events WHERE task_id=? "
            "AND type IN ('decision.route','decision.prefetch') ORDER BY seq",{id},&row))return false;
    QJsonArray decisions;
    while(row.next()){
        auto detail=QJsonDocument::fromJson(row.value(1).toByteArray()).object();
        detail["elapsed_ms"]=row.value(0).toLongLong();
        decisions.append(detail);
    }
    row.finish();
    result["decisions"]=decisions;
    QJsonArray artifacts;
    if(!apiArtifacts(id,artifacts))return false;
    result["artifacts"]=artifacts;
    result["result_file"]=folder+"Result.md";
    const QFileInfo report(root.filePath(folder+"Result.md"));
    const bool safeRun=safeDirectory(root.filePath("TestRuns")) && safeDirectory(report.absolutePath());
    result["result_saved"]=!pendingVerification && safeRun && report.isFile() && !report.isSymLink();
    const QFileInfo execution(root.filePath(folder+"Execution.json"));
    if(safeRun && execution.isFile() && !execution.isSymLink())result["execution_file"]=folder+"Execution.json";
    return true;
}

// Verify completed experiments against output copies captured for this run, then write the result report.
void ProjectPanel::saveApiTaskResult(const QString &id){
    QJsonObject result;
    if(!apiTaskStatus(id,result) || !result["terminal"].toBool())return;
    const auto artifacts=result.value("artifacts").toArray();
    if(result.contains("manifest_file")){
        if(!saveApiExecution(id,artifacts))log("Could not save experiment observations | "+id);
        if(result["state"]=="completed"){
            QSqlQuery row(db);
            if(!sql("SELECT checks_json FROM api_experiments WHERE task_id=? AND verification_json IS NULL",{id},&row))return;
            if(row.next()){
                const auto checks=QJsonDocument::fromJson(row.value(0).toByteArray()).array();
                row.finish();
                const QDir run(QFileInfo(db.databaseName()).absolutePath()+"/TestRuns/"+id);
                const auto read=[&](const QString &name,QByteArray &bytes,QString &error){
                    QJsonObject exact;
                    QJsonArray matches;
                    for(const auto &value:artifacts){
                        const auto artifact=value.toObject();
                        const QString file=artifact.value("file").toString();
                        if(file.compare(name,Qt::CaseInsensitive)==0)exact=artifact;
                        if(artifact.value("requested").toString().compare(name,Qt::CaseInsensitive)==0)
                            matches.append(artifact);
                    }
                    if(exact.isEmpty() && matches.size()==1)exact=matches.first().toObject();
                    if(exact.isEmpty()){
                        error=matches.size()>1?"Several outputs used this requested name. Specify the saved name.":
                            "This run did not archive the requested output.";
                        return false;
                    }
                    const QString file=exact.value("file").toString();
                    const QString folder=run.filePath("Artifacts");
                    if(!safeDirectory(QFileInfo(run.absolutePath()).absolutePath()) || !safeDirectory(run.absolutePath()) ||
                       !safeDirectory(folder) || !validArtifactName(file) ||
                       !artifactBytes(QDir(folder).filePath(file),bytes) || sha256(bytes)!=exact.value("sha256").toString()){
                        error="The archived output is unreadable or has changed.";
                        return false;
                    }
                    return true;
                };
                const auto verification=ExperimentChecks::evaluate(checks,result.value("summary").toString(),read);
                if(!sql("UPDATE api_experiments SET verification_json=? WHERE task_id=? AND verification_json IS NULL",
                    {QString::fromUtf8(QJsonDocument(verification).toJson(QJsonDocument::Compact)),id}) ||
                    !apiTaskStatus(id,result))return;
            }
        }
    }
    QString body="# Task result\n\nTask ID: "+id+"\n\nState: "+result["state"].toString()+
        "\n\nVerdict: "+result["verdict"].toString()+
        "\n\nElapsed (ms): "+QString::number(result["elapsed_ms"].toInteger())+
        "\n\nTokens used: "+QString::number(result["tokens_used"].toInteger())+"\n";
    const QString summary=result["summary"].toString(),reason=result["reason"].toString();
    if(!summary.isEmpty())body+="\n## Summary\n\n"+summary+"\n";
    if(!reason.isEmpty())body+="\n## Reason\n\n"+reason+"\n";
    if(!result.value("verification_reason").toString().isEmpty())
        body+="\n## Verification\n\n"+result.value("verification_reason").toString()+"\n";
    const auto checks=result.value("checks").toArray();
    if(!checks.isEmpty()){
        body+="\n## Acceptance checks\n";
        for(const auto &value:checks){
            const auto check=value.toObject();
            body+="\n- "+check.value("type").toString()+": "+(check.value("passed").toBool()?"passed":"failed");
            if(!check.value("reason").toString().isEmpty())body+=". "+check.value("reason").toString();
        }
        body+='\n';
    }
    if(!saveApiTaskMarkdown(id,"Result.md",body))log("Could not save API task result | "+id);
}

QStringList ProjectPanel::projectFiles() const{
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    const QStringList internal={"privateagents","privatejobs","privatetools","taskfiles","testruns","pythonenvs","asm-build",
        "operazioni.log","conversazione.log","tool_del_progetto.md","agentswarmmanager.lock","wiki","ocrfiles",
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
       (actor!="Manager" && actor!="AgentMaster" && actor!="AgentWorker")){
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

// Compile Python source with the system interpreter, without running it, and call done with the error, or with an empty
// string when the source compiles or the check cannot run (the review and the run still catch problems then). The check
// runs as pendingProcess, so the Manager keeps answering meanwhile and cancelling the task stops it.
void ProjectPanel::checkPythonSyntax(const QString &name,const QString &source,std::function<void(QString)> done){
    const QString python=pythonExecutable();
    if(python.isEmpty()){done({});return;}
    static const char *check=
        "import sys\n"
        "source=sys.stdin.buffer.read().decode('utf-8')\n"
        "try:\n"
        "    compile(source,sys.argv[1],'exec')\n"
        "except (SyntaxError,ValueError) as error:\n"
        "    line=getattr(error,'lineno',None)\n"
        "    text=(getattr(error,'text',None) or '').rstrip()\n"
        "    print(('line %s: ' % line if line else '')+str(getattr(error,'msg',error))+('\\n    '+text if text else ''))\n"
        "    sys.exit(3)\n";
    auto process=new QProcess(this);
    QProcessEnvironment environment;
    for(const auto &key:{"SystemRoot","WINDIR","TEMP","TMP"}){
        const QString value=qEnvironmentVariable(key);
        if(!value.isEmpty())environment.insert(key,value);
    }
    process->setProcessEnvironment(environment);
    process->setWorkingDirectory(QDir::tempPath());
    process->setProgram(python);
    process->setArguments({"-I","-S","-B","-X","utf8","-c",QString::fromLatin1(check),name});
    QString jobError;
    if(!confineToJob(process,ProcessJobPresets::tool,jobError)){
        log("Python syntax check not confined | "+jobError);
        process->deleteLater();done({});return;
    }
    // done runs once: after the process ends, or if it cannot start.
    auto called=std::make_shared<bool>(false);
    auto complete=[process,done,called](const QString &result){
        if(*called)return;
        *called=true;
        process->deleteLater();
        done(result);
    };
    connect(process,&QProcess::errorOccurred,this,[complete](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)complete({});
    });
    connect(process,&QProcess::started,process,[process,source]{
        process->write(source.toUtf8());
        process->closeWriteChannel();
    });
    connect(process,&QProcess::finished,this,[process,complete](int code,QProcess::ExitStatus status){
        complete(status==QProcess::NormalExit && code==3?
                 QString::fromUtf8(process->readAllStandardOutput()).trimmed().left(1000):QString());
    });
    QTimer::singleShot(30000,process,[process]{if(process->state()!=QProcess::NotRunning)process->kill();});
    pendingProcess=process;
    process->start();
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
    static const QRegularExpression agents(R"(\A(?:AgentMaster|AgentInspector|AgentWorker|AgentWiki|CondenserAgent|FlowChartAgent|AgentCoder(?:[1-9][0-9]*)?)\z)");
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
    // FlowChartAgent only writes the flow: everything it needs is in its request.
    if(actor=="FlowChartAgent" || command=="submit_flow")
        return actor=="FlowChartAgent" && (command=="submit_flow" || command=="report_blocked");
    // While the project flow runs, the Master closes nodes with node_done and the Manager ends the task.
    if(command=="node_done")return actor=="AgentMaster" && flowRunning();
    if(command=="finish_task" && actor=="AgentMaster" && flowRunning())return false;
    // Step mode was removed (stage T7): an older TOOL_AGENTI.json may still list its commands.
    if(command=="submit_plan" || command=="complete_step" || command=="revise_plan")return false;
    if(command=="read_wiki_source" || command=="publish_wiki"){
        if(actor!="AgentWiki")return false;
        const auto wiki=config.value(actor);
        return wiki.isUndefined() || wiki.toArray().contains(command);
    }
    if(command=="read_wiki" || command=="search_wiki"){
        if(actor!="AgentMaster" && actor!="AgentWorker")return false;
        const auto permissions=config.value(actor);
        if(!permissions.isArray())return true;
        const auto allowed=permissions.toArray();
        if(allowed.contains("read_wiki") || allowed.contains("search_wiki"))return allowed.contains(command);
        return config.value("_legacyWikiConsult").toBool(true) && allowed.contains("read_file");
    }
    if(command=="record_progress" || command=="read_progress"){
        if(actor!="AgentMaster" && actor!="AgentWorker")return false;
        if(!config.value("_progressConfigured").toBool())return true;
    }
    auto allowed=config.value(actor);
    if(allowed.isUndefined() && actor.startsWith("AgentCoder"))
        allowed=config.value("AgentCoder");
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

namespace {
bool artifactDirectory(const QString &path){
    return (QDir(path).exists() || QDir().mkpath(path)) && safeDirectory(path);
}

bool artifactBytes(const QString &path,QByteArray &bytes){
    auto handle=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),GENERIC_READ,FILE_SHARE_READ,
                            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return false;
    std::unique_ptr<void,decltype(&CloseHandle)> guard(handle,CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(handle,&info) || GetFileType(handle)!=FILE_TYPE_DISK || info.nNumberOfLinks!=1 ||
       (info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) ||
       info.nFileSizeHigh || info.nFileSizeLow>128*1024*1024)return false;
    DWORD count=0;
    bytes.resize(info.nFileSizeLow);
    return ReadFile(handle,bytes.data(),bytes.size(),&count,nullptr) && count==info.nFileSizeLow;
}

bool saveArtifact(const QString &path,const QByteArray &bytes){
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit();
}

QString numberedArtifact(const QString &name,int version){
    QFileInfo info(name);
    return info.completeBaseName()+"_"+QString::number(version)+"."+info.suffix();
}

bool archiveArtifacts(const QString &task,const QString &guides,const QString &name,
                      const std::optional<QByteArray> &tool,const std::optional<QByteArray> &guide){
    if(!tool && !guide)return true;
    const QString toolArchive=task+"/Revisions",guideArchive=guides+"/Revisions";
    if((tool && !artifactDirectory(toolArchive)) || (guide && !artifactDirectory(guideArchive)))return false;
    for(int version=1;;++version){
        const QString suffix=numberedArtifact(name,version);
        const QString toolPath=toolArchive+"/"+suffix,guidePath=guideArchive+"/"+suffix+".md";
        const bool toolExists=QFileInfo::exists(toolPath),guideExists=QFileInfo::exists(guidePath);
        if(toolExists || guideExists){
            QByteArray existingTool,existingGuide;
            if(toolExists==tool.has_value() && guideExists==guide.has_value() &&
               (!tool || (artifactBytes(toolPath,existingTool) && existingTool==*tool)) &&
               (!guide || (artifactBytes(guidePath,existingGuide) && existingGuide==*guide)))return true;
            continue;
        }
        if(tool && !saveArtifact(toolPath,*tool))return false;
        if(guide && !saveArtifact(guidePath,*guide)){
            if(tool)QFile::remove(toolPath);
            return false;
        }
        return true;
    }
}
}

// Archive the previous artifact pair before replacing it. Restore the pair if saving the guide or indexing fails.
bool ProjectPanel::publishTool(const QString &name,const QString &revision,const QString &job,
                               const QByteArray &tool,const QByteArray &guide,QString &error){
    const QString task=taskDirectory(),guides=QFileInfo(db.databaseName()).absolutePath()+"/GuideTool";
    error="Invalid name, source or guide";
    if(!validArtifactName(name) || QUuid(revision).isNull() || QUuid(job).isNull() ||
       tool.isEmpty() || guide.trimmed().isEmpty() || guide.size()>limit || !validText(guide) ||
       (!name.endsWith(".exe",Qt::CaseInsensitive) && (tool.size()>limit || !validText(tool))))return false;
    error="Tool or guide directory unavailable";
    if(!safeDirectory(QFileInfo(db.databaseName()).absolutePath()) || !artifactDirectory(task) || !artifactDirectory(guides))return false;
    const QString toolPath=task+"/"+name,guidePath=guides+"/"+name+".md";
    std::optional<QByteArray> previousTool,previousGuide;
    error="Could not read the previous version";
    if(QFileInfo::exists(toolPath) && !artifactBytes(toolPath,previousTool.emplace()))return false;
    if(QFileInfo::exists(guidePath) && !artifactBytes(guidePath,previousGuide.emplace()))return false;
    // A publication interrupted by a stop left its journal row: the previous pair was archived then, and the files on
    // disk may mix the new tool with the old guide. The same revision published again is not a new revision either.
    // In both cases nothing is archived (roadmap P1).
    QSqlQuery pending(db);
    error="Could not read the publication journal";
    if(!sql("SELECT 1 FROM publication_journal WHERE name=? UNION ALL "
            "SELECT 1 FROM published_tools WHERE name=? AND revision=?",{name,name,revision},&pending))return false;
    const bool republished=pending.next();
    pending.finish();
    error="Could not archive the previous revision";
    if(!republished && (previousTool!=tool || previousGuide!=guide) &&
       !archiveArtifacts(task,guides,name,previousTool,previousGuide))return false;
    error="Could not save the current version";
    if(!sql("INSERT OR REPLACE INTO publication_journal(name,revision) VALUES(?,?)",{name,revision}))return false;
    const QByteArray digest=QCryptographicHash::hash(tool,QCryptographicHash::Sha256).toHex();
    if(!saveArtifact(toolPath,tool))return false;
    testCrashPoint("publish.tool_saved");
    if(saveArtifact(guidePath,guide) && db.transaction()){
        if(sql("INSERT OR REPLACE INTO published_tools(name,revision,job,digest) VALUES(?,?,?,?)",
               {name,revision,job,QString::fromLatin1(digest)}) &&
           sql("DELETE FROM publication_journal WHERE name=?",{name}) && db.commit())return true;
        db.rollback();
    }
    const bool restoredTool=previousTool?saveArtifact(toolPath,*previousTool):QFile::remove(toolPath);
    const bool restoredGuide=previousGuide?saveArtifact(guidePath,*previousGuide):
        (!QFileInfo::exists(guidePath) || QFile::remove(guidePath));
    if(!restoredTool || !restoredGuide)error+=". Rollback incomplete. See Revisions.";
    else sql("DELETE FROM publication_journal WHERE name=?",{name});
    return false;
}

bool ProjectPanel::publishGuide(const QString &name,const QByteArray &guide,QString &error){
    const QString task=taskDirectory(),guides=QFileInfo(db.databaseName()).absolutePath()+"/GuideTool";
    error="Invalid name, guide or directory";
    if(!validArtifactName(name) || guide.trimmed().isEmpty() || guide.size()>limit || !validText(guide) ||
       !safeDirectory(QFileInfo(db.databaseName()).absolutePath()) || !artifactDirectory(guides))return false;
    const QString path=guides+"/"+name+".md";
    QByteArray previous;
    if(QFileInfo::exists(path)){
        error="Could not read the previous guide";
        if(!artifactBytes(path,previous))return false;
        if(previous==guide)return true;
        error="Could not archive the guide";
        if(!archiveArtifacts(task,guides,name,std::nullopt,previous))return false;
    }
    error="Could not save the guide";
    if(!saveArtifact(path,guide))return false;
    return true;
}

bool ProjectPanel::archiveRejectedTool(const QString &name){
    const QString file=snapshot["reviewLanguage"]=="cpp"?QFileInfo(name).completeBaseName()+".cpp":name;
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    const QString guides=root+"/GuideTool";
    return validArtifactName(file) && safeDirectory(root) && artifactDirectory(taskDirectory()) &&
        artifactDirectory(guides) && archiveArtifacts(taskDirectory(),guides,file,reviewSource.toUtf8(),reviewGuide.toUtf8());
}

QJsonArray ProjectPanel::testedTools(){
    QSqlQuery rows(db);
    QJsonArray result;
    if(!sql("SELECT name,revision,job,digest FROM published_tools ORDER BY name",{},&rows))return result;
    const QString guides=QFileInfo(db.databaseName()).absolutePath()+"/GuideTool";
    while(rows.next()){
        const QString name=rows.value(0).toString();
        if(!QFileInfo(QDir(taskDirectory()).filePath(name)).isFile() || !QFileInfo(guides+"/"+name+".md").isFile())continue;
        result.append(QJsonObject{{"file",name},{"revision",rows.value(1).toString()},
                                 {"job",rows.value(2).toString()},{"digest",rows.value(3).toString()}});
    }
    return result;
}

// Private tools are installed by the user in PrivateTools/<folder>/: the program (.py or .exe), GUIDA.md and tool.json
// {"program": "name.py", "secrets": ["VARIABLE", ...]}. Agents see the name and the guide and run them with run_tool;
// their files stay outside the agents' file operations, and no review applies. The Manager passes each one only the
// secrets it declares, from its own environment, plus ASM_PRIVATE_DIR (the tool's data folder) and ASM_CALL_ID.
QJsonArray ProjectPanel::privateTools(){
    QJsonArray result;
    const QString root=QFileInfo(db.databaseName()).absolutePath()+"/PrivateTools";
    if(!QFileInfo(root).isDir() || !safeDirectory(root))return result;
    static const QRegularExpression variable(R"(\A[A-Z][A-Z0-9_]{1,63}\z)");
    const QStringList reserved={"PATH","SYSTEMROOT","WINDIR","TEMP","TMP","OPENAI_API_KEY","OPENAI_ADMIN_KEY",
        "DEEPSEEK_API_KEY","ANTHROPIC_API_KEY"};
    QSet<QString> names;
    for(const auto &published:testedTools())names.insert(published.toObject()["file"].toString().toCaseFolded());
    for(const auto &folder:QDir(root).entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDir::Name)){
        const QString dir=folder.absoluteFilePath();
        QFile manifest(dir+"/tool.json"),guideFile(dir+"/GUIDA.md");
        if(!safeDirectory(dir) || QFileInfo(manifest).isSymLink() || QFileInfo(guideFile).isSymLink() ||
           !manifest.open(QIODevice::ReadOnly) || manifest.size()>limit || !guideFile.open(QIODevice::ReadOnly) ||
           guideFile.size()>limit){
            log("Private tool ignored: tool.json or GUIDA.md missing | "+folder.fileName());continue;
        }
        const auto spec=QJsonDocument::fromJson(manifest.readAll()).object();
        const QByteArray guide=guideFile.readAll();
        const QString program=spec["program"].toString();
        const QString suffix=QFileInfo(program).suffix().toLower();
        QFile programFile(dir+"/"+program);
        if(!validArtifactName(program) || (suffix!="py" && suffix!="exe") || QFileInfo(programFile).isSymLink() ||
           !QFileInfo(programFile).isFile() || !validText(guide) || guide.trimmed().isEmpty() ||
           names.contains(program.toCaseFolded()) || !programFile.open(QIODevice::ReadOnly)){
            log("Private tool ignored: invalid program, guide or duplicate name | "+folder.fileName());continue;
        }
        QCryptographicHash digest(QCryptographicHash::Sha256);
        if(!digest.addData(&programFile)){log("Private tool ignored: unreadable program | "+folder.fileName());continue;}
        QJsonArray secrets;
        for(const auto &entry:spec["secrets"].toArray()){
            const QString secret=entry.toString();
            if(variable.match(secret).hasMatch() && !reserved.contains(secret) && !secret.startsWith("ASM_"))secrets.append(secret);
            else log("Private tool secret ignored | "+folder.fileName()+" | "+secret);
        }
        const QString hash=QString::fromLatin1(digest.result().toHex());
        names.insert(program.toCaseFolded());
        result.append(QJsonObject{{"file",program},{"dir",dir},{"secrets",secrets},{"digest",hash},
            {"guide",toolGuideMarkdown(QString::fromUtf8(guide)).trimmed()},
            {"revision",QUuid::createUuidV5(QUuid("6f1c2d3e-4b5a-4c6d-8e7f-90a1b2c3d4e5"),hash).toString(QUuid::WithoutBraces)}});
    }
    return result;
}

bool ProjectPanel::importLegacyArtifacts(){
    QSqlQuery done(db);
    if(!sql("SELECT done FROM artifact_migration",{},&done))return false;
    if(done.next())return true;
    done.finish();
    QSqlQuery rows(db);
    const QString query=R"SQL(
        SELECT r.task_id,r.operation_id,json_extract(r.details_json,'$.file'),
               json_extract(r.details_json,'$.toolName'),e.type,json_extract(e.details_json,'$.digest')
        FROM task_events r JOIN task_events e ON e.task_id=r.task_id AND
          ((e.type IN ('review.approved','review.revision_requested') AND json_extract(e.details_json,'$.source_run')=r.operation_id
            AND lower(json_extract(r.details_json,'$.file')) LIKE '%.py')
           OR (e.type='build.finished' AND e.operation_id=r.operation_id AND json_extract(e.details_json,'$.ok')=1))
        WHERE r.type='review.requested' AND NOT EXISTS
          (SELECT 1 FROM task_events u WHERE u.task_id=r.task_id AND u.operation_id=r.operation_id AND u.type='tool.reused')
        ORDER BY e.type='review.revision_requested',e.seq DESC
    )SQL";
    if(!sql(query,{},&rows))return false;
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    const QString task=taskDirectory(),guides=root+"/GuideTool";
    if(!safeDirectory(root) || !artifactDirectory(task) || !artifactDirectory(guides))return false;
    QSet<QString> published,migratedSources;
    for(const auto &entry:testedTools())published.insert(entry.toObject()["file"].toString().toCaseFolded());
    while(rows.next()){
        QString job=rows.value(0).toString(),rev=rows.value(1).toString(),source=rows.value(2).toString();
        if(QUuid(job).isNull() || QUuid(rev).isNull())continue;
        bool native=rows.value(4).toString()=="build.finished";
        QString name=rows.value(3).toString();
        if(name.isEmpty())name=native?(source.isEmpty()?"tool":QFileInfo(source).completeBaseName())+".exe":source;
        if(!validArtifactName(name))continue;
        QByteArray tool,guide;
        const QString oldGuide=guides+"/"+rev;
        if(!safeDirectory(oldGuide) || !artifactBytes(oldGuide+"/USO.md",guide))continue;
        if(native){
            const QString build=root+"/asm-build/"+rev;
            if(!safeDirectory(root+"/asm-build") || !safeDirectory(build) || !artifactBytes(build+"/tool.exe",tool))continue;
            const auto digest=rows.value(5).toByteArray();
            if(!digest.isEmpty() && digest!=QCryptographicHash::hash(tool,QCryptographicHash::Sha256).toHex())continue;
        }else if(!validArtifactName(source) || !safeDirectory(task+"/"+job) ||
                 !artifactBytes(task+"/"+job+"/"+source,tool))continue;
        if(!native)migratedSources.insert((job+"/"+source).toCaseFolded());
        const QString key=name.toCaseFolded();
        if(rows.value(4).toString()=="review.revision_requested"){
            if(!archiveArtifacts(task,guides,name,tool,guide))return false;
        }else if(!published.contains(key)){
            QString error;
            if(!publishTool(name,rev,job,tool,guide,error)){log(name+" | "+error);return false;}
            published.insert(key);
        }else{
            QByteArray currentTool,currentGuide;
            if(artifactBytes(task+"/"+name,currentTool) && artifactBytes(guides+"/"+name+".md",currentGuide) &&
               currentTool==tool && currentGuide==guide)continue;
            if(!archiveArtifacts(task,guides,name,tool,guide))return false;
        }
    }
    rows.finish();
    for(const auto &folder:QDir(task).entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDir::Time)){
        if(QUuid(folder.fileName()).isNull() || !safeDirectory(folder.absoluteFilePath()))continue;
        for(const auto &file:QDir(folder.absoluteFilePath()).entryInfoList(QDir::Files|QDir::NoSymLinks)){
            const QString name=file.fileName();
            if(!validArtifactName(name) || migratedSources.contains((folder.fileName()+"/"+name).toCaseFolded()))continue;
            QByteArray bytes,current;
            if(!artifactBytes(file.absoluteFilePath(),bytes))continue;
            const QString target=task+"/"+name;
            if(AgentContents::isSourceFile(name) || QFileInfo::exists(target)){
                if(artifactBytes(target,current) && current==bytes)continue;
                if(!archiveArtifacts(task,guides,name,bytes,std::nullopt))return false;
            }else if(!saveArtifact(target,bytes))return false;
        }
    }
    const QRegularExpression imported(R"(\A(.+)-[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\z)",
                                      QRegularExpression::CaseInsensitiveOption);
    for(const auto &folder:QDir(guides).entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDir::Time)){
        const QString name=imported.match(folder.fileName()).captured(1);
        if(!validArtifactName(name) || !safeDirectory(folder.absoluteFilePath()))continue;
        QByteArray guide;
        if(!artifactBytes(folder.absoluteFilePath()+"/USO.md",guide))continue;
        const QString target=guides+"/"+name+".md";
        if(QFileInfo::exists(target)){
            QByteArray current;
            if(artifactBytes(target,current) && current==guide)continue;
            if(!archiveArtifacts(task,guides,name,std::nullopt,guide))return false;
        }else if(!saveArtifact(target,guide))return false;
    }
    return sql("INSERT INTO artifact_migration(done) VALUES(1)");
}

bool ProjectPanel::requestHtmlReview(const QString &actor,const QString &id,const QString &name,const QString &context){
    const auto extension=QFileInfo(name).suffix().toLower();
    if(!snapshot.value("inspectorEnabled").toBool(true) || !snapshot["reviewHtml"].toBool() ||
       (extension!="html" && extension!="htm"))return false;
    QString source,error;
    if(!taskFile(name,source,false,error)){
        assignmentFailed(actor,id,"Could not read HTML for review | "+error);
        return true;
    }
    approvedRevision.clear();
    reviewRun=id;
    reviewAuthor=actor;
    reviewSource=source;
    reviewGuide.clear();
    snapshot["reviewLanguage"]="html";
    snapshot["htmlReviewFile"]=name;
    snapshot["htmlReviewContext"]=context;
    timeline("review.requested",actor,id,{{"file",name},{"recipient","AgentInspector"}});
    dispatch("AgentInspector","Static HTML review | "+name+
        "\nUse review_source to report concrete violations in the source under your Markdown instructions.\n\n"+source);
    return true;
}

// Execute a Manager-mediated operation. Batched reads can return results to their caller without dispatching another model turn.
void ProjectPanel::localTool(QString action,QString actor,QString id,QJsonObject args,QString payload,QString *queuedResult,
                            const QStringList &prefetchOperations){
    QString name=args["name"].toString(),error;
    const qsizetype previousResult=payload.indexOf("\n[Manager result]",
        actor.startsWith("AgentCoder") && delegated && payload.startsWith(assignment)?assignment.size():0);
    const QString context=previousResult<0?payload:payload.left(previousResult);
    auto finish=[=](bool ok,QString result,const QString &readIdentity=QString()){
        const QString deferred=args["_deferredReads"].toString();
        if(!deferred.isEmpty())
            result+="\n\nRead-only calls deferred: "+deferred+". Send them separately if still needed.";
        timeline("tool.finished",actor,id,{{"action",action},{"ok",ok},{"file",name},{"source_run",reviewRun}});
        if(queuedResult && !ok){
            *queuedResult="[Manager result] "+action+(name.isEmpty()?QString():" "+name)+
                " failed\n"+result;
            return;
        }
        if(action=="run_python" && ok)refreshToolIndex();
        if(cancelled){unlock();return;}
        if(!ok){
            const bool toolNonZeroExit=snapshot.take("toolNonZeroExit").toBool();
            if(action=="record_progress" || action=="read_progress" || action=="read_wiki" || action=="search_wiki"){
                dispatch(actor,context+"\n[Manager result] "+action+" failed | "+result);
                return;
            }
            if(action=="read_file" && (name.contains('/') || name.contains('\\')) &&
               !snapshot["pathCorrectionActors"].toArray().contains(actor)){
                auto actors=snapshot["pathCorrectionActors"].toArray();
                actors.append(actor);
                snapshot["pathCorrectionActors"]=actors;
                dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] Read rejected: "+result+". Use the name shown by list_files.");
                return;
            }
            if(actor=="AgentMaster"){
                if(action=="run_python" || action=="run_cpp")approvedRevision.clear();
                if(toolNonZeroExit){
                    timeline("tool.nonzero_exit",actor,id,{{"action",action},{"file",name}});
                    dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] "+action+
                        " completed with a non-zero exit code. This is the tool's own result, not a Manager error. "
                        "Compare it with the expected behaviour.\n"+result);
                }else{
                    snapshot["restartGoal"]=true;
                    dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] "+action+" failed | "+result);
                }
            } else if(delegated && actor.startsWith("AgentCoder") &&
                      (action=="submit_python" || action=="submit_script" || action=="submit_cpp_file")){
                const int failures=snapshot["reviewRefusals"].toInt()+1;
                snapshot["reviewRefusals"]=failures;
                if(failures>=snapshot["reviewLimit"].toInt(2)){
                    assignmentFailed(actor,id,"Submission attempts exhausted | "+result);
                } else {
                    log("AGENTS | Manager -> "+actor+" | task "+taskId+" | Submission corrections | "+result);
                    dispatch(actor,assignment+"\n[Manager result] "+result+"\nCorrect and resubmit to AgentInspector.");
                }
            } else assignmentFailed(actor,id,result);
            return;
        }
        auto reads=snapshot["localReads"].toObject();
        QString readNotice;
        bool unchangedRead=false;
        if(action=="read_file"){
            const QString key=(readIdentity.isEmpty()?name:readIdentity).toCaseFolded();
            const QString digest=QString::fromLatin1(QCryptographicHash::hash(result.toUtf8(),QCryptographicHash::Sha256).toHex());
            const auto previous=reads.value(key).toObject();
            const auto previousStep=previous.value("step").toInteger();
            const auto step=actionStep(actor,id);
            auto rememberedStep=step;
            // Point back to an earlier read only if the agent's last prompt still showed it in full;
            // otherwise the content has left its context and this read is a fresh one.
            bool previousVisible=false;
            for(const auto &seen:snapshot.value("visibleSteps").toObject().value(actor).toArray())
                if(seen.toInteger()==previousStep)previousVisible=true;
            if(previousVisible && (previous.value("digest").toString()==digest || reads.value(key).toString()==digest ||
               (reads.contains(key) && reads.value(key).toString()==result))){
                unchangedRead=true;
                auto warned=snapshot["duplicateReadWarnings"].toObject();
                const QString entry=actor+"/"+key;
                if(warned.contains(entry)){
                    if(actor!="AgentMaster"){
                        if(queuedResult)*queuedResult="[Manager result] read_file "+name+" failed\nRepeated reads without progress.";
                        else assignmentFailed(actor,id,"Repeated reads without progress | "+name);
                        return;
                    }
                    snapshot["restartGoal"]=true;
                }
                warned.insert(entry,true);
                snapshot["duplicateReadWarnings"]=warned;
                timeline("tool.duplicate_read",actor,id,{{"file",name}});
                QSqlQuery archive(db);
                if(previousStep>0 && sql("SELECT 1 FROM context_steps WHERE step=? AND task_id=? AND actor=? "
                        "AND command<>'' AND result<>''",{previousStep,taskId,actor},&archive) && archive.next()){
                    result=QString("The file is unchanged. Use the content from step %1. Use recall for a specific missing excerpt.").arg(previousStep);
                    if(actor=="AgentMaster")result+=progressHint(name)+" If the assignment's results are ready, call finish_task.";
                    rememberedStep=previousStep;
                }else readNotice="\n\n[Manager] The file is unchanged. Use the returned content for the next step and avoid reading it again.";
            }
            reads.insert(key,QJsonObject{{"digest",digest},{"step",rememberedStep}});
            snapshot["localReads"]=reads;
        }
        QString continuation=context+"\n[Manager result] "+((action=="run_python" || action=="run_cpp")?QString("run_tool"):action);
        if(!name.isEmpty())continuation+=" "+name;
        if(action=="read_file" && actor=="AgentWorker"){
            result=Reads::fencedFileContents(result);
        }
        continuation+="\n"+result+readNotice;
        if(queuedResult){
            *queuedResult=continuation.mid(context.size()+1);
            return;
        }
        if(action=="read_file" && snapshot.contains("lastReadReceipt")){
            auto receipt=snapshot["lastReadReceipt"].toObject();
            receipt["digest"]=QString::fromLatin1(QCryptographicHash::hash(continuation.mid(context.size()+1).toUtf8(),QCryptographicHash::Sha256).toHex());
            snapshot["lastReadReceipt"]=receipt;
        }
        if(unchangedRead && !prefetchOperations.isEmpty() && prefetchMasterConsultation(name,prefetchOperations,continuation))return;
        if(!prefetchOperations.isEmpty()){
            if(action=="search_wiki" && prefetchOperations.contains("read_wiki") &&
               args.value("offset").toString("0").toLongLong()==0 &&
               consultWikiMatches(args.value("query").toString(),QJsonDocument::fromJson(result.toUtf8()).object(),continuation))return;
            const bool noTextMatch=action=="search_text" && result.startsWith("No matches in ");
            const bool noWikiMatch=action=="search_wiki" &&
                QJsonDocument::fromJson(result.toUtf8()).object().value("matches").toArray().isEmpty();
            if((noTextMatch || noWikiMatch) &&
               routeMasterDecision("empty_search",continuation,prefetchOperations,action,args.value("query").toString()))return;
        }
        dispatch(actor,continuation);
    };
    timeline("tool.started",actor,id,{{"action",action},{"file",name},{"package",args["package"].toString()}});
    if(action=="record_progress"){
        QString error;
        const bool ok=recordProjectProgress(actor,args["kind"].toString(),args["note"].toString(),
            args["evidence"].toString(),args["state"].toString(),args["state_revision"].toString(),error);
        finish(ok,ok?"Progress recorded in "+QString(progressDocument)+".":error);
        return;
    }
    if(action=="read_progress"){
        QString result,error;
        const bool ok=readProjectProgress(args["offset"].toString(),result,error);
        finish(ok,ok?result:error);
        return;
    }
    if(action=="read_wiki" || action=="search_wiki"){
        if(!agentToolAllowed(actor,action)){finish(false,"Wiki consultation is disabled for this agent.");return;}
        QString result,error;
        if(action=="read_wiki"){
            const bool ok=readWikiPage(args.value("path").toString("Wiki/Index.md"),args.value("offset").toString("0"),result,error);
            finish(ok,ok?result:error);
        }else{
            bool valid=false;
            const auto offset=args.value("offset").toString("0").toLongLong(&valid);
            if(!valid){finish(false,"Use a nonnegative Wiki search offset.");return;}
            QJsonArray matches;
            qint64 next=-1;
            const bool ok=searchWiki(args.value("query").toString(),offset,matches,next,error);
            if(ok)result=QString::fromUtf8(QJsonDocument(QJsonObject{{"matches",matches},
                {"next_offset",next>=0?QJsonValue(QString::number(next)):QJsonValue(QJsonValue::Null)}}).toJson(QJsonDocument::Compact));
            finish(ok,ok?result:error);
        }
        return;
    }
    if(action=="recall"){
        const auto request=Reads::recallRequest(args);
        if(!request.valid){finish(true,Reads::recallUsage());return;}
        const qint64 step=request.step;
        const QString assignmentId=actor.startsWith("AgentCoder")?snapshot["coderAssignmentId"].toString():QStringLiteral("");
        QSqlQuery row(db);
        if(!sql("SELECT command,result FROM context_steps WHERE step=? AND task_id=? AND actor=? AND assignment_id=? AND result<>'' AND command<>''",
                {step,taskId,actor,assignmentId},&row)){
            finish(false,"Could not read the step archive.");return;
        }
        if(!row.next()){finish(true,"Step unavailable for this agent and task.");return;}
        // A recalled page does not stay in the agent's prompt: an agent that keeps recalling the same step to assemble a
        // larger picture never gets there. After three recalls of a step the agent is told to work with what it has;
        // each refusal is a failed operation (it counts toward the agent's attempts), and after five refusals the task
        // is blocked before the next request even when the attempt limit is higher.
        auto recalls=snapshot.value("recallCounts").toObject();
        const QString recallKey=actor+"|"+assignmentId+"|"+QString::number(step);
        const int recalled=recalls.value(recallKey).toInt()+1;
        recalls[recallKey]=recalled;
        snapshot["recallCounts"]=recalls;
        if(recalled>3){
            const int refused=snapshot.value("recallRefusals").toInt()+1;
            snapshot["recallRefusals"]=refused;
            timeline("recall.repeated",actor,id,{{"step",step},{"count",recalled},{"refused",refused}});
            if(refused>=5)snapshot["recallLoop"]=actor;
            finish(false,"Step "+QString::number(step)+" was already recalled "+QString::number(recalled-1)+
                " times in this task and is not recalled again: a recalled page does not stay in your prompt. "
                "Work with what you have now: write the result, or save notes with write_file and continue from them.");
            return;
        }
        const QString details="Command: "+row.value(0).toString()+"\n\n"+row.value(1).toString();
        finish(true,Reads::recallPage(details,step,request.offset,request.length));return;
    }
    const bool indexRead=actor=="AgentMaster" && (action=="read_file" || action=="tool_guide") &&
        name.compare("TOOL_DEL_PROGETTO.md",Qt::CaseInsensitive)==0;
    if(indexRead && !agentToolAllowed(actor,"list_tools")){
        if(queuedResult){finish(false,"Direct catalog access is disabled for Master.");return;}
        timeline("tool.finished",actor,id,{{"action",action},{"ok",false},{"file",name}});
        dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] "+action+" "+name+
            "\nDirect catalog access is disabled for Master. Use the approved tools named in the assignment or in the progress notes.");
        return;
    }
    if(action=="list_files" || action=="search_text"){
        const bool search=action=="search_text";
        const auto request=Reads::searchRequest(args,search);
        if(!request.error.isEmpty()){finish(false,request.error);return;}
        const QString &scope=request.scope,&filter=request.filter;
        QStringList paths;
        Reads::SearchCounts counts;
        qsizetype &count=counts.listed;
        int scanned=0;
        int &searched=counts.searched,&unreadable=counts.unreadable,&eligible=counts.eligible;
        bool &truncated=counts.truncated;
        auto add=[&](const QString &label,const QDir &dir,const QMap<QString,QString> &names,bool project){
            for(auto file=names.constBegin();file!=names.constEnd();++file){
                const QString shown=file.key(),relative=file.value();
                const QString searchPath=project?relative:"TaskFiles/"+relative;
                if(!shown.contains(filter,Qt::CaseInsensitive) && !relative.contains(filter,Qt::CaseInsensitive) &&
                   (!search || !searchPath.contains(filter,Qt::CaseInsensitive)))continue;
                const QFileInfo info(dir.filePath(relative));
                if(!info.isFile() || info.isSymLink())continue;
                if(search){
                    ++eligible;
                    if(generatedDocument(info.suffix().toLower())){++unreadable;continue;}
                    if(scanned>=200 || paths.size()>=40){truncated=true;return;}
                    ++scanned;
                    QString value,readError;
                    if(!taskFile(relative,value,false,readError,project)){++unreadable;continue;}
                    ++searched;
                    if(!Reads::matchLines(value,request.terms,label+" | "+searchPath,paths)){truncated=true;return;}
                    continue;
                }
                if(++count>120)continue;
                paths.append(label+" | "+shown+" | "+QString::number(info.size())+" bytes");
            }
        };
        const QDir root(QFileInfo(db.databaseName()).absolutePath());
        if(scope!="task")add("project",root,projectFileAliases(),true);
        if(scope!="project" && safeDirectory(root.absolutePath()) &&
           safeDirectory(root.filePath("TaskFiles")) && safeDirectory(taskDirectory())){
            const QDir task(taskDirectory());
            auto names=task.entryList(QDir::Files|QDir::NoSymLinks);
            QMap<QString,QString> pathsByName;
            for(const auto &name:names)pathsByName.insert(name,name);
            add("task",task,pathsByName,false);
        }
        QString report=Reads::searchReport(request,paths,counts);
        if(!search){
            const QJsonObject listing{{"actor",actor},{"scope",scope},{"filter",filter.toCaseFolded()},
                {"digest",QString::fromLatin1(QCryptographicHash::hash(report.toUtf8(),QCryptographicHash::Sha256).toHex())}};
            if(snapshot.value("lastFileListing").toObject()==listing){
                snapshot["repeatedFileListingActor"]=actor;
                report+="\nThe listing is unchanged. Use this result and choose the next operation.";
                timeline("tool.duplicate_listing",actor,id,{{"scope",scope}});
            }
            snapshot["lastFileListing"]=listing;
        }
        finish(true,report);return;
    }
    if(action=="verify_html"){
        const QString extension=QFileInfo(name).suffix().toLower();
        if(extension!="html" && extension!="htm"){finish(false,"An .html or .htm file from the task or project is required.");return;}
        QString source;
        const QString projectPath=projectReadPath(name);
        if(!taskFile(projectPath.isEmpty()?name:projectPath,source,false,error,!projectPath.isEmpty())){
            finish(false,error);return;
        }
        static const QRegularExpression ignored(
            R"(<!--[\s\S]*?-->|<(script|style)\b[^>]*>[\s\S]*?</\1\s*>)",
            QRegularExpression::CaseInsensitiveOption);
        source.remove(ignored);
        static const QRegularExpression document(
            R"(\A\s*(?:<!doctype\s+html\s*>\s*)?<html\b[^>]*>\s*<head\b[^>]*>[\s\S]*?</head\s*>\s*<body\b[^>]*>([\s\S]*?)</body\s*>\s*</html\s*>\s*\z)",
            QRegularExpression::CaseInsensitiveOption);
        const auto match=document.match(source);
        if(!match.hasMatch()){
            finish(false,"Unrecognized HTML structure. The check requires explicit html, head and body elements in that order.");
            return;
        }
        const QString expected=args["expected_text"].toString().simplified();
        if(!expected.isEmpty()){
            static const QRegularExpression tags(R"(<[^>]*>)");
            QString body=match.captured(1);
            body.replace(tags," ");
            const QString text=QTextDocumentFragment::fromHtml(body).toPlainText().simplified();
            if(!text.contains(expected)){finish(false,"Expected text is missing from the static page body.");return;}
        }
        finish(true,QString("Static HTML check passed: html, head and body are present")+
            (expected.isEmpty()?".":", expected text found.")+" Browser behavior was not tested.");
        return;
    }
    if(action=="apply_patch" || action=="verify_file"){
        const QString extension=QFileInfo(name).suffix().toLower();
        const bool source=AgentContents::isSourceFile(name);
        const QString projectPath=action=="verify_file"?projectReadPath(name):QString();
        if(action=="apply_patch"){
            // A refused patch is a correctable request, not a failed attempt or assignment: the agent is told what
            // to do instead. After three refusals in a task the refusal fails as before, so it cannot loop.
            auto refusePatch=[&](const QString &reason){
                const int refusals=snapshot.value("patchRefusals").toInt()+1;
                snapshot["patchRefusals"]=refusals;
                if(refusals>3){finish(false,reason);return;}
                timeline("file.patch_refused",actor,id,{{"file",name}});
                timeline("tool.finished",actor,id,{{"action",action},{"ok",false},{"file",name},{"source_run",reviewRun}});
                dispatch(actor,context+"\n[Manager result] apply_patch failed | "+reason);
            };
            if(source && actor=="AgentMaster"){finish(false,"Source is reserved for Coder and review.");return;}
            if(generatedDocument(extension) || (!source && !taskDocumentExtensions().contains("."+extension))){
                finish(false,"Edits are allowed for source drafts and enabled text formats.");return;
            }
            if(source){
                QSqlQuery row(db);
                if(!sql("SELECT 1 FROM task_events WHERE task_id=? AND type='review.requested' "
                        "AND json_extract(details_json,'$.file')=? COLLATE NOCASE LIMIT 1",{taskId,name},&row)){
                    finish(false,"Review status unavailable.");return;
                }
                if(row.next()){
                    refusePatch(name+" was already submitted for review, so it is not patched in place. Read it with "
                        "read_file if needed, then send the corrected complete source with "+
                        QString(name.endsWith(".cpp",Qt::CaseInsensitive)?"compile_cpp":"submit_python")+
                        " under the same name: it is reviewed again and replaces the earlier version.");
                    return;
                }
                const QString drafts=QFileInfo(db.databaseName()).absolutePath()+"/asm-build/"+taskId+"/drafts/";
                if(!QFileInfo::exists(drafts+name)){
                    finish(false,name+" is not a private draft of this task, so it cannot be patched. "
                        "An approved tool is never edited in place: read it with read_file, then send the corrected "
                        "complete source for review with "+QString(name.endsWith(".cpp",Qt::CaseInsensitive)?"compile_cpp":"submit_python")+
                        " under the same name; the approved version is replaced only after the new review.");
                    return;
                }
            }
            // A task edits only the text files it wrote itself; when the name belongs to an earlier task,
            // the edit goes to this task's numbered version of it, if there is one.
            QString target=name;
            if(!source){
                const auto owned=snapshot.value("ownedTaskFiles").toObject();
                const QString key=name.toCaseFolded();
                target=snapshot.value("taskFileNames").toObject().value(key).toString();
                if(target.isEmpty() || !owned.contains(target.toCaseFolded()))target=owned.value(key).toString();
                // An output of the open flow node keeps its name: an earlier task's version is edited in place.
                if(target.isEmpty() && flowOwnsOutput(name))target=name;
                if(target.isEmpty()){
                    refusePatch(name+" was not written in this task, "
                        "and files of earlier tasks are not edited in place. Read it with read_file and save the corrected "
                        "text with write_file: this task's version is kept under its own name and the earlier file stays unchanged.");
                    return;
                }
            }
            const QString before=args["before"].toString();
            QString after=args["after"].toString();
            // The patch is recorded before it is applied. A call resumed after a stop finds the record: when the file
            // already holds the new text, the patch is reported as done instead of refused (roadmap P1).
            const QString effect="apply_patch "+id+" "+name;
            QJsonObject patch;
            const bool resumedPatch=taskEffect(effect,patch);
            bool ok=resumedPatch && patch.value("done").toBool();
            if(!ok){
                QString current,readError;
                if(resumedPatch && !after.isEmpty() &&
                   taskFile(target,current,false,readError,false,nullptr,false,nullptr,nullptr,source) && current.contains(after))ok=true;
                else{
                    if(!resumedPatch && !recordTaskEffect(effect,{{"target",target}})){finish(false,"Could not record the patch");return;}
                    ok=taskFile(target,after,true,error,false,nullptr,true,&before,nullptr,source);
                    if(ok)testCrashPoint("patch.saved");
                }
                if(ok){
                    if(!source && target==name && flowOwnsOutput(name))flowClaimOutput(name);
                    captureApiOutput(target,target==name?QString():name);
                    timeline("file.modified",actor,id,{{"file",target},{"requested",name}});
                    if(!recordTaskEffect(effect,{{"target",target},{"done",true}})){finish(false,"Could not record the patch");return;}
                }
            }
            if(ok && requestHtmlReview(actor,id,target,context))return;
            finish(ok,ok?"File updated: "+target+(target==name?QString():" (this task's version of "+name+
                ", which belongs to an earlier task)")+(source?QString():flowMeasures(name,target)):error);return;
        }
        const QString expected=args["contains"].toString();
        const bool binary=generatedDocument(extension);
        if(binary && !expected.isEmpty()){finish(false,"For PDF, DOCX and ODT, leave contains empty.");return;}
        QString value;
        QByteArray raw;
        if(!taskFile(projectPath.isEmpty()?name:projectPath,value,false,error,!projectPath.isEmpty(),nullptr,false,nullptr,&raw)){
            finish(false,error);return;
        }
        if(!expected.isEmpty() && !value.contains(expected)){finish(false,"Expected snippet missing.");return;}
        QString check="UTF-8 read";
        bool ok=true;
        if(extension=="json"){
            QJsonParseError parseError;
            QJsonDocument::fromJson(raw,&parseError);
            ok=parseError.error==QJsonParseError::NoError;
            check=ok?"JSON syntax":parseError.errorString();
        }else if(extension=="xml"){
            QXmlStreamReader xml(raw);
            while(!xml.atEnd())xml.readNext();
            ok=!xml.hasError();
            check=ok?"XML syntax":xml.errorString();
        }else if(extension=="pdf"){
            ok=raw.startsWith("%PDF-") && raw.trimmed().endsWith("%%EOF");
            check="PDF header and end marker";
        }else if(extension=="docx" || extension=="odt"){
            QBuffer buffer(&raw);
            buffer.open(QIODevice::ReadOnly);
            QZipReader archive(&buffer);
            QSet<QString> entries;
            for(const auto &entry:archive.fileInfoList())
                if(entry.isFile)entries.insert(entry.filePath);
            ok=archive.status()==QZipReader::NoError && (extension=="docx"
                ? entries.contains("[Content_Types].xml") && entries.contains("_rels/.rels") && entries.contains("word/document.xml")
                : entries.contains("mimetype") && entries.contains("content.xml") && entries.contains("META-INF/manifest.xml"));
            check="Required ZIP components present";
        }else if(extension=="html" || extension=="htm"){
            static const QRegularExpression element(R"(<[a-z][a-z0-9:-]*(?:\s[^<>]*|/?)>)",QRegularExpression::CaseInsensitiveOption);
            ok=element.match(value).hasMatch();
            check="HTML markup present. Browser behavior was not tested";
        }
        if(ok && !expected.isEmpty())check+=". Expected snippet found";
        QString length;
        if(!binary){
            // Lets an agent check a length requirement without writing a counting tool.
            const qsizetype all=AgentContents::characters(value),body=AgentContents::characters(AgentContents::withoutTitle(value));
            length=QString("\nLength: %1 characters").arg(all);
            if(body!=all)length+=QString(", %1 without the title line").arg(body);
            length+=" (Unicode characters, line breaks included).";
        }
        finish(ok,(ok?"Check passed: ":"Check failed: ")+check+"."+length);return;
    }
    if(indexRead || action=="list_tools" || action=="tool_guide" || action=="run_tool"){
        const auto catalog=testedTools();
        const auto privates=privateTools();
        const QString root=QFileInfo(db.databaseName()).absolutePath();
        if(indexRead || action=="list_tools" || (action=="tool_guide" && catalog.isEmpty() && privates.isEmpty())){
            snapshot["emptyCatalogSeen"]=catalog.isEmpty() && privates.isEmpty();
            finish(true,projectToolIndex(root,catalog,privates));return;
        }
        snapshot.remove("privateTool");
        for(const auto &entry:privates){
            const auto item=entry.toObject();
            if(item["file"].toString().compare(name,Qt::CaseInsensitive)!=0)continue;
            const QString guide=item["guide"].toString();
            if(action=="tool_guide"){finish(true,guide);return;}
            const bool native=name.endsWith(".exe",Qt::CaseInsensitive);
            const QString revision=item["revision"].toString();
            approvedRevision=reviewRun=revision;
            reviewSource.clear();reviewGuide=guide;
            snapshot["reviewLanguage"]=native?"cpp":"python";
            snapshot["privateTool"]=item;
            if(native){snapshot["compiledRevision"]=revision;snapshot["compiledDigest"]=item["digest"];}
            args["revision"]=revision;
            if(args["output"].toString().trimmed().compare("stdout",Qt::CaseInsensitive)==0)args["output"]="";
            timeline("tool.private_run",actor,id,{{"tool",item["file"].toString()},{"digest",item["digest"].toString()}});
            localTool(native?"run_cpp":"run_python",actor,id,args,payload);
            return;
        }
        for(const auto &entry:catalog){
            const auto item=entry.toObject();
            if(item["file"].toString().compare(name,Qt::CaseInsensitive)!=0)continue;
            const QString revision=item["revision"].toString();
            QString guide;
            if(!taskFile("GuideTool/"+item["file"].toString()+".md",guide,false,error,true)){
                finish(false,"Guide unavailable | "+error);return;
            }
            guide=toolGuideMarkdown(guide);
            if(action=="tool_guide"){finish(true,guide);return;}
            const bool native=name.endsWith(".exe",Qt::CaseInsensitive);
            QString source;
            if(!native){
                QByteArray raw;
                if(!taskFile(item["file"].toString(),source,false,error,false,nullptr,false,nullptr,&raw)){
                    finish(false,error);return;
                }
                if(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()!=item["digest"].toString().toLatin1()){
                    finish(false,"Source differs from the approved version. Submit a new revision.");return;
                }
            }
            approvedRevision=reviewRun=revision;
            reviewSource=source;reviewGuide=guide;
            snapshot["reviewLanguage"]=native?"cpp":"python";
            if(native){snapshot["compiledRevision"]=revision;snapshot["compiledDigest"]=item["digest"];}
            args["revision"]=revision;
            if(args["output"].toString().trimmed().compare("stdout",Qt::CaseInsensitive)==0)args["output"]="";
            localTool(native?"run_cpp":"run_python",actor,id,args,payload);
            return;
        }
        if(action=="tool_guide"){finish(true,"No tool named "+name+".");return;}
        finish(false,"Tool missing from the catalog: "+name);return;
    }
    if(action=="write_file" || action=="read_file"){
        QString value=args["text"].toString();
        bool write=action=="write_file";
        if(!write && delegated && snapshot.value("delegatedAgent").toString()==actor){
            auto documents=snapshot.value("delegatedDocuments").toArray();
            for(qsizetype index=0;index<documents.size();++index){
                auto document=documents.at(index).toObject();
                if(document["ref"].toString()!=name && document["path"].toString().compare(name,Qt::CaseInsensitive)!=0 &&
                   document["requested"].toString().compare(name,Qt::CaseInsensitive)!=0)continue;
                timeline("file.revision_read",actor,id,{{"file",document["path"].toString()},
                    {"document_id",document["id"].toString()},{"sha256",document["sha256"].toString()},{"pinned",true}});
                document["read"]=true;
                documents.replace(index,document);
                snapshot["delegatedDocuments"]=documents;
                finish(true,document["text"].toString(),document["ref"].toString());return;
            }
        }
        QString actual;
        if(write && !AgentContents::isSourceFile(name) &&
           !taskDocumentExtensions().contains("."+QFileInfo(name).suffix().toLower())){
            finish(false,"Format disabled in "+documentConfigName+": "+QFileInfo(name).suffix());
            return;
        }
        if(name.compare("TOOL_DEL_PROGETTO.md",Qt::CaseInsensitive)==0 && actor!="AgentMaster"){
            finish(false,"Index reserved for Master");return;
        }
        // A Coder can read back its own source drafts, including a draft saved after a rejected review.
        if(!write && actor.startsWith("AgentCoder") && AgentContents::isSourceFile(name) &&
           snapshot["draftNames"].toObject().contains(name.toCaseFolded())){
            const bool ok=taskFile(name,value,false,error,false,nullptr,false,nullptr,nullptr,true);
            finish(ok,ok?value:error);return;
        }
        const QString projectPath=write?QString():projectReadPath(name);
        const bool draft=write && AgentContents::isSourceFile(name);
        QByteArray bytes;
        const bool registerRead=!write && name.compare("TOOL_DEL_PROGETTO.md",Qt::CaseInsensitive)!=0 &&
            !generatedDocument(QFileInfo(name).suffix().toLower()) && !AgentContents::isSourceFile(name);
        // A call resumed after a stop whose file was already written (roadmap P1): the effect record gives the file and
        // this task owns it again, so the write is not repeated as a numbered copy.
        const QString effect="write_file "+id+" "+name;
        QJsonObject written;
        const bool resumedWrite=write && !draft && taskEffect(effect,written);
        bool ok=resumedWrite || taskFile(projectPath.isEmpty()?name:projectPath,value,write,error,!projectPath.isEmpty(),
                                         write?&actual:nullptr,write,nullptr,registerRead?&bytes:nullptr,draft);
        const bool replaced=resumedWrite?written.value("replaced").toBool():ok && write && lastTaskFileReplaced;
        if(ok && write && !resumedWrite)testCrashPoint("file.saved");
        if(resumedWrite){
            actual=written.value("actual").toString();
            auto owned=snapshot.value("ownedTaskFiles").toObject();
            owned[actual.toCaseFolded()]=actual;
            snapshot["ownedTaskFiles"]=owned;
            auto requested=snapshot.value("taskFileNames").toObject();
            requested[name.toCaseFolded()]=actual;
            snapshot["taskFileNames"]=requested;
        }else if(ok && write){
            if(!draft)captureApiOutput(actual,name);
            timeline(replaced?"file.replaced":"file.created",actor,id,{{"requested",name},{"actual",actual}});
            if(!draft && !recordTaskEffect(effect,{{"actual",actual},{"replaced",replaced}})){
                finish(false,"Could not record the written file");return;
            }
            testCrashPoint("file.written");
        }
        if(ok && write){
            if(requestHtmlReview(actor,id,actual,context))return;
            const bool source=AgentContents::isSourceFile(actual);
            const QString renamed=replaced && flowOwnsOutput(name)?". It replaces the earlier version: outputs of the current flow node keep their name"
                :replaced?". It replaces the version written earlier in this task"+
                (actual==name?QString():"; the name "+name+" belongs to an earlier task, so this task's version keeps the name "+actual):
                actual==name?QString():". The requested name was already in use by an earlier task";
            QString next=source?". Private draft awaiting review.":". Use this name for delivery.";
            if(draft){
                auto names=snapshot["draftNames"].toObject();
                names[actual.toCaseFolded()]=name;
                snapshot["draftNames"]=names;
            }
            if(actor.startsWith("AgentCoder")){
                const QString extension=QFileInfo(actual).suffix().toLower();
                const QString submission=extension=="py"?"submit_script":extension=="cpp"?"submit_cpp_file":QString();
                if(!submission.isEmpty() && agentToolAllowed(actor,submission))
                    next=". To submit the file to Inspector, call the alias for "+submission+
                        " with name="+actual+" and a short guide in usage_md.";
            }
            finish(true,(replaced?"File replaced: ":"File created: ")+actual+renamed+next+(source?QString():flowMeasures(name,actual)));
        }else{
            if(ok && registerRead){
                QJsonObject document;
                const QString path=projectPath.isEmpty()?"TaskFiles/"+name:projectPath;
                if(registerDocument(path,bytes,document))timeline("file.revision_read",actor,id,
                    {{"file",path},{"document_id",document["id"].toString()},{"sha256",document["sha256"].toString()}});
            }
            if(ok && actor=="AgentMaster"){
                const QString hint=progressHint(projectPath.isEmpty()?name:projectPath);
                if(!hint.isEmpty())value+="\n\n[Manager]"+hint;
            }
            finish(ok,ok && projectPath.startsWith("GuideTool/",Qt::CaseInsensitive)?toolGuideMarkdown(value):(ok?value:error),projectPath);
        }
        return;
    }
    if(action=="submit_python" || action=="submit_script" || action=="submit_cpp_file" || action=="invia_script"){
        const bool launch=action=="invia_script";
        const bool inlineSource=action=="submit_python" || launch;
        const bool inlineCpp=launch && name.endsWith(".cpp",Qt::CaseInsensitive);
        if(launch && !agentToolAllowed(actor,action)){
            finish(false,"Source submission and execution is disabled for this agent.");return;
        }
        if(inlineCpp && snapshot.value("coderEnabled").toBool(true)){
            finish(false,"AgentMaster can submit and run C++ only when AgentCoder is disabled.");return;
        }
        const bool python=action!="submit_cpp_file" && !inlineCpp;
        QString source,guide=args["usage_md"].toString().trimmed();
        QString publicName=snapshot["draftNames"].toObject().value(name.toCaseFolded()).toString(name);
        if(inlineSource){
            source=args["source"].toString();
            if(!name.isEmpty() && !name.contains('.'))name+=".py";
            publicName=name;
        }
        const QString extension=python?".py":".cpp";
        if(!validArtifactName(publicName) || !name.endsWith(extension,Qt::CaseInsensitive)){
            finish(false,"A filename with this extension is required: "+extension);return;
        }
        if(guide.isEmpty() || guide.toUtf8().size()>limit || guide.contains(QChar::Null)){finish(false,"usage_md guide is empty or invalid");return;}
        if(!inlineSource){
            const bool fromDraft=taskFile(name,source,false,error,false,nullptr,false,nullptr,nullptr,true);
            if(!fromDraft && (snapshot["draftNames"].toObject().contains(name.toCaseFolded()) ||
                              !taskFile(name,source,false,error))){
                finish(false,"Could not read source | "+error);return;
            }
        }
        if(source.trimmed().isEmpty() || source.toUtf8().size()>limit || source.contains(QChar::Null)){
            finish(false,"Source empty or invalid: "+name);return;
        }
        if(python){
            // Compile without running it: a syntax error goes back to the author before it reaches the Inspector. The
            // check runs in the background; when it ends, this same call is handled again with its result ready.
            const QByteArray key=QCryptographicHash::hash((publicName+'\n'+source).toUtf8(),QCryptographicHash::Sha256);
            if(!pythonSyntaxResults.contains(key)){
                checkPythonSyntax(publicName,source,[=](const QString &result){
                    if(cancelled){finish(false,"Task cancelled during the Python syntax check");return;}
                    pythonSyntaxResults.insert(key,result);
                    localTool(action,actor,id,args,payload);
                });
                return;
            }
            const QString syntax=pythonSyntaxResults.take(key);
            if(!syntax.isEmpty()){
                timeline("review.syntax_error",actor,id,{{"file",publicName}});
                finish(false,"Python syntax check failed for "+publicName+" (the source was compiled, not run):\n"+syntax+
                       "\nCorrect the source and submit it again.");
                return;
            }
        }
        approvedRevision.clear();reviewAuthor=actor;reviewSource=source;reviewGuide=guide;reviewRun=id;
        snapshot["reviewLanguage"]=python?"python":"cpp";
        snapshot["candidateName"]=python?publicName:QFileInfo(publicName).completeBaseName()+".exe";
        if(launch)
            snapshot["launchSubmittedScript"]=QJsonObject{{"input",args["input"]},{"output",args["output"]},{"context",context}};
        requestToolReview();
        return;
    }
    // An execution request must refer to the current approved revision. Native execution also requires a matching build.
    const bool native=action=="run_cpp";
    const bool run=native || action=="run_python",install=action=="install_package";
    // A private tool (privateTools()) runs as the user installed it: no wrapper, its declared secrets, its data folder.
    const QJsonObject privateTool=snapshot.value("privateTool").toObject();
    const bool privateRun=run && !privateTool.isEmpty() && privateTool["revision"].toString()==approvedRevision;
    const QString privateProgram=privateRun?QDir(privateTool["dir"].toString()).filePath(privateTool["file"].toString()):QString();
    const QString package=args["package"].toString();
    const QString version=args["version"].toString();
    const QRegularExpression distribution(R"(\A[A-Za-z0-9][A-Za-z0-9._-]{0,100}\z)");
    const QRegularExpression release(R"(\A[0-9][A-Za-z0-9.+!_-]{0,60}\z)");
    if(run && (actor!="AgentMaster" || approvedRevision.isEmpty() || approvedRevision!=reviewRun ||
       args["revision"]!=approvedRevision || snapshot["reviewLanguage"]!=(native?"cpp":"python") || (native && snapshot["compiledRevision"]!=reviewRun))){
        finish(false,"Revision not authorized");return;
    }
    const QString outputName=args["output"].toString();
    if(run && !outputName.isEmpty()){
        // stdout can be saved in any enabled text format; generated documents and source files are excluded.
        const QString extension=QFileInfo(outputName).suffix().toLower();
        if(!validArtifactName(outputName) || AgentContents::isSourceFile(outputName) || generatedDocument(extension)){
            finish(false,"Invalid output name. Use a filename with an enabled text format, for example report.csv, "
                         "or omit output to receive stdout.");return;
        }
        if(extension!="txt" && !taskDocumentExtensions().contains("."+extension)){
            finish(false,"."+extension+" format disabled in "+documentConfigName+".");return;
        }
    }
    if(run && args["input"].toString().toUtf8().size()>limit){finish(false,"Input exceeds 64 KiB");return;}
    const bool manifest=run && args.contains("files");
    if(manifest && (!args["files"].isObject() || !args["input"].toString().isEmpty())){
        finish(false,"Pass the manifest as a files object and leave input empty.");return;
    }
    if(!run && (!distribution.match(package).hasMatch() || (install && !release.match(version).hasMatch()))){
        finish(false,"Invalid package name or version");return;
    }
    QByteArray input;
    const bool experiment=snapshot.contains("apiAssignment");
    QJsonObject resolved,inputHashes,stagedFiles;
    if(manifest && !toolFileManifest(args["files"].toObject(),input,resolved,error,experiment?&inputHashes:nullptr,&stagedFiles)){
        finish(false,error);return;
    }
    // Use a task-local venv outside the agent file namespace.
    const QString envDir=QFileInfo(db.databaseName()).absolutePath()+"/PythonEnvs/"+taskId;
    QString interpreter=envDir+"/Scripts/python.exe";
    if(!native && (!QFileInfo::exists(envDir+"/.asm-ready") || !QFileInfo::exists(interpreter))){
        const QString base=pythonExecutable();
        if(base.isEmpty()){finish(false,"Python not found. Set ASM_PYTHON to the path of python.exe.");return;}
        auto setup=new QProcess(this);
        QString jobError;
        if(!confineToJob(setup,ProcessJobPresets::pythonSetup,jobError)){
            setup->deleteLater();finish(false,"Could not confine the Python setup process | "+jobError);return;
        }
        auto setupEnv=QProcessEnvironment::systemEnvironment();
        setupEnv.remove("OPENAI_ADMIN_KEY");
        setup->setProcessEnvironment(setupEnv);
        pendingProcess=setup;
        connect(setup,&QProcess::errorOccurred,this,[=](QProcess::ProcessError e){
            if(e==QProcess::FailedToStart){setup->deleteLater();finish(false,"Could not start Python");}
        });
        connect(setup,&QProcess::finished,this,[=](int code,QProcess::ExitStatus status){
            setup->deleteLater();
            QSaveFile ready(envDir+"/.asm-ready");
            if(cancelled || code!=0 || status!=QProcess::NormalExit || !QFileInfo::exists(interpreter) ||
               !ready.open(QIODevice::WriteOnly) || !ready.commit()){
                finish(false,"Could not create the Python environment | "+QString::fromUtf8(setup->readAllStandardError().left(1200)));return;
            }
            localTool(action,actor,id,args,payload);
        });
        QTimer::singleShot(120000,setup,[setup]{if(setup->state()!=QProcess::NotRunning)setup->kill();});
        setup->start(base,{"-I","-m","venv",envDir});return;
    }
    if(!QDir().mkpath(taskDirectory())){finish(false,"Task folder unavailable");return;}
    if(manifest)timeline("tool.inputs",actor,id,{{"file",name},{"files",resolved},{"bytes",input.size()}});
    std::shared_ptr<QTemporaryDir> staging;
    // A tool runs in a folder of the task's build area: a resume after a stop removes what an interrupted run left there.
    const QString stagingRoot=QFileInfo(db.databaseName()).absolutePath()+"/asm-build/"+taskId;
    if(run && !QDir().mkpath(stagingRoot)){finish(false,"Temporary folder unavailable");return;}
    QStringList command{"-I","-X","utf8"};
    // Copy the binary into its working directory and check the staged bytes against the approved build digest.
    if(native){
        staging=std::make_shared<QTemporaryDir>(stagingRoot+"/run-XXXXXX");
        interpreter=staging->filePath("tool.exe");
        QFile candidate(privateRun?privateProgram:QDir(taskDirectory()).filePath(name));
        if(!staging->isValid() || !candidate.copy(interpreter)){finish(false,"Could not prepare the executable");return;}
        QFile staged(interpreter);
        QCryptographicHash digest(QCryptographicHash::Sha256);
        if(!staged.open(QIODevice::ReadOnly) || !digest.addData(&staged) ||
           QString::fromLatin1(digest.result().toHex())!=snapshot["compiledDigest"].toString()){
            finish(false,"Executable differs from the authorized build");return;
        }
        command.clear();
        if(!manifest)input=args["input"].toString().toUtf8();
    } else if(install){
        QString wheels=snapshot["wheels"].toString();
        if(!safeDirectory(wheels)){finish(false,"Approved wheel folder unavailable");return;}
        command<< "-m"<<"pip"<<"--isolated"<<"install"<<"--disable-pip-version-check"<<"--no-cache-dir"
               <<"--no-index"<<"--only-binary=:all:"<<"--find-links"<<wheels<<(package+"=="+version);
    } else if(!run){
        command<<"-c"<<"import sys,importlib.metadata as m\ntry: print(m.version(sys.argv[1]))\nexcept m.PackageNotFoundError: print('not installed')"<<package;
    } else {
        staging=std::make_shared<QTemporaryDir>(stagingRoot+"/run-XXXXXX");
        if(!staging->isValid() || !safeDirectory(staging->path())){finish(false,"Temporary folder unavailable");return;}
        if(privateRun){
            QFile program(privateProgram);
            QCryptographicHash digest(QCryptographicHash::Sha256);
            if(!program.open(QIODevice::ReadOnly) || !digest.addData(&program) ||
               QString::fromLatin1(digest.result().toHex())!=privateTool["digest"].toString()){
                finish(false,"The private tool changed while it was starting: run it again");return;
            }
            if(!manifest)input=args["input"].toString().toUtf8();
            command<<privateProgram;
        } else {
        const QString stdinText=manifest?QString::fromUtf8(input):args["input"].toString();
        QJsonObject texts;
        if(!manifest){
            const QStringList patterns={"*.txt","*.json","*.csv"};
            const QStringList taskFiles=QDir(taskDirectory()).entryList(patterns,QDir::Files|QDir::Hidden|QDir::System);
            for(const auto &file:taskFiles){
                QString value;
                if(!taskFile(file,value,false,error)){finish(false,"Input rejected | "+file+" | "+error);return;}
                texts.insert(file,value);
                if(experiment)inputHashes.insert("TaskFiles/"+file,sha256(value.toUtf8()));
            }
            const auto aliases=projectFileAliases();
            for(auto file=aliases.constBegin();file!=aliases.constEnd();++file){
                if(!QDir::match(patterns,file.value()))continue;
                QString value;
                if(!taskFile(file.value(),value,false,error,true)){finish(false,"Input rejected | "+file.key()+" | "+error);return;}
                texts.insert(file.key(),value);
                if(!texts.contains(file.value()))texts.insert(file.value(),value);
                if(experiment)inputHashes.insert(file.value(),sha256(value.toUtf8()));
            }
        }
        input=QJsonDocument(QJsonObject{{"source",reviewSource},{"inputs",texts},{"stdin",stdinText}}).toJson(QJsonDocument::Compact);
        // Reads come from the Manager's inputs or from plain names in the working folder; writes go only to plain names there.
        command<<"-S"<<"-B"<<"-c"<<R"PY(import io, json, os, pathlib, sys
sys.path.append(str(pathlib.Path(sys.executable).parents[1]/'Lib'/'site-packages'))
request = json.load(sys.stdin.buffer)
inputs = request['inputs']
input_text = request.get('stdin', '')
sys.stdin = io.TextIOWrapper(io.BytesIO(input_text.encode('utf-8')), encoding='utf-8')
if input_text in inputs:
    sys.argv.append(input_text)
real_open = open
# realpath gives one spelling of a folder: a short 8.3 name (C:\Users\RUNNER~1) and its long name compare equal.
working = os.path.normcase(os.path.realpath(os.getcwd()))
def plain_name(file):
    name = os.fspath(file) if not isinstance(file, int) else ''
    name = name.decode('utf-8') if isinstance(name, bytes) else str(name)
    if not name or name in ('.', '..'):
        return ''
    if not any(c in name for c in '/\\:'):
        return name
    # A path to a file of the working folder itself, absolute or built from the script's folder, names that file.
    full = os.path.abspath(name)
    base = os.path.basename(full)
    return base if os.path.normcase(os.path.realpath(os.path.dirname(full))) == working and base not in ('', '.', '..') else ''
def input_name(file):
    name = str(os.fspath(file)).replace('\\', '/') if not isinstance(file, int) else ''
    if name in inputs:
        return name
    local = plain_name(file)
    return local if local in inputs else ''
def manager_open(file, mode='r', buffering=-1, encoding=None, errors=None, newline=None):
    local = plain_name(file)
    if any(c in mode for c in 'wax+'):
        if not local:
            raise PermissionError('Write files by plain name in the working folder. The Manager saves them in TaskFiles.')
        return real_open(local, mode, buffering, encoding, errors, newline)
    known = input_name(file)
    if known:
        stream = io.BytesIO(inputs[known].encode('utf-8'))
        return stream if 'b' in mode else io.TextIOWrapper(stream, encoding=encoding or 'utf-8', errors=errors, newline=newline)
    if local and real_isfile(local):
        return real_open(local, mode, buffering, encoding, errors, newline)
    raise FileNotFoundError(str(file).replace('\\', '/'))
# The Manager's inputs exist for the tool's own checks too.
real_exists, real_isfile = os.path.exists, os.path.isfile
real_path_exists, real_path_is_file = pathlib.Path.exists, pathlib.Path.is_file
os.path.exists = lambda path: bool(input_name(path)) or real_exists(path)
os.path.isfile = lambda path: bool(input_name(path)) or real_isfile(path)
pathlib.Path.exists = lambda self, **options: bool(input_name(self)) or real_path_exists(self, **options)
pathlib.Path.is_file = lambda self, **options: bool(input_name(self)) or real_path_is_file(self, **options)
namespace = {'__name__':'__main__', '__file__':'tool.py', 'open':manager_open, 'task_inputs':inputs}
pathlib.Path.open = manager_open
exec(compile(request['source'], 'tool.py', 'exec'), namespace)
)PY";
        }
    }
    // Copy the declared input files into the working folder, read-only, so the tool can open them by plain name.
    QSet<QString> stagedNames{QStringLiteral("tool.exe")};
    if(run && staging){
        for(auto file=stagedFiles.constBegin();file!=stagedFiles.constEnd();++file){
            const QByteArray bytes=file.value().toString().toUtf8();
            QFile copy(staging->filePath(file.key()));
            if(!copy.open(QIODevice::WriteOnly|QIODevice::NewOnly) || copy.write(bytes)!=bytes.size()){
                finish(false,"Could not prepare the input file "+file.key()+" for the tool");return;
            }
            copy.close();
            copy.setPermissions(QFileDevice::ReadOwner|QFileDevice::ReadUser|QFileDevice::ReadGroup|QFileDevice::ReadOther);
            stagedNames.insert(file.key().toCaseFolded());
        }
    }
    auto proc=new QProcess(this);
    {
        // Every process started for an agent runs in a Windows job: limits, no leftover children, no breakaway.
        QString jobError;
        if(!confineToJob(proc,run?ProcessJobPresets::tool:ProcessJobPresets::pythonSetup,jobError)){
            proc->deleteLater();finish(false,"Could not confine the tool process | "+jobError);return;
        }
    }
    pendingProcess=proc;
    auto environment=QProcessEnvironment::systemEnvironment();
    if(run){
        QProcessEnvironment minimal;
        for(const auto &key:{"SystemRoot","WINDIR","TEMP","TMP"})if(environment.contains(key))minimal.insert(key,environment.value(key));
        if(native){  // a C++ tool finds Qt6Core.dll and the MinGW runtime beside the Manager, or in the compiler's folder
            const QString compiler=Toolchain::compilerBin(QCoreApplication::applicationDirPath());
            minimal.insert("PATH",(compiler.isEmpty()?QString():QDir::toNativeSeparators(compiler)+";")+
                QDir::toNativeSeparators(QCoreApplication::applicationDirPath())+";"+QDir(minimal.value("SystemRoot")).filePath("System32"));
        }
        environment=minimal;
    }
    environment.remove("OPENAI_API_KEY");environment.remove("DEEPSEEK_API_KEY");
    environment.remove("ANTHROPIC_API_KEY");environment.remove("OPENAI_ADMIN_KEY");
    if(privateRun){
        for(const auto &entry:privateTool["secrets"].toArray()){
            const QString value=qEnvironmentVariable(entry.toString().toLocal8Bit().constData());
            if(!value.isEmpty())environment.insert(entry.toString(),value);
        }
        const QString data=privateTool["dir"].toString()+"/data";
        if(!QDir().mkpath(data) || !safeDirectory(data)){finish(false,"Private tool data folder unavailable");return;}
        environment.insert("ASM_PRIVATE_DIR",QDir::toNativeSeparators(data));
        environment.insert("ASM_CALL_ID",id);
    }
    proc->setProcessEnvironment(environment);
    proc->setWorkingDirectory(run?staging->path():taskDirectory());
    if(staging)connect(proc,&QObject::destroyed,[staging]{});
    proc->setProgram(interpreter);proc->setArguments(command);
    auto out=std::make_shared<QByteArray>(),err=std::make_shared<QByteArray>();
    auto drain=[proc,out,err]{
        auto append=[proc](QByteArray &target,QByteArray addition){
            target+=addition.left(qMax<qsizetype>(0,limit+1-target.size()));
            if(target.size()>limit && proc->state()!=QProcess::NotRunning)proc->kill();
        };
        append(*out,proc->readAllStandardOutput());append(*err,proc->readAllStandardError());
    };
    connect(proc,&QProcess::readyReadStandardOutput,proc,drain);
    connect(proc,&QProcess::readyReadStandardError,proc,drain);
    if(run && experiment){
        const QString revision=approvedRevision;
        const QString digest=native?snapshot.value("compiledDigest").toString():sha256(reviewSource.toUtf8());
        connect(proc,&QProcess::started,this,[=]{
            timeline("tool.revision_used",actor,id,{{"file",name},{"revision",revision},{"sha256",digest}});
            timeline("tool.execution_input",actor,id,{{"file",name},{"files",resolved},
                {"file_content_sha256",inputHashes},{"stdin_sha256",sha256(input)},{"bytes",input.size()}});
        });
    }
    connect(proc,&QProcess::started,proc,[proc,input]{proc->write(input);proc->closeWriteChannel();});
    if(run)connect(proc,&QProcess::started,proc,[]{testCrashPoint("tool.started");});
    QTimer::singleShot(120000,proc,[proc]{if(proc->state()!=QProcess::NotRunning)proc->kill();});
    connect(proc,&QProcess::errorOccurred,this,[=](QProcess::ProcessError e){
        if(e==QProcess::FailedToStart){proc->deleteLater();finish(false,"Could not start | "+proc->errorString());}
    });
    connect(proc,&QProcess::finished,this,[=](int code,QProcess::ExitStatus status){
        drain();proc->deleteLater();
        if(run && !cancelled){
            // The latest run of each tool in this task, for the flow clauses tool_exit and output_contains.
            auto runs=snapshot.value("toolRuns").toObject();
            runs[name.toCaseFolded()]=QJsonObject{{"code",status==QProcess::NormalExit?code:-1},
                                                  {"stdout",QString::fromUtf8(out->left(65536)).replace("\r\n","\n")}};
            snapshot["toolRuns"]=runs;
        }

        if(cancelled || status!=QProcess::NormalExit || code!=0 || out->size()>limit || err->size()>limit){
            // A tool that runs to completion and returns a non-zero code produced data (e.g. an expected error case),
            // not a Manager failure: the caller must not count it as a failed Master attempt.
            if(run && !cancelled && status==QProcess::NormalExit && out->size()<=limit && err->size()<=limit)
                snapshot["toolNonZeroExit"]=true;
            const QString jobNote=processJobExitNote(code);
            finish(false,QString("Local tool | code %1%4\nStdout:\n%2\nStderr:\n%3").arg(code)
                .arg(QString::fromUtf8(out->left(limit)),QString::fromUtf8(err->left(limit)),jobNote.isEmpty()?QString():" | "+jobNote));return;
        }
        if(run){
            QString text=QString::fromUtf8(*out),failure;
            QString actual;
            if(!validText(*out)){finish(false,"Stdout is not valid UTF-8");return;}
            // Windows text-mode streams turn \n into \r\n: keep the line breaks the tool meant to write.
            text.replace("\r\n","\n");
            approvedRevision.clear();
            // Collect the tool's own files first: a file it wrote wins over a copy of stdout with the same name.
            QStringList created,skipped,collected;
            if(staging)collectToolFiles(staging->path(),stagedNames,actor,id,name,created,skipped,&collected);
            const bool toolWroteOutput=!outputName.isEmpty() && collected.contains(outputName,Qt::CaseInsensitive);
            bool outputReplaced=false;
            if(!outputName.isEmpty() && !toolWroteOutput){
                if(!taskFile(outputName,text,true,failure,false,&actual,true)){finish(false,"Output could not be saved | "+failure);return;}
                outputReplaced=lastTaskFileReplaced;
                captureApiOutput(actual,outputName);
                timeline(outputReplaced?"file.replaced":"file.created",actor,id,{{"requested",outputName},{"actual",actual}});
            }
            testCrashPoint("tool.outputs_saved");
            const QString evidence=!actual.isEmpty()?actual:created.isEmpty()?QString():QString(created.first()).section(' ',0,0);
            if(!evidence.isEmpty() &&
               !recordProjectProgress("Manager","execution","Esecuzione di "+name+" completata (codice 0)."+
                                      (created.isEmpty()?QString():" File creati: "+created.join(", ")+"."),
                                      "TaskFiles/"+evidence,{},{},failure))
                log("Could not record tool execution in project progress | "+failure);
            QString storage=actual.isEmpty()?QString():"\nFile saved in TaskFiles: "+actual+
                (outputReplaced?" (replaces the version written earlier in this task"+
                    (actual.compare(outputName,Qt::CaseInsensitive)==0?QString(")"):"; "+outputName+" belongs to an earlier task)"):
                 actual.compare(outputName,Qt::CaseInsensitive)==0?QString():" (requested "+outputName+", already in use by an earlier task)");
            if(toolWroteOutput)storage+="\nstdout was not saved as "+outputName+": the tool wrote that file itself.";
            if(!created.isEmpty())storage+="\nFiles created by the tool and saved in TaskFiles: "+created.join(", ");
            if(!skipped.isEmpty())storage+="\nFiles created by the tool and not saved: "+skipped.join("; ");
            if(storage.isEmpty())
                storage="\nNo file saved. If the task requires a file, call write_file with stdout and the requested filename.";
            finish(true,"Eseguito "+name+" | exit code 0"+storage+"\n\nStdout (tool data):\n"+text);
        } else finish(true,install?"Installato "+package+"=="+version:QString::fromUtf8(*out).trimmed());
    });
    proc->start();
}
