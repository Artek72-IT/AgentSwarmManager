#include "ProjectPanel.h"

// Capture the role flags and tool permissions when constructing a task configuration.
bool ProjectPanel::taskConfiguration(QJsonObject &data,QString &configError){
    QJsonArray documentExtensions;
    QJsonObject agentToolOptions;
    if(!loadProjectDocumentExtensions(documentExtensions,configError) || !loadAgentToolOptions(agentToolOptions,configError))return false;
    QSqlQuery rows(db);
    if(!sql("SELECT agents.id,provider,model,effort,web_access.enabled,web_access.domain,agent_cloud_memory.mode,agent_prompt_cache.enabled,agent_cloud_output.max_tokens,agent_cloud_context.max_tokens "
            "FROM agents LEFT JOIN agent_effort USING(id) LEFT JOIN web_access USING(id) "
            "LEFT JOIN agent_cloud_memory USING(id) LEFT JOIN agent_prompt_cache USING(id) LEFT JOIN agent_cloud_output USING(id) "
            "LEFT JOIN agent_cloud_context USING(id) "
            "WHERE agents.id<>'AgentManager'",{},&rows)) return false;
    QJsonObject profiles;
    while(rows.next()){
        QString actor=rows.value(0).toString(), text;
        const QString provider=rows.value(1).toString();
        if((actor=="AgentInspector" && !enableInspector->isChecked()) ||
           (actor.startsWith("AgentCoder") && !enableCoder->isChecked()))continue;
        if(!privateText(actor,text,false))return false;
        profiles.insert(actor,QJsonObject{{"md",text},{"provider",provider},
            {"model",rows.value(2).toString()},{"effort",rows.value(3).toString()},
            {"webEnabled",rows.value(4).toBool()},{"webDomain",rows.value(5).toString()},
            {"cloudTurnMemory",rows.value(6).isNull()?-1:rows.value(6).toInt()},
            {"promptCacheAffinity",rows.value(7).toBool()},
            {"maxOutputTokens",rows.value(8).isNull()?defaultCloudOutputTokens(actor,provider):rows.value(8).toInt()},
            {"contextTokens",rows.value(9).isNull()?defaultCloudContextTokens:rows.value(9).toInt()}});
    }
    data=QJsonObject{{"profiles",profiles},{"phase","start"},{"port",port->value()},{"localOnly",localOnly->isChecked()},
        {"web",web->isChecked()},{"resource",resource->text()},{"agentWeb",agentWeb->isChecked()},{"domain",allowedSite->text()}};
    data["slots"]=slotLimit->value();   // delegate_parallel needs at least two
    data["wheels"]=wheelDirectory;
    data["documentExtensions"]=documentExtensions;
    data["agentToolOptions"]=agentToolOptions;
    data["decisionConfiguration"]=decisionConfiguration();
    QJsonArray decisionProfiles;
    if(!loadDecisionProfiles(decisionProfiles,configError))return false;
    data["decisionProfiles"]=decisionProfiles;
    WikiSettings wikiSettings;
    if(!loadWikiSettings(wikiSettings)){
        configError="Could not read the project Wiki settings.";
        return false;
    }
    data["wikiSettings"]=wikiSettings.toJson();
    data["reviewThreshold"]=reviewThreshold->value();
    data["reviewLimit"]=reviewLimit->value();
    data["aliasLength"]=aliasLength->value();
    data["useCondenser"]=useCondenser->isChecked();
    data["useFlow"]=useFlow->isChecked();
    data["flowApproval"]=useFlowApproval->isChecked();
    data["condenserTriggerTokens"]=condenserTriggerTokens->value();
    data["condenserSummaryTokens"]=condenserSummaryTokens->value();
    data["reviewHtml"]=reviewHtml->isChecked();
    data["inspectorEnabled"]=enableInspector->isChecked();
    data["coderEnabled"]=enableCoder->isChecked();
    data["pauseManagerRequests"]=pauseManagerRequests->isChecked();
    data["useMarkdownMemory"]=useMarkdownMemory->isChecked();
    data["masterLimit"]=masterLimit->value();
    return true;
}

