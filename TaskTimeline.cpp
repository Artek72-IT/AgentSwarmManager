// The task timeline (task_events), token status and the history tab.
#include "ProjectPanel.h"
#include "ProviderRequest.h"
#include "OperationCatalog.h"
#include "PromptContext.h"
#include "PromptHistory.h"
#include "CallValidation.h"
#include "AgentChatSummary.h"
#include "ui_ProjectPanel.h"
#include "AgentContents.h"
#include "LocalChatStream.h"
#include "ToolIndex.h"
#include "TestHooks.h"
#include "ProcessJob.h"
#include "Toolchain.h"
#include <QScopeGuard>

using namespace Prompt;

void ProjectPanel::showTaskOutcome(const QString &id,const QString &state,const QString &reason){
    const bool completed=state=="concluso";
    const QString status="Task "+displayTaskState(state).toLower()+QString(" • ")+id.left(8);
    const QString detail=completed?QString():reason.simplified();
    taskOutcome->setText(status+(detail.isEmpty()?QString():"\n"+compactText(detail,320)));
    taskOutcome->setToolTip(id+(detail.isEmpty()?QString():"\n"+detail.toHtmlEscaped()));
    taskOutcome->setStyleSheet(completed
        ?"QLabel { background: #146344; color: white; font-weight: bold; padding: 6px; }"
        :"QLabel { background: #854322; color: white; font-weight: bold; padding: 6px; }");
    taskOutcome->show();
}

void ProjectPanel::scheduleTokenStatus(){
    const int interval=active.isEmpty()?60000:300000;
    if(db.isOpen() && (!tokenStatusTimer.isActive() || tokenStatusTimer.interval()!=interval))
        tokenStatusTimer.start(interval);
}

void ProjectPanel::renderTokenStatus(){
    QStringList lines;
    if(!tokenUsageText.isEmpty())lines.append(tokenUsageText);
    for(const auto &status:std::as_const(providerTokenStatus))lines.append(status);
    tokenStatus->setText(lines.isEmpty()?"Open a project to see token usage.":lines.join("\n"));
}

void ProjectPanel::updateTokenStatus(){
    if(!db.isOpen() || coordinator)return;
    scheduleTokenStatus();
    QSqlQuery rows(db);
    if(!sql("SELECT provider,SUM(used),SUM(CASE WHEN used IS NULL THEN 1 ELSE 0 END) "
            "FROM runs GROUP BY provider ORDER BY provider",{},&rows))return;
    QStringList usage;
    while(rows.next()){
        QString entry=rows.value(0).toString()+" "+QLocale().toString(rows.value(1).toLongLong());
        const auto unknown=rows.value(2).toLongLong();
        if(unknown)entry+=QString(" (%1 requests without usage data)").arg(unknown);
        usage.append(entry);
    }
    tokenUsageText=QString("Project tokens (%1) · ").arg(QTime::currentTime().toString("HH:mm"))+
        (usage.isEmpty()?QString("No requests"):usage.join("  |  "));
    renderTokenStatus();
    bool deepSeek=false,openai=false;
    if(!localOnly->isChecked() && sql("SELECT DISTINCT provider FROM agents",{},&rows)){
        while(rows.next()){
            const auto service=rows.value(0).toString();
            deepSeek|=service=="DeepSeek";
            openai|=service=="OpenAI";
        }
    }
    pollProviderStatus(deepSeek,openai);
}

void ProjectPanel::managerChatEvent(const QString &actor,bool response,const QString &value,const QString &details){
    if(actor.isEmpty() || taskId.isEmpty())return;
    log("AGENTS | "+(response?"Manager -> "+actor:actor+" -> Manager")+" | task "+taskId+
        (response?" | Reply summary: ":" | Command summary: ")+value+
        (response || details.isEmpty()?QString():"\n"+details));
}

