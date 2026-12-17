#include "ProviderRequest.h"
#include <QCryptographicHash>
#include <QJsonDocument>

namespace{

QString chatText(const QJsonValue &content){
    if(content.isString())return content.toString();
    QStringList parts;
    for(const auto &part:content.toArray())
        if(part.toObject().value("text").isString())parts.append(part.toObject().value("text").toString());
    return parts.join("\n");
}

// The Manager's chat-completions messages as Anthropic Messages: system messages become the top-level system blocks,
// tool calls tool_use blocks, tool results tool_result blocks in a user turn, and consecutive turns of one role merge.
// The conversation starts and ends with a user turn: Claude takes no assistant prefill.
void claudeMessages(const QJsonArray &chat,QJsonArray &system,QJsonArray &messages){
    const auto append=[&messages](const QString &role,const QJsonArray &blocks){
        if(blocks.isEmpty())return;
        if(!messages.isEmpty() && messages.last().toObject().value("role")==role){
            auto last=messages.last().toObject();
            auto content=last.value("content").toArray();
            for(const auto &block:blocks)content.append(block);
            last["content"]=content;
            messages.replace(messages.size()-1,last);
            return;
        }
        messages.append(QJsonObject{{"role",role},{"content",blocks}});
    };
    const auto textBlock=[](const QString &text){return QJsonObject{{"type","text"},{"text",text}};};
    for(const auto &entry:chat){
        const auto message=entry.toObject();
        const QString role=message.value("role").toString();
        const QString text=chatText(message.value("content"));
        if(role=="system" || role=="developer"){
            if(!text.trimmed().isEmpty())system.append(textBlock(text));
            continue;
        }
        if(role=="tool"){
            append("user",{QJsonObject{{"type","tool_result"},{"tool_use_id",message.value("tool_call_id").toString()},
                {"content",text.trimmed().isEmpty()?QString("(empty result)"):text}}});
            continue;
        }
        QJsonArray blocks;
        if(!text.trimmed().isEmpty())blocks.append(textBlock(text));
        if(role!="assistant"){append("user",blocks);continue;}
        for(const auto &value:message.value("tool_calls").toArray()){
            const auto call=value.toObject();
            const auto function=call.value("function").toObject();
            const auto input=QJsonDocument::fromJson(function.value("arguments").toString().toUtf8());
            blocks.append(QJsonObject{{"type","tool_use"},{"id",call.value("id").toString()},
                {"name",function.value("name").toString()},{"input",input.isObject()?input.object():QJsonObject{}}});
        }
        append("assistant",blocks);
    }
    if(messages.isEmpty() || messages.first().toObject().value("role")!="user")
        messages.prepend(QJsonObject{{"role","user"},{"content",QJsonArray{textBlock("Continue.")}}});
    if(messages.last().toObject().value("role")!="user")
        messages.append(QJsonObject{{"role","user"},{"content",QJsonArray{textBlock("Continue.")}}});
}

// Claude: Anthropic Messages API, always streamed (the output limit includes thinking and can be large).
ProviderRequest buildClaudeRequest(const ProviderRequestSpec &spec){
    ProviderRequest out;
    auto &req=out.request;
    req.setUrl(QUrl("https://api.anthropic.com/v1/messages"));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    out.transferTimeoutMs=spec.coder?300000:120000;
    req.setTransferTimeout(out.transferTimeoutMs);
    if(!spec.replayServer.isEmpty()){
        QUrl target=spec.replayServer;
        target.setPath("/v1/messages");
        req.setUrl(target);
        req.setRawHeader("X-ASM-Test-Actor",spec.runActor.toUtf8());
        req.setRawHeader("X-ASM-Test-Operations",spec.operations.join(',').toUtf8());
        out.replay=true;
    }
    req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    req.setRawHeader("x-api-key",spec.key);
    req.setRawHeader("anthropic-version",claudeApiVersion);

    QJsonArray system,messages;
    claudeMessages(spec.messages,system,messages);
    auto &body=out.body;
    body=QJsonObject{{"model",spec.model},{"max_tokens",spec.maxOutput},{"messages",messages},{"stream",true}};
    out.stream=true;
    if(!system.isEmpty()){
        // Cache breakpoint after the instructions: tools and system prompt are the stable prefix of every turn.
        auto last=system.last().toObject();
        last["cache_control"]=QJsonObject{{"type","ephemeral"}};
        system.replace(system.size()-1,last);
        body["system"]=system;
    }
    QJsonArray tools;
    for(const auto &value:spec.tools){
        const auto function=value.toObject().value("function").toObject();
        auto schema=function.value("parameters").toObject();
        if(!schema.contains("type"))schema["type"]="object";
        QJsonObject tool{{"name",function.value("name")},{"input_schema",schema},{"eager_input_streaming",true}};
        if(function.contains("description"))tool["description"]=function.value("description");
        tools.append(tool);
    }
    if(!tools.isEmpty()){
        body["tools"]=tools;
        // Current Claude models refuse a forced tool choice ("any"/"tool") while thinking: the prompt asks for the call.
        if(spec.actor=="AgentInspector" || spec.actor=="AgentMaster")body["tool_choice"]=QJsonObject{{"type","auto"}};
    }
    // Adaptive thinking on the current models (Claude Haiku 4.5 predates it); the profile effort sets its depth.
    if(!spec.model.startsWith("claude-haiku-4"))body["thinking"]=QJsonObject{{"type","adaptive"}};
    QString effort=spec.profileEffort;
    if(effort=="none")effort.clear();
    if(!effort.isEmpty())body["output_config"]=QJsonObject{{"effort",effort}};
    // A safety classifier may decline a request on these models: the API then reruns it on a fallback model it picks.
    static const QStringList fallbackModels{"claude-fable-5-2","claude-fable-5-1","claude-opus-5-5","claude-opus-5","claude-sonnet-5-5"};
    if(fallbackModels.contains(spec.model)){
        req.setRawHeader("anthropic-beta","server-side-fallback-2026-07-01");
        body["fallbacks"]="default";
    }
    out.effort=effort;
    return out;
}

}

