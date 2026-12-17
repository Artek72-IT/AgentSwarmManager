#include "ProjectPanel.h"
#include "AgentRoles.h"

// delegate_parallel: the Master hands out independent assignments that run at the same time. Each becomes a child task
// (table parallel_children) that runs in its own execution slot with the usual delegation machinery: review, build,
// checkpoints and resume. The parent waits without holding a slot; when every child has ended, the Master receives all
// the results together. A child takes a share of the parent's remaining budget and gives back what it did not use.

namespace{

// What the Master should read of a child's result: the delegate's own report, without the delegation preamble.
QString childReport(const QString &payload){
    QString text=payload;
    const int start=text.indexOf("[Manager result] Result from ");
    if(start>=0)text=text.mid(start+QString("[Manager result] ").size());
    const int end=text.lastIndexOf("\nEvaluate the result against the criteria");
    if(end>=0)text=text.left(end);
    text=text.trimmed();
    return text.size()>6000?text.left(6000)+"\n[Result shortened: read the files it names.]":text;
}

}

QStringList ProjectPanel::parallelWorkers() const{
    QStringList workers;
    const auto profiles=snapshot.value("profiles").toObject();
    for(auto it=profiles.constBegin();it!=profiles.constEnd();++it)
        if(AgentRoles::isWorker(it.key()) && (!snapshot.value("localOnly").toBool() || it.value().toObject()["provider"]=="Locale"))
            workers.append(it.key());
    return workers;
}

bool ProjectPanel::parallelAvailable(bool local,const QStringList &eligibleCoders) const{
    return !local && !snapshot.contains("parentTask") && !snapshot.value("useFlow").toBool() &&
        snapshot.value("slots").toInt(1)>=2 && eligibleCoders.size()+parallelWorkers().size()>=2 &&
        agentToolAllowed("AgentMaster","delegate_parallel");
}

// The tasks the scheduler counts against the slots: a parent waiting for its children does not hold one.
int ProjectPanel::runningTasks() const{
    return int(std::count_if(active.begin(),active.end(),[](const ProjectPanel *worker){return !worker->waitingChildren;}));
}