void ProjectPanel::enqueue(){
    if(documentImport){
        QMessageBox::information(this,"Project documents","Wait for the current document import to finish.");return;
    }
    if(!save())return;
    followLocalModel();
    QJsonObject data;
    QString configError;
    if(!prepareMasterJob(data,configError)){
        if(!configError.isEmpty()){
            log(configError);
            QMessageBox::warning(this,"Project configuration",configError);
        }
        return;
    }
    queueProjectJob("AgentMaster",data);
}

bool ProjectPanel::prepareMasterJob(QJsonObject &data,QString &configError){
    if(!taskConfiguration(data,configError))return false;
    const auto master=data.value("profiles").toObject().value("AgentMaster").toObject();
    const QString masterProvider=master.value("provider").toString();
    if((masterProvider=="OpenAI" || masterProvider=="DeepSeek" || masterProvider=="Claude") && master.value("model").toString().trimmed().isEmpty()){
        configError="Select a "+masterProvider+" model on the AgentMaster tab before submitting the task.";
        return false;
    }
    auto profiles=data.value("profiles").toObject();
    for(auto it=profiles.begin();it!=profiles.end();++it){
        auto profile=it.value().toObject();
        profile["md"]=initialAgentMarkdown(it.key(),data);
        it.value()=profile;
    }
    data["profiles"]=profiles;
    QStringList indexedDocuments;
    if(!indexedProjectDocuments(indexedDocuments)){
        configError="Could not read the project document index.";
        return false;
    }
    data["projectDocumentIndex"]=QJsonArray::fromStringList(indexedDocuments);
    return true;
}

// Persist the task snapshot before recording the queue row and its budget. API tests also record their submission metadata.
namespace{
// A short title people can recognise a task by in lists: the recurring task's name, otherwise the first line of the
// assignment (Markdown marks removed), at most 90 characters. Empty when there is nothing to show.
QString taskTitle(const QString &role,const QJsonObject &data){
    const QString recurring=data.value("recurringTask").toObject().value("name").toString().simplified();
    if(!recurring.isEmpty())return recurring.left(90);
    QString text=data.value("apiAssignment").toString();
    if(role=="AgentWiki")text=data.value("wikiResearch").toString();
    if(text.isEmpty() && role=="AgentMaster"){
        const QString master=data.value("profiles").toObject().value("AgentMaster").toObject().value("md").toString();
        static const QRegularExpression section(R"((?m)^## Project assignment[ \t]*\r?$([\s\S]*?)(?=^#{1,2}[ \t]|\z))");
        text=section.match(master).captured(1);
    }
    static const QRegularExpression marks(R"(^(?:[#>*\-\s]+|\d+[.)]\s+)+|[*_`]+)");
    for(const auto &line:text.split('\n')){
        QString shown=line;
        shown.remove(marks);
        shown=shown.simplified();
        if(shown.isEmpty())continue;
        if(shown.size()>90)shown=shown.left(89).trimmed()+QChar(0x2026);
        return role=="AgentWiki"?"Wiki: "+shown:shown;
    }
    return role=="AgentWiki"?QString("Wiki"):QString();
}
}