QString claudeFinishReason(const QString &stopReason){
    if(stopReason=="end_turn" || stopReason=="stop_sequence")return "stop";
    if(stopReason=="max_tokens" || stopReason=="model_context_window_exceeded")return "length";
    if(stopReason=="tool_use")return "tool_calls";
    if(stopReason=="refusal")return "content_filter";
    return stopReason;
}

QJsonObject claudeUsage(const QJsonObject &usage){
    if(usage.isEmpty())return {};
    const qint64 input=usage.value("input_tokens").toInteger(),written=usage.value("cache_creation_input_tokens").toInteger(),
        read=usage.value("cache_read_input_tokens").toInteger(),output=usage.value("output_tokens").toInteger();
    return {{"prompt_tokens",input+written+read},{"completion_tokens",output},{"total_tokens",input+written+read+output},
            {"prompt_tokens_details",QJsonObject{{"cached_tokens",read}}},{"cache_creation_input_tokens",written}};
}

QJsonObject claudeChatResult(const QJsonObject &response){
    if(response.contains("error") || response.value("type")!="message")return response;
    QString text;
    QJsonArray calls;
    for(const auto &value:response.value("content").toArray()){
        const auto block=value.toObject();
        const QString type=block.value("type").toString();
        // A fallback block marks where the fallback model took over: what the declined model wrote before it is dropped.
        if(type=="fallback"){text.clear();calls=QJsonArray();}
        else if(type=="text")text+=block.value("text").toString();
        else if(type=="tool_use")
            calls.append(QJsonObject{{"id",block.value("id")},{"type","function"},{"function",QJsonObject{{"name",block.value("name")},
                {"arguments",QString::fromUtf8(QJsonDocument(block.value("input").toObject()).toJson(QJsonDocument::Compact))}}}});
    }
    QJsonObject message{{"role","assistant"},{"content",text}};
    if(!calls.isEmpty())message["tool_calls"]=calls;
    const QString stop=response.value("stop_reason").toString();
    if(stop=="refusal")message["refusal"]=response.value("stop_details").toObject().value("explanation").toString("refusal");
    return {{"usage",claudeUsage(response.value("usage").toObject())},
            {"choices",QJsonArray{QJsonObject{{"message",message},{"finish_reason",claudeFinishReason(stop)}}}}};
}

