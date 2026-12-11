#include "FlowSpec.h"
#include <QHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>

namespace FlowSpec {
namespace {

constexpr int maxExpandedNodes=60;
constexpr int maxItems=50;
constexpr int maxAttempts=5;
constexpr int defaultAttempts=3;

const QSet<QString> &nodeTypes(){static const QSet<QString> set{"lavoro","per_ogni","revisione","fine"};return set;}
const QSet<QString> &workExecutors(){static const QSet<QString> set{"AgentMaster","AgentCoder","AgentWorker"};return set;}
const QSet<QString> &reviewers(){static const QSet<QString> set{"AgentInspector","utente"};return set;}

const QHash<QString,QSet<QString>> &allowedFields(){
    static const QHash<QString,QSet<QString>> fields{
        {"lavoro",{"id","type","title","after","goal","executor","inputs","outputs","notes","done","max_attempts"}},
        {"per_ogni",{"id","type","title","after","items","sequential","node"}},
        {"revisione",{"id","type","title","after","files","criteria","reviewer","on_fail","done","max_attempts"}},
        {"fine",{"id","type","title","after","done"}},
        {"template",{"type","title","goal","executor","inputs","outputs","notes","done","max_attempts"}}};
    return fields;
}

class Checker {
public:
    explicit Checker(const Context &context):context(context){}
    Result run(const QJsonObject &flow);

private:
    const Context &context;
    Result result;
    QSet<QString> reported;
    bool expansionFailed=false;  // a malformed per_ogni: the graph is not checked, its references would mislead

    void issue(const QString &code,const QString &node,const QString &message){
        // Expanded children (ids with a dot) repeat their template's mistakes: each one is reported once.
        const QString key=code+'\n'+(node.contains('.')?QString():node)+'\n'+message;
        if(reported.contains(key))return;
        reported.insert(key);
        result.issues.append({code,node,message});
    }
    bool text(const QJsonObject &object,const QString &field,const QString &node,int limit,bool required);
    bool names(const QJsonObject &object,const QString &field,const QString &node,bool required);
    void checkNode(const QJsonObject &node,const QString &id,const QString &type);
    void checkClause(const QJsonValue &value,const QString &node,const QString &type);
    void checkWorkClauses(const QJsonObject &node,const QString &id);
    void checkExecutor(const QJsonObject &node,const QString &id,const QString &type);
    QJsonArray expand(const QJsonArray &nodes);
    void checkGraph(const QJsonObject &flow);
    void checkRevision(const QJsonObject &flow);
};

bool validName(const QString &name){
    static const QRegularExpression pattern(R"(\A[^\\/:*?"<>|\x00-\x1f]{1,120}\z)");
    return pattern.match(name).hasMatch() && !name.startsWith('.') && name.trimmed()==name;
}

bool validGlob(const QString &glob){
    static const QRegularExpression pattern(R"(\A[^\\/:"<>|\x00-\x1f]{1,120}\z)");
    return pattern.match(glob).hasMatch() && !glob.startsWith('.');
}

QString substitute(QString text,int position,const QString &item){
    static const QRegularExpression index(R"(\{n(?::0([1-9]))?\})");
    text.replace("{item}",item);
    QString out;
    qsizetype last=0;
    for(auto it=index.globalMatch(text);it.hasNext();){
        const auto match=it.next();
        out+=text.mid(last,match.capturedStart()-last);
        const int width=match.captured(1).isEmpty()?0:match.captured(1).toInt();
        out+=QString("%1").arg(position,width,10,QChar('0'));
        last=match.capturedEnd();
    }
    return out+text.mid(last);
}

QJsonValue substituteValue(const QJsonValue &value,int position,const QString &item){
    if(value.isString())return substitute(value.toString(),position,item);
    if(value.isArray()){
        QJsonArray out;
        for(const auto &entry:value.toArray())out.append(substituteValue(entry,position,item));
        return out;
    }
    if(value.isObject()){
        QJsonObject out;
        const auto object=value.toObject();
        for(auto it=object.begin();it!=object.end();++it)out[it.key()]=substituteValue(it.value(),position,item);
        return out;
    }
    return value;
}

QStringList strings(const QJsonValue &value){
    QStringList out;
    for(const auto &entry:value.toArray())if(entry.isString())out.append(entry.toString());
    return out;
}

