// Tasks submitted through the API and MCP: archived Markdown, results, status and experiment records.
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
                        "useMarkdownMemory","pauseManagerRequests","apiLocalModel","agentToolOptions","decisionConfiguration","decisionProfiles"})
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
