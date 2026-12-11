// Flow mode (docs/FlowChartAgent_Progetto.md): before the Master works, FlowChartAgent writes the project flow.
// The Manager validates it with FlowSpec, sends the errors back for a corrected flow and saves the accepted flow in
// Flusso/flusso.json, then runs it one node at a time (section 8): the Master works on the current node and closes it
// with node_done, the Manager checks the end clauses and opens the next node. Review and approval clauses come later.
#include "ProjectPanel.h"
#include "FlowSpec.h"
#include "ToolIndex.h"
#include "AgentContents.h"
#include <QCryptographicHash>
#include <QSaveFile>

namespace {
constexpr int maxFlowAttempts=3;    // flows refused in a row before the task is blocked
constexpr int maxNodeRevisions=3;   // revisions of the flow caused by the same blocked node before it waits for the user
constexpr qsizetype maxListedFiles=200;
constexpr qint64 maxCheckedBytes=16*1024*1024;
constexpr int maxSummary=400;
constexpr qsizetype maxReviewChars=80000;      // file text sent to the Inspector for one flow review
constexpr qsizetype maxReviewFileChars=24000;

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
    // A revision: the current definition, what each node has done so far and why the Manager asks for it.
    const auto revisionRequest=snapshot.value("flowRevision").toObject();
    QString task="Write the flow for this assignment and send it with submit_flow.";
    if(!revisionRequest.isEmpty()){
        const auto current=revisionRequest.value("previous").toObject();
        const int revision=current.value("revision").toInt(1);
        text+=QString("## Current flow (revision %1)\n```json\n").arg(revision)+
            QString::fromUtf8(QJsonDocument(current).toJson(QJsonDocument::Compact))+"\n```\n\n";
        QStringList states;
        QSqlQuery nodes(db);
        if(sql("SELECT node,state,attempts,summary FROM flow_state WHERE revision=? ORDER BY rowid",{revision},&nodes))
            while(nodes.next())
                states.append("- "+nodes.value(0).toString()+": "+nodes.value(1).toString()+
                    QString(", %1 attempts").arg(nodes.value(2).toInt())+
                    (nodes.value(3).toString().isEmpty()?QString():" | "+shortened(nodes.value(3).toString(),300)));
        text+="## Node states\n"+(states.isEmpty()?QString("No node has run yet."):states.join('\n'))+"\n\n";
        text+="## Why a revision is needed\n"+revisionRequest.value("reason").toString()+"\n\n";
        task=QString("Send the revised flow with submit_flow, with revision %1. Closed nodes keep their id, type and outputs, "
            "and their files stay as they are; to redo a closed node, list it in reopen with the reason. Nodes that are not "
            "closed may change, be split or be removed. If the flow already fits, send it again unchanged except for the revision.")
            .arg(revision+1);
    }
    if(refusal.isEmpty())return text+task;
    text+="## Your previous flow was refused\n"+refusal+"\n\n";
    if(!previous.isEmpty())
        text+="Previous flow:\n```json\n"+QString::fromUtf8(QJsonDocument(previous).toJson(QJsonDocument::Compact))+"\n```\n\n";
    return text+"Correct every error and send the complete flow again with submit_flow."+
        (revisionRequest.isEmpty()?QString():QString(" It must be revision %1.")
            .arg(revisionRequest.value("previous").toObject().value("revision").toInt(1)+1));
}

