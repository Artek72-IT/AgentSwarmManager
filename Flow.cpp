// Flow mode (docs/FlowChartAgent_Progetto.md): before the Master works, FlowChartAgent writes the project flow.
// The Manager validates it with FlowSpec, sends the errors back for a corrected flow and saves the accepted flow in
// Flusso/flusso.json, then runs it one node at a time (section 8): the Master works on the current node and closes it
// with node_done, the Manager checks the end clauses and opens the next node. Review and approval clauses come later.
#include "AgentRoles.h"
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
constexpr qsizetype maxInlineInput=12000;      // characters of one input attached to the node context (the 16g outline had 10k)
constexpr qsizetype maxInlineInputs=16000;     // characters of all the inputs attached to one node
constexpr qsizetype maxReviewChars=80000;      // file text sent to the Inspector for one flow review
constexpr qsizetype maxReviewFileChars=24000;

// SQLite stores a null QString as NULL: columns declared NOT NULL get an empty string instead.
QString nonNull(const QString &text){
    return text.isNull()?QString(""):text;
}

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
    for(const auto &id:profiles.keys())if(AgentRoles::isWorker(id)){roles.insert("AgentWorker");break;}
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
        // A correction is not a revision: in the 16f run the corrected first flow came back as revision 2.
        QString(" A corrected flow keeps its revision number: it must be revision %1.")
            .arg(revisionRequest.isEmpty()?1:revisionRequest.value("previous").toObject().value("revision").toInt(1)+1);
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

// Validation of a flow for this project: its files, the enabled executors (from `configuration`, a task snapshot or the
// panel's current settings) and, for a revision, the previous definition with the nodes closed under it (R1-R3).
bool ProjectPanel::flowValidate(const QJsonObject &flow,const QJsonObject &previous,const QJsonObject &configuration,
                                QJsonArray &nodes,QStringList &order,QSet<QString> &closed,QStringList &issues,bool saved){
    FlowSpec::Context context;
    context.saved=saved;
    QStringList documents;
    indexedProjectDocuments(documents);
    context.projectFiles=flowProjectFiles(taskDirectory(),documents,nullptr);
    context.executors=enabledExecutors(configuration);
    closed.clear();
    if(!previous.isEmpty()){
        context.previous=previous;
        QSqlQuery rows(db);
        if(sql("SELECT node FROM flow_state WHERE revision=? AND state='closed'",{previous.value("revision").toInt(1)},&rows))
            while(rows.next())closed.insert(rows.value(0).toString());
        context.closed=closed;
    }
    const auto result=FlowSpec::validate(flow,context);
    for(const auto &issue:result.issues)
        issues.append("- "+issue.code+(issue.node.isEmpty()?QString():" ["+issue.node+"]")+" "+issue.message);
    nodes=result.nodes;
    order=result.order;
    return result.ok;
}