// Files a clause reads, for V8: a clause counts when it checks one of the node's own outputs.
QStringList clauseFiles(const QJsonObject &clause){
    const QString name=clause.keys().value(0);
    const auto value=clause.value(name);
    if(name=="exists")return {value.toString()};
    if(name=="chars" || name=="contains" || name=="not_contains")return {value.toObject().value("file").toString()};
    return {};
}

// A tool's source goes through review and becomes an approved tool, never a file written in the task: it cannot be an
// output or the file of a clause (V11). The tool is checked by running it (tool_exit, output_contains).
bool sourceName(const QString &name){
    static const QSet<QString> extensions{"py","cpp","cc","cxx","c","h","hpp"};
    const qsizetype dot=name.lastIndexOf('.');
    return dot>0 && extensions.contains(name.mid(dot+1).toLower());
}

bool Checker::text(const QJsonObject &object,const QString &field,const QString &node,int limit,bool required){
    if(!object.contains(field)){
        if(required)issue("V1",node,QString("Field %1 is required.").arg(field));
        return false;
    }
    const auto value=object.value(field);
    if(!value.isString() || value.toString().trimmed().isEmpty()){
        issue("V1",node,QString("Field %1 must be a non-empty string.").arg(field));
        return false;
    }
    if(value.toString().size()>limit){
        issue("V1",node,QString("Field %1 has %2 characters; at most %3 are allowed.").arg(field).arg(value.toString().size()).arg(limit));
        return false;
    }
    return true;
}

bool Checker::names(const QJsonObject &object,const QString &field,const QString &node,bool required){
    if(!object.contains(field)){
        if(required)issue("V1",node,QString("Field %1 is required.").arg(field));
        return false;
    }
    const auto value=object.value(field);
    if(!value.isArray() || (required && value.toArray().isEmpty())){
        issue("V1",node,QString("Field %1 must be a%2 list of file names.").arg(field,required?" non-empty":""));
        return false;
    }
    bool ok=true;
    for(const auto &entry:value.toArray()){
        if(!entry.isString() || !validName(entry.toString())){
            issue("V1",node,QString("%1 lists an invalid file name: %2. Use plain names without folders.")
                .arg(field,entry.isString()?entry.toString():QString::fromUtf8(QJsonDocument(QJsonArray{entry}).toJson(QJsonDocument::Compact))));
            ok=false;
        }
    }
    return ok;
}