void ProjectPanel::timeline(QString type,QString actor,QString operation,QVariantMap fields){
    if(type=="tool.started" || type=="tool.finished" || type=="task.completion_requested" ||
       type=="task.blocked" || type=="assignment.failed" || type=="review.scored"){
        const auto step=actionStep(actor,operation);
        if(step)fields["step"]=step;
    }
    const QString utc=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    const auto elapsed=taskClock.elapsed();
    const QString details=QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(fields)).toJson(QJsonDocument::Compact));
    sql("INSERT INTO task_events(task_id,utc,elapsed_ms,type,actor,operation_id,details_json) VALUES(?,?,?,?,?,?,?)",
        {taskId,utc,elapsed,type,actor,operation,details});
    if(coordinator && coordinator->tabs->currentIndex()==2) coordinator->loadHistory();
    if(type=="task.started"){
        QSignalBlocker block(history);
        history->insertItem(0,utc+"   "+actor+"   "+taskId,taskId);
        history->setCurrentIndex(0);
    }
    if(tabs->currentIndex()==2 && history->currentData().toString()==taskId) showHistory();
    log(QString("%1 | task %2 | +%3 ms | %4 | %5 | %6").arg(type,taskId).arg(elapsed).arg(actor,operation,details));
    if(type=="tool.finished" || type=="web.finished" || type=="build.finished")
        managerChatEvent(actor,true,fields.value("ok").toBool()?"ok":"failed");
    else if(type=="manager.request_paused")managerChatEvent(actor,true,"paused");
    else if(type=="manager.request_continued")managerChatEvent(actor,true,"continued");
    else if(type=="task.delegated")managerChatEvent(actor,true,"delegated");
    else if(type=="task.completion_requested")managerChatEvent(actor,true,"accepted");
    else if(type=="review.requested")managerChatEvent(actor,true,"review_pending");
    else if(type=="review.scored")managerChatEvent(actor,true,"review");
    else if(type=="review.revision_requested")managerChatEvent(fields.value("recipient").toString(),true,"revision");
    else if(type=="assignment.failed")managerChatEvent(actor,true,"failed");
    else if(type=="task.blocked")managerChatEvent(actor,true,"blocked");
}

qint64 ProjectPanel::actionStep(const QString &actor,const QString &run){
    if(run.isEmpty())return 0;
    QSqlQuery row(db);
    if(!sql("SELECT step FROM context_steps WHERE task_id=? AND actor=? AND run_id=?",
            {taskId,actor,run},&row) || !row.next())return 0;
    return row.value(0).toLongLong();
}

void ProjectPanel::saveActionResult(const QString &actor,const QString &run,const QString &result){
    if(run.isEmpty())return;
    sql("UPDATE context_steps SET result=? WHERE task_id=? AND actor=? AND run_id=? AND result=''",
        {result,taskId,actor,run});
}

void ProjectPanel::loadHistory(){
    const QString selected=history->currentData().toString();
    QSignalBlocker block(history);
    history->clear();
    QSqlQuery q(db);
    if(sql("SELECT task_id,utc,actor FROM task_events WHERE type='task.started' ORDER BY seq DESC",{},&q)){
        while(q.next()) history->addItem(q.value(1).toString()+"   "+q.value(2).toString()+"   "+q.value(0).toString(),q.value(0));
    }
    int index=history->findData(selected);
    if(index>=0) history->setCurrentIndex(index);
    showHistory();
}

void ProjectPanel::showHistory(){
    historyRows->setRowCount(0);
    const QString id=history->currentData().toString();
    historySummary->setText("No task recorded");
    if(id.isEmpty()) return;
    QSqlQuery q(db);
    if(!sql("SELECT utc,type,actor,elapsed_ms,details_json FROM task_events WHERE task_id=? ORDER BY seq",{id},&q)) return;
    QString state=(id==taskId || active.contains(id))?"In progress":"No result recorded";
    qint64 tokens=0, elapsed=0;
    int missing=0;
    while(q.next()){
        int row=historyRows->rowCount();
        historyRows->insertRow(row);
        auto fields=QJsonDocument::fromJson(q.value(4).toByteArray()).object();
        auto type=q.value(1).toString();
        QString count;
        if(type=="api.finished"){
            auto used=fields.value("total_tokens");
            if(used.isDouble()){tokens+=used.toInteger(); count=QString::number(used.toInteger());}
            else {++missing; count="N/A";}
        }
        if(type=="task.finished") state=fields.value("cancelled").toBool()?"Canceled":fields.value("ok").toBool()?"Completed":"Failed";
        elapsed=q.value(3).toLongLong();
        QStringList values={QDateTime::fromString(q.value(0).toString(),Qt::ISODateWithMs).toLocalTime().toString("dd/MM/yyyy HH:mm:ss.zzz"),type,q.value(2).toString(),QString::number(elapsed),fields.value("duration_ms").toVariant().toString(),count};
        for(int col=0;col<values.size();++col){
            auto item=new QTableWidgetItem(values[col]);
            item->setToolTip(q.value(4).toString());
            historyRows->setItem(row,col,item);
        }
    }
    QString summaryText=QString("%1   |   Last event at %2 ms   |   Reported tokens: %3").arg(state).arg(elapsed).arg(tokens);
    if(missing) summaryText+=QString("   |   Requests with unknown usage: %1").arg(missing);
    historySummary->setText(summaryText);
}