void ProjectPanel::startParallelDelegation(const QString &actor,const QString &run,const QJsonObject &args,const QString &payload,
                                           const QStringList &eligibleCoders){
    auto *owner=coordinator?coordinator:this;
    const auto list=args.value("assignments").toArray();
    const QString context=payload.section("\n[Manager result]",0,0);
    const auto reject=[&](const QString &reason){
        timeline("task.parallel_rejected",actor,run,{{"reason",reason}});
        dispatch(actor,context+"\n[Manager result] Parallel delegation not sent: "+reason+" Correct it and retry.");
    };
    // Each assignment gets the least busy Coder or Worker, counting the delegations already running in other tasks.
    QHash<QString,int> load;
    for(const auto *worker:owner->active)
        if(worker!=this && !worker->cancelled && worker->delegated)++load[worker->snapshot.value("delegatedAgent").toString()];
    const QStringList workers=parallelWorkers();
    struct Child{QString agent,task;QJsonArray documents;};
    QList<Child> children;
    for(const auto &value:list){
        const auto item=value.toObject();
        const QStringList pool=item.value("agent").toString()=="AgentWorker"?workers:eligibleCoders;
        if(pool.isEmpty()){reject("no "+item.value("agent").toString()+" is available.");return;}
        const auto chosen=*std::min_element(pool.begin(),pool.end(),[&](const QString &left,const QString &right){
            if(load.value(left)!=load.value(right))return load.value(left)<load.value(right);
            if(left.size()!=right.size())return left.size()<right.size();
            return left<right;
        });
        ++load[chosen];
        QJsonArray documents;
        QString error;
        if(!pinDocuments(item.value("documents").toArray(),documents,error)){reject(error);return;}
        children.append({chosen,item.value("task").toString().trimmed(),documents});
    }
    // Budget: the parent's remaining tokens are split in equal shares, one for each child and one kept for the Master.
    QSqlQuery q(db);
    qint64 remaining=0;
    if(sql("SELECT b.budget-COALESCE((SELECT SUM(COALESCE(used,reserved)) FROM runs WHERE task_id=b.task_id "
           "AND provider IS NOT 'Locale' AND agent IS NOT 'CondenserAgent'),0) FROM job_budgets b WHERE b.task_id=?",{taskId},&q) && q.next())
        remaining=q.value(0).toLongLong();
    q.finish();
    const qint64 share=qMax<qint64>(0,remaining/(children.size()+1));
    QJsonArray ids,recipients;
    for(int i=0;i<children.size();++i){
        auto data=snapshot;
        for(const auto key:{"apiAssignment","apiRequest","agentChatHistory","pendingDiaryOutcomes","lastManagerCalls",
                            "deferredCalls","lastContextRuns","pathCorrectionActors","attachmentActor","lastRespondingRun",
                            "parallelChildren","restartGoal","callAction","callId","callArgs","callPrefetch","builtRevision",
                            "reviewRun","approvedRevision","reviewAuthor","reviewSource","reviewGuide","sequenceCondense",
                            "condenserInput","condenserHistoryThrough","inspectorVerdicts","consultationStreak"})
            data.remove(key);
        data["parentTask"]=taskId;
        data["childPosition"]=i+1;
        data["phase"]="start";
        data["delegated"]=true;
        data["assignment"]=children[i].task;
        data["delegatedAgent"]=children[i].agent;
        data["delegatedDocuments"]=children[i].documents;
        data["attemptDelegated"]=true;
        data["reviewRefusals"]=0;
        data["buildFailures"]=0;
        data["buildFailed"]=false;
        if(AgentRoles::isCoder(children[i].agent))data["coderAssignmentId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QString id=owner->queueChildTask(taskId,i+1,children[i].agent,children[i].task,data,share);
        if(id.isEmpty()){blockTask(actor,run,"Could not queue the parallel assignments");return;}
        ids.append(id);
        recipients.append(children[i].agent);
    }
    if(share>0)sql("UPDATE job_budgets SET budget=budget-? WHERE task_id=?",{share*children.size(),taskId});
    snapshot["parallelChildren"]=ids;
    snapshot["attemptDelegated"]=true;
    snapshot["reviewRefusals"]=0;
    snapshot.remove("consultationStreak");
    snapshot["buildFailures"]=0;
    delegated=false;
    waitingChildren=true;
    timeline("task.parallel_started",actor,run,{{"children",ids},{"recipients",recipients},{"budget_each",share}});
    log("AGENTS | AgentMaster -> Manager | task "+taskId+" | "+QString::number(children.size())+" parallel assignments");
    if(!checkpoint("children",actor,payload)){blockTask(actor,run,"Could not save the resume point");return;}
    managerChatEvent(actor,true,"ok");
    QTimer::singleShot(0,owner,[owner]{owner->pump();});
}

// On the coordinator: one child task, queued with its own snapshot, budget and title.
QString ProjectPanel::queueChildTask(const QString &parent,int position,const QString &agent,const QString &task,
                                     const QJsonObject &data,qint64 budgetShare){
    const QString id=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString text=QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
    if(!storeJob(id,text,true) || !db.transaction())return {};
    const QString title=QString("↳ %1 #%2: %3").arg(agent).arg(position).arg(task.section('\n',0,0).left(120));
    if(!sql("INSERT INTO jobs VALUES(?,?,'in coda')",{id,agent}) ||
       !sql("INSERT INTO job_budgets(task_id,budget) VALUES(?,?)",{id,budgetShare}) ||
       !sql("INSERT INTO job_titles(task_id,title) VALUES(?,?)",{id,title}) ||
       !sql("INSERT INTO parallel_children(child,parent,position,agent,task,budget) VALUES(?,?,?,?,?,?)",
            {id,parent,position,agent,task,budgetShare}) ||
       !sql("INSERT INTO task_events(task_id,utc,elapsed_ms,type,actor,details_json) VALUES(?,?,0,'task.queued',?,?)",
            {id,QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),agent,
             QString::fromUtf8(QJsonDocument(QJsonObject{{"parent",parent},{"position",position}}).toJson(QJsonDocument::Compact))}) ||
       !db.commit()){
        db.rollback();return {};
    }
    if(updateTaskTimer)updateTaskTimer(id,true);
    log("Queued | "+agent+" | "+id+" | parallel assignment of "+parent);
    updateJobs();
    return id;
}

// In a child: the delegate is done (or failed) and the result would go to the Master. It is recorded for the parent
// and the child ends.
void ProjectPanel::finishChildTask(const QString &payload){
    const bool ok=!snapshot.value("restartGoal").toBool();
    const QString report=childReport(payload);
    sql("UPDATE parallel_children SET state='done',ok=?,result=? WHERE child=? AND state='pending'",{ok?1:0,report,taskId});
    timeline("task.child_result",snapshot.value("delegatedAgent").toString(),{},{{"ok",ok},{"parent",snapshot.value("parentTask")}});
    if(!ok)taskFailureReason=report.left(2000);
    unlock(ok);
}

