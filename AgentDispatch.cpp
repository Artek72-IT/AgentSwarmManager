// One agent turn: the request to the model (dispatch) and the handling of its answer.
#include "AgentDispatchShared.h"

void ProjectPanel::send(){
    if(busy) return;
    taskClock.start(); buildFailed=false;
    timeline("task.started",current);
    reviewSource.clear();
    reviewRun.clear();
    reviewAuthor.clear();
    assignment.clear();
    delegated = false;
    attachment.clear();

    if(!web->isChecked()){ dispatch(current,{}); return; }
    QUrl url(resource->text().trimmed(),QUrl::StrictMode);
    if(!url.isValid() || url.scheme()!="https" || url.host().isEmpty() || !url.userInfo().isEmpty()){
        log("Web resource: enter a valid HTTPS URL"); unlock(); return;
    }
    web->setChecked(false);
    fetchPage(url,current,{},{});
}

void ProjectPanel::fetchPage(QUrl url, QString actor, QString payload, QString previous){
    snapshot.insert("url",url.toString()); attachment=previous;
    if(!checkpoint("web",actor,payload)){unlock();return;}
    busy=true;
    lockInputs(true);
    QNetworkRequest request(url);
    request.setTransferTimeout(30000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    const auto pageId=QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto start=taskClock.elapsed();
    timeline("web.started",actor,pageId,{{"host",url.host()}});
    auto reply=net.get(request); pendingReply=reply;
    log("Requesting web document | "+url.host()+" | "+actor);
    constexpr int limit=65536;
    reply->setReadBufferSize(limit+1);
    connect(reply,&QNetworkReply::readyRead,this,[reply]{ if(reply->bytesAvailable()>65536) reply->abort(); });
    connect(reply,&QNetworkReply::finished,this,[this,reply,actor,payload,previous,pageId,start]{
        const auto mime=reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
        const auto bytes=reply->readAll();
        const bool ok=reply->error()==QNetworkReply::NoError &&
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==200 &&
            mime.startsWith("text/") && !bytes.isEmpty() && bytes.size()<=65536;
        reply->deleteLater();
        timeline("web.finished",actor,pageId,{{"ok",ok},{"duration_ms",taskClock.elapsed()-start},{"bytes",bytes.size()},{"http",reply->attribute(QNetworkRequest::HttpStatusCodeAttribute)}});
        if(!ok){
            log("Could not retrieve the web document");
            if(cancelled || snapshot.value("pendingDiaryOutcomes").toObject().value(actor)!="read_page"){
                unlock();return;
            }
            dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] read_page failed | Could not retrieve the web document.");
            return;
        }
        snapshot["attachmentActor"]=actor;
        log("Retrieved web document | "+QString::number(bytes.size())+" bytes | "+actor);
        if(snapshot.value("pendingDiaryOutcomes").toObject().value(actor)=="read_page"){
            attachment=previous;
            dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] read_page "+reply->url().toString()+"\n"+QString::fromUtf8(bytes));
        }else{
            attachment=previous+"\n"+QString::fromUtf8(bytes);
            dispatch(actor,payload);
        }
        attachment.clear();
    });
}

QString ProjectPanel::selectCoder(const QStringList &eligibleCoders) const{
    const auto *owner=coordinator?coordinator:this;
    QHash<QString,int> assignments;
    for(const auto *worker:owner->active){
        if(worker!=this && !worker->cancelled && worker->delegated)
            ++assignments[worker->snapshot.value("delegatedAgent").toString()];
    }
    const auto selected=std::min_element(eligibleCoders.constBegin(),eligibleCoders.constEnd(),[&](const QString &left,const QString &right){
        const int leftCount=assignments.value(left),rightCount=assignments.value(right);
        if(leftCount!=rightCount)return leftCount<rightCount;
        if(left.size()!=right.size())return left.size()<right.size();
        return left<right;
    });
    return selected==eligibleCoders.constEnd()?QString():*selected;
}