void Checker::checkClause(const QJsonValue &value,const QString &node,const QString &type){
    const auto clause=value.toObject();
    if(!value.isObject() || clause.size()!=1){
        issue("V1",node,"Each entry of done must be an object with exactly one clause, for example {\"exists\": \"file.md\"}.");
        return;
    }
    const QString name=clause.keys().first();
    const auto arg=clause.value(name);
    const auto object=arg.toObject();
    for(const auto &file:clauseFiles(clause))
        if(sourceName(file))
            issue("V11",node,QString("Clause %1 reads %2, the source of a tool: an approved tool is not a file of the task. "
                                     "Check the tool with tool_exit or output_contains, and the files it writes with "
                                     "exists, chars or contains.").arg(name,file));
    const auto bad=[&](const QString &shape){issue("V1",node,QString("Clause %1 must be %2.").arg(name,shape));};
    const auto fileField=[&](const QString &field){return object.value(field).isString() && validName(object.value(field).toString());};
    const auto onlyFields=[&](const QSet<QString> &allowed){
        for(const auto &key:object.keys())if(!allowed.contains(key)){issue("V1",node,QString("Clause %1 has an unknown field: %2.").arg(name,key));return false;}
        return true;
    };
    if(name=="exists"){
        if(!arg.isString() || !validName(arg.toString()))bad("a file name");
    }else if(name=="chars"){
        if(!arg.isObject() || !fileField("file") || (!object.contains("min") && !object.contains("max")))
            {bad("{\"file\": name, \"min\": n, \"max\": n, \"exclude_title\": true|false} with min, max or both");return;}
        if(!onlyFields({"file","min","max","exclude_title"}))return;
        const auto min=object.value("min"),max=object.value("max");
        if((object.contains("min") && (!min.isDouble() || min.toInt(-1)<0 || min.toDouble()!=min.toInt())) ||
           (object.contains("max") && (!max.isDouble() || max.toInt(-1)<1 || max.toDouble()!=max.toInt())))
            {bad("bounded by whole numbers: min >= 0, max >= 1");return;}
        if(object.contains("min") && object.contains("max") && min.toInt()>max.toInt())bad("with min not above max");
        if(object.contains("exclude_title") && !object.value("exclude_title").isBool())bad("with exclude_title true or false");
    }else if(name=="contains" || name=="not_contains"){
        if(!arg.isObject() || !fileField("file") || !object.value("text").isString() || object.value("text").toString().isEmpty())
            {bad("{\"file\": name, \"text\": text}");return;}
        onlyFields({"file","text"});
    }else if(name=="count"){
        const int bounds=int(object.contains("equals"))+int(object.contains("min"))+int(object.contains("max"));
        if(!arg.isObject() || !object.value("glob").isString() || !validGlob(object.value("glob").toString()) || !bounds)
            {bad("{\"glob\": \"capitolo_*.md\", \"equals\": n} (or min, max)");return;}
        if(!onlyFields({"glob","equals","min","max"}))return;
        for(const auto &key:{"equals","min","max"})
            if(object.contains(key) && (!object.value(key).isDouble() || object.value(key).toInt(-1)<0)){bad("bounded by whole numbers >= 0");return;}
    }else if(name=="tool_exit"){
        if(!arg.isObject() || !fileField("tool") || (object.contains("code") && !object.value("code").isDouble()))
            {bad("{\"tool\": name, \"code\": 0}");return;}
        onlyFields({"tool","code"});
    }else if(name=="output_contains"){
        if(!arg.isObject() || !fileField("tool") || !object.value("text").isString() || object.value("text").toString().isEmpty())
            {bad("{\"tool\": name, \"text\": text}");return;}
        onlyFields({"tool","text"});
    }else if(name=="summary_equals"){
        if(type!="fine"){issue("V1",node,"Clause summary_equals belongs only to the fine node.");return;}
        if(!arg.isString() || arg.toString().isEmpty() || arg.toString().size()>200)bad("a non-empty text of at most 200 characters");
    }else if(name=="review"){
        if(!arg.isObject() || !object.value("criteria").isString() || object.value("criteria").toString().trimmed().isEmpty() ||
           object.value("criteria").toString().size()>600 || !object.value("min_score").isDouble() ||
           object.value("min_score").toInt(-1)<0 || object.value("min_score").toInt()>100)
            {bad("{\"criteria\": text of at most 600 characters, \"min_score\": 0-100}");return;}
        onlyFields({"criteria","min_score"});
    }else if(name=="approval"){
        if(!arg.isString() || arg.toString().trimmed().isEmpty() || arg.toString().size()>300)bad("a question of at most 300 characters");
    }else{
        issue("V1",node,QString("Unknown clause %1. Known clauses: exists, chars, contains, not_contains, count, tool_exit, "
            "output_contains, summary_equals, review, approval.").arg(name));
    }
}

void Checker::checkExecutor(const QJsonObject &node,const QString &id,const QString &type){
    if(type=="lavoro"){
        const QString executor=node.value("executor").toString();
        if(!node.value("executor").isString() || !workExecutors().contains(executor))
            issue("V1",id,"Field executor must be AgentMaster, AgentCoder or AgentWorker.");
        else if(!context.executors.contains(executor))
            issue("V10",id,QString("%1 is not enabled in this project; choose an enabled executor.").arg(executor));
    }else if(type=="revisione"){
        const QString reviewer=node.value("reviewer").toString();
        if(!node.value("reviewer").isString() || !reviewers().contains(reviewer))
            issue("V1",id,"Field reviewer must be AgentInspector or utente.");
        else if(reviewer=="AgentInspector" && !context.executors.contains(reviewer))
            issue("V10",id,"AgentInspector is not enabled in this project; use reviewer utente or enable the Inspector.");
    }
}

void Checker::checkWorkClauses(const QJsonObject &node,const QString &id){
    QSet<QString> outputs;
    for(const auto &name:strings(node.value("outputs")))outputs.insert(name.toCaseFolded());
    if(outputs.isEmpty()){
        issue("V8",id,"A lavoro node declares its outputs and checks at least one of them with exists, chars, contains or not_contains.");
        return;
    }
    for(const auto &clause:node.value("done").toArray())
        for(const auto &file:clauseFiles(clause.toObject()))
            if(outputs.contains(file.toCaseFolded()))return;
    issue("V8",id,"No deterministic clause checks an output of this node: add exists, chars, contains or not_contains on one of its outputs.");
}