// On the coordinator, when a child task has ended in any way: a child that ended without a result (blocked,
// cancelled, failed) is recorded as such, then the parent collects if it is waiting.
void ProjectPanel::childTaskEnded(const QString &parent,const QString &child,const QString &state,const QString &reason){
    sql("UPDATE parallel_children SET state='done',ok=0,result=? WHERE child=? AND state='pending'",
        {QString("The assignment ended without a result (%1)%2").arg(state,reason.isEmpty()?QString("."):": "+reason.left(2000)),child});
    if(auto *waiting=active.value(parent);waiting && waiting->waitingChildren)
        QTimer::singleShot(0,waiting,[waiting]{waiting->collectParallelResults();});
}

// In the parent: when every child has ended, the Master receives all the results; until then the parent waits.
void ProjectPanel::collectParallelResults(){
    if(!waitingChildren || taskId.isEmpty())return;
    if(cancelled){unlock();return;}
    struct Row{QString child,agent,task,result,state;int position=0;bool ok=false;qint64 budget=0;};
    QList<Row> rows;
    QSqlQuery q(db);
    if(!sql("SELECT child,position,agent,task,budget,state,COALESCE(ok,0),result FROM parallel_children WHERE parent=? ORDER BY position",
            {taskId},&q)){blockTask("AgentMaster",{},"Could not read the parallel assignments");return;}
    while(q.next())rows.append({q.value(0).toString(),q.value(2).toString(),q.value(3).toString(),q.value(7).toString(),
                                q.value(5).toString(),q.value(1).toInt(),q.value(6).toBool(),q.value(4).toLongLong()});
    q.finish();
    bool pending=false;
    for(const auto &row:rows){
        if(row.state!="pending")continue;
        pending=true;
        // A child interrupted by a stop of the Manager resumes with its parent.
        QSqlQuery job(db);
        if(sql("SELECT state FROM jobs WHERE id=?",{row.child},&job) && job.next() && job.value(0).toString()=="interrotto"){
            job.finish();
            sql("UPDATE jobs SET state='in coda' WHERE id=? AND state='interrotto'",{row.child});
            auto *owner=coordinator?coordinator:this;
            QTimer::singleShot(0,owner,[owner]{owner->pump();});
        }
    }
    if(pending || rows.isEmpty())return;
    // Unused shares go back to the parent; the files the children wrote become the parent's too.
    auto files=snapshot.value("ownedTaskFiles").toObject();
    auto names=snapshot.value("taskFileNames").toObject();
    int completed=0;
    QStringList sections;
    for(const auto &row:rows){
        if(sql("SELECT COALESCE(SUM(COALESCE(used,reserved)),0) FROM runs WHERE task_id=? AND provider IS NOT 'Locale' "
               "AND agent IS NOT 'CondenserAgent'",{row.child},&q) && q.next()){
            const qint64 unused=row.budget-q.value(0).toLongLong();
            q.finish();
            if(unused>0)sql("UPDATE job_budgets SET budget=budget+? WHERE task_id=?",{unused,taskId});
        }
        q.finish();
        if(sql("SELECT requested,actual FROM task_files WHERE task_id=?",{row.child},&q))
            while(q.next()){
                const QString actual=q.value(1).toString();
                files[actual.toCaseFolded()]=actual;
                names[q.value(0).toString()]=actual;
            }
        q.finish();
        completed+=row.ok;
        sections.append(QString("### %1. %2 (%3)\nAssignment: %4\n%5").arg(row.position).arg(row.agent,
            row.ok?QString("completed"):QString("not completed"),row.task.left(1500),row.result));
    }
    snapshot["ownedTaskFiles"]=files;
    snapshot["taskFileNames"]=names;
    snapshot.remove("parallelChildren");
    if(completed<rows.size())snapshot["restartGoal"]=true;
    waitingChildren=false;
    timeline("task.parallel_finished","AgentMaster",{},{{"children",qint64(rows.size())},{"completed",completed}});
    managerChatEvent("AgentMaster",true,"received");
    dispatch("AgentMaster",QString("[Manager result] Parallel assignments ended: %1 of %2 completed.\n\n").arg(completed).arg(rows.size())+
        sections.join("\n\n")+"\n\nEvaluate the results against the criteria and report any remaining work.");
}
