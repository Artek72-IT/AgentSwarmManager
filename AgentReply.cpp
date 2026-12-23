// The answer of the model to one agent turn: parse it, run the operations it asks for and decide the next turn.
#include "AgentDispatchShared.h"

void ProjectPanel::handleAgentReply(const AgentTurn &turn){
    // The turn's values, as dispatch captured them.
    const auto reply=turn.reply;
    const auto id=turn.id;
    const auto actor=turn.actor;
    const auto tools=turn.tools;
    const auto commands=turn.commands;
    const auto recipients=turn.recipients;
    const auto eligibleCoders=turn.eligibleCoders;
    const auto payload=turn.payload;
    const auto start=turn.start;
    const auto plus=turn.plus;
    const auto local=turn.local;
    const auto deepseek=turn.deepseek;
    const auto claude=turn.claude;
    const auto deepSeekRetry=turn.deepSeekRetry;
    const auto lengthRetry=turn.lengthRetry;
    const auto diary=turn.diary;
    const auto projectMemory=turn.projectMemory;
    const auto localMaster=turn.localMaster;
    const auto memory=turn.memory;
    const auto actionDiaryEnabled=turn.actionDiaryEnabled;
    const auto reviewMemory=turn.reviewMemory;
    const auto condensing=turn.condensing;
    const auto condenserSummaryBytes=turn.condenserSummaryBytes;
    const auto historyScope=turn.historyScope;
    const auto isolatedReview=turn.isolatedReview;
    const auto live=turn.live;
    const auto activity=turn.activity;
    const auto runActor=turn.runActor;
    const auto maxOutput=turn.maxOutput;
    const auto stream=turn.stream;
    const auto isStream=turn.isStream;
    const auto previous=turn.previous;
    auto bytes=reply->readAll();
    const bool queued=!turn.queuedData.isEmpty();   // a call of a sequence (CallSequence.cpp), not a model response
    const bool streamed=!queued && isStream();
    if(streamed)stream->feed(bytes,true);
    auto data = queued ? turn.queuedData : streamed ? stream->result() : plus ? plusResponse(bytes) :
        claude ? claudeChatResult(QJsonDocument::fromJson(bytes).object()) : QJsonDocument::fromJson(bytes).object();
    auto choices = data["choices"].toArray();
    QString answer;
    auto choice = choices.isEmpty()?QJsonObject():choices.first().toObject();
    auto message = choice["message"].toObject();
    answer=message["content"].toString();
    QString thought=message.value("reasoning_content").toString(message.value("reasoning").toString());
    if(local){
        if(!streamed && stream->display){
            if(!thought.isEmpty())stream->display("Thinking",thought);
            if(!answer.isEmpty())stream->display("Chat",answer);
        }
        if(answer.trimmed().startsWith("<think>")){
            auto end=answer.indexOf("</think>");
            if(end<0){stream->problem="Incomplete thinking block";answer.clear();}
            else{
                if(thought.isEmpty())thought=answer.mid(answer.indexOf("<think>")+7,end-answer.indexOf("<think>")-7);
                answer=answer.mid(end+8).trimmed();
            }
            message["content"]=answer;
        }
    }
    const auto signature=Calls::readFooter(answer,runActor);
    const QJsonObject &footer=signature.fields;
    const bool hasFooter=signature.present;
    const bool senderValid=signature.senderValid;
    const QString chatText=answer;
    if(!local && live && !chatText.isEmpty())
        live(runActor,runActor+" | "+taskId+" | "+id,"Chat",chatText);
    if(activity)activity(taskId,runActor,"Manager");
    const auto consumption=data.value("usage").toObject();
    if(plus || reply->url().host()=="api.openai.com"){
        bool valid=false;
        const auto left=reply->rawHeader("x-ratelimit-remaining-tokens").toLongLong(&valid);
        if(valid && left>=0){
            auto owner=coordinator?coordinator:this;
            const QString service=plus?"ChatGPT Plus":"OpenAI";
            owner->providerTokenStatus[service+" rate limit"]=QString("%1 · Remaining tokens at last response (%2): %3")
                .arg(service,QTime::currentTime().toString("HH:mm:ss"),QLocale().toString(left));
            owner->renderTokenStatus();
        }
    }
    if(claude && reply->url().host()=="api.anthropic.com"){
        bool valid=false;
        const auto left=reply->rawHeader("anthropic-ratelimit-input-tokens-remaining").toLongLong(&valid);
        if(valid && left>=0){
            auto owner=coordinator?coordinator:this;
            owner->providerTokenStatus["Claude rate limit"]=QString("Claude · Remaining input tokens per minute at last response (%1): %2")
                .arg(QTime::currentTime().toString("HH:mm:ss"),QLocale().toString(left));
            owner->renderTokenStatus();
        }
    }
    const QJsonValue usage=consumption.value("total_tokens");
    auto cachedTokens=consumption.value(plus?"input_tokens_details":"prompt_tokens_details").toObject().value("cached_tokens");
    if(cachedTokens.isUndefined())cachedTokens=consumption.value("prompt_cache_hit_tokens");
    int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if(local)measureLocalPrompt(runActor,http,consumption.value("prompt_tokens").toInteger());
    QVariant charged;
    if(usage.isDouble() && usage.toInteger(-1)>=0) charged = usage.toInteger();
    else if(http==400 || http==401 || http==403 || http==404 || http==429) charged = 0;
    if(condensing){
        const QString summary=limitSummary(answer.simplified(),condenserSummaryBytes);
        const QString finish=choice["finish_reason"].toString();
        const auto calls=message["tool_calls"].toArray();
        QString reason;
        if(cancelled)reason="Request canceled";
        else if(reply->error()!=QNetworkReply::NoError)reason=reply->errorString();
        else if(http!=200)reason=QString("HTTP %1").arg(http);
        else if(!stream->problem.isEmpty())reason=stream->problem;
        else if(finish=="length")reason="Generation stopped at the token limit";
        else if(!calls.isEmpty())reason="Received a tool call during summarization";
        else if(hasFooter && (!senderValid || footer.size()!=1 || !footer.contains("da")))reason="Invalid text signature";
        else if(finish!="stop")reason=finish.isEmpty()?"Response missing a finish reason":"Terminazione: "+finish;
        else if(summary.isEmpty())reason="Empty final response";
        const bool complete=reason.isEmpty();
        const QString detail=complete?summary:"Summary unavailable | "+reason;
        if(live && !complete)live(runActor,runActor+" | "+taskId+" | "+id,"Result",detail);
        publishChat(runActor,id,chatText);
        bool saved=sql("UPDATE runs SET status=?,used=?,answer=? WHERE id=?",{complete?"received":"error",charged,detail,id});
        timeline("api.finished",runActor,id,{{"ok",complete},{"http",http},{"finish_reason",finish},
            {"output_tokens",consumption["completion_tokens"].toInt()},{"total_tokens",usage},
            {"cached_input_tokens",cachedTokens},{"duration_ms",taskClock.elapsed()-start}});
        const QString recipient=actor;
        log("AGENTS | "+runActor+" -> "+recipient+" | task "+taskId+" | "+detail);
        const auto results=snapshot.take("sequenceCondense").toObject();
        if(results.value("actor").toString()==recipient){
            // The results of several calls (CallSequence.cpp): the summary replaces them in the message; if the
            // summary failed, the message keeps the excerpts it already had.
            reply->deleteLater();
            if(cancelled || !saved){unlock();return;}
            timeline("calls.condensed_finished",recipient,id,{{"ok",complete},{"summary_bytes",qint64(summary.toUtf8().size())}});
            dispatch(recipient,complete?results.value("prefix").toString()+"\n\n"+
                QString("Summary by CondenserAgent of %1 bytes of results; use recall with the step numbers above for the full text.\n\n")
                    .arg(results.value("bytes").toInteger())+summary:payload);
            return;
        }
        snapshot.remove("condenserInput");
        const auto through=snapshot.take("condenserHistoryThrough");
        if(complete){
            auto histories=snapshot.value("condensedHistory").toObject();
            histories[historyScope]=QJsonObject{{"summary",summary},{"through",through}};
            snapshot["condensedHistory"]=histories;
        }
        reply->deleteLater();
        if(cancelled || !saved){unlock();return;}
        dispatch(recipient,payload);return;
    }
    snapshot["lastRespondingAgent"]=actor;
    snapshot["lastRespondingRun"]=id;
    QJsonObject chatOutput;
    for(const auto field:{"role","content","tool_calls","refusal"}){
        if(message.contains(field))chatOutput.insert(field,message.value(field));
    }
    if(choice.contains("finish_reason"))chatOutput.insert("finish_reason",choice["finish_reason"]);
    if(chatOutput.isEmpty()){
        const bool timedOut=bytes.isEmpty() && reply->error()==QNetworkReply::TimeoutError;
        chatOutput.insert("diagnostica",timedOut ? "Timed out before receiving any chat content" : "No readable chat message");
    }
    log("Chat output | "+actor+" | "+id+" | "+QString::fromUtf8(QJsonDocument(chatOutput).toJson(QJsonDocument::Compact)));
    auto calls = message["tool_calls"].toArray();
    const QString chatHeader="AGENTS | "+actor+" -> Manager | task "+taskId;
    // Several operations in one response: only reads run at once (readOnlyBatch); otherwise the first call runs here
    // and the others follow in order (CallSequence.cpp). Terminal calls before the last keep the strict rejection.
    const auto selection=Calls::select(calls,commands,actor,local,isolatedReview);
    calls=selection.calls;
    const bool readOnlyBatch=selection.readOnlyBatch;
    const QJsonArray sequenceCalls=selection.sequence;
    const QStringList deferredOperations=selection.deferredOperations;
    if(local && !thought.isEmpty())log(chatHeader+" | Thinking\n"+thought);
    if(http==200 && message["content"].toString().isEmpty() && calls.isEmpty())
        log(chatHeader+" | No text or tool call received | "+choice["finish_reason"].toString()+
            (reply->error()==QNetworkReply::NoError?QString():" | "+reply->errorString()));
    if(!message["content"].toString().isEmpty())log(chatHeader+"\n"+message["content"].toString());
    auto toolArguments=[local](const QJsonObject &fn){return Calls::arguments(fn,local);};
    QStringList renderedCalls;
    for(const auto &entry:calls){
        const auto fn=entry.toObject()["function"].toObject();
        const QString alias=fn["name"].toString();
        const auto raw=fn["arguments"];
        const auto fields=toolArguments(fn);
        managerChatEvent(runActor,false,commands.value(alias,"unknown"),agentCommandDetails(fields));
        QString rendered=commands.value(alias,alias);
        const QString statement=fields.value("messaggio").toString();
        if(!statement.isEmpty())rendered=statement+"\nOperation: "+rendered;
        if(fields.isEmpty())rendered+="\n"+raw.toString();
        for(auto it=fields.begin();it!=fields.end();++it){
            if(it.key()=="messaggio")continue;
            rendered+="\n"+it.key()+" = "+(it.value().isString()?it.value().toString():
                QString::fromUtf8(QJsonDocument(QJsonArray{it.value()}).toJson(QJsonDocument::Compact)).sliced(1).chopped(1));
        }
        renderedCalls.append(rendered);
    }
    auto showCalls=[this,renderedCalls,chatHeader,live,local,runActor,id](qint64 step){
        const QString label=step?QString(" | #%1").arg(step):QString();
        for(const auto &rendered:renderedCalls){
            log(chatHeader+label+" | tool request\n"+rendered);
            if(live && (!local || step))
                live(runActor,runActor+" | "+taskId+" | "+id+label,"Tool",
                     local?rendered.section('\n',0,0):rendered);
        }
    };
    bool requested = message.contains("tool_calls") && !message["tool_calls"].isNull();
    if(local && message["tool_calls"].isArray() && calls.isEmpty())requested=false;
    QString action;
    QString rejectionDetail;
    bool toolSenderValid=false;
    QJsonObject args;
    QString handoffNote;
    QString actionNote;
    struct QueuedCall { QString action; QJsonObject args; QString note; };
    QList<QueuedCall> queuedCalls;
    const bool toolFinish=choice["finish_reason"]=="tool_calls" || (local && choice["finish_reason"]=="stop");
    if(requested && (calls.size()==1 || readOnlyBatch) && !tools.isEmpty() && toolFinish &&
       message["role"]=="assistant" && reply->error()==QNetworkReply::NoError && http==200){
      for(const auto &entry:calls){
        action.clear();
        auto call=entry.toObject(), fn=call["function"].toObject();
        args=toolArguments(fn);
        const bool declaresSender=args.contains("da");
        args.remove("messaggio");
        actionNote=Calls::takeActionNote(args);
        if(local && actor=="AgentMaster")handoffNote=args.take("promemoria").toString().trimmed();
        const bool senderMatches=!declaresSender || args.take("da").toString()==actor;
        toolSenderValid=senderMatches && senderValid;
        bool offered=false; for(const auto &tool : tools) if(tool.toObject().value("function").toObject().value("name")==fn.value("name")) offered=true;
        if(call.value("type")=="function" && !call.value("id").toString().isEmpty() && offered){
            Calls::Context context;
            context.actor=actor; context.commands=commands; context.tools=tools;
            context.approvedRevision=approvedRevision; context.reviewRun=reviewRun;
            context.allowedSite=allowedSite->text().trimmed();
            context.recipients=recipients; context.eligibleCoders=eligibleCoders;
            const auto verdict=Calls::validate(fn.value("name").toString(),args,context);
            action=verdict.action;
            if(!verdict.rejection.isEmpty())rejectionDetail=verdict.rejection;
        }
        if(readOnlyBatch){
            // A batch needs an action note per call only where the agent keeps an action diary, as a single call does.
            const bool missingNote=actionDiaryEnabled && !Calls::validActionNote(actionNote);
            if(!toolSenderValid || action.isEmpty() || missingNote){
                if(missingNote && rejectionDetail.isEmpty())rejectionDetail="resoconto field: "+actionNoteInstruction;
                action.clear();
                queuedCalls.clear();
                break;
            }
            queuedCalls.append({action,args,actionNote});
        }
      }
      if(!queuedCalls.isEmpty()){
          const auto &first=queuedCalls.first();
          action=first.action;
          args=first.args;
          actionNote=first.note;
      }
      // The calls that follow in a sequence are checked now: one that would be rejected rejects the whole response,
      // before anything runs.
      for(qsizetype i=0;!action.isEmpty() && i<sequenceCalls.size();++i){
          const auto call=sequenceCalls.at(i).toObject();
          const auto fn=call.value("function").toObject();
          auto fields=toolArguments(fn);
          const bool declares=fields.contains("da");
          const bool sender=(!declares || fields.take("da").toString()==actor) && senderValid;
          fields.remove("messaggio");
          const QString note=Calls::takeActionNote(fields);
          bool offered=false;
          for(const auto &tool:tools)if(tool.toObject().value("function").toObject().value("name")==fn.value("name"))offered=true;
          QString problem;
          const QString operation=commands.value(fn.value("name").toString(),"unknown");
          if(!sender)problem="sender mismatch";
          else if(!offered || call.value("type")!="function" || call.value("id").toString().isEmpty())
              problem="unknown or unavailable alias: "+fn.value("name").toString();
          else if(actionDiaryEnabled && !Calls::validActionNote(note))problem="resoconto field: "+actionNoteInstruction;
          else{
              Calls::Context context;
              context.actor=actor; context.commands=commands; context.tools=tools;
              context.approvedRevision=approvedRevision; context.reviewRun=reviewRun;
              context.allowedSite=allowedSite->text().trimmed();
              context.recipients=recipients; context.eligibleCoders=eligibleCoders;
              const auto verdict=Calls::validate(fn.value("name").toString(),fields,context);
              if(verdict.action.isEmpty())problem=verdict.rejection.isEmpty()?QString("invalid call"):verdict.rejection;
          }
          if(!problem.isEmpty()){
              action.clear();
              rejectionDetail=QString("call %1 of %2 (%3): ").arg(i+2).arg(sequenceCalls.size()+1).arg(operation)+problem+
                  " Nothing was executed.";
          }
      }
    }
    if(requested && action.isEmpty() && rejectionDetail.isEmpty() && calls.size()==1){
        const QString alias=calls.first().toObject().value("function").toObject().value("name").toString();
        if(!commands.contains(alias))rejectionDetail="unknown or unavailable alias: "+alias+".";
    }
    if(requested) answer=action.isEmpty()?(rejectionDetail.isEmpty()?QString("Tool call rejected"):"Tool call rejected | "+rejectionDetail):action;
    if(requested && action.isEmpty() && !rejectionDetail.isEmpty())log("Rejected message | "+actor+" | "+id+" | "+answer);
    bool ok=reply->error()==QNetworkReply::NoError && http==200 && !answer.isEmpty() && (!requested || !action.isEmpty());
    if((local || streamed) && (!stream->problem.isEmpty() || (streamed && choice["finish_reason"].toString().isEmpty()))){
        ok=false;
        answer=stream->problem.isEmpty()?"Response stream interrupted":stream->problem;
    }
    const bool validFooter=Calls::footerValid(signature,action,args);
    if(http==200 && ((requested && !toolSenderValid) || !validFooter)){
        ok=false;
        answer=requested && !toolSenderValid ? "Tool sender mismatch or invalid call" : "Invalid text signature or proposed recipient";
        if(requested && calls.size()!=1 && !readOnlyBatch)answer="Expected one operational call, received "+QString::number(calls.size());
        else if(requested && !toolFinish)answer="Invalid tool-call finish reason: "+choice["finish_reason"].toString();
        log("Rejected message | "+actor+" | "+id+" | "+answer);
    }
    if(http==200 && choice["finish_reason"]=="content_filter"){
        ok=false;
        answer="Response declined by the provider's safety classifier | "+message.value("refusal").toString("refusal");
        log("Declined response | "+runActor+" | "+id+" | "+answer);
    }
    if(http==200 && choice["finish_reason"]=="length"){
        ok=false;
        answer=QString("Generation limit reached (%1 output tokens). Response incomplete.").arg(maxOutput);
        log("Incomplete response | "+runActor+" | "+id+" | "+answer);
    }
    if(ok && message["role"]!="assistant"){
        ok=false;
        answer="Invalid response role";
    }
    if(ok && actionDiaryEnabled && requested && !Calls::validActionNote(actionNote)){
        ok=false;
        answer="resoconto field: "+actionNoteInstruction;
    }
    if(ok && localMaster && action=="delegate_task" && (handoffNote.isEmpty() || handoffNote.size()>1000)){
        ok=false;
        answer="In promemoria, state the work completed and the next step (1-1000 characters).";
    }
    if(actor=="AgentInspector" && !reviewRun.isEmpty() && action.isEmpty()){
        ok=false;
        if(choice["finish_reason"]!="length")answer="Review missing a valid verdict";
        sql("UPDATE runs SET status=?,answer=? WHERE id=?",{"review incomplete",answer,reviewRun});
    }
    if(!ok){
        showCalls(0);
        if(requested)managerChatEvent(runActor,true,"rejected");
    }
    if(http==429){
        bool validDelay=false;
        const int seconds=reply->rawHeader("Retry-After").toInt(&validDelay);
        const QString detail=Calls::rateLimitDetail(data.value("error").toObject(),validDelay,seconds);
        answer=detail;
        log(detail);
    }
    if(http>=400 && (local || http!=429)){
        const auto error=data.value("error");
        QString detail=error.isObject()?error.toObject().value("message").toString():error.toString();
        if(local && detail.isEmpty())detail=QString::fromUtf8(bytes.left(2048)).trimmed();
        if(detail.isEmpty())detail=reply->errorString();
        answer=QString("HTTP %1 | %2").arg(http).arg(compactText(detail.simplified(),600));
        log(chatHeader+" | "+answer);
    }
    if(!http && reply->error()!=QNetworkReply::NoError){
        answer=QString("Qt transport error %1 | %2").arg(int(reply->error())).arg(reply->errorString());
        log(actor+" | "+id+" | "+answer);
    }
    if(!queued)timeline("api.finished",actor,id,{{"ok",ok},{"duration_ms",taskClock.elapsed()-start},{"http",http},{"network_error",int(reply->error())},
        {"input_tokens",consumption.value("prompt_tokens").toVariant()},{"output_tokens",consumption.value("completion_tokens").toVariant()},
        {"total_tokens",usage.toVariant()},{"cached_input_tokens",cachedTokens.toVariant()},{"action",action}});
    QString state = ok?"received":"error";
    if(sql("UPDATE runs SET status=?,used=?,answer=? WHERE id=?",{state,charged,answer,id})) {
        if(!(ok && action=="finish_task"))publishChat(actor,id,chatText);
        const QString tokenText=usage.toInteger(-1)>=0 ? charged.toString() :
            (charged.isNull() ? "unknown, reservation retained" : "not reported, reservation released");
        if(!queued)log(QString("API response | %1 | HTTP %2 | %3 | tokens %4").arg(id).arg(http).arg(state,tokenText));
        if(cancelled){reply->deleteLater();callSequences.clear();unlock();return;}
        if(queued && !ok){
            // Checked with the response, so this is rare: the state changed since. The sequence stops here.
            reply->deleteLater();
            if(callSequences.contains(actor)){
                auto &sequence=callSequences[actor];
                sequence.sections.append("### "+sequence.operation+"\nNot executed: "+answer);
                finishCallSequence(actor,"The sequence stopped at "+sequence.operation+
                    ", which was rejected: the operations after it were not executed.");
            }
            return;
        }
        if(deepseek && !ok && http==200 && reply->error()==QNetworkReply::NoError &&
           calls.size()>1 && !tools.isEmpty() && !deepSeekRetry){
            snapshot["deepSeekMultiToolRetry"]=actor;
            QJsonArray grouped;
            for(const auto &entry:calls)
                grouped.append(commands.value(entry.toObject().value("function").toObject().value("name").toString(),"unknown"));
            snapshot["deepSeekMultiToolCalls"]=grouped;
            log(actor+" | Retrying with one tool call");
            reply->deleteLater();
            dispatch(actor,payload);
            return;
        }
        if(deepSeekRetry){snapshot.remove("deepSeekMultiToolRetry");snapshot.remove("deepSeekMultiToolCalls");}
        if(!local && http==200 && reply->error()==QNetworkReply::NoError && choice["finish_reason"]=="length" &&
           calls.isEmpty() && message["content"].toString().trimmed().isEmpty() && !lengthRetry){
            snapshot["reasoningLengthRetry"]=actor;
            timeline("api.length_retry",actor,id,{{"max_output_tokens",maxOutput}});
            log(actor+" | Output limit reached while reasoning: retrying once with short reasoning");
            reply->deleteLater();
            dispatch(actor,payload);
            return;
        }
        if(lengthRetry)snapshot.remove("reasoningLengthRetry");
        if(ok && memory && action!="finish_task" && !chatText.isEmpty()){
            auto history=snapshot.value("agentChatHistory").toObject();
            auto chats=history.value(actor).toArray();
            const QString stored=limitSummary(chatText,4096);
            chats.append(stored==chatText?stored:stored+"\n[Chat shortened.]");
            if(chats.size()>4)chats.removeFirst();
            history[actor]=chats;
            snapshot["agentChatHistory"]=history;
        }
        if(local && http==200 && !ok && reply->error()==QNetworkReply::NoError){
            reply->deleteLater();
            if(snapshot["localProtocolRetry"].toBool()){snapshot.remove("localProtocolRetry");assignmentFailed(actor,id,answer);return;}
            snapshot["localProtocolRetry"]=true;
            dispatch(actor,isolatedReview?payload:payload.section("\n[Manager result]",0,0)+"\n[Manager result] "+answer);
            return;
        }
        if(local && ok){
            snapshot.remove("localProtocolRetry");
        }
        if(ok)snapshot.remove("delegatedProtocolRetry");
        // A delegated agent gets one corrective retry with the rejection reason before the assignment fails.
        if(!local && delegated && !ok && requested && http==200 && reply->error()==QNetworkReply::NoError &&
           actor!="AgentInspector" && !isolatedReview && choice["finish_reason"]!="length"){
            if(snapshot["delegatedProtocolRetry"].toString()!=actor){
                snapshot["delegatedProtocolRetry"]=actor;
                log(actor+" | Retrying delegated assignment after rejection | "+answer);
                reply->deleteLater();
                dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] "+answer+
                    "\nCorrect the call and send one operation with the accepted fields.");
                return;
            }
            snapshot.remove("delegatedProtocolRetry");
        }
        // FlowChartAgent: a rejected call or an answer without submit_flow counts as a refused flow and is retried
        // with the reason, up to the refused-flow limit (Flow.cpp).
        if(actor=="FlowChartAgent" && reply->error()==QNetworkReply::NoError && http==200 && !cancelled &&
           ((!ok && requested) || (ok && action.isEmpty()))){
            reply->deleteLater();
            flowRefused(id,!ok?answer:QString("The answer had no submit_flow call. Send the flow with submit_flow."),{});
            return;
        }
        // A flow review without a valid verdict is asked again once; a second failure blocks the task.
        if(actor=="AgentInspector" && snapshot["reviewLanguage"]=="flow" && reply->error()==QNetworkReply::NoError &&
           http==200 && !cancelled && (!ok || action.isEmpty())){
            reply->deleteLater();
            if(snapshot["flowReviewRetry"].toBool()){
                blockTask(actor,id,"AgentInspector did not return a valid verdict for the flow review | "+answer);
                return;
            }
            snapshot["flowReviewRetry"]=true;
            timeline("call.retry",actor,id,{{"reason",compactText(answer,300)}});
            dispatch(actor,payload+"\n\n[Manager] Your last answer was not accepted: "+(action.isEmpty()?QString("no review_source call."):answer)+
                "\nSubmit one verdict with review_source.");
            return;
        }
        // The Master gets the same single corrective retry, so one malformed call does not end the task.
        // It keeps its latest result: the rejection is added after it.
        if(!local && !delegated && actor=="AgentMaster" && !ok && requested && http==200 &&
           reply->error()==QNetworkReply::NoError && choice["finish_reason"]!="length"){
            if(snapshot["delegatedProtocolRetry"].toString()!=actor){
                snapshot["delegatedProtocolRetry"]=actor;
                timeline("call.retry",actor,id,{{"reason",answer}});
                log(actor+" | Retrying after rejection | "+answer);
                reply->deleteLater();
                dispatch(actor,payload+"\n\n[Manager] Your last call was rejected and nothing was executed | "+answer+
                    "\nCorrect the call and send one operation with the accepted fields.");
                return;
            }
            snapshot.remove("delegatedProtocolRetry");
        }
        if(!ok && (delegated ||(actor=="AgentInspector" && snapshot["reviewLanguage"]=="html"))){
            reply->deleteLater();
            assignmentFailed(actor,id,answer.isEmpty()?QString("API request failed | HTTP %1").arg(http):answer);return;
        }
        if(ok && action.isEmpty() && actor.startsWith("AgentCoder") && delegated){
            reply->deleteLater();
            assignmentFailed(actor,id,"Submission or verdict missing | "+answer);return;
        }
        if(ok && action.isEmpty() && !delegated){
            reply->deleteLater();
            if(actor=="AgentWiki"){
                // A text without an operation gets one reminder, as the Master's does; a second one in a row blocks.
                const QString hint=snapshot.contains("wikiResearch")?"Use the publish_topic alias for notes and finish_research to end.":
                                   "Use the publish_wiki alias to save the source note.";
                if(snapshot.value("wikiMissingCall").toBool()){
                    blockTask(actor,id,hint+" | "+compactText(answer.simplified(),300));return;
                }
                snapshot["wikiMissingCall"]=true;
                timeline("agent.no_operation",actor,id,{{"text",compactText(answer.simplified(),200)}});
                dispatch(actor,payload+"\n[Manager] Your last response had no operation: \""+compactText(answer.simplified(),200)+
                    "\". Continue with an operation now. "+hint);return;
            }
            if(actor!="AgentMaster"){deliver(actor,answer);return;}
            if(snapshot["missingFinalCommand"].toBool()){
                blockTask(actor,id,"Master command missing after reminder | "+answer);return;
            }
            snapshot["missingFinalCommand"]=true;
            const QString lastAnswer=memory && !chatText.isEmpty()?QString():"\nPrevious response: "+answer;
            dispatch(actor,payload+lastAnswer+(flowRunning()
                ?QString("\nCall node_done when the outputs of the current node are ready, or choose the next operation.")
                :QString("\nCall finish_task if the criteria are met, or choose the next operation.")));
            return;
        }
        if(ok && !action.isEmpty()){
            reply->deleteLater();
            if(!sequenceCalls.isEmpty())
                startCallSequence(turn,sequenceCalls,deferredOperations,action,snapshot.value("restartGoal").toBool());
            else if(!deferredOperations.isEmpty()){
                auto deferred=snapshot.value("deferredCalls").toObject();
                deferred[actor]=deferredOperations.join(", ");
                snapshot["deferredCalls"]=deferred;
                timeline("calls.deferred",actor,id,{{"executed",action},{"deferred",deferredOperations.join(", ")}});
            }
            handleManagerRequest(runActor,id,renderedCalls.join("\n\n"),[=]() mutable {
                snapshot.remove("lastReadReceipt");
                if(local && action=="read_file"){
                    auto call=calls.first().toObject();
                    auto fn=call["function"].toObject();
                    if(fn["arguments"].isObject())fn["arguments"]=QString::fromUtf8(QJsonDocument(fn["arguments"].toObject()).toJson(QJsonDocument::Compact));
                    call["function"]=fn;
                    snapshot["lastReadReceipt"]=QJsonObject{{"actor",actor},{"call",call},{"file",args["name"]},
                        {"chat",memory?QString():chatText}};
                }
                if(actor=="AgentMaster")snapshot.remove("missingFinalCommand");
                if(actor=="AgentWiki")snapshot.remove("wikiMissingCall");
                // A delegated agent that only consults, turn after turn, makes no progress (project 16d: a Coder
                // recalled chapter pages for a million tokens): past the limit the assignment goes back to the Master.
                if(delegated && actor!="AgentMaster" && actor!="AgentInspector"){
                    constexpr int maxConsultationTurns=12;
                    bool consulting=Calls::readOnly(action);
                    for(const auto &queued:queuedCalls)consulting=consulting && Calls::readOnly(queued.action);
                    auto streaks=snapshot.value("consultationStreak").toObject();
                    const int streak=consulting?streaks.value(actor).toInt()+1:0;
                    streaks[actor]=streak;
                    if(streak>maxConsultationTurns)streaks.remove(actor);
                    snapshot["consultationStreak"]=streaks;
                    if(streak>maxConsultationTurns){
                        timeline("assignment.consultation_limit",actor,id,{{"turns",streak}});
                        assignmentFailed(actor,id,QString("%1 turns in a row only read or recalled files, without writing or "
                            "submitting anything. Narrow the assignment: state what the recipient needs from the files "
                            "(for a tool, their format) instead of having it read all of them.").arg(streak));
                        return;
                    }
                }
                if(actor=="AgentMaster" && action!="report_blocked" &&
                   (!snapshot["masterAttempts"].toInt() || (action!="finish_task" &&
                       (snapshot["restartGoal"].toBool() || ((action=="delegate_task" || action=="delegate_parallel") &&
                        snapshot["attemptDelegated"].toBool()))))){
                    int attempt=snapshot["masterAttempts"].toInt()+1;
                    if(attempt>snapshot["masterLimit"].toInt(3)){
                        const QString trigger=snapshot["restartGoal"].toBool()?"a previous step failed":
                            action=="delegate_task" || action=="delegate_parallel"?"a new delegation":"a new attempt";
                        blockTask(actor,id,QString("Master attempts exhausted (Maximum Master attempts = %1; attempt %2 started by %3) | ")
                            .arg(snapshot["masterLimit"].toInt(3)).arg(attempt).arg(trigger)+action+" | "+payload.left(2000));return;
                    }
                    snapshot["masterAttempts"]=attempt;
                    snapshot["restartGoal"]=false;
                    snapshot["attemptDelegated"]=false;
                    timeline("master.attempt",actor,id,{{"attempt",attempt},{"action",action}});
                }
                const auto function=calls.first().toObject().value("function").toObject();
                const auto arguments=toolArguments(function);
                const QString invocation=function.value("name").toString()+QString::fromUtf8(
                    QJsonDocument(arguments).toJson(QJsonDocument::Compact));
                const QString command=chatText.isEmpty()?invocation:chatText+"\n"+invocation;
                const QString scope=actor.startsWith("AgentCoder")
                    ?snapshot["coderAssignmentId"].toString(QStringLiteral("")):QStringLiteral("");
                if(!queuedCalls.isEmpty()){
                    QStringList results,invocations,steps;
                    timeline("tool.batch_queued",actor,id,{{"count",queuedCalls.size()}});
                    for(qsizetype i=0;i<queuedCalls.size();++i){
                        const auto &queued=queuedCalls.at(i);
                        const QString run=i==0?id:QUuid::createUuid().toString(QUuid::WithoutBraces);
                        const auto fn=calls.at(i).toObject().value("function").toObject();
                        const QString request=fn.value("name").toString()+QString::fromUtf8(
                            QJsonDocument(toolArguments(fn)).toJson(QJsonDocument::Compact));
                        if(!sql("INSERT INTO context_steps(task_id,actor,assignment_id,run_id,operation,command,result) "
                                "VALUES(?,?,?,?,?,?,'')",{taskId,actor,scope,run,queued.action,memory?request:QStringLiteral("")})){
                            blockTask(actor,id,"Could not save queued consultation");return;
                        }
                        const auto step=actionStep(actor,run);
                        if(!step || (actionDiaryEnabled && !appendAction(diary,QString("#%1 ").arg(step)+queued.note))){
                            blockTask(actor,id,"Could not record consultation step");return;
                        }
                        log(chatHeader+QString(" | #%1 | richiesta tool\n").arg(step)+renderedCalls.at(i));
                        if(queued.action!="list_files"){
                            snapshot.remove("lastFileListing");
                            snapshot.remove("repeatedFileListingActor");
                        }
                        QString result;
                        if(actor=="AgentMaster")
                            observeMasterDecision(queued.action,queued.args,commands.values(),!eligibleCoders.isEmpty(),payload);
                        localTool(queued.action,actor,run,queued.args,payload,&result);
                        saveActionResult(actor,run,result);
                        if(actionDiaryEnabled && !appendAction(diary,compactText(result.simplified(),320),true)){
                            blockTask(actor,id,"Could not save the result to the action log");return;
                        }
                        const QString marker="[Manager result] ";
                        results.append(QString("### Step #%1 · ").arg(step)+queued.action+"\n"+
                                       reservedSourceRead(actor,result.startsWith(marker)?result.mid(marker.size()):result));
                        const QString stepNumber=QString("#%1").arg(step);
                        steps.append(stepNumber);
                        invocations.append(stepNumber+" "+request);
                    }
                    auto contextRuns=snapshot.value("lastContextRuns").toObject();
                    contextRuns.remove(actor);
                    snapshot["lastContextRuns"]=contextRuns;
                    auto previousCalls=snapshot.value("lastManagerCalls").toObject();
                    previousCalls[actor]=invocations.join('\n');
                    snapshot["lastManagerCalls"]=previousCalls;
                    const qsizetype split=payload.indexOf("\n[Manager result]",
                        delegated && actor.startsWith("AgentCoder") && payload.startsWith(assignment)?assignment.size():0);
                    deliverCallResults(actor,split<0?payload:payload.left(split),results,steps,{},{},
                                       "Consultation results in order",memory && commands.values().contains("recall"));
                    return;
                }
                if(!sql("INSERT OR IGNORE INTO context_steps(task_id,actor,assignment_id,run_id,operation,command,result) "
                        "VALUES(?,?,?,?,?,?,'')",{taskId,actor,scope,id,action,memory?command:QStringLiteral("")})){
                    blockTask(actor,id,"Could not assign a step number");return;
                }
                const auto step=actionStep(actor,id);
                if(!step){blockTask(actor,id,"Step number unavailable");return;}
                showCalls(step);
                auto contextRuns=snapshot.value("lastContextRuns").toObject();
                const auto briefArguments=compactCommand(args);
                contextRuns[actor]=QJsonObject{{"id",id},{"operation",action},
                    {"brief",compactText(action+" "+QString::fromUtf8(
                        QJsonDocument(briefArguments).toJson(QJsonDocument::Compact)),320)}};
                snapshot["lastContextRuns"]=contextRuns;
                if(actionDiaryEnabled && !appendAction(diary,QString("#%1 ").arg(step)+actionNote)){
                    blockTask(actor,id,"Could not save the action log");return;
                }
                if(!isolatedReview){
                    auto previousCalls=snapshot.value("lastManagerCalls").toObject();
                    previousCalls[actor]=memory?invocation:command;
                    snapshot["lastManagerCalls"]=previousCalls;
                }
                if(actionDiaryEnabled){
                    auto outcomes=snapshot.value("pendingDiaryOutcomes").toObject();
                    outcomes[actor]=action;
                    snapshot["pendingDiaryOutcomes"]=outcomes;
                }
                if(action!="list_files"){
                    snapshot.remove("lastFileListing");
                    snapshot.remove("repeatedFileListingActor");
                }
                QStringList prefetchOperations;
                if(actor=="AgentMaster" &&
                   (snapshot.value("decisionConfiguration").toObject().value("mode")=="route" ||
                    observeMasterDecision(action,args,commands.values(),!eligibleCoders.isEmpty(),payload,true)))
                    prefetchOperations=commands.values();
                if(localMaster){
                    QString state="Latest action note: "+actionNote;
                    if(action=="delegate_task")state="Delegation to "+args["agent"].toString()+": "+handoffNote;
                    if(action=="finish_task")state="Completion: "+args["summary"].toString();
                    if(action=="report_blocked")state="Blocker: "+args["reason"].toString();
                    if(!writeGuide(projectMemory,"# Latest local Master update\nTask "+taskId+"\n"+state.simplified().left(480)+"\n")){
                        blockTask(actor,id,"Could not save project memory");return;
                    }
                }
                if(action=="submit_flow"){flowSubmitted(id,args);return;}
                if(actor=="AgentMaster" && flowRunning()){
                    if(action=="finish_task"){
                        timeline("node.refused",actor,id,{{"action",action}});
                        dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] finish_task not executed | "
                            "The project flow is running: close the current node with node_done. The Manager ends the task "
                            "when the fine node passes.");
                        return;
                    }
                    if(action=="node_done"){flowNodeDone(actor,id,args,payload);return;}
                }
                if(action=="return_result"){
                    saveActionResult(actor,id,"[Manager result] return_result\nResult forwarded to Master.");
                    managerChatEvent(actor,true,"forwarded");
                    deliver(actor,args["result"].toString());return;
                }
                if(action=="finish_task"){
                    const QString summary=args["summary"].toString().trimmed();
                    saveActionResult(actor,id,"[Manager result] finish_task\nTask completed.");
                    timeline("task.completion_requested",actor,id,{{"summary",summary}});
                    if(chatText.isEmpty()){
                        log(chatHeader+QString(" | #%1").arg(step)+"\n"+summary);
                        if(live)live(runActor,runActor+" | "+taskId+" | "+id+QString(" | #%1").arg(step),"Chat",summary);
                    }
                    publishChat(actor,id,chatText.isEmpty()?summary:chatText);
                    buildFailed=false;
                    unlock(true);return;
                }
                if(action=="read_wiki_source" || action=="publish_wiki"){
                    wikiTool(action,id,args,payload);return;
                }
                if(QStringList{"web_search","fetch_url","read_web_page","publish_topic","finish_research"}.contains(action)){
                    wikiResearchTool(action,id,args,payload);return;
                }
                if(action=="estimate"){estimateTool(actor,id,args,payload);return;}
                if(action=="decide"){decideTool(actor,id,args,payload);return;}
                if(action=="read_page"){ fetchPage(QUrl(args.value("url").toString()),actor,payload,previous); return; }
                if(action=="list_tools" || action=="tool_guide" || action=="run_tool"){
                    if(!checkpointCall(actor,payload,action,id,args,{})){blockTask(actor,id,"Could not save the resume point");return;}
                    localTool(action,actor,id,args,payload);return;
                }
                if(QStringList{"recall","read_file","read_progress","record_progress","read_wiki","search_wiki","read_card","write_card","write_file","list_files","search_text","apply_patch","verify_file","verify_html","check_package","install_package","run_python","run_cpp","submit_python","submit_script","submit_cpp_file","invia_script"}.contains(action)){
                    if(!checkpointCall(actor,payload,action,id,args,prefetchOperations)){
                        blockTask(actor,id,"Could not save the resume point");return;
                    }
                    localTool(action,actor,id,args,payload,nullptr,prefetchOperations);return;
                }
                if(action=="report_blocked"){
                    assignmentFailed(actor,id,args.value("reason").toString());return;
                }
                if(action=="delegate_parallel"){
                    startParallelDelegation(actor,id,args,payload,eligibleCoders);return;
                }
                if(action=="delegate_task"){
                    const QString target=args.value("agent").toString();
                    const QString recipient=target=="AgentWorker"?target:selectCoder(eligibleCoders);
                    if(recipient.isEmpty()){blockTask(actor,id,"No eligible Coder for this assignment");return;}
                    QJsonArray documents;
                    QString documentsError;
                    if(!pinDocuments(args.value("documents").toArray(),documents,documentsError)){
                        timeline("task.documents_rejected",actor,id,{{"reason",documentsError}});
                        dispatch(actor,payload.section("\n[Manager result]",0,0)+
                            "\n[Manager result] Delegation not sent: "+documentsError+". Correct documents and retry.");
                        return;
                    }
                    if(localMaster){
                        QString folder=QFileInfo(db.databaseName()).absolutePath()+"/PrivateJobs/"+taskId;
                        if(!QDir().mkpath(folder) || !writeGuide(folder+"/AgentMaster.md","# AgentMaster\n\n"+handoffNote+"\n")){
                            blockTask(actor,id,"Could not save Master memory before delegation");return;
                        }
                        timeline("handoff.saved",actor,id,{{"recipient",recipient}});
                    }
                    snapshot["attemptDelegated"]=true;
                    snapshot["reviewRefusals"]=0;
                    snapshot.remove("consultationStreak");
                    snapshot["buildFailures"]=0;
                    approvedRevision.clear();
                    reviewRun.clear();
                    reviewAuthor.clear();
                    delegated=true;
                    assignment=args.value("task").toString();
                    snapshot["delegatedAgent"]=recipient;
                    snapshot["delegatedDocuments"]=documents;
                    if(recipient.startsWith("AgentCoder")){
                        snapshot["coderAssignmentId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);
                        auto history=snapshot.value("agentChatHistory").toObject();
                        history.remove(recipient);
                        snapshot["agentChatHistory"]=history;
                        auto outcomes=snapshot.value("pendingDiaryOutcomes").toObject();
                        outcomes.remove(recipient);
                        snapshot["pendingDiaryOutcomes"]=outcomes;
                        auto previousCalls=snapshot.value("lastManagerCalls").toObject();
                        previousCalls.remove(recipient);
                        snapshot["lastManagerCalls"]=previousCalls;
                        auto deferredCalls=snapshot.value("deferredCalls").toObject();
                        deferredCalls.remove(recipient);
                        snapshot["deferredCalls"]=deferredCalls;
                        auto contextRuns=snapshot.value("lastContextRuns").toObject();
                        contextRuns.remove(recipient);
                        snapshot["lastContextRuns"]=contextRuns;
                        auto corrected=snapshot["pathCorrectionActors"].toArray();
                        const auto correction=std::find(corrected.begin(),corrected.end(),QJsonValue(recipient));
                        if(correction!=corrected.end())corrected.erase(correction);
                        snapshot["pathCorrectionActors"]=corrected;
                        if(snapshot["attachmentActor"]==recipient){
                            snapshot.remove("attachmentActor");
                            attachment.clear();
                        }
                    }
                    timeline("task.delegated",actor,id,{{"recipient",recipient}});
                    if(!documents.isEmpty())timeline("task.documents_pinned",actor,id,
                        {{"recipient",recipient},{"references",documentReferences(documents)}});
                    log("AGENTS | AgentMaster -> Manager -> "+recipient+" | task "+taskId+" | Assignment\n"+assignment);
                    dispatch(recipient,assignment);
                } else if(action=="build_revision"){
                    timeline("build.authorized",actor,id,{{"source_run",approvedRevision}});
                    compileSource(reviewRun,reviewSource);
                } else if(action=="compile_cpp"){
                    snapshot["reviewLanguage"]="cpp";
                    snapshot["candidateName"]=args.value("name");
                    approvedRevision.clear();
                    reviewAuthor=actor;
                    reviewSource=args.value("source").toString();
                    reviewGuide=args.value("usage_md").toString();
                    reviewRun=id;
                    const QString candidateDir=QFileInfo(db.databaseName()).absolutePath()+"/asm-build/"+id;
                    if(!QDir().mkpath(candidateDir) || !writeGuide(candidateDir+"/main.cpp",reviewSource)){
                        blockTask(actor,id,"Could not save candidate source");return;
                    }
                    refreshToolIndex();
                    requestToolReview();
                } else if(action=="review_source"){
                    const int threshold=snapshot.value("reviewThreshold").toInt(70);
                    const int score=args.value("score").toInt();
                    const bool violation=args.value("violation").toBool();
                    if(snapshot["reviewLanguage"]=="flow"){   // a review node or clause of the project flow (Flow.cpp)
                        flowReviewed(actor,id,score,violation,args.value("reason").toString());
                        return;
                    }
                    if(reviewMemory){
                        auto verdicts=snapshot.value("inspectorVerdicts").toArray();
                        verdicts.append(QString("- Score %1/100 | violation: %2 | %3").arg(score)
                            .arg(violation?"yes":"no",compactText(args["reason"].toString().simplified(),200)));
                        if(verdicts.size()>4)verdicts.removeFirst();
                        snapshot["inspectorVerdicts"]=verdicts;
                    }
                    saveActionResult(actor,id,QString("[Manager result] review_source\nVerdict recorded: %1.")
                        .arg(!violation && score>threshold?"approved":"rejected"));
                    timeline("review.scored",actor,id,{{"source_run",reviewRun},{"score",score},{"threshold",threshold},{"violation",violation}});
                    if(snapshot["reviewLanguage"]=="html"){
                        const bool accepted=!violation && score>threshold;
                        const QString author=reviewAuthor;
                        const QString file=snapshot.take("htmlReviewFile").toString();
                        const QString context=snapshot.take("htmlReviewContext").toString();
                        const QString reason=args.value("reason").toString();
                        const QString sourceRun=reviewRun;
                        timeline(accepted?"review.approved":"review.revision_requested",actor,id,
                                 {{"source_run",sourceRun},{"file",file},{"reason",reason}});
                        snapshot.remove("reviewLanguage");
                        reviewRun.clear();
                        reviewSource.clear();
                        reviewAuthor.clear();
                        if(accepted && score==100 && delegated && author.startsWith("AgentCoder")){
                            const QString result="File delivered: "+file+"\nAgentInspector verdict: static HTML review approved (100/100).\n"+reason;
                            saveActionResult(author,sourceRun,"[Manager result] "+result);
                            timeline("message.routed",actor,id,{{"recipient","AgentMaster"},{"source_run",sourceRun}});
                            deliver(author,result);
                            return;
                        }
                        if(!accepted){
                            const int refusals=snapshot["reviewRefusals"].toInt()+1;
                            snapshot["reviewRefusals"]=refusals;
                            if(refusals>=snapshot["reviewLimit"].toInt(2)){
                                assignmentFailed(actor,id,"HTML review attempts exhausted for "+file+" | "+reason);return;
                            }
                        }
                        dispatch(author,context+"\n[Manager result] "+(accepted?"HTML review approved: ":"HTML review rejected: ")+file+
                            "\n"+reason+(accepted?"":"\nThe file is saved as a draft. Use apply_patch to correct it."));
                        return;
                    }
                    if(!violation && score>threshold){
                        log("Approvazione | "+reviewRun+" | "+args.value("reason").toString());
                        acceptToolSubmission(actor,id,score);
                } else {
                    QString reason=args.value("reason").toString();
                    const auto launch=snapshot.take("launchSubmittedScript").toObject();
                    if(!launch.isEmpty()){
                        timeline("review.revision_requested",actor,id,{{"source_run",reviewRun},{"recipient",reviewAuthor}});
                        approvedRevision.clear();
                        const int refusals=snapshot["reviewRefusals"].toInt()+1;
                        snapshot["reviewRefusals"]=refusals;
                        if(refusals>=snapshot["reviewLimit"].toInt(2)){
                            // The script was the Master's own means to an end: the task goes on, and the Master's
                            // attempt limit, not the review limit, decides when it has to stop.
                            snapshot["reviewRefusals"]=0;
                            snapshot["restartGoal"]=true;
                            timeline("review.attempts_exhausted",actor,id,{{"source_run",reviewRun},{"recipient",reviewAuthor}});
                            dispatch(reviewAuthor,launch.value("context").toString()+
                                QString("\n[Manager result] invia_script rejected by Inspector %1 times, the review limit. "
                                        "The script was not run | ").arg(refusals)+reason+
                                "\nThe task continues and your next operation starts a new attempt. "
                                "Reach the result without this script, or submit a simpler one.");
                            return;
                        }
                        dispatch(reviewAuthor,launch.value("context").toString()+
                            "\n[Manager result] invia_script rejected by Inspector | "+reason+
                            "\nRevise the source before submitting it again.");
                        return;
                    }
                    if(reviewAuthor=="AgentMaster"){
                        approvedRevision.clear();
                        dispatch("AgentMaster","Incompatible legacy tool: "+reason+". Resolve the task directly or delegate an adaptation.");return;
                    }
                    if(!archiveRejectedTool(snapshot["candidateName"].toString())){
                        assignmentFailed(actor,id,"Could not archive the rejected version");return;
                    }
                    sql("UPDATE runs SET status=?,answer=? WHERE id=?",{"revision requested",reason,reviewRun});
                    timeline("review.revision_requested",actor,id,{{"source_run",reviewRun},{"recipient",reviewAuthor}});
                    log("Revision requested | "+reviewRun+" | "+reviewAuthor+" | "+reason);
                    int refusals=snapshot["reviewRefusals"].toInt()+1;
                    snapshot["reviewRefusals"]=refusals;
                    if(refusals>=snapshot["reviewLimit"].toInt(2)){
                        assignmentFailed(actor,id,"Review attempts exhausted for "+reviewAuthor+" | "+reason);return;
                    }
                    dispatch(reviewAuthor,revisionRequest("Revision requested: "+reason));
                    }
                }
                return;
            });
            return;
        }
        if(ok && !requested && delegated && actor!="AgentMaster" && actor!="AgentInspector"){
            reply->deleteLater(); deliver(actor,answer); return;
        }
    }
    if(!ok)taskFailureReason=answer;
    reply->deleteLater();
    unlock();
}