// Saves an accepted flow. The replaced definition is kept in Flusso/revisioni, the revision is recorded with `record`
// (author, reason, node, assignment, approval, task) and the closed nodes that still hold move to the new revision:
// not those listed in reopen (with their repetitions), nor those that now come after a node that is not closed.
bool ProjectPanel::flowStore(const QJsonObject &flow,const QJsonArray &nodes,const QStringList &order,const QJsonObject &previous,
                             const QSet<QString> &closed,const QJsonObject &record,QStringList &kept,QString &error){
    const int revision=flow.value("revision").toInt(1);
    if(!previous.isEmpty()){
        const QString archive=flowFolder()+"/revisioni";
        const QString copyPath=archive+QString("/flusso_r%1.json").arg(previous.value("revision").toInt(1));
        QSaveFile copy(copyPath);
        const QByteArray old=QJsonDocument(previous).toJson(QJsonDocument::Indented);
        if(!QFileInfo::exists(copyPath) &&
           (!QDir().mkpath(archive) || !copy.open(QIODevice::WriteOnly) || copy.write(old)!=old.size() || !copy.commit())){
            error="Could not keep the previous flow in Flusso/revisioni";
            return false;
        }
    }
    const QByteArray bytes=QJsonDocument(flow).toJson(QJsonDocument::Indented);
    QSaveFile file(flowFolder()+"/flusso.json");
    if(!QDir().mkpath(flowFolder()) || !file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()){
        error="Could not save Flusso/flusso.json";
        return false;
    }
    const QString digest=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
    // A revision number starts clean: no state or question left from an earlier definition with the same number.
    if(!sql("DELETE FROM flow_state WHERE revision=?",{revision}) || !sql("DELETE FROM flow_user WHERE revision=?",{revision}) ||
       !sql("INSERT OR REPLACE INTO flow_revisions(revision,task_id,author,reason,utc,sha256,assignment,node,approval) "
            "VALUES(?,?,?,?,?,?,?,?,?)",
            {revision,record.value("task").toString(taskId),record.value("author").toString(),record.value("reason").toString(),
             QDateTime::currentDateTimeUtc().toString(Qt::ISODate),digest,record.value("assignment").toString(),
             record.value("node").toString(),record.value("approval").toString("auto")})){
        error="Could not record the flow revision";
        return false;
    }
    kept.clear();
    if(previous.isEmpty())return true;
    QSet<QString> reopened;
    for(const auto &entry:flow.value("reopen").toArray())reopened.insert(entry.toObject().value("node").toString());
    const int old=previous.value("revision").toInt(1);
    QHash<QString,QJsonObject> byId;
    for(const auto &entry:nodes)byId.insert(entry.toObject().value("id").toString(),entry.toObject());
    QSet<QString> held;
    for(const auto &nodeId:order){
        const auto node=byId.value(nodeId);
        if(!closed.contains(nodeId) || reopened.contains(nodeId) || reopened.contains(node.value("parent").toString()))continue;
        bool ready=true;
        for(const auto &before:node.value("after").toArray())ready&=held.contains(before.toString());
        if(!ready)continue;
        held.insert(nodeId);
        if(!sql("INSERT OR REPLACE INTO flow_state(revision,node,state,attempts,summary,written,task_id,utc) "
                "SELECT ?,node,state,attempts,summary,written,task_id,utc FROM flow_state WHERE revision=? AND node=?",
                {revision,old,nodeId})){
            error="Could not carry the flow state into the new revision";
            return false;
        }
        kept.append(nodeId);
    }
    return true;
}

void ProjectPanel::flowWaitForApproval(int revision){
    timeline("flow.waiting_user","Manager",{},{{"revision",revision}});
    blockTask("Manager",{},QString("The project flow (revision %1) waits for the user's approval: approve it or ask for a "
        "revision in the Flow view of the dashboard, then continue the flow.").arg(revision));
}

