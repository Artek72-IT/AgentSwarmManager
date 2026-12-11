#include "ProviderRequest.h"
#include <QCryptographicHash>

ProviderRequest buildProviderRequest(const ProviderRequestSpec &spec){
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
    if(spec.deepseek && !spec.local && !spec.plus && !spec.replayServer.isEmpty()){
        // Regression tests: the replay server needs the actor and the alias of each operation to answer like a model.
        QUrl target=spec.replayServer;
        target.setPath("/chat/completions");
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
