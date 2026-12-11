// Flow mode (docs/FlowChartAgent_Progetto.md): before the Master works, FlowChartAgent writes the project flow.
// The Manager validates it with FlowSpec, sends the errors back for a corrected flow and saves the accepted flow in
// Flusso/flusso.json. Stage T2: the task ends once the flow is saved; running the nodes comes with stage T3.
#include "ProjectPanel.h"
#include "FlowSpec.h"
#include "ToolIndex.h"
#include <QCryptographicHash>
#include <QSaveFile>

namespace {
constexpr int maxFlowAttempts=3;    // flows refused in a row before the task is blocked
constexpr qsizetype maxListedFiles=200;

QString shortened(const QString &text,qsizetype length){
    return text.size()>length?text.left(length-1)+QChar(0x2026):text;
}

int workNodes(const QJsonArray &nodes){
    int count=0;
    for(const auto &node:nodes)if(node.toObject().value("type")!="per_ogni")++count;
    return count;
}
}

bool ProjectPanel::flowModeActive() const{
    return snapshot.value("useFlow").toBool();
}

QString ProjectPanel::flowFolder() const{
    return QFileInfo(db.databaseName()).absolutePath()+"/Flusso";
}

// The assignment the Master would receive: the API task, or the "## Project assignment" section of its Markdown.
QString ProjectPanel::taskAssignmentText() const{
    if(snapshot.contains("apiAssignment"))return snapshot.value("apiAssignment").toString().trimmed();
    const QString md=snapshot.value("profiles").toObject().value("AgentMaster").toObject().value("md").toString();
    static const QRegularExpression section(R"((?m)^## Project assignment[ \t]*\r?$([\s\S]*?)(?=^#{1,2}[ \t]|\z))");
    const auto match=section.match(md);
    return (match.hasMatch()?match.captured(1):md).trimmed();
}

namespace {
QSet<QString> flowProjectFiles(const QString &taskFiles,const QStringList &documents,QStringList *listed){
    QSet<QString> names;
    const auto entries=QDir(taskFiles).entryInfoList(QDir::Files|QDir::NoDotAndDotDot,QDir::Name);
    for(const auto &entry:entries){
        names.insert(entry.fileName().toCaseFolded());
        if(listed && listed->size()<maxListedFiles)listed->append(entry.fileName());
    }
    for(const auto &document:documents){
        const QString name=QFileInfo(document).fileName();
        if(name.isEmpty())continue;
        names.insert(name.toCaseFolded());
        if(listed && listed->size()<maxListedFiles)listed->append(name+" (project document)");
    }
    return names;
}

QSet<QString> enabledExecutors(const QJsonObject &snapshot){
    QSet<QString> roles{"AgentMaster"};
    const auto profiles=snapshot.value("profiles").toObject();
    static const QRegularExpression coder(R"(\AAgentCoder[1-9][0-9]*\z)");
    if(snapshot.value("coderEnabled").toBool(true))
        for(const auto &id:profiles.keys())if(coder.match(id).hasMatch()){roles.insert("AgentCoder");break;}
    if(profiles.contains("AgentWorker"))roles.insert("AgentWorker");
    if(snapshot.value("inspectorEnabled").toBool(true))roles.insert("AgentInspector");
    return roles;
}
}

QString ProjectPanel::flowRequest(const QString &refusal,const QJsonObject &previous){
    QString text="## Project assignment\n\n"+taskAssignmentText()+"\n\n";
    QStringList files;
    QStringList documents;
    indexedProjectDocuments(documents);
    flowProjectFiles(taskDirectory(),documents,&files);
    text+="## Files already in the project\n"+(files.isEmpty()?QString("None."):"- "+files.join("\n- "))+"\n\n";
    const auto enabled=enabledExecutors(snapshot);
    QStringList executors(enabled.begin(),enabled.end());
    executors.sort();
    text+="## Enabled executors and reviewers\n"+executors.join(", ")+". The user can always review (reviewer utente).\n\n";
    QStringList tools;
    const QString guides=QFileInfo(db.databaseName()).absolutePath()+"/GuideTool/";
    QSqlQuery rows(db);
    if(sql("SELECT name FROM published_tools ORDER BY name",{},&rows)){
        while(rows.next()){
            const QString name=rows.value(0).toString();
            QFile guide(guides+name+".md");
            QString purpose;
            if(guide.open(QIODevice::ReadOnly))purpose=toolGuidePurpose(QString::fromUtf8(guide.readAll()));
            tools.append(name+(purpose.isEmpty()?QString():" | "+shortened(purpose.simplified(),120)));
        }
    }
    text+="## Approved tools\n"+(tools.isEmpty()?QString("None."):"- "+tools.join("\n- "))+"\n\n";
    if(refusal.isEmpty())return text+"Write the flow for this assignment and send it with submit_flow.";
    text+="## Your previous flow was refused\n"+refusal+"\n\n";
    if(!previous.isEmpty())
        text+="Previous flow:\n```json\n"+QString::fromUtf8(QJsonDocument(previous).toJson(QJsonDocument::Compact))+"\n```\n\n";
    return text+"Correct every error and send the complete flow again with submit_flow.";
}