bool ProjectPanel::queueProjectJob(const QString &jobRole,QJsonObject data,int tokenBudget,QString *queuedId){
    const QString id=QUuid::createUuid().toString(QUuid::WithoutBraces);
    const bool apiTest=data.contains("apiAssignment");
    const auto request=data.value("apiRequest").toObject();
    const int effectiveBudget=tokenBudget>0?tokenBudget:budget->value();
    if(apiTest && !saveApiTaskMarkdown(id,"Task.md",data["apiAssignment"].toString()))return false;
    QString text=QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
    if(!storeJob(id,text,true) || !db.transaction())return false;
    if(!sql("INSERT INTO jobs VALUES(?,?,'in coda')",{id,jobRole}) ||
       (apiTest && (!sql("INSERT INTO api_test_runs VALUES(?)",{id}) || !recordApiExperiment(id,data,effectiveBudget))) ||
       (apiTest && !sql("INSERT INTO task_events(task_id,utc,elapsed_ms,type,actor,details_json) "
                        "VALUES(?,?,0,'task.queued',?,'{}')",
                        {id,QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),jobRole})) ||
       (!request.isEmpty() && !sql("INSERT INTO api_test_requests(request_id,fingerprint,task_id) VALUES(?,?,?)",
                                   {request.value("id").toString(),request.value("fingerprint").toString(),id})) ||
       !sql("INSERT INTO job_budgets(task_id,budget) VALUES(?,?)",{id,effectiveBudget}) ||
       !sql("INSERT INTO job_titles(task_id,title) VALUES(?,?)",{id,taskTitle(jobRole,data)}) || !db.commit()){
        db.rollback();return false;
    }
    output->clear();
    taskOutcome->hide();
    if(updateTaskTimer)updateTaskTimer(id,true);
    if(jobRole=="AgentMaster")web->setChecked(false);

    log("Queued | "+jobRole+" | "+id);
    if(jobRole=="AgentWiki"){
        beginWorkflowProgress("wiki","Wiki","Wiki update queued");
        updateWorkflowProgress("wiki","Wiki update queued",0,data["wikiPending"].toArray().size());
    }

    updateJobs();
    jobs->setCurrentIndex(jobs->findData(id));
    if(queuedId)*queuedId=id;
    pump();
    return true;
}

// Persist the continuation and the review state together. Both are required when resuming an approved build.
bool ProjectPanel::checkpoint(QString phase,QString actor,QString payload){
    snapshot.insert("phase",phase);
    snapshot.insert("actor",actor);
    snapshot.insert("payload",payload);
    snapshot.insert("attachment",attachment);
    snapshot.insert("delegated",delegated);
    snapshot.insert("assignment",assignment);
    snapshot.insert("reviewRun",reviewRun);
    snapshot.insert("approvedRevision",approvedRevision);
    snapshot.insert("reviewAuthor",reviewAuthor);
    snapshot.insert("reviewSource",reviewSource);
    snapshot.insert("reviewGuide",reviewGuide);
    snapshot.insert("buildFailed",buildFailed);
    if(phase!="call")
        for(const auto key:{"callAction","callId","callArgs","callPrefetch"})snapshot.remove(key);
    if(phase!="built")snapshot.remove("builtRevision");
    QString text=QString::fromUtf8(QJsonDocument(snapshot).toJson(QJsonDocument::Compact));
    return storeJob(taskId,text,true);
}

// Keep a call the model has already sent, with the state the Manager reached before running it: a resume runs the
// call again instead of asking the model for a new response (roadmap P1).
bool ProjectPanel::checkpointCall(const QString &actor,const QString &payload,const QString &action,const QString &id,
                                  const QJsonObject &args,const QStringList &prefetchOperations){
    snapshot["callAction"]=action;
    snapshot["callId"]=id;
    snapshot["callArgs"]=args;
    snapshot["callPrefetch"]=QJsonArray::fromStringList(prefetchOperations);
    return checkpoint("call",actor,payload);
}

// Effects on disk that a resumed call must not repeat, keyed by the call that made them.
bool ProjectPanel::taskEffect(const QString &effect,QJsonObject &result){
    QSqlQuery row(db);
    if(!sql("SELECT result FROM task_effects WHERE task_id=? AND effect=?",{taskId,effect},&row) || !row.next())return false;
    result=QJsonDocument::fromJson(row.value(0).toString().toUtf8()).object();
    return true;
}

bool ProjectPanel::recordTaskEffect(const QString &effect,const QJsonObject &result){
    return sql("INSERT OR REPLACE INTO task_effects(task_id,effect,result) VALUES(?,?,?)",
               {taskId,effect,QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact))});
}

void ProjectPanel::updateJobs(){
    const QSignalBlocker blocker(jobs);
    const QString selected=jobs->currentData().toString();
    QSqlQuery rows(db);
    if(!sql("SELECT id,actor,state FROM jobs ORDER BY rowid DESC",{},&rows))return;
    jobs->clear();
    while(rows.next()){
        const QString id=rows.value(0).toString();
        const auto worker=active.value(id);
        const bool paused=worker && bool(worker->pausedRequest);
        const QString status=paused?"Paused":displayTaskState(rows.value(2).toString());
        const QString actor=paused?worker->pausedActor:rows.value(1).toString();
        jobs->addItem(status+" | "+actor+" | "+id,id);
    }
    int index=jobs->findData(selected);
    if(index>=0)jobs->setCurrentIndex(index);
    open->setEnabled(active.isEmpty() && !documentImport);
    refresh();
}

