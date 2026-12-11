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
constexpr qsizetype maxListedFiles=200;
constexpr qint64 maxCheckedBytes=16*1024*1024;
constexpr int maxSummary=400;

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
        flowExecute(flow,result.nodes,result.order);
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
        if(type=="revisione"){
            blockTask("Manager",id,"Flow node "+nodeId+" is a revisione node: review nodes are not run yet (stage T4 of the flow).");
            return;
        }
        bool exactAnswer=false;
        for(const auto &entry:node.value("done").toArray()){
            const QString name=clauseName(entry.toObject());
            if(!FlowSpec::deterministicClause(name)){
                blockTask("Manager",id,"Flow node "+nodeId+" uses the clause "+name+", which is not run yet (stages T4 and T6 of the flow).");
                return;
            }
            exactAnswer=exactAnswer || name=="summary_equals";
        }
        if(type=="fine" && !exactAnswer){
            QStringList passed;
            const QStringList failures=flowCheckClauses(node,{},passed);
            if(!failures.isEmpty()){
                state["state"]="blocked";
                state["attempts"]=state.value("attempts").toInt()+1;
                store(nodeId,state);
                timeline("node.check_failed","Manager",id,{{"node",nodeId},{"attempt",state.value("attempts").toInt()},
                    {"failures",failures.join("; ")}});
                timeline("node.blocked","Manager",id,{{"node",nodeId}});
                blockTask("Manager",id,"The fine node of the flow did not pass | "+failures.join("; "));
                return;
            }
            state["state"]="closed";
            state["attempts"]=state.value("attempts").toInt()+1;
            store(nodeId,state);
            timeline("node.closed","Manager",id,{{"node",nodeId},{"checks",passed.join("; ")}});
            complete("Flow completed: "+run.value("title").toString()+". End clauses: "+passed.join("; ")+".");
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
        }else failures.append("the clause "+name+" is not checked by the Manager");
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
    if(node.contains("notes"))text+="Notes: "+node.value("notes").toString()+"\n";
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
    const auto reply=[&](const QString &text){
        timeline("tool.finished",actor,id,{{"action","node_done"},{"ok",false}});
        dispatch(actor,context+"\n[Manager result] node_done failed | "+text);
    };
    auto run=snapshot.value("flowRun").toObject();
    auto states=run.value("states").toObject();
    const QString current=run.value("current").toString();
    const auto node=run.value("nodes").toObject().value(current).toObject();
    if(node.isEmpty()){reply("No flow node is open.");return;}
    const QString summary=args.value("summary").toString().trimmed();
    if(summary.isEmpty() || summary.size()>maxSummary){
        reply(QString("Give a summary of the node in 1-%1 characters.").arg(maxSummary));return;
    }
    auto state=states.value(current).toObject();
    const int attempts=state.value("attempts").toInt()+1;
    state["attempts"]=attempts;
    QStringList passed;
    const QStringList failures=flowCheckClauses(node,summary,passed);
    const auto store=[&]{
        states[current]=state;
        run["states"]=states;
        snapshot["flowRun"]=run;
        if(!flowSaveNode(current))log("Could not save the state of flow node "+current);
    };
    const QString executor=node.value("executor").toString("AgentMaster");
    if(!failures.isEmpty()){
        const int limit=node.value("max_attempts").toInt(3);
        timeline("node.check_failed",actor,id,{{"node",current},{"attempt",attempts},{"executor",executor},
            {"failures",failures.join("; ")}});
        if(attempts>=limit){
            state["state"]="blocked";
            store();
            timeline("node.blocked",actor,id,{{"node",current},{"attempt",attempts}});
            blockTask(actor,id,QString("Flow node %1 failed its end clauses %2 times | ").arg(current).arg(attempts)+failures.join("; "));
            return;
        }
        store();
        reply("Node "+current+" is not done: "+failures.join("; ")+"."+
              (passed.isEmpty()?QString():" Passed: "+passed.join("; ")+".")+
              QString(" Failed checks for this node: %1 of %2. Correct the outputs and call node_done again.").arg(attempts).arg(limit));
        return;
    }
    QStringList written;
    const auto owned=snapshot.value("ownedTaskFiles").toObject();
    const auto requested=snapshot.value("taskFileNames").toObject();
    for(const QString &output:stringList(node.value("outputs"))){
        const QString key=output.toCaseFolded();
        QString actual=requested.value(key).toString();
        if(actual.isEmpty() || !owned.contains(actual.toCaseFolded()))actual=owned.value(key).toString();
        if(!actual.isEmpty())written.append(actual);
    }
    state["state"]="closed";
    state["summary"]=summary;
    state["written"]=QJsonArray::fromStringList(written);
    store();
    timeline("node.closed",actor,id,{{"node",current},{"attempt",attempts},{"executor",executor},{"checks",passed.join("; ")}});
    timeline("tool.finished",actor,id,{{"action","node_done"},{"ok",true}});
    QStringList evidence;
    for(const QString &file:written)evidence.append("TaskFiles/"+file);
    QString failure;
    if(!recordProjectProgress("Manager","execution",shortened("Nodo "+current+" del flusso chiuso: "+node.value("title").toString()+
                                  ". Esito: "+summary,1200),shortened(evidence.join("; "),400),{},{},failure))
        log("Could not record the flow node in project progress | "+failure);
    run["current"]=QString();
    // The next node's history starts here: this result is the first thing the Master sees in it.
    run["activeSince"]=actionStep(actor,id);
    snapshot["flowRun"]=run;
    if(node.value("type")=="fine"){
        run["finalAnswer"]=summary;
        snapshot["flowRun"]=run;
        flowAdvance(actor,id,context,{});
        return;
    }
    flowAdvance(actor,id,context,"node_done\nNode "+current+" closed. Manager checks passed: "+passed.join("; ")+".");
}