void Checker::checkNode(const QJsonObject &node,const QString &id,const QString &type){
    const QString kind=type;
    for(const auto &key:node.keys())
        if(!allowedFields().value(kind).contains(key))
            issue("V1",id,QString("Field %1 is not allowed in a %2 node.").arg(key,kind=="template"?QString("per_ogni template"):kind));
    const QString nodeType=kind=="template"?QString("lavoro"):kind;
    text(node,"title",id,60,true);
    if(kind!="template" && node.contains("after")){
        const auto after=node.value("after").toArray();
        if(!node.value("after").isArray() || std::any_of(after.begin(),after.end(),[](const QJsonValue &v){return !v.isString();}))
            issue("V1",id,"Field after must be a list of node ids.");
    }
    if(node.contains("max_attempts")){
        const auto value=node.value("max_attempts");
        if(!value.isDouble() || value.toDouble()!=value.toInt() || value.toInt()<1 || value.toInt()>maxAttempts)
            issue("V9",id,QString("max_attempts must be a whole number from 1 to %1.").arg(maxAttempts));
    }
    if(nodeType=="lavoro"){
        text(node,"goal",id,600,true);
        text(node,"notes",id,1000,false);
        names(node,"inputs",id,false);
        names(node,"outputs",id,true);
        for(const auto &output:strings(node.value("outputs")))
            if(sourceName(output))
                issue("V11",id,QString("%1 is the source of a tool, not an output: the Coder submits it for review and the "
                                       "Manager publishes the approved tool. List as outputs the files the tool writes, and "
                                       "check the tool with tool_exit or output_contains.").arg(output));
        checkExecutor(node,id,nodeType);
    }else if(nodeType=="revisione"){
        names(node,"files",id,true);
        text(node,"criteria",id,600,true);
        checkExecutor(node,id,nodeType);
        if(node.contains("on_fail") && !node.value("on_fail").isString())issue("V1",id,"Field on_fail must be a node id.");
    }
    if(nodeType!="per_ogni"){
        const auto done=node.value("done");
        if(!done.isArray() || done.toArray().isEmpty())issue("V1",id,"Field done must be a non-empty list of clauses.");
        else for(const auto &clause:done.toArray())checkClause(clause,id,nodeType);
        if(nodeType=="lavoro" && done.isArray())checkWorkClauses(node,id);
    }
}