void ProjectPanel::handleManagerRequest(const QString &actor,const QString &run,const QString &preview,std::function<void()> execute){
    if(!coordinator || !snapshot["pauseManagerRequests"].toBool()){
        execute();
        return;
    }
    pausedActor=actor;
    pausedRun=run;
    pausedRequest=std::move(execute);
    timeline("manager.request_paused",actor,run);
    const QString header=actor+" -> Manager | task "+taskId+" | Paused before executing";
    log("AGENTS | "+header+"\n"+preview);
    if(coordinator->showLocalOutput)coordinator->showLocalOutput(actor,header,"Tool",preview);
    if(coordinator->showActivity)coordinator->showActivity(taskId,actor,"Paused");
    coordinator->updateJobs();
}

void ProjectPanel::continueManagerRequest(){
    continueManagerRequestFor(jobs->currentData().toString());
}

void ProjectPanel::continueManagerRequestFor(const QString &id){
    const auto worker=active.value(id);
    if(!worker || !worker->pausedRequest)return;
    auto execute=std::move(worker->pausedRequest);
    worker->pausedRequest={};
    const QString actor=std::exchange(worker->pausedActor,QString());
    worker->timeline("manager.request_continued",actor,std::exchange(worker->pausedRun,QString()));
    if(showActivity)showActivity(worker->taskId,actor,"Manager");
    updateJobs();
    execute();
}