ProviderRequest buildProviderRequest(const ProviderRequestSpec &spec){
    if(spec.claude)return buildClaudeRequest(spec);
    ProviderRequest out;
    auto &req=out.request;
    // Ask the local router to load the selected model on demand, even with --no-models-autoload.
    req.setUrl(QUrl(spec.local?QString("http://127.0.0.1:%1/v1/chat/completions?autoload=true").arg(spec.localPort)
        :spec.openai?"https://api.openai.com/v1/chat/completions":"https://api.deepseek.com/chat/completions"));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    // A source revision can spend several minutes in inference before any transfer.
    out.transferTimeoutMs=spec.local?600000:(spec.coder?300000:120000);
    req.setTransferTimeout(out.transferTimeoutMs);
    if(spec.plus)req.setUrl(QUrl("https://api.openai.com/v1/responses"));
    if((spec.deepseek || spec.openai || spec.local) && !spec.plus && !spec.replayServer.isEmpty()){
        // Regression tests: the replay server needs the actor and the alias of each operation to answer like a model.
        // OpenAI goes to /openai/chat/completions; the local server keeps its own path, at the test port.
        QUrl target=spec.replayServer;
        if(spec.local)target=QUrl(QString("http://127.0.0.1:%1/v1/chat/completions?autoload=true").arg(spec.localPort));
        else target.setPath(spec.openai?"/openai/chat/completions":"/chat/completions");
        req.setUrl(target);
        req.setRawHeader("X-ASM-Test-Actor",spec.runActor.toUtf8());
        req.setRawHeader("X-ASM-Test-Operations",spec.operations.join(',').toUtf8());
        out.replay=true;
    }
    req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    if(!spec.local)req.setRawHeader("Authorization","Bearer "+spec.key);

    auto &body=out.body;
    body=QJsonObject{{"model",spec.model},{"messages",spec.messages},{spec.openai?"max_completion_tokens":"max_tokens",spec.maxOutput}};
    out.stream=spec.local || ((spec.deepseek || spec.openai) && !spec.tools.isEmpty());
    if(out.stream){
        body["stream"]=true;
        body["stream_options"]=QJsonObject{{"include_usage",true}};
    }
    QString effort=spec.profileEffort;
    if(spec.local){
        for(auto it=spec.localSampling.begin();it!=spec.localSampling.end();++it)body[it.key()]=it.value();
        effort=spec.localEffort=="default"?QString():spec.localEffort;
    }
    if(spec.openai && !spec.tools.isEmpty() && (spec.model=="gpt-6-sol" || spec.model=="gpt-6-luna"))effort="none";
    if(!effort.isEmpty()){
        if(spec.service!="DeepSeek" || effort!="none")body.insert("reasoning_effort",effort);
        if(spec.service=="DeepSeek")body.insert("thinking",QJsonObject{{"type",effort=="none"?"disabled":"enabled"}});
    }
    if(!spec.tools.isEmpty())body.insert("tools",spec.tools);
    if(spec.local && !spec.tools.isEmpty())body.insert("parallel_tool_calls",false);
    if((spec.actor=="AgentInspector" || spec.actor=="AgentMaster") && !spec.tools.isEmpty()){
        // DeepSeek defaults to thinking even when no effort is specified.
        const bool deepseekThinking=spec.deepseek && effort!="none";
        body.insert("tool_choice",deepseekThinking?"auto":"required");
    }
    if(spec.plus && spec.toResponses)body=spec.toResponses(body);
    out.cacheKey=(spec.openai || spec.plus) && spec.cacheAffinity;
    if(out.cacheKey){
        const QByteArray seed=(spec.cacheSeed+"\nprompt-cache\n"+spec.runActor+"\n"+spec.service+"\n"+spec.model).toUtf8();
        body["prompt_cache_key"]=QString::fromLatin1(QCryptographicHash::hash(seed,QCryptographicHash::Sha256).toHex());
    }
    out.effort=effort;
    return out;
}