QJsonArray Checker::expand(const QJsonArray &nodes){
    QJsonArray out;
    for(const auto &entry:nodes){
        auto node=entry.toObject();
        const QString id=node.value("id").toString();
        const QString type=node.value("type").toString();
        if(type!="per_ogni"){
            if(type=="lavoro" || type=="revisione")node["max_attempts"]=node.value("max_attempts").toInt(defaultAttempts);
            out.append(node);
            continue;
        }
        QList<QString> items;
        const auto list=node.value("items");
        if(list.isArray()){
            for(const auto &item:list.toArray()){
                if(item.isString() && !item.toString().trimmed().isEmpty())items.append(item.toString());
                else if(item.isDouble() && item.toDouble()==item.toInt())items.append(QString::number(item.toInt()));
                else{issue("V1",id,"items must list whole numbers or non-empty texts.");items.clear();break;}
            }
            if(items.isEmpty()){expansionFailed=true;if(list.toArray().isEmpty())issue("V1",id,"items must not be empty.");continue;}
        }else if(list.isObject()){
            const auto from=list.toObject().value("from"),to=list.toObject().value("to");
            if(!from.isDouble() || !to.isDouble() || from.toDouble()!=from.toInt() || to.toDouble()!=to.toInt() || from.toInt()>to.toInt()){
                issue("V1",id,"items as a range must be {\"from\": a, \"to\": b} with whole numbers and a <= b.");expansionFailed=true;continue;
            }
            if(qint64(to.toInt())-from.toInt()>=maxItems){
                issue("V9",id,QString("A per_ogni node repeats at most %1 times.").arg(maxItems));expansionFailed=true;continue;
            }
            for(int i=from.toInt();i<=to.toInt();++i)items.append(QString::number(i));
        }else{
            issue("V1",id,"Field items is required: a list of values or {\"from\": a, \"to\": b}.");expansionFailed=true;continue;
        }
        if(items.isEmpty()){issue("V1",id,"items must not be empty.");expansionFailed=true;continue;}
        if(items.size()>maxItems){issue("V9",id,QString("A per_ogni node repeats at most %1 times.").arg(maxItems));expansionFailed=true;continue;}
        if(node.contains("sequential") && !node.value("sequential").isBool())issue("V1",id,"Field sequential must be true or false.");
        const bool sequential=node.value("sequential").toBool(true);
        const auto templ=node.value("node").toObject();
        if(!node.value("node").isObject()){issue("V1",id,"Field node is required: the lavoro node repeated for each item.");expansionFailed=true;continue;}
        if(templ.contains("type") && templ.value("type")!="lavoro")issue("V1",id,"The node repeated by per_ogni must be of type lavoro.");
        // The template is checked as its first repetition: {n:02} is not a valid file name, capitolo_01.md is.
        checkNode(substituteValue(templ,1,items.first()).toObject(),id+".node","template");
        QJsonArray children;
        const auto groupAfter=node.value("after").toArray();
        for(int i=0;i<items.size();++i){
            auto child=substituteValue(templ,i+1,items.at(i)).toObject();
            const QString childId=id+"."+QString::number(i+1);
            child["id"]=childId;
            child["type"]="lavoro";
            child["parent"]=id;
            child["item"]=items.at(i);
            child["max_attempts"]=templ.value("max_attempts").toInt(defaultAttempts);
            child["after"]=sequential && i>0?QJsonArray{children.last()}:groupAfter;
            children.append(childId);
            out.append(child);
        }
        QJsonObject group{{"id",id},{"type","per_ogni"},{"title",node.value("title")},{"sequential",sequential},
            {"items",QJsonArray::fromStringList(items)},{"children",children},{"after",children},{"group_after",groupAfter}};
        out.append(group);
    }
    return out;
}