// Claim queued tasks in order up to the slot limit. Each worker shares the project database and owns its task state.
void ProjectPanel::pump(){
    if(documentImport || localModelPending())return;  // setLocalModel calls again when the local model is ready or failed
    while(db.isOpen() && runningTasks()<slotLimit->value()){
        QSqlQuery row(db);
        if(!sql("SELECT id,actor FROM jobs WHERE state='in coda' ORDER BY rowid LIMIT 1",{},&row) || !row.next())break;
        QString id=row.value(0).toString(), role=row.value(1).toString(), text;
        row.finish();
        if(role=="AgentManager"){
            if(!sql("UPDATE jobs SET state='bloccato' WHERE id=?",{id}))break;
            if(updateTaskTimer)updateTaskTimer(id,false);
            log("This task uses a retired role. Submit a new task from Master | "+id);
            updateJobs();continue;
        }
        if(!storeJob(id,text,false)){
            if(!sql("UPDATE jobs SET state='fallito' WHERE id=?",{id}))break;
            saveApiTaskResult(id);
            if(updateTaskTimer)updateTaskTimer(id,false);
            updateJobs();continue;
        }
        const auto jobSnapshot=QJsonDocument::fromJson(text.toUtf8()).object();
        const QString phase=jobSnapshot.value("phase").toString();
        if(resetProjectLog && !resetProjectLog()){
            sql("UPDATE jobs SET state=? WHERE id=?",{phase=="start"?"fallito":"interrotto",id});
            saveApiTaskResult(id);
            if(updateTaskTimer)updateTaskTimer(id,false);
            updateJobs();
            break;
        }
        if(!sql("UPDATE jobs SET state='attivo' WHERE id=?",{id}))break;
        auto worker=new ProjectPanel(log);
        worker->setParent(this);
        worker->hide();
        worker->coordinator=this;
        worker->db=db;
        worker->taskId=id;
        worker->current=role;
        worker->snapshot=jobSnapshot;
        if(role=="AgentWiki"){
            if(!workflowProgress.contains("wiki"))beginWorkflowProgress("wiki","Wiki","Starting Wiki update");
            updateWorkflowProgress("wiki",phase=="start"?"Starting Wiki update":"Resuming Wiki update",
                                   jobSnapshot["wikiPosition"].toInt(),jobSnapshot["wikiPending"].toArray().size());
        }
        if(!worker->snapshot.contains("masterLimit")){
            // Older checkpoints stored review events but no per-assignment counters.
            QSqlQuery counts(db);
            if(!sql("SELECT COUNT(*),COALESCE(MAX(seq),0) FROM task_events WHERE task_id=? AND type='task.delegated'",{id},&counts) || !counts.next()){
                worker->unlock();continue;
            }
            const int delegations=counts.value(0).toInt();
            const auto lastDelegation=counts.value(1);
            counts.finish();
            if(!sql("SELECT COUNT(*) FROM task_events WHERE task_id=? AND seq>? AND type='review.revision_requested'",{id,lastDelegation},&counts) || !counts.next()){
                worker->unlock();continue;
            }
            worker->snapshot["masterLimit"]=masterLimit->value();
            worker->snapshot["reviewLimit"]=reviewLimit->value();
            worker->snapshot["masterAttempts"]=delegations;
            worker->snapshot["attemptDelegated"]=delegations>0;
            worker->snapshot["reviewRefusals"]=counts.value(0).toInt();
        }
        const auto &s=worker->snapshot;
        worker->agent->addItems(s.value("profiles").toObject().keys());
        worker->port->setValue(s.value("port").toInt());
        worker->localOnly->setChecked(s.value("localOnly").toBool());
        worker->web->setChecked(s.value("web").toBool());
        worker->resource->setText(s.value("resource").toString());
        worker->agentWeb->setChecked(s.value("agentWeb").toBool());
        worker->allowedSite->setText(s.value("domain").toString());
        active.insert(id,worker);
        scheduleTokenStatus();
        updateJobs();
        if(phase=="start" && worker->snapshot.contains("parentTask")){
            // A parallel assignment of another task (ParallelTasks.cpp): it starts with its delegate.
            worker->taskClock.start();
            worker->timeline("task.started",role,{},{{"parent",worker->snapshot.value("parentTask")}});
            worker->delegated=true;
            worker->assignment=s.value("assignment").toString();
            worker->dispatch(role,worker->assignment);
            continue;
        }
        if(phase=="start"){
            if(role=="AgentWiki"){
                worker->taskClock.start();
                worker->timeline("task.started",role);
                if(worker->snapshot.contains("wikiResearch"))worker->startWikiResearch();
                else worker->continueWiki();
            }else{
                worker->current="AgentMaster";
                worker->send();
            }
            continue;
        }
        worker->taskClock.start();
        worker->timeline("task.resumed",role);
        {
            // The files the task wrote before the stop are its own, even those written after the last checkpoint.
            QSqlQuery owned(db);
            if(sql("SELECT requested,actual FROM task_files WHERE task_id=?",{id},&owned)){
                auto files=worker->snapshot.value("ownedTaskFiles").toObject();
                auto names=worker->snapshot.value("taskFileNames").toObject();
                while(owned.next()){
                    const QString actual=owned.value(1).toString();
                    files[actual.toCaseFolded()]=actual;
                    names[owned.value(0).toString()]=actual;
                }
                worker->snapshot["ownedTaskFiles"]=files;
                worker->snapshot["taskFileNames"]=names;
            }
            // Working folders of tool runs interrupted by the stop.
            const QDir build(QFileInfo(db.databaseName()).absolutePath()+"/asm-build/"+id);
            for(const auto &folder:build.entryInfoList({"run-*"},QDir::Dirs|QDir::NoDotAndDotDot|QDir::Hidden))
                if(!folder.isSymLink())QDir(folder.absoluteFilePath()).removeRecursively();
        }
        worker->attachment=s.value("attachment").toString();
        worker->delegated=s.value("delegated").toBool();
        worker->assignment=s.value("assignment").toString();
        worker->reviewRun=s.value("reviewRun").toString();
        worker->approvedRevision=s.value("approvedRevision").toString();
        worker->reviewAuthor=s.value("reviewAuthor").toString();
        worker->reviewSource=s.value("reviewSource").toString();
        worker->reviewGuide=s.value("reviewGuide").toString();
        worker->buildFailed=s.value("buildFailed").toBool();
        QString actor=s.value("actor").toString(), payload=s.value("payload").toString();
        if(phase=="api" || phase=="web")
            payload.replace("\n[Esito Manager]","\n[Manager result]");
        if(phase=="children"){worker->waitingChildren=true;worker->collectParallelResults();}
        else if(phase=="api")worker->dispatch(actor,payload);
        else if(phase=="call"){
            QStringList prefetch;
            for(const auto &operation:s.value("callPrefetch").toArray())prefetch.append(operation.toString());
            worker->localTool(s.value("callAction").toString(),actor,s.value("callId").toString(),
                              s.value("callArgs").toObject(),payload,nullptr,prefetch);
        }
        else if(phase=="built" && !worker->reviewRun.isEmpty() && s.value("builtRevision").toString()==worker->reviewRun &&
                worker->approvedRevision==worker->reviewRun)
            // Compiled and published before the stop: continue with the launch or the report, without compiling again.
            worker->buildFinished(worker->reviewRun,0,true,s.contains("launchSubmittedScript")
                ?QString("Executable ready for execution"):QString("Use list_tools and run_tool with the executable name"));
        else if(phase=="web")worker->fetchPage(QUrl(s.value("url").toString()),actor,payload,worker->attachment);
        else if(phase=="build" && !worker->approvedRevision.isEmpty() && worker->approvedRevision==worker->reviewRun && payload==worker->reviewSource)
            worker->compileSource(worker->reviewRun,payload);
        else worker->unlock();
    }
}