// Build and send one role's turn. The current role, project permissions and tool schemas define the allowed operations.
void ProjectPanel::dispatch(QString actor, QString payload){
    if(cancelled){callSequences.clear();unlock();return;}
    // A parallel assignment ends where a delegation would return to the Master (ParallelTasks.cpp).
    if(actor=="AgentMaster" && snapshot.contains("parentTask") && !markdownPreview){finishChildTask(payload);return;}
    if(continueCallSequence(actor,payload))return;
    if(actor=="AgentMaster" && !markdownPreview &&
       !snapshot["decisionStartupChecked"].toBool() && (snapshot["phase"]=="start" || snapshot["phase"]=="web")){
        snapshot["decisionStartupChecked"]=true;
        if(routeMasterDecision("start",payload))return;
    }
    if(snapshot.value("recallLoop").toString()==actor){
        blockTask(actor,{},"Recall loop: the agent kept recalling the same earlier results instead of producing the result. "
            "Raise its Cloud context tokens so that the results stay in its prompt, or split the assignment.");return;
    }
    if((actor=="AgentInspector" && !snapshot.value("inspectorEnabled").toBool(true)) ||
       (actor.startsWith("AgentCoder") && !snapshot.value("coderEnabled").toBool(true))){
        blockTask(actor,{},"The agent is disabled for this task.");return;
    }
    if(actor=="AgentMaster"){
        const QString marker="\n[Manager result] read_file ";
        const qsizetype start=payload.indexOf(marker);
        if(start>=0){
            const QString path=payload.mid(start+marker.size()).section('\n',0,0).trimmed();
            if(AgentContents::isSourceFile(path) && QFileInfo::exists(QDir(taskDirectory()).filePath(path))){
                payload.truncate(start);
                payload+="\n[Manager result] read_file "+path+"\nTask source is reserved for review. Run the approved tool by name.";
            }
        }
    }
    const auto profiles=snapshot.value("profiles").toObject();
    if(actor=="AgentMaster" && !snapshot["catalogChecked"].toBool()){
        if(testedTools().isEmpty() && privateTools().isEmpty())snapshot["emptyCatalogSeen"]=true;
        snapshot["catalogChecked"]=true;
    }
    // Flow mode: before the Master works, FlowChartAgent writes the project flow (Flow.cpp).
    if(actor=="AgentMaster" && !markdownPreview && flowModeActive() &&
       !snapshot["flowStarted"].toBool()){
        snapshot["flowStarted"]=true;
        startFlow();
        return;
    }
    const bool flowAgent=actor=="FlowChartAgent";
    const bool wiki=actor=="AgentWiki";
    const bool reviewing=actor=="AgentInspector" && !reviewRun.isEmpty();
    if(snapshot.value("localReadActor").toString()!=actor || !payload.contains("\n[Manager result]")){
        snapshot.remove("localReads");
        snapshot.remove("duplicateReadWarnings");
        snapshot["localReadActor"]=actor;
    }
    const auto actorProfile=profiles.value(actor).toObject();
    const bool isolatedReview=reviewing;
    static const QRegularExpression coderId(R"(\AAgentCoder[1-9][0-9]*\z)");
    const bool coder=coderId.match(actor).hasMatch();
    const QString previousAgent=snapshot.value("lastRespondingAgent").toString();
    const bool handoff=(actor=="AgentMaster" || coder) && !previousAgent.isEmpty() && previousAgent!=actor;
    const QString handoffKey=handoff?QString::fromLatin1(QCryptographicHash::hash(
        (snapshot["lastRespondingRun"].toString()+"\n"+actor+"\n"+payload).toUtf8(),QCryptographicHash::Sha256).toHex()):QString();
    const bool condenserEnabled=handoff && snapshot.value("useCondenser").toBool();
    const bool condenserAttempted=handoff && snapshot["condenserHandoffKey"]==handoffKey;
    // The results of several calls past the condenser threshold (CallSequence.cpp) are summarized before the agent sees them.
    const bool condensingResults=!markdownPreview && snapshot.value("sequenceCondense").toObject().value("actor").toString()==actor;
    const QString segment=condensingResults?snapshot.value("sequenceCondense").toObject().value("input").toString():
        condenserEnabled && condenserAttempted && snapshot["condenserHistoryThrough"].toInteger()>0
        ?snapshot["condenserInput"].toString():QString();
    const bool condensing=!segment.isEmpty() || (markdownPreview && actor=="CondenserAgent");
    const QString runActor=condensing?QStringLiteral("CondenserAgent"):actor;
    const auto runProfile=profiles.value(runActor).toObject();
    auto profile=runProfile;
    if((flowAgent || condensing || wiki) && (runProfile["provider"]=="Come Master" ||
       (runProfile["provider"]=="OpenAI" && runProfile["model"].toString().isEmpty())))
        profile=profiles.value("AgentMaster").toObject();
    auto skipAuxiliary=[&](const QString &reason){
        log(runActor+" | "+reason);
        if(markdownPreview)return;
        if(condensing){
            snapshot.remove("condenserInput");
            snapshot.remove("condenserHistoryThrough");
            snapshot.remove("sequenceCondense");
        }
        else if(actor=="AgentInspector" && snapshot["reviewLanguage"]=="html"){assignmentFailed(actor,{},reason);return;}
        else {blockTask(actor,{},reason);return;}
        dispatch(actor,payload);
    };
    const bool projectMarkdownMemory=snapshot.value("useMarkdownMemory").toBool(true);
    const bool cloudRole=actorProfile.value("provider")!="Locale";
    const int cloudMemory=cloudRole?actorProfile.value("cloudTurnMemory").toInt(-1):-1;
    // FlowChartAgent answers one request at a time: each request carries everything it needs, retries included.
    const bool memory=!isolatedReview && !flowAgent && (wiki || (cloudMemory<0?projectMarkdownMemory:cloudMemory==1));
    const bool actionDiaryEnabled=memory && !wiki;
    const bool reviewMemory=isolatedReview && cloudMemory==1;
    agentWeb->setChecked(!isolatedReview && !wiki && actorProfile.value("webEnabled").toBool(snapshot.value("agentWeb").toBool()));
    allowedSite->setText(actorProfile.value("webDomain").toString(snapshot.value("domain").toString()));
    if(!markdownPreview && !checkpoint("api",actor,payload)){unlock();return;}
    // The next phases (turnModel, turnTools, turnContext, turnSend) share what this turn decides.
    TurnPlan t;
    t.actor=actor;
    t.payload=payload;
    t.actorProfile=actorProfile;
    t.isolatedReview=isolatedReview;
    t.coder=coder;
    t.handoff=handoff;
    t.condensing=condensing;
    t.runProfile=runProfile;
    t.profile=profile;
    t.skipAuxiliary=skipAuxiliary;
    t.memory=memory;
    t.actionDiaryEnabled=actionDiaryEnabled;
    t.profiles=profiles;
    t.flowAgent=flowAgent;
    t.wiki=wiki;
    t.coderId=coderId;
    t.projectMarkdownMemory=projectMarkdownMemory;
    t.previousAgent=previousAgent;
    t.handoffKey=handoffKey;
    t.condenserEnabled=condenserEnabled;
    t.condenserAttempted=condenserAttempted;
    t.segment=segment;
    t.runActor=runActor;
    t.reviewMemory=reviewMemory;
    if(!turnModel(t) || !turnTools(t) || !turnContext(t))return;
    turnSend(t);
}

