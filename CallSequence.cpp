// Several operations in one response: the Manager runs them one after the other and answers the agent once, with the
// results in order. Each call goes through handleAgentReply as if the model had sent it alone, so it gets its own step,
// checks, approval and action note like any call; dispatch hands each result back here (continueCallSequence) instead
// of sending it to the model. The sequence stops at the first failed call; past the condenser threshold the combined
// results are summarized by CondenserAgent before they reach the agent.
#include "AgentDispatchShared.h"
#include <QRegularExpression>

namespace{

// The reply of a queued call: handleAgentReply reads the parsed response from AgentTurn::queuedData.
class QueuedReply:public QNetworkReply{
public:
    explicit QueuedReply(QObject *parent):QNetworkReply(parent){
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute,200);
        setError(NoError,QString());
        QIODevice::open(QIODevice::ReadOnly);
        setFinished(true);
    }
    void abort() override{}
protected:
    qint64 readData(char *,qint64) override{return -1;}
};

// The text of one result, without the [Manager result] marker.
QString resultText(QString chunk){
    while(chunk.startsWith('\n'))chunk.remove(0,1);
    const QString marker="[Manager result] ";
    if(chunk.startsWith(marker))chunk.remove(0,marker.size());
    return chunk.trimmed();
}

// Whether the first line of a result reports that the operation did not succeed.
bool failedResult(const QString &result){
    static const QRegularExpression failure("\\b(failed|rejected|refused|not sent|not executed|non-zero exit|Operation blocked)\\b",
                                            QRegularExpression::CaseInsensitiveOption);
    return failure.match(result.section('\n',0,0)).hasMatch();
}

QString operationOf(const QJsonObject &call,const QHash<QString,QString> &commands){
    return commands.value(call.value("function").toObject().value("name").toString(),"unknown");
}

}

QString ProjectPanel::reservedSourceRead(const QString &actor,const QString &result){
    if(actor!="AgentMaster" || !result.startsWith("read_file "))return result;
    const QString path=result.mid(10).section('\n',0,0).trimmed();
    if(!AgentContents::isSourceFile(path) || !QFileInfo::exists(QDir(taskDirectory()).filePath(path)))return result;
    return "read_file "+path+"\nTask source is reserved for review. Run the approved tool by name.";
}

void ProjectPanel::startCallSequence(const AgentTurn &turn,const QJsonArray &remaining,const QStringList &notExecuted,
                                     const QString &operation,bool restartGoal){
    CallSequence sequence;
    sequence.turn=turn;
    sequence.turn.reply=nullptr;
    sequence.turn.stream.reset();
    sequence.turn.isStream=[]{return false;};
    sequence.remaining=remaining;
    sequence.notExecuted=notExecuted;
    const qsizetype previousResult=turn.payload.indexOf("\n[Manager result]",
        turn.actor.startsWith("AgentCoder") && delegated && turn.payload.startsWith(assignment)?assignment.size():0);
    sequence.context=previousResult<0?turn.payload:turn.payload.left(previousResult);
    sequence.run=turn.id;
    sequence.operation=operation;
    sequence.restartGoal=restartGoal;
    QStringList queued{operation};
    for(const auto &call:remaining)queued.append(operationOf(call.toObject(),turn.commands));
    timeline("calls.sequence",turn.actor,turn.id,{{"operations",queued.join(", ")},{"count",int(queued.size())},
                                                  {"not_executed",notExecuted.join(", ")}});
    log("AGENTS | "+turn.actor+" -> Manager | task "+taskId+" | Several operations in one response: running in order "+
        queued.join(", ")+(notExecuted.isEmpty()?QString():" | not executed: "+notExecuted.join(", ")));
    callSequences.insert(turn.actor,sequence);
}

// dispatch calls this first: a result for an agent whose sequence is running is kept, and the next call starts.
bool ProjectPanel::continueCallSequence(const QString &actor,const QString &payload){
    if(callSequences.isEmpty())return false;
    if(!callSequences.contains(actor)){
        abandonCallSequences();
        return false;
    }
    auto &sequence=callSequences[actor];
    const QString chunk=payload.startsWith(sequence.context)?payload.mid(sequence.context.size()):
        payload.mid(qMax<qsizetype>(0,payload.indexOf("\n[Manager result]")));
    const QString result=reservedSourceRead(actor,resultText(chunk));
    const qint64 step=actionStep(actor,sequence.run);
    // Each call keeps its own result in its step, for recall, as when the agent sends it alone.
    if(step && sequence.turn.memory)
        sql("UPDATE context_steps SET result=? WHERE step=? AND result=''",{"[Manager result] "+result,step});
    const QString label=step?QString("#%1").arg(step):QString();
    sequence.sections.append("### "+(label.isEmpty()?QString():"Step "+label+" · ")+sequence.operation+"\n"+result);
    if(!label.isEmpty())sequence.steps.append(label);
    const bool failed=failedResult(result) || (!sequence.restartGoal && snapshot.value("restartGoal").toBool());
    if(failed){
        finishCallSequence(actor,"The sequence stopped at "+(label.isEmpty()?sequence.operation:label)+
            ", which did not succeed: the operations after it were not executed.");
        return true;
    }
    if(sequence.remaining.isEmpty()){finishCallSequence(actor,{});return true;}
    QTimer::singleShot(0,this,[this,actor]{nextSequenceCall(actor);});
    return true;
}