void ProjectPanel::cancelJob(){
    cancelJobById(jobs->currentData().toString());
}

// Cancel the active operation first. The worker's completion path reports the final state.
void ProjectPanel::cancelJobById(const QString &id){
    if(auto worker=active.value(id)){
        worker->cancelled=true;
        worker->timeline("task.cancel_requested",worker->current);
        if(worker->waitingChildren){
            // Waiting for parallel assignments: they are cancelled with it.
            QSqlQuery children(db);
            QStringList ids;
            if(sql("SELECT child FROM parallel_children WHERE parent=? AND state='pending'",{id},&children))
                while(children.next())ids.append(children.value(0).toString());
            children.finish();
            for(const auto &child:ids)cancelJobById(child);
            worker->unlock();
        }else if(worker->pausedRequest){
            worker->pausedRequest={};
            worker->unlock();
        }else if(worker->pendingProcess && worker->pendingProcess->state()!=QProcess::NotRunning) worker->pendingProcess->kill();
        else if(worker->pendingReply && !worker->pendingReply->isFinished()) worker->pendingReply->abort();
        return;
    }
    QSqlQuery changed(db);
    if(sql("UPDATE jobs SET state='annullato' WHERE id=? AND state IN ('in coda','interrotto')",{id},&changed) && changed.numRowsAffected()==1){
        changed.finish();
        sql("INSERT INTO task_events(task_id,utc,elapsed_ms,type,actor,details_json) "
            "SELECT id,?,0,'task.canceled',actor,'{}' FROM jobs WHERE id=?",
            {QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),id});
        saveApiTaskResult(id);
        if(updateTaskTimer)updateTaskTimer(id,false);
        QSqlQuery role(db);
        if(sql("SELECT actor FROM jobs WHERE id=?",{id},&role) && role.next() && role.value(0)=="AgentWiki")
            finishWorkflowProgress("wiki","Wiki update canceled.");
        log("Task canceled | "+id);updateJobs();
    }
}

void ProjectPanel::resumeJob(){
    QString id=jobs->currentData().toString();
    QSqlQuery row(db);
    if(!sql("SELECT state FROM jobs WHERE id=?",{id},&row) || !row.next() || row.value(0)!="interrotto")return;
    row.finish();
    if(QMessageBox::question(this,"Resume task","Repeat the interrupted step? An API request may already have been charged.",QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
    resumeJobById(id);
}

// Requeue an interrupted task from its last checkpoint. The caller has already asked for confirmation.
bool ProjectPanel::resumeJobById(const QString &id){
    QSqlQuery changed(db);
    if(!sql("UPDATE jobs SET state='in coda' WHERE id=? AND state='interrotto'",{id},&changed) || changed.numRowsAffected()!=1)
        return false;
    changed.finish();
    log("Resume authorized | "+id);updateJobs();pump();
    return true;
}