// Phase 2 of an agent turn: provider, model, key, saved prompt and the memory files of the turn.
bool ProjectPanel::turnModel(TurnPlan &t){
    // What earlier phases decided, under the names dispatch gave it.
    auto &actor=t.actor;
    auto &payload=t.payload;
    auto &actorProfile=t.actorProfile;
    auto &isolatedReview=t.isolatedReview;
    auto &coder=t.coder;
    auto &handoff=t.handoff;
    auto &condensing=t.condensing;
    auto &runProfile=t.runProfile;
    auto &profile=t.profile;
    auto &skipAuxiliary=t.skipAuxiliary;
    auto &memory=t.memory;
    auto &actionDiaryEnabled=t.actionDiaryEnabled;
    QString privateMd=actorProfile.value("md").toString(),service=profile.value("provider").toString(),modelId=profile.value("model").toString();
    const bool hasWiki=wikiPublishedPaths().size()>1,hasCoder=snapshot.value("coderEnabled").toBool(true);
    privateMd=availableGuidance(privateMd,hasWiki,hasCoder);
    const auto savedPrompt=agentPromptMessages(condensing?availableGuidance(runProfile.value("md").toString(),hasWiki,hasCoder):privateMd);
    const bool local=service=="Locale";
    if(local){
        const QString explicitModel=snapshot.value("apiLocalModel").toString();
        if(!explicitModel.isEmpty())modelId=explicitModel;
        else{
            const QString path=QSettings("AgentSwarmManager","Locale").value("modelPath").toString();
            if(!path.isEmpty())modelId=QFileInfo(path).completeBaseName();
        }
    }
    QString memoryMd;
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    const bool localMaster=memory && local && actor=="AgentMaster" && !condensing;
    const QString diary=actionDiary(root,taskId,actor,localMaster,coder?snapshot["coderAssignmentId"].toString():QString());
    const qsizetype split=isolatedReview?-1:payload.indexOf("\n[Manager result]",
        coder && delegated && payload.startsWith(assignment)?assignment.size():0);
    const QString assignmentText=split<0?payload:payload.left(split);
    const QString currentResult=split<0?QString():payload.mid(split+1);
    const QString lastCall=!handoff && !currentResult.isEmpty()
        ?snapshot.value("lastManagerCalls").toObject().value(actor).toString():QString();
    const QString contextAssignment=coder?snapshot["coderAssignmentId"].toString(QStringLiteral("")):QStringLiteral("");
    qint64 currentStep=0;
    bool currentStepArchived=false;
    if(!isolatedReview && !currentResult.isEmpty()){
        const auto call=snapshot.value("lastContextRuns").toObject().value(actor).toObject();
        const QString run=call.value("id").toString();
        if(!run.isEmpty()){
            currentStep=actionStep(actor,run);
        }
        if(memory && currentStep){
            if(!sql("UPDATE context_steps SET result=? WHERE step=? AND result=''",{currentResult,currentStep})){
                blockTask(actor,{},"Exchange history unavailable");return false;
            }
            currentStepArchived=true;
        }
    }
    auto pendingOutcomes=snapshot.value("pendingDiaryOutcomes").toObject();
    if(actionDiaryEnabled && pendingOutcomes.contains(actor) && !currentResult.isEmpty()){
        constexpr qsizetype markerLength=sizeof("[Manager result] ")-1;
        QString outcome=currentResult.mid(markerLength).simplified();
        if(outcome.size()>320)outcome=outcome.left(319)+QChar(0x2026);
        const QString target=actionDiary(root,taskId,actor,actor=="AgentMaster" && local,
            coder?snapshot["coderAssignmentId"].toString():QString());
        if(!appendAction(target,outcome,true)){blockTask(actor,{},"Could not save the result to the action log");return false;}
        pendingOutcomes.remove(actor);
        snapshot["pendingDiaryOutcomes"]=pendingOutcomes;
        if(!checkpoint("api",actor,payload)){unlock();return false;}
    }
    const QString projectMemory=root+"/PrivateJobs/"+taskId+"/AgentMaster.stato.md";
    if(localMaster){
        QFile projectFile(projectMemory);
        if(projectFile.exists()){
            if(!projectFile.open(QIODevice::ReadOnly)){blockTask(actor,{},"Could not read project memory");return false;}
            memoryMd+="\n\n"+QString::fromUtf8(projectFile.readAll());
        }
        QFile memory(QFileInfo(db.databaseName()).absolutePath()+"/PrivateJobs/"+taskId+"/AgentMaster.md");
        if(memory.exists()){
            if(!memory.open(QIODevice::ReadOnly)){blockTask(actor,{},"Could not read Master memory");return false;}
            memoryMd+="\nDelegation notes for this task:\n"+QString::fromUtf8(memory.readAll());
        }
    }
    const bool openai=service=="OpenAI";
    const bool plus=service=="ChatGPT Plus";
    const bool deepseek=service=="DeepSeek";
    const bool claude=service=="Claude";
    if(!markdownPreview && ((!local && !openai && !plus && !deepseek && !claude) || (localOnly->isChecked() && !local))){
        skipAuxiliary("Provider incompatible with the configuration | "+service);return false;
    }
    if(!markdownPreview && local && !modelId.isEmpty() && !localModelIds.contains(modelId)){
        QNetworkRequest list(QUrl(QString("http://127.0.0.1:%1/v1/models").arg(testLocalPort()?testLocalPort():port->value())));
        list.setTransferTimeout(15000);
        list.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        auto reply=loopback.get(list);
        pendingReply=reply;
        connect(reply,&QNetworkReply::finished,this,[this,reply,actor,payload,modelId]{
            reply->deleteLater();
            if(cancelled){unlock();return;}
            auto doc=QJsonDocument::fromJson(reply->readAll()).object();
            QStringList names,matches;
            for(const auto &entry:doc.value("data").toArray()){
                auto name=entry.toObject().value("id").toString();
                if(name.isEmpty())continue;
                names.append(name);
                if(name.compare(modelId,Qt::CaseInsensitive)==0 ||
                   name.compare(modelId+"-GGUF",Qt::CaseInsensitive)==0)matches.append(name);
            }
            QString resolved=modelId;
            if(reply->error()==QNetworkReply::NoError && !names.isEmpty() && !names.contains(modelId)){
                if(matches.size()==1)resolved=matches.first();
                else if(matches.size()>1){
                    assignmentFailed(actor,{},"Ambiguous model: "+modelId+" | Available IDs: "+matches.join(", "));return;
                }
                // The server may accept an alias absent from its model list.
            }
            if(resolved!=modelId)log("AGENTS | Manager | Local model "+modelId+" -> "+resolved);
            localModelIds.insert(modelId,resolved);
            dispatch(actor,payload);
        });
        return false;
    }
    if(local)modelId=localModelIds.value(modelId,modelId);
    if(privateMd.trimmed().isEmpty()){
        skipAuxiliary("Enter the Markdown instructions for "+actor);return false;
    }
    QByteArray key;
    if(!markdownPreview && !local){
        QJsonObject record;
        if(!credentials(service,record)){skipAuxiliary("Credentials unavailable");return false;}
        if(plus){
            key=record.value("access_token").toString().toUtf8();
            if(key.isEmpty()){skipAuxiliary("Connect your subscription using Continue with ChatGPT");return false;}
            if(record.value("expires").toInteger()<=QDateTime::currentSecsSinceEpoch()+30){plusRefresh(actor,payload);return false;}
            const auto models=record.value("models").toArray();
            if(modelId.trimmed().isEmpty() && !models.isEmpty())
                modelId=models.first().toString();
        } else {
            key=record.value("key").toString().trimmed().toUtf8();
            if(key.isEmpty()) key=qgetenv(openai?"OPENAI_API_KEY":claude?"ANTHROPIC_API_KEY":"DEEPSEEK_API_KEY").trimmed();
            if(key.isEmpty()){
                skipAuxiliary("Chiave "+service+" missing. Open API credentials.");return false;
            }
        }
    }
    if(!markdownPreview && modelId.trimmed().isEmpty()){
        skipAuxiliary("Select a model for "+service);return false;
    }
    // What later phases use.
    t.privateMd=privateMd;
    t.service=service;
    t.modelId=modelId;
    t.hasWiki=hasWiki;
    t.hasCoder=hasCoder;
    t.savedPrompt=savedPrompt;
    t.local=local;
    t.memoryMd=memoryMd;
    t.localMaster=localMaster;
    t.diary=diary;
    t.assignmentText=assignmentText;
    t.currentResult=currentResult;
    t.lastCall=lastCall;
    t.contextAssignment=contextAssignment;
    t.currentStep=currentStep;
    t.currentStepArchived=currentStepArchived;
    t.projectMemory=projectMemory;
    t.openai=openai;
    t.plus=plus;
    t.deepseek=deepseek;
    t.claude=claude;
    t.key=key;
    return true;
}