void Checker::checkGraph(const QJsonObject &flow){
    const auto nodes=result.nodes;
    QHash<QString,QJsonObject> byId;
    QStringList declared;
    for(const auto &entry:nodes){
        const auto node=entry.toObject();
        byId.insert(node.value("id").toString(),node);
        declared.append(node.value("id").toString());
    }
    const auto edges=[&](const QJsonObject &node){return strings(node.value("after"));};
    // V2: references. Children of a per_ogni are reached through the group id.
    QSet<QString> topLevel;
    for(const auto &entry:flow.value("nodes").toArray())topLevel.insert(entry.toObject().value("id").toString());
    bool references=true;
    for(const auto &entry:flow.value("nodes").toArray()){
        const auto node=entry.toObject();
        const QString id=node.value("id").toString();
        for(const auto &target:strings(node.value("after"))){
            if(!topLevel.contains(target)){issue("V2",id,QString("after names %1, which is not a node of the flow.").arg(target));references=false;}
            else if(target==id){issue("V3",id,"A node cannot come after itself.");references=false;}
        }
        if(node.value("on_fail").isString() && !topLevel.contains(node.value("on_fail").toString())){
            issue("V2",id,QString("on_fail names %1, which is not a node of the flow.").arg(node.value("on_fail").toString()));references=false;
        }
    }
    if(!references)return;
    // V3: topological order (Kahn), stable in declaration order.
    QHash<QString,int> pending;
    QHash<QString,QStringList> next;
    for(const auto &id:declared){
        pending[id]=edges(byId.value(id)).size();
        for(const auto &before:edges(byId.value(id)))next[before].append(id);
    }
    QStringList order;
    QSet<QString> placed;
    bool progress=true;
    while(progress && order.size()<declared.size()){
        progress=false;
        for(const auto &id:declared){
            if(placed.contains(id) || pending.value(id))continue;
            order.append(id);placed.insert(id);progress=true;
            for(const auto &after:next.value(id))--pending[after];
            break;
        }
    }
    if(order.size()<declared.size()){
        QStringList cycle;
        for(const auto &id:declared)if(!placed.contains(id) && !byId.value(id).contains("parent"))cycle.append(id);
        issue("V3",{},"The after links form a cycle among: "+cycle.join(", ")+". Repeated work belongs to max_attempts or on_fail, not to a loop.");
        return;
    }
    result.order=order;
    QHash<QString,QSet<QString>> ancestors;
    for(const auto &id:order){
        QSet<QString> set;
        for(const auto &before:edges(byId.value(id))){set.insert(before);set.unite(ancestors.value(before));}
        ancestors.insert(id,set);
    }
    // V4: on_fail goes back to an earlier node.
    for(const auto &id:order){
        const auto node=byId.value(id);
        if(!node.contains("on_fail"))continue;
        if(node.value("type")!="revisione"){issue("V1",id,"Only a revisione node has on_fail.");continue;}
        if(!ancestors.value(id).contains(node.value("on_fail").toString()))
            issue("V4",id,QString("on_fail must name a node that comes before this review; %1 does not.").arg(node.value("on_fail").toString()));
    }
    // V6: one producer per output.
    QHash<QString,QString> producer;
    for(const auto &id:order){
        for(const auto &name:strings(byId.value(id).value("outputs"))){
            const QString key=name.toCaseFolded();
            if(producer.contains(key) && producer.value(key)!=id)
                issue("V6",id,QString("%1 is already an output of %2: each file has one producing node.").arg(name,producer.value(key)));
            else producer.insert(key,id);
        }
    }
    // V5: inputs exist in the project or come from an earlier node.
    for(const auto &id:order){
        const auto node=byId.value(id);
        const QStringList needed=strings(node.value("inputs"))+strings(node.value("files"));
        for(const auto &name:needed){
            const QString key=name.toCaseFolded();
            if(context.projectFiles.contains(key))continue;
            const QString from=producer.value(key);
            if(from.isEmpty())
                issue("V5",id,QString("%1 is not in the project and no node produces it.").arg(name));
            else if(!ancestors.value(id).contains(from))
                issue("V5",id,QString("%1 comes from %2, which does not come before this node: add it to after.").arg(name,from));
        }
    }
    // V7: exactly one fine node, after every other node.
    QStringList ends;
    for(const auto &id:order)if(byId.value(id).value("type")=="fine")ends.append(id);
    if(ends.size()!=1){
        issue("V7",{},ends.isEmpty()?QString("The flow needs one fine node with the clause of the whole task."):
            "The flow has more than one fine node: "+ends.join(", ")+".");
        return;
    }
    const QString end=ends.first();
    if(next.contains(end))issue("V7",end,"No node can come after the fine node.");
    QStringList unreachable;
    for(const auto &id:order)
        if(id!=end && !ancestors.value(end).contains(id) && !byId.value(id).contains("parent"))unreachable.append(id);
    if(!unreachable.isEmpty())
        issue("V7",end,"These nodes do not lead to the fine node: "+unreachable.join(", ")+". Add them to its after chain.");
    // V9: size after expansion.
    int work=0;
    for(const auto &id:order)if(byId.value(id).value("type")!="per_ogni")++work;
    if(work>maxExpandedNodes)
        issue("V9",{},QString("The flow has %1 nodes after expansion; at most %2 are allowed.").arg(work).arg(maxExpandedNodes));
}