void ProjectPanel::startFlow(){
    const QString path=flowFolder()+"/flusso.json";
    if(QFileInfo::exists(path)){
        // Stage T2 stops here: the flow exists and its nodes run from stage T3 on.
        QFile file(path);
        QJsonParseError error;
        const auto flow=file.open(QIODevice::ReadOnly)?QJsonDocument::fromJson(file.readAll(),&error).object():QJsonObject{};
        FlowSpec::Context context;
        QStringList documents;
        indexedProjectDocuments(documents);
        context.projectFiles=flowProjectFiles(taskDirectory(),documents,nullptr);
        context.executors=enabledExecutors(snapshot);
        const auto result=FlowSpec::validate(flow,context);
        const int revision=flow.value("revision").toInt(1);
        timeline("flow.loaded","Manager",{},{{"revision",revision},{"nodes",workNodes(result.nodes)},{"valid",result.ok}});
        if(!result.ok){
            blockTask("Manager",{},"Flusso/flusso.json is not a valid flow: "+result.issues.value(0).code+" "+
                result.issues.value(0).message);
            return;
        }
        timeline("task.completion_requested","Manager",{},{{"summary",QString("Flow revision %1 is ready with %2 nodes. "
            "Running the nodes is not available yet.").arg(revision).arg(workNodes(result.nodes))}});
        unlock(true);
        return;
    }
    snapshot["flowAttempts"]=0;
    timeline("flow.requested","FlowChartAgent");
    dispatch("FlowChartAgent",flowRequest({},{}));
}

void ProjectPanel::flowRefused(const QString &id,const QString &reason,const QJsonObject &flow){
    const int attempt=snapshot.value("flowAttempts").toInt()+1;
    snapshot["flowAttempts"]=attempt;
    timeline("flow.invalid","FlowChartAgent",id,{{"attempt",attempt},{"reason",shortened(reason,2000)}});
    log("FlowChartAgent | Flow refused ("+QString::number(attempt)+") | "+shortened(reason.simplified(),600));
    if(attempt>=maxFlowAttempts){
        blockTask("FlowChartAgent",id,QString("Flow refused %1 times | ").arg(attempt)+shortened(reason,1500));
        return;
    }
    dispatch("FlowChartAgent",flowRequest(reason,flow));
}

void ProjectPanel::flowSubmitted(const QString &id,const QJsonObject &args){
    const auto flow=args.value("flow").toObject();
    FlowSpec::Context context;
    QStringList documents;
    indexedProjectDocuments(documents);
    context.projectFiles=flowProjectFiles(taskDirectory(),documents,nullptr);
    context.executors=enabledExecutors(snapshot);
    const auto result=FlowSpec::validate(flow,context);
    if(!result.ok){
        QStringList lines;
        for(const auto &issue:result.issues)
            lines.append("- "+issue.code+(issue.node.isEmpty()?QString():" ["+issue.node+"]")+" "+issue.message);
        flowRefused(id,lines.join('\n'),flow);
        return;
    }
    const QByteArray bytes=QJsonDocument(flow).toJson(QJsonDocument::Indented);
    QSaveFile file(flowFolder()+"/flusso.json");
    if(!QDir().mkpath(flowFolder()) || !file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()){
        blockTask("FlowChartAgent",id,"Could not save Flusso/flusso.json");
        return;
    }
    const int revision=flow.value("revision").toInt(1);
    const QString digest=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
    if(!sql("INSERT OR REPLACE INTO flow_revisions(revision,task_id,author,reason,utc,sha256) VALUES(?,?,?,?,?,?)",
            {revision,taskId,"FlowChartAgent","created",QDateTime::currentDateTimeUtc().toString(Qt::ISODate),digest})){
        blockTask("FlowChartAgent",id,"Could not record the flow revision");
        return;
    }
    const int nodes=workNodes(result.nodes);
    saveActionResult("FlowChartAgent",id,QString("[Manager result] submit_flow\nFlow accepted: revision %1, %2 nodes.").arg(revision).arg(nodes));
    timeline("flow.created","FlowChartAgent",id,{{"revision",revision},{"nodes",nodes},{"file","Flusso/flusso.json"},
        {"order",result.order.join(", ")}});
    QString failure;
    if(!recordProjectProgress("Manager","execution",QString("Flusso del progetto creato da FlowChartAgent: revisione %1, %2 nodi (%3).")
            .arg(revision).arg(nodes).arg(shortened(flow.value("title").toString(),120)),"Flusso/flusso.json",{},{},failure))
        log("Could not record the flow in project progress | "+failure);
    timeline("task.completion_requested","Manager",id,{{"summary",QString("Flow created: revision %1, %2 nodes, saved in "
        "Flusso/flusso.json. Running the nodes is not available yet.").arg(revision).arg(nodes)}});
    unlock(true);
}