QJsonObject ProjectPanel::flowDefinition() const{
    QFile file(flowFolder()+"/flusso.json");
    if(!file.open(QIODevice::ReadOnly) || file.size()>maxCheckedBytes)return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

// Asks FlowChartAgent to revise the flow: the assignment changed, or a node is blocked (`node`).
void ProjectPanel::flowAskRevision(const QJsonObject &flow,const QString &reason,const QString &node){
    const int revision=flow.value("revision").toInt(1);
    if(!node.isEmpty()){
        QSqlQuery count(db);
        if(sql("SELECT COUNT(*) FROM flow_revisions WHERE node=?",{node},&count) && count.next() &&
           count.value(0).toInt()>=maxNodeRevisions){
            blockTask("Manager",{},QString("Flow node %1 is still blocked after %2 revisions of the flow: the flow waits for the user | ")
                .arg(node).arg(maxNodeRevisions)+reason);
            return;
        }
    }
    QJsonArray closed;
    QSqlQuery rows(db);
    if(sql("SELECT node FROM flow_state WHERE revision=? AND state='closed'",{revision},&rows))
        while(rows.next())closed.append(rows.value(0).toString());
    auto run=snapshot.value("flowRun").toObject();
    if(!run.isEmpty()){run["current"]=QString();snapshot["flowRun"]=run;}
    snapshot["flowRevision"]=QJsonObject{{"reason",reason},{"node",node},{"previous",flow},{"closed",closed}};
    snapshot["flowAttempts"]=0;
    timeline("flow.revision_requested","FlowChartAgent",{},{{"revision",revision},{"node",node},{"reason",shortened(reason,1000)}});
    dispatch("FlowChartAgent",flowRequest({},{}));
}

bool ProjectPanel::flowOwnsOutput(const QString &name) const{
    if(!flowRunning())return false;
    const auto run=snapshot.value("flowRun").toObject();
    const auto node=run.value("nodes").toObject().value(run.value("current").toString()).toObject();
    for(const auto &output:node.value("outputs").toArray())
        if(output.toString().compare(name,Qt::CaseInsensitive)==0)return true;
    return false;
}

// Marks an output of the open node, edited in place, as written by this task.
void ProjectPanel::flowClaimOutput(const QString &name){
    auto owned=snapshot.value("ownedTaskFiles").toObject();
    owned[name.toCaseFolded()]=name;
    snapshot["ownedTaskFiles"]=owned;
    auto requested=snapshot.value("taskFileNames").toObject();
    requested[name.toCaseFolded()]=name;
    snapshot["taskFileNames"]=requested;
}

void ProjectPanel::startFlow(){
    const QString path=flowFolder()+"/flusso.json";
    if(QFileInfo::exists(path)){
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
        // The same assignment resumes the flow from its first open node; a different one asks for a revision.
        QSqlQuery recorded(db);
        if(sql("SELECT assignment FROM flow_revisions WHERE revision=?",{revision},&recorded) && recorded.next()){
            const QString assignment=recorded.value(0).toString();
            if(!assignment.isEmpty() && assignment.simplified()!=taskAssignmentText().simplified()){
                flowAskRevision(flow,"The new task has a different assignment from the one this flow was written for. "
                    "Adapt the flow to the new assignment in the Project assignment section, keeping the work already closed "
                    "where it still serves.",{});
                return;
            }
        }
        flowExecute(flow,result.nodes,result.order);
        return;
    }
    snapshot.remove("flowRevision");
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
    const auto revisionRequest=snapshot.value("flowRevision").toObject();
    const auto previous=revisionRequest.value("previous").toObject();
    if(!revisionRequest.isEmpty()){
        // Rules R1-R3: closed nodes keep id, type and outputs unless reopened, and the revision number goes up by one.
        context.previous=previous;
        for(const auto &node:revisionRequest.value("closed").toArray())context.closed.insert(node.toString());
    }
    const auto result=FlowSpec::validate(flow,context);
    if(!result.ok){
        QStringList lines;
        for(const auto &issue:result.issues)
            lines.append("- "+issue.code+(issue.node.isEmpty()?QString():" ["+issue.node+"]")+" "+issue.message);
        flowRefused(id,lines.join('\n'),flow);
        return;
    }
    const int revision=flow.value("revision").toInt(1);
    if(!revisionRequest.isEmpty()){
        // The replaced definition is kept, never modified: Flusso/revisioni/flusso_rN.json.
        const QString archive=flowFolder()+"/revisioni";
        const QString kept=archive+QString("/flusso_r%1.json").arg(previous.value("revision").toInt(1));
        QSaveFile copy(kept);
        const QByteArray old=QJsonDocument(previous).toJson(QJsonDocument::Indented);
        if(!QFileInfo::exists(kept) &&
           (!QDir().mkpath(archive) || !copy.open(QIODevice::WriteOnly) || copy.write(old)!=old.size() || !copy.commit())){
            blockTask("FlowChartAgent",id,"Could not keep the previous flow in Flusso/revisioni");
            return;
        }
    }
    const QByteArray bytes=QJsonDocument(flow).toJson(QJsonDocument::Indented);
    QSaveFile file(flowFolder()+"/flusso.json");
    if(!QDir().mkpath(flowFolder()) || !file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()){
        blockTask("FlowChartAgent",id,"Could not save Flusso/flusso.json");
        return;
    }
    const QString digest=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
    const QString reason=revisionRequest.isEmpty()?QString("created"):shortened(revisionRequest.value("reason").toString(),1000);
    if(!sql("INSERT OR REPLACE INTO flow_revisions(revision,task_id,author,reason,utc,sha256,assignment,node) VALUES(?,?,?,?,?,?,?,?)",
            {revision,taskId,"FlowChartAgent",reason,QDateTime::currentDateTimeUtc().toString(Qt::ISODate),digest,
             taskAssignmentText(),revisionRequest.value("node").toString()})){
        blockTask("FlowChartAgent",id,"Could not record the flow revision");
        return;
    }
    const int nodes=workNodes(result.nodes);
    QStringList carried;
    if(!revisionRequest.isEmpty()){
        // Closed nodes stay closed under the new revision unless reopened (with their repetitions), or unless a node
        // they come after is no longer closed: new work before a closed end, for instance, reopens it.
        QSet<QString> reopened;
        for(const auto &entry:flow.value("reopen").toArray())reopened.insert(entry.toObject().value("node").toString());
        const int old=previous.value("revision").toInt(1);
        QHash<QString,QJsonObject> byId;
        for(const auto &entry:result.nodes)byId.insert(entry.toObject().value("id").toString(),entry.toObject());
        QSet<QString> kept;
        for(const auto &nodeId:result.order){
            const auto node=byId.value(nodeId);
            if(!context.closed.contains(nodeId) || reopened.contains(nodeId) || reopened.contains(node.value("parent").toString()))
                continue;
            bool ready=true;
            for(const auto &before:node.value("after").toArray())ready&=kept.contains(before.toString());
            if(!ready)continue;
            kept.insert(nodeId);
            if(!sql("INSERT OR REPLACE INTO flow_state(revision,node,state,attempts,summary,written,task_id,utc) "
                    "SELECT ?,node,state,attempts,summary,written,task_id,utc FROM flow_state WHERE revision=? AND node=?",
                    {revision,old,nodeId})){
                blockTask("FlowChartAgent",id,"Could not carry the flow state into the new revision");
                return;
            }
            carried.append(nodeId);
        }
        snapshot.remove("flowRevision");
        saveActionResult("FlowChartAgent",id,QString("[Manager result] submit_flow\nFlow revised: revision %1, %2 nodes, %3 closed nodes kept.")
            .arg(revision).arg(nodes).arg(carried.size()));
        timeline("flow.revised","FlowChartAgent",id,{{"revision",revision},{"nodes",nodes},{"kept",carried.join(", ")},
            {"reopened",QStringList(reopened.begin(),reopened.end()).join(", ")},{"reason",reason}});
    }else{
        saveActionResult("FlowChartAgent",id,QString("[Manager result] submit_flow\nFlow accepted: revision %1, %2 nodes.").arg(revision).arg(nodes));
        timeline("flow.created","FlowChartAgent",id,{{"revision",revision},{"nodes",nodes},{"file","Flusso/flusso.json"},
            {"order",result.order.join(", ")}});
    }
    QString failure;
    if(!recordProjectProgress("Manager","execution",QString("Flusso del progetto %1 da FlowChartAgent: revisione %2, %3 nodi (%4).")
            .arg(revisionRequest.isEmpty()?"creato":"rivisto").arg(revision).arg(nodes)
            .arg(shortened(flow.value("title").toString(),120)),"Flusso/flusso.json",{},{},failure))
        log("Could not record the flow in project progress | "+failure);
    flowExecute(flow,result.nodes,result.order);
}

// ---- Running the flow (stage T3) ----

namespace {
QStringList stringList(const QJsonValue &value){
    QStringList result;
    for(const auto &entry:value.toArray())result.append(entry.toString());
    return result;
}

QString clauseName(const QJsonObject &clause){
    return clause.isEmpty()?QString():clause.constBegin().key();
}

QString lengthRule(const QJsonObject &rule){
    const qint64 minimum=rule.value("min").toInteger(),maximum=rule.value("max").toInteger();
    QString text;
    if(rule.contains("min") && rule.contains("max"))text=QString("%1-%2 characters").arg(minimum).arg(maximum);
    else if(rule.contains("min"))text=QString("at least %1 characters").arg(minimum);
    else text=QString("at most %1 characters").arg(maximum);
    if(rule.value("exclude_title").toBool())text+=" without the title line";
    return text;
}

QString countRule(const QJsonObject &rule){
    if(rule.contains("equals"))return QString("exactly %1").arg(rule.value("equals").toInteger());
    QStringList parts;
    if(rule.contains("min"))parts.append(QString("at least %1").arg(rule.value("min").toInteger()));
    if(rule.contains("max"))parts.append(QString("at most %1").arg(rule.value("max").toInteger()));
    return parts.join(" and ");
}

// The end clause as the executor reads it.
QString clauseText(const QJsonObject &clause){
    const QString name=clauseName(clause);
    const auto value=clause.value(name);
    const auto rule=value.toObject();
    if(name=="exists")return value.toString()+" exists";
    if(name=="chars")return rule.value("file").toString()+" has "+lengthRule(rule);
    if(name=="contains")return rule.value("file").toString()+" contains \""+rule.value("text").toString()+"\"";
    if(name=="not_contains")return rule.value("file").toString()+" does not contain \""+rule.value("text").toString()+"\"";
    if(name=="count")return "files matching "+rule.value("glob").toString()+": "+countRule(rule);
    if(name=="tool_exit")return QString("the latest run of %1 in this task ends with code %2")
        .arg(rule.value("tool").toString()).arg(rule.value("code").toInteger());
    if(name=="output_contains")return "the latest run of "+rule.value("tool").toString()+" prints \""+rule.value("text").toString()+"\"";
    if(name=="summary_equals")return "the node_done summary is exactly \""+value.toString()+"\"";
    if(name=="review")return "review: "+rule.value("criteria").toString();
    if(name=="approval")return "approval by the user: "+value.toString();
    return name;
}

// Closed nodes the given node depends on, directly or through others, in flow order.
QStringList ancestors(const QString &id,const QJsonObject &nodes,const QStringList &order){
    QSet<QString> seen;
    QStringList pending=stringList(nodes.value(id).toObject().value("after"));
    while(!pending.isEmpty()){
        const QString next=pending.takeLast();
        if(seen.contains(next))continue;
        seen.insert(next);
        pending+=stringList(nodes.value(next).toObject().value("after"));
    }
    QStringList result;
    for(const QString &node:order)if(seen.contains(node))result.append(node);
    return result;
}
}

bool ProjectPanel::flowRunning() const{
    return flowModeActive() && !snapshot.value("flowRun").toObject().value("current").toString().isEmpty();
}

qint64 ProjectPanel::flowHistoryFloor() const{
    return flowRunning()?snapshot.value("flowRun").toObject().value("activeSince").toInteger():0;
}

bool ProjectPanel::flowSaveNode(const QString &node){
    const auto run=snapshot.value("flowRun").toObject();
    const auto state=run.value("states").toObject().value(node).toObject();
    return sql("INSERT OR REPLACE INTO flow_state(revision,node,state,attempts,summary,written,task_id,utc) VALUES(?,?,?,?,?,?,?,?)",
        {run.value("revision").toInt(),node,state.value("state").toString("pending"),state.value("attempts").toInt(),
         state.value("summary").toString(),
         QString::fromUtf8(QJsonDocument(state.value("written").toArray()).toJson(QJsonDocument::Compact)),
         taskId,QDateTime::currentDateTimeUtc().toString(Qt::ISODate)});
}

void ProjectPanel::flowExecute(const QJsonObject &flow,const QJsonArray &nodes,const QStringList &order){
    const int revision=flow.value("revision").toInt(1);
    QJsonObject map;
    for(const auto &entry:nodes)map[entry.toObject().value("id").toString()]=entry;
    // The state of earlier tasks: closed nodes stay closed, attempts keep counting.
    QJsonObject states;
    QSqlQuery rows(db);
    if(!sql("SELECT node,state,attempts,summary,written FROM flow_state WHERE revision=?",{revision},&rows)){
        blockTask("Manager",{},"Could not read the flow state");
        return;
    }
    int closed=0;
    while(rows.next()){
        const QString node=rows.value(0).toString();
        if(!map.contains(node))continue;
        const QString state=rows.value(1).toString();
        if(state=="closed")++closed;
        states[node]=QJsonObject{{"state",state=="closed"?state:QString("pending")},{"attempts",rows.value(2).toInt()},
            {"summary",rows.value(3).toString()},{"written",QJsonDocument::fromJson(rows.value(4).toString().toUtf8()).array()}};
    }
    snapshot["flowRun"]=QJsonObject{{"revision",revision},{"title",flow.value("title")},{"goal",flow.value("goal")},
        {"nodes",map},{"order",QJsonArray::fromStringList(order)},{"states",states},{"current",QString()},{"activeSince",0}};
    timeline("flow.started","Manager",{},{{"revision",revision},{"nodes",workNodes(nodes)},{"closed",closed}});
    flowAdvance("AgentMaster",{},{},{});
}

// Opens the first node that is not closed. Group nodes close with their children; the fine node without an exact
// answer is checked by the Manager alone. `opening` is the result of the call that led here, if any.
void ProjectPanel::flowAdvance(const QString &actor,const QString &id,const QString &context,const QString &opening){
    auto run=snapshot.value("flowRun").toObject();
    auto states=run.value("states").toObject();
    const auto nodes=run.value("nodes").toObject();
    const QStringList order=stringList(run.value("order"));
    const auto store=[&](const QString &node,const QJsonObject &state){
        states[node]=state;
        run["states"]=states;
        snapshot["flowRun"]=run;
        if(!flowSaveNode(node))log("Could not save the state of flow node "+node);
    };
    const auto complete=[&](const QString &summary){
        int count=0;
        for(const QString &node:order)if(nodes.value(node).toObject().value("type")!="per_ogni")++count;
        timeline("flow.completed","Manager",id,{{"revision",run.value("revision").toInt()},{"nodes",count}});
        run["current"]=QString();
        snapshot["flowRun"]=run;
        QString failure;
        if(!recordProjectProgress("Manager","outcome",shortened("Flusso completato: "+run.value("title").toString()+". "+summary,1200),
                                  "Flusso/flusso.json",{},{},failure))
            log("Could not record the flow outcome in project progress | "+failure);
        timeline("task.completion_requested",id.isEmpty()?QString("Manager"):actor,id,{{"summary",summary}});
        if(!id.isEmpty())publishChat(actor,id,summary);
        buildFailed=false;
        unlock(true);
    };
    for(const QString &nodeId:order){
        auto state=states.value(nodeId).toObject();
        if(state.value("state")=="closed")continue;
        const auto node=nodes.value(nodeId).toObject();
        const QString type=node.value("type").toString();
        if(type=="per_ogni"){
            // Its children come before it in the order and are all closed.
            state["state"]="closed";
            store(nodeId,state);
            timeline("node.closed","Manager",id,{{"node",nodeId},{"group",true}});
            continue;
        }
        if(type=="revisione" && node.value("reviewer")=="utente"){
            blockTask("Manager",id,"Flow node "+nodeId+" is reviewed by the user: user reviews come with the web view (stage T6 of the flow).");
            return;
        }
        bool exactAnswer=false;
        for(const auto &entry:node.value("done").toArray()){
            const QString name=clauseName(entry.toObject());
            if(name=="approval"){
                blockTask("Manager",id,"Flow node "+nodeId+" asks for the user's approval: approvals come with the web view (stage T6 of the flow).");
                return;
            }
            exactAnswer=exactAnswer || name=="summary_equals";
        }
        if(type=="revisione" || (type=="fine" && !exactAnswer)){
            // The Manager evaluates these nodes itself: clauses first, then the Inspector where a review is asked.
            state["state"]="in_corso";
            store(nodeId,state);
            run["current"]=nodeId;
            snapshot["flowRun"]=run;
            timeline("node.started","Manager",id,{{"node",nodeId},{"attempt",state.value("attempts").toInt()+1},
                {"executor",type=="revisione"?QString("AgentInspector"):QString("Manager")}});
            flowEvaluate({},{},{},{});
            return;
        }
        // A work node, or the fine node that needs the exact final answer: the Master works on it.
        state["state"]="in_corso";
        store(nodeId,state);
        run["current"]=nodeId;
        snapshot["flowRun"]=run;
        const QString executor=node.value("executor").toString("AgentMaster");
        timeline("node.started","Manager",id,{{"node",nodeId},{"attempt",state.value("attempts").toInt()+1},{"executor",executor}});
        QString text=opening.isEmpty()?QString("flow\nThe project flow is running: ")+run.value("title").toString()+".":opening;
        text+="\nNode "+nodeId+" is open: "+node.value("title").toString();
        if(type!="fine")text+=" | "+node.value("goal").toString();
        else text+=" | All other nodes are closed. Check the result and call node_done with the final answer as the summary.";
        dispatch("AgentMaster",context+"\n[Manager result] "+text);
        return;
    }
    // Reached after node_done on the fine node (its summary is the final answer) or with every node already closed.
    const QString answer=run.value("finalAnswer").toString();
    complete(!answer.isEmpty()?answer:"The project flow was already completed: "+run.value("title").toString()+".");
}

QStringList ProjectPanel::flowCheckClauses(const QJsonObject &node,const QString &summary,QStringList &passed) const{
    QStringList failures;
    const auto owned=snapshot.value("ownedTaskFiles").toObject();
    const auto requested=snapshot.value("taskFileNames").toObject();
    QSet<QString> outputs;
    for(const QString &name:stringList(node.value("outputs")))outputs.insert(name.toCaseFolded());
    // A node's outputs must be written in this task (an earlier task's file with that name does not count); other files
    // may come from earlier nodes or tasks.
    const auto resolve=[&](const QString &name,QString &problem){
        const QString key=name.toCaseFolded();
        QString actual=requested.value(key).toString();
        if(actual.isEmpty() || !owned.contains(actual.toCaseFolded()))actual=owned.value(key).toString();
        if(actual.isEmpty()){
            if(outputs.contains(key)){problem=name+" was not written in this task";return QString();}
            actual=name;
        }
        const QFileInfo info(QDir(taskDirectory()).filePath(actual));
        if(!info.isFile() || info.isSymLink()){problem=actual+" is missing from TaskFiles";return QString();}
        return actual;
    };
    const auto read=[&](const QString &actual,QString &content){
        QFile file(QDir(taskDirectory()).filePath(actual));
        if(file.size()>maxCheckedBytes || !file.open(QIODevice::ReadOnly))return false;
        content=QString::fromUtf8(file.readAll());
        return true;
    };
    const auto runs=snapshot.value("toolRuns").toObject();
    for(const auto &entry:node.value("done").toArray()){
        const auto clause=entry.toObject();
        const QString name=clauseName(clause);
        const auto value=clause.value(name);
        const auto rule=value.toObject();
        QString problem;
        if(name=="exists"){
            const QString actual=resolve(value.toString(),problem);
            if(actual.isEmpty())failures.append(problem);
            else passed.append(actual+" exists"+(actual.compare(value.toString(),Qt::CaseInsensitive)?
                " (saved as "+actual+": "+value.toString()+" belongs to an earlier task)":QString()));
        }else if(name=="chars" || name=="contains" || name=="not_contains"){
            const QString actual=resolve(rule.value("file").toString(),problem);
            QString content;
            if(actual.isEmpty()){failures.append(problem);continue;}
            if(!read(actual,content)){failures.append(actual+" could not be read");continue;}
            if(name=="chars"){
                const bool body=rule.value("exclude_title").toBool();
                const qsizetype count=AgentContents::characters(body?AgentContents::withoutTitle(content):content);
                const QString measured=QString("%1 has %2 characters%3").arg(actual).arg(count).arg(body?" without the title line":"");
                if((rule.contains("min") && count<rule.value("min").toInteger()) ||
                   (rule.contains("max") && count>rule.value("max").toInteger()))
                    failures.append(measured+", required "+lengthRule(rule));
                else passed.append(measured);
            }else{
                const QString text=rule.value("text").toString();
                const bool found=content.contains(text);
                if(found==(name=="contains"))passed.append(clauseText(clause));
                else failures.append(actual+(found?" contains \"":" does not contain \"")+text+"\"");
            }
        }else if(name=="count"){
            const QString glob=rule.value("glob").toString();
            const qint64 count=QDir(taskDirectory()).entryList({glob},QDir::Files).size();
            const bool ok=rule.contains("equals")?count==rule.value("equals").toInteger():
                (!rule.contains("min") || count>=rule.value("min").toInteger()) &&
                (!rule.contains("max") || count<=rule.value("max").toInteger());
            const QString measured=QString("%1 files match %2").arg(count).arg(glob);
            if(ok)passed.append(measured);
            else failures.append(measured+", required "+countRule(rule));
        }else if(name=="tool_exit" || name=="output_contains"){
            const QString tool=rule.value("tool").toString();
            const auto latest=runs.value(tool.toCaseFolded()).toObject();
            if(latest.isEmpty()){failures.append(tool+" has not been run in this task");continue;}
            if(name=="tool_exit"){
                const qint64 code=latest.value("code").toInteger();
                if(code==rule.value("code").toInteger())passed.append(QString("%1 ended with code %2").arg(tool).arg(code));
                else failures.append(QString("the latest run of %1 ended with code %2, required %3")
                    .arg(tool).arg(code).arg(rule.value("code").toInteger()));
            }else{
                const QString text=rule.value("text").toString();
                if(latest.value("stdout").toString().contains(text))passed.append(tool+" printed \""+text+"\"");
                else failures.append("the latest run of "+tool+" did not print \""+text+"\"");
            }
        }else if(name=="summary_equals"){
            if(summary==value.toString())passed.append("summary is \""+summary+"\"");
            else failures.append("the summary is \""+shortened(summary,80)+"\", required exactly \""+value.toString()+"\"");
        }else if(name!="review" && name!="approval")failures.append("the clause "+name+" is not checked by the Manager");
    }
    return failures;
}

QString ProjectPanel::flowNodeContext(const QHash<QString,QString> &commands) const{
    if(!flowRunning())return {};
    const auto run=snapshot.value("flowRun").toObject();
    const auto nodes=run.value("nodes").toObject();
    const auto states=run.value("states").toObject();
    const QStringList order=stringList(run.value("order"));
    const QString current=run.value("current").toString();
    const auto node=nodes.value(current).toObject();
    const auto operation=[&commands](const QString &name){
        const QString alias=commands.key(name);
        return alias.isEmpty()?name:alias+" ("+name+")";
    };
    int total=0,closed=0;
    for(const QString &id:order){
        if(nodes.value(id).toObject().value("type")=="per_ogni")continue;
        ++total;
        if(states.value(id).toObject().value("state")=="closed")++closed;
    }
    QString text="## Project flow: "+run.value("title").toString()+"\nProject goal: "+run.value("goal").toString()+"\n"+
        QString("The Manager runs the flow one node at a time; %1 of %2 nodes are closed. Work only on the current node. "
                "When its outputs are ready, call %3 with a summary of at most %4 characters: the Manager checks the end "
                "clauses and opens the next node. The Manager ends the task when the fine node passes, so finish_task is "
                "not used. Closed nodes are summarised below and their files stay in TaskFiles.\n")
            .arg(closed).arg(total).arg(operation("node_done")).arg(maxSummary);
    QStringList built;
    for(const QString &id:ancestors(current,nodes,order)){
        const auto earlier=nodes.value(id).toObject();
        const auto state=states.value(id).toObject();
        if(earlier.value("type")=="per_ogni" || state.value("state")!="closed")continue;
        QString line="- "+id+" ("+earlier.value("title").toString()+"): "+state.value("summary").toString();
        const QStringList written=stringList(state.value("written"));
        if(!written.isEmpty())line+=" | Files: "+written.join(", ");
        built.append(line);
    }
    if(!built.isEmpty())text+="\n### Closed nodes this node builds on\n"+built.join('\n')+"\n";
    const QString type=node.value("type").toString();
    text+="\n### Current node: "+current+" | "+node.value("title").toString()+"\n";
    if(type=="fine")text+="This is the fine node: every other node is closed. Check the final result and call "+
        operation("node_done")+" with the final answer, in the exact format the clauses require, as the summary.\n";
    else text+="Goal: "+node.value("goal").toString()+"\n";
    if(node.contains("parent")){
        const QString parent=node.value("parent").toString();
        int count=0;
        for(const QString &id:order)if(nodes.value(id).toObject().value("parent")==parent)++count;
        text+=QString("Repetition %1 of %2 in %3 (item: %4).\n").arg(current.section('.',-1)).arg(count)
            .arg(parent,node.value("item").toVariant().toString());
    }
    if(node.contains("notes"))text+="Notes: "+node.value("notes").toString()+"\n";
    const QString feedback=states.value(current).toObject().value("feedback").toString();
    if(!feedback.isEmpty())text+="This node was reopened. "+feedback+"\nCorrect the outputs accordingly, then call "+
        operation("node_done")+".\n";
    const QStringList inputs=stringList(node.value("inputs")),outputs=stringList(node.value("outputs"));
    if(!inputs.isEmpty())text+="Inputs: "+inputs.join(", ")+"\n";
    if(!outputs.isEmpty())text+="Outputs to write in this task: "+outputs.join(", ")+"\n";
    const QString executor=node.value("executor").toString("AgentMaster");
    if(executor!="AgentMaster")
        text+="This node is assigned to "+executor+": delegate the work with "+operation("delegate_task")+
            ", check the result, then call "+operation("node_done")+".\n";
    QStringList clauses;
    bool lengths=false;
    for(const auto &entry:node.value("done").toArray()){
        clauses.append(clauseText(entry.toObject()));
        lengths=lengths || clauseName(entry.toObject())=="chars";
    }
    text+="End clauses checked by the Manager at node_done: "+clauses.join("; ")+".\n";
    if(lengths)text+="The Manager counts the characters itself and a failed check reports the count; "+
        operation("verify_file")+" also reports them. Do not write a tool to count them.\n";
    const auto state=states.value(current).toObject();
    const int attempts=state.value("attempts").toInt();
    if(attempts)text+=QString("Failed checks for this node: %1 of %2.\n").arg(attempts).arg(node.value("max_attempts").toInt(3));
    return text.trimmed();
}

void ProjectPanel::flowNodeDone(const QString &actor,const QString &id,const QJsonObject &args,const QString &payload){
    const QString context=payload.section("\n[Manager result]",0,0);
    const QString current=snapshot.value("flowRun").toObject().value("current").toString();
    const QString summary=args.value("summary").toString().trimmed();
    QString problem;
    if(current.isEmpty())problem="No flow node is open.";
    else if(summary.isEmpty() || summary.size()>maxSummary)problem=QString("Give a summary of the node in 1-%1 characters.").arg(maxSummary);
    if(!problem.isEmpty()){
        timeline("tool.finished",actor,id,{{"action","node_done"},{"ok",false}});
        dispatch(actor,context+"\n[Manager result] node_done failed | "+problem);
        return;
    }
    flowEvaluate(actor,id,context,summary);
}

QString ProjectPanel::flowResolveFile(const QString &name) const{
    const auto owned=snapshot.value("ownedTaskFiles").toObject();
    const QString key=name.toCaseFolded();
    QString actual=snapshot.value("taskFileNames").toObject().value(key).toString();
    if(actual.isEmpty() || !owned.contains(actual.toCaseFolded()))actual=owned.value(key).toString();
    return actual;
}

// One evaluation of the current node, which counts as one attempt: the deterministic clauses, then the Inspector when
// the node asks for a review. `actor` is the Master when it called node_done, empty when the Manager evaluates alone.
void ProjectPanel::flowEvaluate(const QString &actor,const QString &id,const QString &context,const QString &summary){
    auto run=snapshot.value("flowRun").toObject();
    auto states=run.value("states").toObject();
    const QString current=run.value("current").toString();
    const auto node=run.value("nodes").toObject().value(current).toObject();
    auto state=states.value(current).toObject();
    state["attempts"]=state.value("attempts").toInt()+1;
    states[current]=state;
    run["states"]=states;
    snapshot["flowRun"]=run;
    if(!flowSaveNode(current))log("Could not save the state of flow node "+current);
    QStringList passed;
    const QStringList failures=flowCheckClauses(node,summary,passed);
    if(!failures.isEmpty()){flowNodeFailed(actor,id,context,failures,passed);return;}
    bool review=node.value("type")=="revisione";
    for(const auto &entry:node.value("done").toArray())review=review || clauseName(entry.toObject())=="review";
    if(review){flowRequestReview(actor,id,context,summary,passed);return;}
    flowCloseNode(actor,id,context,summary,passed);
}

void ProjectPanel::flowRequestReview(const QString &actor,const QString &id,const QString &context,const QString &summary,
                                     const QStringList &passed){
    const auto run=snapshot.value("flowRun").toObject();
    const QString current=run.value("current").toString();
    const auto node=run.value("nodes").toObject().value(current).toObject();
    if(!snapshot.value("inspectorEnabled").toBool(true)){
        blockTask(actor.isEmpty()?QString("Manager"):actor,id,"Flow node "+current+" needs a review by AgentInspector, which is disabled in this project.");
        return;
    }
    const bool reviewNode=node.value("type")=="revisione";
    QStringList criteria;
    if(reviewNode)criteria.append(node.value("criteria").toString());
    int minimum=-1;
    for(const auto &entry:node.value("done").toArray()){
        const auto clause=entry.toObject();
        if(clauseName(clause)!="review")continue;
        const auto rule=clause.value("review").toObject();
        if(!criteria.contains(rule.value("criteria").toString()))criteria.append(rule.value("criteria").toString());
        if(rule.contains("min_score"))minimum=qMax(minimum,rule.value("min_score").toInt());
    }
    // Without a min_score the project's approval rule applies: strictly above the review threshold.
    if(minimum<0)minimum=snapshot.value("reviewThreshold").toInt(70)+1;
    const QStringList files=stringList(node.value(reviewNode?"files":"outputs"));
    QString documents;
    qsizetype room=maxReviewChars;
    for(const QString &name:files){
        QString actual=flowResolveFile(name);
        if(actual.isEmpty())actual=name;
        QFile file(QDir(taskDirectory()).filePath(actual));
        QString content;
        if(file.size()<=maxCheckedBytes && file.open(QIODevice::ReadOnly))content=QString::fromUtf8(file.readAll());
        else content="[The Manager could not read this file.]";
        const qsizetype share=qMin(room,maxReviewFileChars);
        if(content.size()>share)content=content.left(share)+QString("\n[File shortened: %1 more characters not shown.]").arg(content.size()-share);
        room=qMax<qsizetype>(0,room-content.size());
        documents+="\n\n### "+actual+"\n````\n"+content+"\n````";
    }
    snapshot["flowReview"]=QJsonObject{{"node",current},{"actor",actor},{"id",id},{"context",context},{"summary",summary},
        {"passed",QJsonArray::fromStringList(passed)},{"minimum",minimum}};
    snapshot.remove("flowReviewRetry");
    approvedRevision.clear();
    reviewRun=id.isEmpty()?"flow-"+current:id;
    reviewAuthor=actor.isEmpty()?QString("Manager"):actor;
    reviewSource.clear();
    reviewGuide.clear();
    snapshot["reviewLanguage"]="flow";
    timeline("review.requested",reviewAuthor,id,{{"node",current},{"files",files.join(", ")},{"recipient","AgentInspector"}});
    dispatch("AgentInspector","Flow review | node "+current+": "+node.value("title").toString()+
        "\nProject goal: "+run.value("goal").toString()+
        "\nCriteria: "+criteria.join(" | ")+
        QString("\nThe review passes with no violation and a score of at least %1.").arg(minimum)+
        "\nScore from 0 to 100 how well the files meet the criteria. Set violation=true only for a concrete failure of a "
        "criterion, and say in reason what to correct and in which file. Submit the verdict with review_source."+documents);
}

void ProjectPanel::flowReviewed(const QString &actor,const QString &id,int score,bool violation,const QString &reason){
    const auto review=snapshot.take("flowReview").toObject();
    snapshot.remove("reviewLanguage");
    snapshot.remove("flowReviewRetry");
    reviewRun.clear();
    reviewSource.clear();
    reviewAuthor.clear();
    const int minimum=review.value("minimum").toInt();
    const bool accepted=!violation && score>=minimum;
    const QString node=review.value("node").toString();
    saveActionResult(actor,id,QString("[Manager result] review_source\nVerdict recorded: %1.").arg(accepted?"passed":"not passed"));
    timeline(accepted?"review.approved":"review.revision_requested",actor,id,
             {{"node",node},{"score",score},{"min_score",minimum},{"violation",violation},{"reason",shortened(reason,1000)}});
    QStringList passed=stringList(review.value("passed"));
    const QString verdict=QString("review %1/100 (minimum %2)%3: %4").arg(score).arg(minimum)
        .arg(violation?", violation":"",shortened(reason.simplified(),600));
    const QString author=review.value("actor").toString();
    const QString run=review.value("id").toString(),context=review.value("context").toString();
    if(!accepted){flowNodeFailed(author,run,context,{verdict},passed);return;}
    passed.append(verdict);
    const bool reviewNode=snapshot.value("flowRun").toObject().value("nodes").toObject().value(node).toObject().value("type")=="revisione";
    flowCloseNode(author,run,context,reviewNode?shortened("Review passed, "+verdict,maxSummary):review.value("summary").toString(),passed);
}

void ProjectPanel::flowNodeFailed(const QString &actor,const QString &id,const QString &context,const QStringList &failures,
                                  const QStringList &passed){
    auto run=snapshot.value("flowRun").toObject();
    auto states=run.value("states").toObject();
    const auto nodes=run.value("nodes").toObject();
    const QStringList order=stringList(run.value("order"));
    const QString current=run.value("current").toString();
    const auto node=nodes.value(current).toObject();
    auto state=states.value(current).toObject();
    const int attempts=state.value("attempts").toInt(),limit=node.value("max_attempts").toInt(3);
    const QString who=actor.isEmpty()?QString("Manager"):actor;
    const auto store=[&](const QString &key,const QJsonObject &value){
        states[key]=value;
        run["states"]=states;
        snapshot["flowRun"]=run;
        if(!flowSaveNode(key))log("Could not save the state of flow node "+key);
    };
    // A blocked node asks FlowChartAgent for a revision of the flow; the task stops only after repeated revisions.
    const auto block=[&](const QString &reason){
        state["state"]="blocked";
        store(current,state);
        timeline("node.blocked",who,id,{{"node",current},{"attempt",attempts}});
        if(!id.isEmpty())saveActionResult(who,id,"[Manager result] node_done\nFlow node "+current+" is blocked: the flow is being revised.");
        flowAskRevision(flowDefinition(),"Node "+current+" is blocked. "+reason,current);
    };
    timeline("node.check_failed",who,id,{{"node",current},{"attempt",attempts},
        {"executor",node.value("executor").toString(node.value("type")=="revisione"?"AgentInspector":"Manager")},
        {"failures",failures.join("; ")}});
    if(node.value("type")=="revisione"){
        const QString target=node.value("on_fail").toString();
        if(target.isEmpty()){block("Flow review "+current+" did not pass and has no on_fail node to redo | "+failures.join("; "));return;}
        if(attempts>=limit){block(QString("Flow review %1 did not pass %2 times | ").arg(current).arg(attempts)+failures.join("; "));return;}
        // Redo the on_fail node (all its repetitions for a per_ogni) and every closed node that depends on it.
        const QString feedback=shortened("Review "+current+" did not pass: "+failures.join("; "),900);
        QSet<QString> reopened;
        QStringList listed;
        for(const QString &nodeId:order){
            if(nodeId==current)break;
            const auto candidate=nodes.value(nodeId).toObject();
            const bool own=nodeId==target || candidate.value("parent")==target;
            bool dependent=false;
            for(const QString &before:stringList(candidate.value("after")))dependent=dependent || reopened.contains(before);
            if(!own && !dependent)continue;
            reopened.insert(nodeId);
            auto entry=states.value(nodeId).toObject();
            if(entry.value("state")!="closed")continue;
            entry["state"]="pending";
            if(candidate.value("type")!="per_ogni")entry["feedback"]=feedback;
            // Going back counts as an attempt of the node that is redone.
            if(own && candidate.value("type")!="per_ogni"){
                const int redo=entry.value("attempts").toInt()+1;
                entry["attempts"]=redo;
                if(redo>=candidate.value("max_attempts").toInt(3)){
                    block(QString("Flow review %1 sent %2 back, which has used its %3 attempts | ").arg(current,nodeId)
                        .arg(candidate.value("max_attempts").toInt(3))+failures.join("; "));
                    return;
                }
            }
            store(nodeId,entry);
            listed.append(nodeId);
        }
        state["state"]="pending";
        store(current,state);
        run["current"]=QString();
        snapshot["flowRun"]=run;
        timeline("node.reopened",who,id,{{"node",target},{"by",current},{"nodes",listed.join(", ")}});
        flowAdvance(who,id,{},"review\nThe review of node "+current+" did not pass: "+failures.join("; ")+
            "\nReopened: "+listed.join(", ")+".");
        return;
    }
    if(actor.isEmpty()){block("Flow node "+current+" did not pass | "+failures.join("; "));return;}
    if(attempts>=limit){block(QString("Flow node %1 failed its end clauses %2 times | ").arg(current).arg(attempts)+failures.join("; "));return;}
    store(current,state);
    timeline("tool.finished",actor,id,{{"action","node_done"},{"ok",false}});
    dispatch(actor,context+"\n[Manager result] node_done failed | Node "+current+" is not done: "+failures.join("; ")+"."+
        (passed.isEmpty()?QString():" Passed: "+passed.join("; ")+".")+
        QString(" Failed checks for this node: %1 of %2. Correct the outputs and call node_done again.").arg(attempts).arg(limit));
}

void ProjectPanel::flowCloseNode(const QString &actor,const QString &id,const QString &context,const QString &summary,
                                 const QStringList &passed){
    auto run=snapshot.value("flowRun").toObject();
    auto states=run.value("states").toObject();
    const QString current=run.value("current").toString();
    const auto node=run.value("nodes").toObject().value(current).toObject();
    const QString type=node.value("type").toString();
    QStringList written;
    for(const QString &output:stringList(node.value("outputs"))){
        const QString actual=flowResolveFile(output);
        if(!actual.isEmpty())written.append(actual);
    }
    auto state=states.value(current).toObject();
    state["state"]="closed";
    state["summary"]=summary;
    state["written"]=QJsonArray::fromStringList(written);
    state.remove("feedback");
    states[current]=state;
    run["states"]=states;
    run["current"]=QString();
    const QString who=actor.isEmpty()?QString("Manager"):actor;
    const QString executor=node.value("executor").toString(type=="revisione"?"AgentInspector":type=="fine"&&actor.isEmpty()?"Manager":"AgentMaster");
    timeline("node.closed",who,id,{{"node",current},{"attempt",state.value("attempts").toInt()},{"executor",executor},
        {"checks",passed.join("; ")}});
    if(actor=="AgentMaster" && !id.isEmpty()){
        timeline("tool.finished",actor,id,{{"action","node_done"},{"ok",true}});
        // The next node's history starts here: this result is the first thing the Master sees in it.
        run["activeSince"]=actionStep(actor,id);
    }
    if(type=="fine")
        run["finalAnswer"]=actor.isEmpty()?"Flow completed: "+run.value("title").toString()+". End clauses: "+passed.join("; ")+".":summary;
    snapshot["flowRun"]=run;
    if(!flowSaveNode(current))log("Could not save the state of flow node "+current);
    QStringList evidence;
    for(const QString &file:written)evidence.append("TaskFiles/"+file);
    QString failure;
    if(type!="fine" &&
       !recordProjectProgress("Manager","execution",shortened("Nodo "+current+" del flusso chiuso: "+node.value("title").toString()+
                              ". Esito: "+summary,1200),shortened(evidence.join("; "),400),{},{},failure))
        log("Could not record the flow node in project progress | "+failure);
    if(type=="fine"){flowAdvance(who,id,context,{});return;}
    flowAdvance(who,id,context,(actor=="AgentMaster"?QString("node_done\n"):QString("review\n"))+
        "Node "+current+" closed. Manager checks passed: "+passed.join("; ")+".");
}