void Checker::checkRevision(const QJsonObject &flow){
    if(context.saved)return;
    if(context.previous.isEmpty()){
        if(flow.contains("reopen"))issue("V1",{},"Field reopen belongs only to a revision of an existing flow.");
        if(flow.value("revision").toInt(1)!=1)issue("R3",{},"The first flow of a project has revision 1.");
        return;
    }
    const int previous=context.previous.value("revision").toInt(1);
    if(flow.value("revision").toInt()!=previous+1)
        issue("R3",{},QString("This revision must have revision %1.").arg(previous+1));
    QHash<QString,QString> reopened;
    const auto reopen=flow.value("reopen");
    if(flow.contains("reopen") && !reopen.isArray())issue("R2",{},"Field reopen must be a list of {\"node\": id, \"reason\": text}.");
    for(const auto &entry:reopen.toArray()){
        const auto object=entry.toObject();
        const QString node=object.value("node").toString();
        const QString reason=object.value("reason").toString().trimmed();
        if(!context.closed.contains(node))issue("R2",node,QString("reopen names %1, which is not a closed node.").arg(node.isEmpty()?QString("an empty id"):node));
        else if(reason.isEmpty() || reason.size()>300)issue("R2",node,"Each reopened node needs a reason of at most 300 characters.");
        else reopened.insert(node,reason);
    }
    // The previous definition is expanded with the same rules, without reporting its issues.
    Context quiet;
    quiet.executors={"AgentMaster","AgentCoder","AgentWorker","AgentInspector"};
    Checker before(quiet);
    const auto old=before.run(context.previous);
    QHash<QString,QJsonObject> oldNodes,newNodes;
    for(const auto &entry:old.nodes)oldNodes.insert(entry.toObject().value("id").toString(),entry.toObject());
    for(const auto &entry:result.nodes)newNodes.insert(entry.toObject().value("id").toString(),entry.toObject());
    for(const auto &id:context.closed){
        if(reopened.contains(id) || !oldNodes.contains(id))continue;
        const auto now=newNodes.value(id);
        const auto was=oldNodes.value(id);
        if(now.isEmpty())issue("R1",id,QString("%1 is closed and cannot be removed; list it in reopen with a reason to change it.").arg(id));
        else if(now.value("type")!=was.value("type") || strings(now.value("outputs"))!=strings(was.value("outputs")))
            issue("R1",id,QString("%1 is closed: its type and outputs stay the same unless it is listed in reopen.").arg(id));
    }
}

Result Checker::run(const QJsonObject &flow){
    for(const auto &key:flow.keys())
        if(!QSet<QString>{"schema","title","goal","revision","nodes","reopen"}.contains(key))
            issue("V1",{},QString("Field %1 is not part of the flow schema.").arg(key));
    if(flow.value("schema").toInt()!=1 || !flow.value("schema").isDouble())issue("V1",{},"Field schema must be 1.");
    text(flow,"title",{},120,true);
    text(flow,"goal",{},1000,true);
    if(flow.contains("revision") && (!flow.value("revision").isDouble() || flow.value("revision").toInt()<1))
        issue("V1",{},"Field revision must be a whole number from 1.");
    const auto nodes=flow.value("nodes").toArray();
    if(!flow.value("nodes").isArray() || nodes.isEmpty()){
        issue("V1",{},"Field nodes must be a non-empty list.");
        result.ok=false;
        return result;
    }
    static const QRegularExpression idPattern(R"(\A[a-z0-9_]{1,40}\z)");
    QSet<QString> ids;
    bool shape=true;
    for(const auto &entry:nodes){
        if(!entry.isObject()){issue("V1",{},"Each node must be an object.");shape=false;continue;}
        const auto node=entry.toObject();
        const QString id=node.value("id").toString();
        const QString type=node.value("type").toString();
        if(!idPattern.match(id).hasMatch()){issue("V1",id,"Field id must be 1-40 characters among a-z, 0-9 and _.");shape=false;continue;}
        if(ids.contains(id)){issue("V2",id,QString("The id %1 is used by more than one node.").arg(id));shape=false;continue;}
        ids.insert(id);
        if(!nodeTypes().contains(type)){issue("V1",id,"Field type must be lavoro, per_ogni, revisione or fine.");shape=false;continue;}
        if(type!="per_ogni")checkNode(node,id,type);
        else for(const auto &key:node.keys())
            if(!allowedFields().value(type).contains(key))issue("V1",id,QString("Field %1 is not allowed in a per_ogni node.").arg(key));
    }
    if(shape){
        result.nodes=expand(nodes);
        if(!expansionFailed){
            checkGraph(flow);
            checkRevision(flow);
        }
    }
    result.ok=result.issues.isEmpty();
    return result;
}

}

bool deterministicClause(const QString &name){
    static const QSet<QString> set{"exists","chars","contains","not_contains","count","tool_exit","output_contains","summary_equals"};
    return set.contains(name);
}

Result validate(const QJsonObject &flow,const Context &context){
    Checker checker(context);
    return checker.run(flow);
}

QJsonObject toJson(const Result &result){
    QJsonArray issues;
    for(const auto &issue:result.issues)issues.append(QJsonObject{{"code",issue.code},{"node",issue.node},{"message",issue.message}});
    return {{"ok",result.ok},{"issues",issues},{"nodes",result.nodes},{"order",QJsonArray::fromStringList(result.order)}};
}

}