void ProjectPanel::startFlow(){
    if(!QFileInfo::exists(flowFolder()+"/flusso.json")){
        snapshot.remove("flowRevision");
        snapshot["flowAttempts"]=0;
        timeline("flow.requested","FlowChartAgent");
        dispatch("FlowChartAgent",flowRequest({},{}));
        return;
    }
    const auto flow=flowDefinition();
    QJsonArray nodes;
    QStringList order,issues;
    QSet<QString> closed;
    const bool valid=flowValidate(flow,{},snapshot,nodes,order,closed,issues,true);
    const int revision=flow.value("revision").toInt(1);
    QString assignment,approval="auto";
    QSqlQuery recorded(db);
    if(sql("SELECT assignment,approval FROM flow_revisions WHERE revision=?",{revision},&recorded) && recorded.next()){
        assignment=recorded.value(0).toString();
        approval=recorded.value(1).toString();
    }
    recorded.finish();
    timeline("flow.loaded","Manager",{},{{"revision",revision},{"nodes",workNodes(nodes)},{"valid",valid},{"approval",approval}});
    if(!valid){
        blockTask("Manager",{},"Flusso/flusso.json is not a valid flow: "+issues.value(0).mid(2));
        return;
    }
    // A revision the user asked for in the Flow view comes first.
    QSqlQuery request(db);
    if(sql("SELECT reason FROM flow_requests WHERE id=1",{},&request) && request.next()){
        const QString reason=request.value(0).toString();
        request.finish();
        if(!sql("DELETE FROM flow_requests WHERE id=1")){blockTask("Manager",{},"Could not read the revision asked by the user");return;}
        flowAskRevision(flow,"The user asks for a revision: "+reason,{});
        return;
    }
    request.finish();
    // The same assignment resumes the flow from its first open node; a different one asks for a revision.
    if(!assignment.isEmpty() && assignment.simplified()!=taskAssignmentText().simplified()){
        flowAskRevision(flow,"The new task has a different assignment from the one this flow was written for. "
            "Adapt the flow to the new assignment in the Project assignment section, keeping the work already closed "
            "where it still serves.",{});
        return;
    }
    if(approval=="pending"){
        if(snapshot.value("flowApproval").toBool(false)){flowWaitForApproval(revision);return;}
        sql("UPDATE flow_revisions SET approval='auto' WHERE revision=?",{revision});
    }else if(approval=="approved"){
        sql("UPDATE flow_revisions SET approval='started' WHERE revision=?",{revision});
        timeline("flow.approved","utente",{},{{"revision",revision}});
    }
    flowExecute(flow,nodes,order);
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
    const auto revisionRequest=snapshot.value("flowRevision").toObject();
    const auto previous=revisionRequest.value("previous").toObject();
    QJsonArray nodes;
    QStringList order,issues;
    QSet<QString> closed;
    if(!flowValidate(flow,previous,snapshot,nodes,order,closed,issues)){flowRefused(id,issues.join('\n'),flow);return;}
    const int revision=flow.value("revision").toInt(1);
    const bool approve=snapshot.value("flowApproval").toBool(false);
    const QString reason=revisionRequest.isEmpty()?QString("created"):shortened(revisionRequest.value("reason").toString(),1000);
    QStringList kept;
    QString error;
    if(!flowStore(flow,nodes,order,previous,closed,{{"author","FlowChartAgent"},{"reason",reason},
            {"node",revisionRequest.value("node").toString()},{"assignment",taskAssignmentText()},
            {"approval",approve?"pending":"auto"}},kept,error)){
        blockTask("FlowChartAgent",id,error);
        return;
    }
    snapshot.remove("flowRevision");
    const int count=workNodes(nodes);
    const QString waiting=approve?" It waits for the user's approval.":"";
    if(!revisionRequest.isEmpty()){
        QStringList reopened;
        for(const auto &entry:flow.value("reopen").toArray())reopened.append(entry.toObject().value("node").toString());
        saveActionResult("FlowChartAgent",id,QString("[Manager result] submit_flow\nFlow revised: revision %1, %2 nodes, %3 closed nodes kept.")
            .arg(revision).arg(count).arg(kept.size())+waiting);
        timeline("flow.revised","FlowChartAgent",id,{{"revision",revision},{"nodes",count},{"kept",kept.join(", ")},
            {"reopened",reopened.join(", ")},{"reason",reason}});
    }else{
        saveActionResult("FlowChartAgent",id,QString("[Manager result] submit_flow\nFlow accepted: revision %1, %2 nodes.")
            .arg(revision).arg(count)+waiting);
        timeline("flow.created","FlowChartAgent",id,{{"revision",revision},{"nodes",count},{"file","Flusso/flusso.json"},
            {"order",order.join(", ")}});
    }
    QString failure;
    if(!recordProjectProgress("Manager","execution",QString("Flusso del progetto %1 da FlowChartAgent: revisione %2, %3 nodi (%4).%5")
            .arg(revisionRequest.isEmpty()?"creato":"rivisto").arg(revision).arg(count)
            .arg(shortened(flow.value("title").toString(),120),approve?QString(" Attende l'approvazione dell'utente."):QString()),
            "Flusso/flusso.json",{},{},failure))
        log("Could not record the flow in project progress | "+failure);
    if(approve){flowWaitForApproval(revision);return;}
    flowExecute(flow,nodes,order);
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
        // A node waiting for the user keeps waiting: the user's answer decides it (flowUserAnswer).
        states[node]=QJsonObject{{"state",state=="closed" || state=="waiting_user"?state:QString("pending")},{"attempts",rows.value(2).toInt()},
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
        if(state.value("state")=="waiting_user"){flowUserAnswer(nodeId,id);return;}
        bool exactAnswer=false;
        for(const auto &entry:node.value("done").toArray())exactAnswer=exactAnswer || clauseName(entry.toObject())=="summary_equals";
        if(type=="revisione" || (type=="fine" && !exactAnswer)){
            // The Manager evaluates these nodes itself: clauses first, then the Inspector where a review is asked.
            state["state"]="in_corso";
            store(nodeId,state);
            run["current"]=nodeId;
            snapshot["flowRun"]=run;
            timeline("node.started","Manager",id,{{"node",nodeId},{"attempt",state.value("attempts").toInt()+1},
                {"executor",type!="revisione"?QString("Manager"):node.value("reviewer").toString("AgentInspector")}});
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
        // The Master's attempts count per node while the flow runs: the node's own limit is max_attempts. In the 16f run
        // the re-delegations of one blocked node used up the attempts of the whole task just after the flow was revised.
        snapshot["masterAttempts"]=0;
        snapshot["restartGoal"]=false;
        snapshot["attemptDelegated"]=false;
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

// After write_file or apply_patch: the chars clauses of the open node on that file, measured now. In the 16f run the
// Master spent a verify_file and often a read_file per chapter to learn the length it had just written.
QString ProjectPanel::flowMeasures(const QString &requested,const QString &actual) const{
    if(!flowRunning())return {};
    const auto run=snapshot.value("flowRun").toObject();
    const auto node=run.value("nodes").toObject().value(run.value("current").toString()).toObject();
    QStringList lines;
    for(const auto &entry:node.value("done").toArray()){
        const auto clause=entry.toObject();
        if(clauseName(clause)!="chars")continue;
        const auto rule=clause.value("chars").toObject();
        if(rule.value("file").toString().compare(requested,Qt::CaseInsensitive)!=0)continue;
        QFile file(QDir(taskDirectory()).filePath(actual));
        if(file.size()>maxCheckedBytes || !file.open(QIODevice::ReadOnly))continue;
        const QString content=QString::fromUtf8(file.readAll());
        const bool body=rule.value("exclude_title").toBool();
        const qsizetype count=AgentContents::characters(body?AgentContents::withoutTitle(content):content);
        const bool inside=(!rule.contains("min") || count>=rule.value("min").toInteger()) &&
                          (!rule.contains("max") || count<=rule.value("max").toInteger());
        lines.append(QString("%1 has %2 characters%3; the node requires %4: %5.").arg(actual).arg(count)
            .arg(body?" without the title line":"",lengthRule(rule),inside?"within the range":"outside the range, correct it"));
    }
    return lines.isEmpty()?QString():"\nMeasured by the Manager: "+lines.join(" ");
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
    // Short inputs come with the node, so the executor does not spend a read_file on each (in the 16f run the Master
    // read the story outline again for every chapter). Longer ones stay a read_file away.
    QString attached;
    qsizetype room=maxInlineInputs;
    for(const QString &input:inputs){
        QFile file(QDir(taskDirectory()).filePath(input));
        if(!QFileInfo(file).isFile() || file.size()>maxInlineInput*4 || !file.open(QIODevice::ReadOnly))continue;
        const QString content=QString::fromUtf8(file.readAll()).trimmed();
        if(content.size()>maxInlineInput || content.size()>room)continue;
        room-=content.size();
        attached+="\n#### Input "+input+" (complete, as in TaskFiles now)\n"+content+"\n";
    }
    if(!attached.isEmpty())text+="\n### Inputs attached to this node\nThese files are complete here: do not read them again."+
        attached+"\n";
    const QString executor=node.value("executor").toString("AgentMaster");
    if(executor!="AgentMaster"){
        text+="This node is assigned to "+executor+": delegate the work with "+operation("delegate_task")+
            ", check the result, then call "+operation("node_done")+".";
        // In the 16g run the Master ran the approved tool itself, then delegated "running it" to the Coder twice.
        if(executor.startsWith("AgentCoder"))
            text+=" The Coder writes the tool and submits it for review; it cannot run tools. Once the tool is approved, "
                  "run it yourself with "+operation("run_tool")+" and do not delegate again.";
        text+="\n";
    }
    QStringList clauses;
    bool lengths=false;
    for(const auto &entry:node.value("done").toArray()){
        clauses.append(clauseText(entry.toObject()));
        lengths=lengths || clauseName(entry.toObject())=="chars";
    }
    text+="End clauses checked by the Manager at node_done: "+clauses.join("; ")+".\n";
    if(lengths)text+="The Manager counts the characters itself and a failed check reports the count; "+
        operation("verify_file")+" also reports them. Do not write a tool to count them.\n";
    // The Manager checks the clauses it can check now, so the executor knows when the node is done. In the 16g run every
    // clause of the assembly node passed after the first tool run, yet the Master went on delegating until it was blocked.
    // Not for a node reopened with a reason, or whose review already failed: its outputs pass but must still change.
    const bool reworked=!feedback.isEmpty() || states.value(current).toObject().value("attempts").toInt()>0;
    if(type=="lavoro"){
        QJsonArray checkable;
        bool deferred=false;
        for(const auto &entry:node.value("done").toArray()){
            const QString name=clauseName(entry.toObject());
            if(name=="review" || name=="approval")deferred=true;
            else if(name=="summary_equals"){checkable={};break;}
            else checkable.append(entry);
        }
        if(!checkable.isEmpty() && !(reworked && deferred) && feedback.isEmpty()){
            QJsonObject probe=node;
            probe["done"]=checkable;
            QStringList passed;
            if(flowCheckClauses(probe,{},passed).isEmpty())
                text+="The Manager checked the end clauses now and they all pass ("+passed.join("; ")+"). The node is done: "
                      "call "+operation("node_done")+" with a summary, without further work or delegations"+
                      (deferred?QString(" (the review follows node_done).\n"):QString(".\n"));
        }
    }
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
    // The Inspector reviews first (a revisione node with reviewer AgentInspector, or a review clause), then the user
    // answers (a revisione node with reviewer utente, or an approval clause).
    bool review=node.value("type")=="revisione" && node.value("reviewer").toString("AgentInspector")!="utente";
    for(const auto &entry:node.value("done").toArray())review=review || clauseName(entry.toObject())=="review";
    if(review){flowRequestReview(actor,id,context,summary,passed);return;}
    if(flowNeedsUser(node)){flowAskUser(actor,id,summary,passed);return;}
    flowCloseNode(actor,id,context,summary,passed);
}

bool ProjectPanel::flowNeedsUser(const QJsonObject &node) const{
    if(node.value("type")=="revisione" && node.value("reviewer")=="utente")return true;
    for(const auto &entry:node.value("done").toArray())if(clauseName(entry.toObject())=="approval")return true;
    return false;
}

// The node waits for the user: the question is saved for the Flow view and the task stops. The next task finds the
// node waiting and goes on with the answer (flowUserAnswer).
void ProjectPanel::flowAskUser(const QString &actor,const QString &id,const QString &summary,const QStringList &passed){
    auto run=snapshot.value("flowRun").toObject();
    auto states=run.value("states").toObject();
    const QString current=run.value("current").toString();
    const auto node=run.value("nodes").toObject().value(current).toObject();
    const bool review=node.value("type")=="revisione" && node.value("reviewer")=="utente";
    QStringList questions;
    if(review)questions.append("Review "+stringList(node.value("files")).join(", ")+": "+node.value("criteria").toString());
    for(const auto &entry:node.value("done").toArray()){
        const auto clause=entry.toObject();
        if(clauseName(clause)=="approval")questions.append(clause.value("approval").toString());
    }
    const QString question=questions.join(" | ");
    auto state=states.value(current).toObject();
    state["state"]="waiting_user";
    states[current]=state;
    run["states"]=states;
    run["current"]=QString();
    snapshot["flowRun"]=run;
    if(!flowSaveNode(current) ||
       !sql("INSERT OR REPLACE INTO flow_user(revision,node,kind,question,answer,comment,summary,passed,asked_utc,answered_utc) "
            "VALUES(?,?,?,?,NULL,'',?,?,?,NULL)",
            {run.value("revision").toInt(),current,review?"review":"approval",nonNull(question),nonNull(summary),
             QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(passed)).toJson(QJsonDocument::Compact)),
             QDateTime::currentDateTimeUtc().toString(Qt::ISODate)})){
        blockTask("Manager",id,"Could not save the question of flow node "+current+" for the user");
        return;
    }
    const QString who=actor.isEmpty()?QString("Manager"):actor;
    timeline("node.waiting_user",who,id,{{"node",current},{"question",shortened(question,600)}});
    if(!id.isEmpty())saveActionResult(actor,id,"[Manager result] node_done\nFlow node "+current+" waits for the user: "+question);
    blockTask("Manager",{},"Flow node "+current+" waits for the user: "+shortened(question,600)+
        ". Answer in the Flow view of the dashboard, then continue the flow.");
}

// A node found waiting for the user at the start of a task: no answer yet stops the task again; an approval closes the
// node; a refusal counts as a failed attempt (a work node goes back to its executor with the user's comment).
void ProjectPanel::flowUserAnswer(const QString &nodeId,const QString &id){
    auto run=snapshot.value("flowRun").toObject();
    auto states=run.value("states").toObject();
    const auto node=run.value("nodes").toObject().value(nodeId).toObject();
    auto state=states.value(nodeId).toObject();
    QSqlQuery row(db);
    if(!sql("SELECT answer,comment,summary,passed,question FROM flow_user WHERE revision=? AND node=?",
            {run.value("revision").toInt(),nodeId},&row) || !row.next()){
        blockTask("Manager",id,"Flow node "+nodeId+" waits for the user, but its question is missing: edit or revise the flow.");
        return;
    }
    const QString answer=row.value(0).toString(),comment=row.value(1).toString(),summary=row.value(2).toString();
    QStringList passed=stringList(QJsonDocument::fromJson(row.value(3).toString().toUtf8()).array());
    const QString question=row.value(4).toString();
    row.finish();
    if(answer.isEmpty()){
        timeline("node.waiting_user","Manager",id,{{"node",nodeId},{"question",shortened(question,600)}});
        blockTask("Manager",id,"Flow node "+nodeId+" still waits for the user: "+shortened(question,600)+
            ". Answer in the Flow view of the dashboard, then continue the flow.");
        return;
    }
    const bool approved=answer=="approved";
    run["current"]=nodeId;
    snapshot["flowRun"]=run;
    const QString verdict=QString("user %1").arg(approved?"approved":"did not approve")+(comment.isEmpty()?QString():": "+comment);
    timeline(approved?"review.approved":"review.revision_requested","utente",id,
             {{"node",nodeId},{"reviewer","utente"},{"reason",shortened(comment,1000)}});
    const QString type=node.value("type").toString();
    if(approved){
        passed.append(verdict);
        flowCloseNode({},id,{},type=="revisione"?shortened("Approved by the user"+(comment.isEmpty()?QString():": "+comment),maxSummary)
                                                :summary,passed);
        return;
    }
    const bool executorNode=type=="lavoro" || (type=="fine" && !summary.isEmpty());
    if(executorNode && state.value("attempts").toInt()<node.value("max_attempts").toInt(3)){
        // Back to the executor with the comment; its next node_done is a new attempt.
        timeline("node.check_failed","utente",id,{{"node",nodeId},{"attempt",state.value("attempts").toInt()},
            {"executor","utente"},{"failures",shortened(verdict,1000)}});
        state["state"]="pending";
        state["feedback"]=shortened("The user did not approve the result"+(comment.isEmpty()?QString("."):": "+comment),900);
        states[nodeId]=state;
        run["states"]=states;
        run["current"]=QString();
        snapshot["flowRun"]=run;
        if(!flowSaveNode(nodeId))log("Could not save the state of flow node "+nodeId);
        flowAdvance("Manager",id,{},{});
        return;
    }
    flowNodeFailed({},id,{},{verdict},passed);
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
    const auto definition=snapshot.value("flowRun").toObject().value("nodes").toObject().value(node).toObject();
    const QString closing=definition.value("type")=="revisione"?shortened("Review passed, "+verdict,maxSummary):review.value("summary").toString();
    if(flowNeedsUser(definition)){flowAskUser(author,run,closing,passed);return;}
    flowCloseNode(author,run,context,closing,passed);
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
        {"executor",node.value("type")=="revisione"?node.value("reviewer").toString("AgentInspector"):node.value("executor").toString("Manager")},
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
        run["finalAnswer"]=summary.isEmpty()?"Flow completed: "+run.value("title").toString()+". End clauses: "+passed.join("; ")+".":summary;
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

// ---- The Flow view of the dashboard and its API (stage T6) ----

namespace {
QJsonObject rowObject(QSqlQuery &row,const QStringList &names){
    QJsonObject out;
    for(int i=0;i<names.size();++i){
        const auto value=row.value(i);
        if(value.isNull())out[names[i]]=QJsonValue::Null;
        else if(value.typeId()==QMetaType::LongLong || value.typeId()==QMetaType::Int)out[names[i]]=value.toLongLong();
        else out[names[i]]=value.toString();
    }
    return out;
}
}

// The executors the panel would enable for the next task, without reading the agents' Markdown.
QJsonObject ProjectPanel::flowPanelConfiguration(){
    QJsonObject profiles;
    QSqlQuery rows(db);
    if(sql("SELECT id FROM agents WHERE id<>'AgentManager'",{},&rows))
        while(rows.next())profiles[rows.value(0).toString()]=QJsonObject{};
    return {{"profiles",profiles},{"coderEnabled",enableCoder->isChecked()},{"inspectorEnabled",enableInspector->isChecked()}};
}

QJsonObject ProjectPanel::flowOverview(){
    QJsonObject out{{"flow_mode",useFlow->isChecked()},{"approval_required",useFlowApproval->isChecked()},
                    {"task_running",!active.isEmpty()}};
    QSqlQuery rows(db);
    if(sql("SELECT reason,utc FROM flow_requests WHERE id=1",{},&rows) && rows.next())
        out["revision_requested"]=rowObject(rows,{"reason","utc"});
    rows.finish();
    if(!QFileInfo::exists(flowFolder()+"/flusso.json")){out["exists"]=false;return out;}
    const auto flow=flowDefinition();
    const int revision=flow.value("revision").toInt(1);
    out["exists"]=true;
    out["flow"]=flow;
    out["revision"]=revision;
    QJsonArray nodes;
    QStringList order,issues;
    QSet<QString> closed;
    out["valid"]=flowValidate(flow,{},flowPanelConfiguration(),nodes,order,closed,issues,true);
    out["issues"]=QJsonArray::fromStringList(issues);
    out["nodes"]=nodes;
    out["order"]=QJsonArray::fromStringList(order);
    if(sql("SELECT author,reason,utc,assignment,node,approval,task_id FROM flow_revisions WHERE revision=?",{revision},&rows) && rows.next())
        out["record"]=rowObject(rows,{"author","reason","utc","assignment","node","approval","task_id"});
    rows.finish();
    QJsonObject states;
    if(sql("SELECT node,state,attempts,summary,written,task_id,utc FROM flow_state WHERE revision=?",{revision},&rows))
        while(rows.next()){
            auto state=rowObject(rows,{"node","state","attempts","summary","written","task_id","utc"});
            state["written"]=QJsonDocument::fromJson(state.value("written").toString().toUtf8()).array();
            states[state.take("node").toString()]=state;
        }
    rows.finish();
    out["states"]=states;
    QJsonObject questions;
    if(sql("SELECT node,kind,question,answer,comment,asked_utc,answered_utc FROM flow_user WHERE revision=?",{revision},&rows))
        while(rows.next()){
            auto question=rowObject(rows,{"node","kind","question","answer","comment","asked_utc","answered_utc"});
            questions[question.take("node").toString()]=question;
        }
    rows.finish();
    out["questions"]=questions;
    // Tokens of the tasks that wrote or ran this flow.
    if(sql("SELECT COALESCE(SUM(used),0),COUNT(DISTINCT task_id) FROM runs WHERE task_id IN "
           "(SELECT task_id FROM flow_state UNION SELECT task_id FROM flow_revisions)",{},&rows) && rows.next())
        out["usage"]=QJsonObject{{"tokens",rows.value(0).toLongLong()},{"tasks",rows.value(1).toLongLong()}};
    return out;
}

QJsonArray ProjectPanel::flowRevisionList(){
    QJsonArray out;
    QSqlQuery rows(db);
    if(sql("SELECT revision,author,reason,utc,node,approval,task_id FROM flow_revisions ORDER BY revision DESC",{},&rows))
        while(rows.next())out.append(rowObject(rows,{"revision","author","reason","utc","node","approval","task_id"}));
    return out;
}

bool ProjectPanel::flowApprove(int revision,QString &error){
    const auto flow=flowDefinition();
    if(flow.isEmpty() || flow.value("revision").toInt(1)!=revision){error="La revisione indicata non è quella corrente del flusso.";return false;}
    QSqlQuery changed(db);
    if(!sql("UPDATE flow_revisions SET approval='approved' WHERE revision=? AND approval='pending'",{revision},&changed)){
        error="Approvazione non salvata.";return false;
    }
    if(changed.numRowsAffected()!=1){error="Questa revisione del flusso non attende un'approvazione.";return false;}
    log(QString("Flow | Revision %1 approved by the user").arg(revision));
    return true;
}

bool ProjectPanel::flowAnswer(const QString &node,bool approved,const QString &comment,QString &error){
    const int revision=flowDefinition().value("revision").toInt(1);
    if(comment.size()>2000){error="Il commento supera 2000 caratteri.";return false;}
    if(!approved && comment.trimmed().isEmpty()){error="Scrivi che cosa va corretto.";return false;}
    QSqlQuery changed(db);
    if(!sql("UPDATE flow_user SET answer=?,comment=?,answered_utc=? WHERE revision=? AND node=? AND answer IS NULL",
            {approved?"approved":"rejected",nonNull(comment.trimmed()),QDateTime::currentDateTimeUtc().toString(Qt::ISODate),revision,node},&changed)){
        error="Risposta non salvata: "+lastSqlError;return false;
    }
    if(changed.numRowsAffected()!=1){error="Il nodo "+node+" non attende una risposta.";return false;}
    log("Flow | Node "+node+(approved?" approved":" not approved")+" by the user");
    return true;
}

bool ProjectPanel::flowRequestRevision(const QString &reason,QString &error){
    if(!QFileInfo::exists(flowFolder()+"/flusso.json")){error="Il progetto non ha ancora un flusso.";return false;}
    if(reason.trimmed().isEmpty() || reason.size()>2000){error="Scrivi il motivo della revisione (al massimo 2000 caratteri).";return false;}
    if(!sql("INSERT OR REPLACE INTO flow_requests(id,reason,utc) VALUES(1,?,?)",
            {reason.trimmed(),QDateTime::currentDateTimeUtc().toString(Qt::ISODate)})){error="Richiesta non salvata.";return false;}
    return true;
}

// The user's own definition: validated as the next revision of the current flow and approved by its author.
bool ProjectPanel::flowReplace(QJsonObject flow,QString &error,QStringList &issues,QJsonObject &saved){
    const bool exists=QFileInfo::exists(flowFolder()+"/flusso.json");
    const auto previous=exists?flowDefinition():QJsonObject{};
    if(exists && previous.isEmpty()){error="Flusso/flusso.json non è leggibile.";return false;}
    flow["revision"]=exists?previous.value("revision").toInt(1)+1:1;
    QJsonArray nodes;
    QStringList order;
    QSet<QString> closed;
    if(!flowValidate(flow,previous,flowPanelConfiguration(),nodes,order,closed,issues)){error="Il flusso non è valido.";return false;}
    QString assignment;
    QSqlQuery row(db);
    if(exists && sql("SELECT assignment FROM flow_revisions WHERE revision=?",{previous.value("revision").toInt(1)},&row) && row.next())
        assignment=row.value(0).toString();
    row.finish();
    QStringList kept;
    if(!flowStore(flow,nodes,order,previous,closed,{{"author","utente"},{"reason","edited in the Flow view"},
            {"assignment",assignment},{"approval","approved"},{"task",QString("")}},kept,error))return false;
    // Progress notes belong to tasks: the next task records the new revision when it loads it (flow.approved).
    log(QString("Flow | Revision %1 written by the user in the Flow view, %2 nodes").arg(flow.value("revision").toInt()).arg(workNodes(nodes)));
    saved=QJsonObject{{"revision",flow.value("revision")},{"kept",QJsonArray::fromStringList(kept)}};
    return true;
}