void ProjectPanel::nextSequenceCall(const QString &actor){
    if(!callSequences.contains(actor))return;
    if(cancelled){callSequences.clear();unlock();return;}
    auto &sequence=callSequences[actor];
    const auto call=sequence.remaining.takeAt(0).toObject();
    sequence.run=QUuid::createUuid().toString(QUuid::WithoutBraces);
    sequence.operation=operationOf(call,sequence.turn.commands);
    sequence.restartGoal=snapshot.value("restartGoal").toBool();
    AgentTurn turn=sequence.turn;
    turn.id=sequence.run;
    turn.reply=new QueuedReply(this);
    turn.start=taskClock.elapsed();
    turn.queuedData=QJsonObject{{"choices",QJsonArray{QJsonObject{
        {"message",QJsonObject{{"role","assistant"},{"content",""},{"tool_calls",QJsonArray{call}}}},
        {"finish_reason","tool_calls"}}}}};
    handleAgentReply(turn);
}

void ProjectPanel::finishCallSequence(const QString &actor,const QString &stopReason){
    const auto sequence=callSequences.take(actor);
    QStringList notExecuted;
    for(const auto &call:sequence.remaining)notExecuted.append(operationOf(call.toObject(),sequence.turn.commands));
    notExecuted+=sequence.notExecuted;
    timeline("calls.sequence_finished",actor,sequence.run,{{"executed",int(sequence.sections.size())},
        {"not_executed",notExecuted.join(", ")},{"stopped",!stopReason.isEmpty()}});
    deliverCallResults(actor,sequence.context,sequence.sections,sequence.steps,notExecuted,stopReason,
                       "Operation results in order",
                       sequence.turn.memory && sequence.turn.commands.values().contains("recall"));
}

// The work passed to another agent, or the task ended, while calls were still queued: they are not executed, and the
// agent (or the Master, for a delegated agent) is told so, as for the calls dropped when the response was read.
void ProjectPanel::abandonCallSequences(){
    auto deferred=snapshot.value("deferredCalls").toObject();
    for(auto it=callSequences.cbegin();it!=callSequences.cend();++it){
        QStringList notExecuted;
        for(const auto &call:it->remaining)notExecuted.append(operationOf(call.toObject(),it->turn.commands));
        notExecuted+=it->notExecuted;
        if(notExecuted.isEmpty())continue;
        deferred[it.key()]=notExecuted.join(", ");
        timeline("calls.deferred",it.key(),it->run,{{"executed",it->operation},{"deferred",notExecuted.join(", ")}});
    }
    snapshot["deferredCalls"]=deferred;
    callSequences.clear();
}

// One message with the results of several calls, in order. Past the condenser threshold, CondenserAgent summarizes
// them first (AgentReply.cpp); otherwise, with recall available, a large message keeps an excerpt of each result.
void ProjectPanel::deliverCallResults(const QString &actor,const QString &context,const QStringList &sections,
                                      const QStringList &steps,const QStringList &notExecuted,const QString &stopReason,
                                      const QString &heading,bool canRecall){
    QString header="[Manager result] "+heading;
    if(!steps.isEmpty())header+="\nSteps: "+steps.join(", ");
    if(!stopReason.isEmpty())header+="\n"+stopReason;
    if(!notExecuted.isEmpty())
        header+="\nNot executed: "+notExecuted.join(", ")+". Send them again if they are still needed, after checking these results.";
    const QString body=sections.join("\n\n");
    QStringList excerpts=sections;
    constexpr qsizetype excerptLimit=12288;
    if(canRecall && !sections.isEmpty() && limitSummary(body,excerptLimit)!=body){
        // Keep each step visible when one result is large.
        const qsizetype share=excerptLimit/sections.size();
        for(qsizetype i=0;i<excerpts.size();++i){
            const QString excerpt=limitSummary(excerpts.at(i),share);
            if(excerpt==excerpts.at(i))continue;
            const QString step=i<steps.size()?steps.at(i).mid(1):QString();
            excerpts[i]=excerpt+(step.isEmpty()?QString("\n[Excerpt.]"):
                "\n[Excerpt. Use recall(step="+step+", length=8192) for the archived result.]");
        }
    }
    const QString prefix=context+"\n"+header;
    const QString shortened=prefix+"\n\n"+excerpts.join("\n\n");
    const int triggerTokens=snapshot.value("condenserTriggerTokens").toInt();
    const qsizetype triggerBytes=qsizetype(2)*triggerTokens;
    if(sections.size()>1 && snapshot.value("useCondenser").toBool() && triggerTokens>0 && body.toUtf8().size()>triggerBytes){
        const int summaryTokens=snapshot.value("condenserSummaryTokens").toInt();
        const qsizetype summaryBytes=summaryTokens>0?qMin(triggerBytes,qsizetype(2)*summaryTokens):triggerBytes/2;
        snapshot["sequenceCondense"]=QJsonObject{{"actor",actor},{"input",body},{"prefix",prefix},
            {"bytes",qint64(body.toUtf8().size())}};
        snapshot["condenserSummaryBytes"]=qint64(summaryBytes);
        timeline("calls.condensed",actor,{},{{"result_bytes",qint64(body.toUtf8().size())},{"trigger_bytes",qint64(triggerBytes)},
                                             {"summary_bytes",qint64(summaryBytes)}});
    }
    dispatch(actor,shortened);
}