// Phase 5 of an agent turn: register the run and send the request; the answer goes to handleAgentReply.
void ProjectPanel::turnSend(TurnPlan &t){
    // What earlier phases decided, under the names dispatch gave it.
    auto &actor=t.actor;
    auto &payload=t.payload;
    auto &isolatedReview=t.isolatedReview;
    auto &coder=t.coder;
    auto &condensing=t.condensing;
    auto &runActor=t.runActor;
    auto &runProfile=t.runProfile;
    auto &profile=t.profile;
    auto &skipAuxiliary=t.skipAuxiliary;
    auto &memory=t.memory;
    auto &actionDiaryEnabled=t.actionDiaryEnabled;
    auto &reviewMemory=t.reviewMemory;
    auto &service=t.service;
    auto &modelId=t.modelId;
    auto &local=t.local;
    auto &localMaster=t.localMaster;
    auto &diary=t.diary;
    auto &currentStep=t.currentStep;
    auto &projectMemory=t.projectMemory;
    auto &openai=t.openai;
    auto &plus=t.plus;
    auto &deepseek=t.deepseek;
    auto &claude=t.claude;
    auto &key=t.key;
    auto &deepSeekRetry=t.deepSeekRetry;
    auto &lengthRetry=t.lengthRetry;
    auto &tools=t.tools;
    auto &recipients=t.recipients;
    auto &eligibleCoders=t.eligibleCoders;
    auto &protocolSeed=t.protocolSeed;
    auto &operations=t.operations;
    auto &commands=t.commands;
    auto &maxOutput=t.maxOutput;
    auto &budget=t.budget;
    auto &historyScope=t.historyScope;
    auto &condenserSummaryBytes=t.condenserSummaryBytes;
    auto &messages=t.messages;
    if(promptSize(messages,tools)>budget){
        skipAuxiliary("Instructions, assignment or tool schemas exceed available context");return;
    }
    localPromptBytes=promptSize(messages,tools);
    const bool exemptFromBudget=local || condensing;
    // Use the same estimate as the context budget, with room for API framing.
    const qint64 reservation=local?0:(promptSize(messages,tools)+1)/2+maxOutput+128;
    QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSqlQuery q(db);
    if(!sql("INSERT INTO runs(id,agent,provider,model,reserved,status,task_id) "
            "SELECT ?,?,?,?,?,'pending',? WHERE (? OR ? <= (SELECT budget FROM job_budgets WHERE task_id=?) "
            "- (SELECT COALESCE(SUM(COALESCE(used,reserved)),0) FROM runs "
            "WHERE task_id=? AND provider IS NOT 'Locale' AND agent IS NOT 'CondenserAgent')) "
            "AND (? OR NOT EXISTS(SELECT 1 FROM project_token_limit WHERE ceiling>0 AND ceiling < ? + "
            "(SELECT COALESCE(SUM(COALESCE(used,reserved)),0) FROM runs WHERE provider!='Locale')))",
        {id,runActor,service,modelId,reservation,taskId,exemptFromBudget,reservation,taskId,taskId,local,reservation},&q)){ unlock(); return; }
    if(q.numRowsAffected()!=1){
        q.finish();
        if(sql("SELECT b.budget-COALESCE(SUM(COALESCE(r.used,r.reserved)),0) "
               "FROM job_budgets b LEFT JOIN runs r ON r.task_id=b.task_id "
               "AND r.provider IS NOT 'Locale' AND r.agent IS NOT 'CondenserAgent' "
               "WHERE b.task_id=? GROUP BY b.task_id",{taskId},&q) && q.next()){
            const qint64 available=q.value(0).toLongLong();
            q.finish();
            if(exemptFromBudget || available>=reservation){skipAuxiliary("Project token limit reached or insufficient for the next cloud request.");return;}
            skipAuxiliary(QString("Insufficient budget: %1 tokens available, %2 estimated for the next request.")
                .arg(QLocale().toString(available),QLocale().toString(reservation)));
        }else{
            skipAuxiliary("Task budget unavailable.");
        }
        return;
    }
    ProviderRequestSpec spec;
    spec.service=service; spec.model=modelId; spec.actor=actor; spec.runActor=runActor;
    spec.local=local; spec.openai=openai; spec.deepseek=deepseek; spec.plus=plus; spec.claude=claude; spec.coder=coder;
    spec.localPort=testLocalPort()?testLocalPort():port->value(); spec.messages=messages; spec.tools=tools; spec.maxOutput=maxOutput;
    spec.profileEffort=lengthRetry && (deepseek || claude)?QString("low"):profile.value("effort").toString();
    if(local){
        QSettings settings("AgentSwarmManager","Locale");
        if(settings.contains("temp"))spec.localSampling["temperature"]=settings.value("temp").toDouble();
        if(settings.contains("topK"))spec.localSampling["top_k"]=settings.value("topK").toInt();
        if(settings.contains("topP"))spec.localSampling["top_p"]=settings.value("topP").toDouble();
        if(settings.contains("minP"))spec.localSampling["min_p"]=settings.value("minP").toDouble();
        if(settings.contains("seed"))spec.localSampling["seed"]=settings.value("seed").toInt();
        if(settings.contains("repeatPenalty"))spec.localSampling["repeat_penalty"]=settings.value("repeatPenalty").toDouble();
        spec.localEffort=settings.value("reasoningEffort","default").toString();
    }
    spec.cacheAffinity=runProfile.value("promptCacheAffinity").toBool(); spec.cacheSeed=protocolSeed;
    spec.key=key; spec.toResponses=&ProjectPanel::plusBody;
    spec.replayServer=claude?testClaudeUrl():openai?testOpenAiUrl():deepseek?testDeepSeekUrl():QUrl();
    if(local && testLocalPort())spec.replayServer=QUrl(QString("http://127.0.0.1:%1").arg(testLocalPort()));
    for(auto it=commands.constBegin();it!=commands.constEnd();++it)spec.operations.append(it.key()+"="+it.value());
    const ProviderRequest built=buildProviderRequest(spec);
    const QNetworkRequest &req=built.request;
    const QJsonObject &body=built.body;
    const bool streamChat=built.stream;
    const QString effortId=built.effort;
    const int transferTimeoutMs=built.transferTimeoutMs;
    const bool useCacheKey=built.cacheKey;
    if(built.replay)log("Test replay server | "+req.url().toString()+" | "+runActor);
    busy = true;
    lockInputs(true);
    refresh();
    const auto start=taskClock.elapsed();
    const auto requestBody=QJsonDocument(body).toJson(QJsonDocument::Compact);
    QVariantMap invocation{{"provider",service},{"model",modelId},{"reserved_tokens",reservation},
        {"max_output_tokens",maxOutput},{"reasoning_effort",effortId},{"transfer_timeout_ms",transferTimeoutMs},{"prompt_cache_key_enabled",useCacheKey}};
    if(snapshot.contains("apiAssignment"))
        invocation["request_sha256"]=QString::fromLatin1(QCryptographicHash::hash(requestBody,QCryptographicHash::Sha256).toHex());
    timeline("api.started",runActor,id,invocation);
    log("API request | " + runActor + " | " + displayProvider(service) + " | " + id);
    if(local)log("Local router | "+modelId+" | load on demand | port "+QString::number(port->value()));
    const QString responseStep=currentStep?QString(" | #%1").arg(currentStep):QString();
    if(!condensing)log("AGENTS | Manager -> "+actor+" | task "+taskId+responseStep+
        (payload.isEmpty()?QString(" | Starting task from assigned Markdown")+
            (actor=="AgentMaster" && snapshot.contains("apiAssignment")?"\n"+snapshot.value("apiAssignment").toString():QString()):
            QString(" | Message\n")+payload));
    for(const auto &entry:messages){
        const auto msg=entry.toObject();
        const QString role=msg["role"].toString();
        log("CHAT | Manager -> "+runActor+" | task "+taskId+" | "+id+" | "+role+"\n"+messageDetail(msg));
    }
    auto reply = (local?loopback:net).post(req,requestBody);
    pendingReply=reply;
    auto owner=coordinator?coordinator:this;
    const QString sentView=renderSentMarkdown(messages);
    if(owner->showSentMarkdown)
        owner->showSentMarkdown(runActor,taskId,id,sentView);
    auto stream=std::make_shared<LocalChatStream>();
    auto live=owner->showLocalOutput;
    auto activity=owner->showActivity;
    if(activity)activity(taskId,runActor,"Manager");
    stream->composing=[this,runActor,commands](int index,const QString &alias){
        log("AGENTS | "+runActor+" -> Manager | task "+taskId+" | Composing command\n"+
            QString("Comando %1").arg(index+1)+(commands.contains(alias)?" - "+commands.value(alias):QString()));
    };
    if(local)stream->display=[live,activity,task=taskId,runActor,label=runActor+" | "+taskId+" | "+id](QString kind,QString text){
        if(activity)activity(task,runActor,kind=="Tool"?"Manager":kind);
        if(live)live(runActor,label,kind,text);
    };
    auto isStream=[streamChat,reply]{return streamChat && reply->header(QNetworkRequest::ContentTypeHeader).toString().startsWith("text/event-stream",Qt::CaseInsensitive);};
    if(streamChat)connect(reply,&QNetworkReply::readyRead,this,[reply,stream,isStream]{
        if(isStream())stream->feed(reply->readAll());
    });
    // The answer is handled in AgentReply.cpp with what this turn decided.
    connect(reply,&QNetworkReply::finished,this,[this,turn=AgentTurn{reply,id,actor,tools,commands,recipients,eligibleCoders,payload,start,plus,local,deepseek,claude,deepSeekRetry,lengthRetry,diary,projectMemory,localMaster,memory,actionDiaryEnabled,reviewMemory,condensing,condenserSummaryBytes,historyScope,isolatedReview,live,activity,runActor,maxOutput,stream,isStream,snapshot["attachmentActor"].toString(actor)==actor?attachment:QString()}]{handleAgentReply(turn);});
}

