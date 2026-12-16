// Operations on the project memory: progress, wiki and recall of earlier steps.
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

void ProjectPanel::toolRecordProgress(ToolCall &call){
    QString &actor=call.actor;
    QJsonObject &args=call.args;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
    QString error;
    const bool ok=recordProjectProgress(actor,args["kind"].toString(),args["note"].toString(),
        args["evidence"].toString(),args["state"].toString(),args["state_revision"].toString(),error);
    finish(ok,ok?"Progress recorded in "+QString(progressDocument)+".":error);
    return;
}

void ProjectPanel::toolReadProgress(ToolCall &call){
    QJsonObject &args=call.args;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
    QString result,error;
    const bool ok=readProjectProgress(args["offset"].toString(),result,error);
    finish(ok,ok?result:error);
    return;
}

void ProjectPanel::toolWiki(ToolCall &call){
    QString &action=call.action;
    QString &actor=call.actor;
    QJsonObject &args=call.args;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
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

void ProjectPanel::toolRecall(ToolCall &call){
    QString &actor=call.actor;
    QString &id=call.id;
    QJsonObject &args=call.args;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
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
    contextRecallWarning(actor,id,step);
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

// A recall of a step whose result the last prompt did not show in full means the agent's context could not hold it.
// From the third such recall in a task the context is too small for the results the agent works with: the Manager
// says so once per agent and task (timeline event context.too_small and a log line), naming the setting to raise.
void ProjectPanel::contextRecallWarning(const QString &actor,const QString &run,qint64 step){
    for(const auto &shown:snapshot.value("visibleSteps").toObject().value(actor).toArray())
        if(shown.toInteger()==step)return;
    auto counts=snapshot.value("truncatedRecalls").toObject();
    const int count=counts.value(actor).toInt()+1;
    counts[actor]=count;
    snapshot["truncatedRecalls"]=counts;
    if(count!=3)return;
    const auto profile=snapshot.value("profiles").toObject().value(actor).toObject();
    const bool local=profile.value("provider").toString()=="Locale";
    const int tokens=profile.value("contextTokens").toInt(defaultCloudContextTokens);
    timeline("context.too_small",actor,run,{{"recalls",count},{"local",local},{"context_tokens",local?QJsonValue():QJsonValue(tokens)}});
    log("Context too small | "+actor+" | "+QString::number(count)+" recalls of results the prompt had cut | "+
        (local?QString("raise the local model context"):
               QString("raise the agent's context (now %1 tokens) in the agent settings").arg(tokens)));
}
