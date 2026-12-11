// Checks how ProviderRequest.cpp shapes a chat request for each provider, without the Manager or a network.
// Usage: ProviderRequestTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../ProviderRequest.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <cstdio>

namespace{

int passed=0, failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

QString json(const QJsonValue &value){
    return value.isObject()?QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact)):
        value.isArray()?QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact)):value.toVariant().toString();
}

ProviderRequestSpec base(){
    ProviderRequestSpec spec;
    spec.service="DeepSeek"; spec.model="deepseek-v4-flash"; spec.actor=spec.runActor="AgentMaster";
    spec.deepseek=true; spec.maxOutput=4096; spec.key="test_key";
    spec.messages=QJsonArray{QJsonObject{{"role","user"},{"content","hello"}}};
    return spec;
}

QJsonArray oneTool(){
    return QJsonArray{QJsonObject{{"type","function"},{"function",QJsonObject{{"name","cmd_abc"},{"parameters",QJsonObject{}}}}}};
}

QJsonObject responses(QJsonObject body){
    body["converted"]=true;
    return body;
}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);

    {   // DeepSeek without tools: plain request, no streaming, no effort fields.
        const auto r=buildProviderRequest(base());
        expect(r.request.url()==QUrl("https://api.deepseek.com/chat/completions"),"DeepSeek endpoint: "+r.request.url().toString());
        expect(r.request.rawHeader("Authorization")=="Bearer test_key","DeepSeek bearer key");
        expect(r.body["max_tokens"].toInt()==4096 && !r.body.contains("max_completion_tokens"),"DeepSeek uses max_tokens");
        expect(!r.stream && !r.body.contains("stream"),"DeepSeek without tools does not stream");
        expect(!r.body.contains("thinking") && !r.body.contains("reasoning_effort"),"no effort, no thinking field");
        expect(r.transferTimeoutMs==120000,"cloud transfer timeout 120 s");
        expect(!r.replay,"no replay server");
    }
    {   // DeepSeek Master with tools and effort "none": streams, thinking disabled, the tool call is required.
        auto spec=base(); spec.tools=oneTool(); spec.profileEffort="none";
        const auto r=buildProviderRequest(spec);
        expect(r.stream && r.body["stream_options"].toObject()["include_usage"].toBool(),"tools make DeepSeek stream with usage");
        expect(json(r.body["thinking"])=="{\"type\":\"disabled\"}","effort none disables thinking: "+json(r.body["thinking"]));
        expect(!r.body.contains("reasoning_effort"),"DeepSeek does not send reasoning_effort none");
        expect(r.body["tool_choice"].toString()=="required","no thinking: tool_choice required");
        expect(r.body["tools"].toArray().size()==1,"tools are sent");
    }
    {   // DeepSeek thinking (default effort): tool_choice auto, because thinking rejects "required".
        auto spec=base(); spec.tools=oneTool(); spec.profileEffort="high";
        const auto r=buildProviderRequest(spec);
        expect(r.body["reasoning_effort"].toString()=="high","effort high is sent");
        expect(json(r.body["thinking"])=="{\"type\":\"enabled\"}","effort high enables thinking");
        expect(r.body["tool_choice"].toString()=="auto","thinking: tool_choice auto");
        auto worker=spec; worker.actor="AgentWorker";
        expect(!buildProviderRequest(worker).body.contains("tool_choice"),"Worker gets no tool_choice");
    }
    {   // Coder turns may wait longer for the first byte.
        auto spec=base(); spec.coder=true;
        expect(buildProviderRequest(spec).transferTimeoutMs==300000,"coder transfer timeout 300 s");
    }
    {   // OpenAI: its endpoint, max_completion_tokens, forced effort none for gpt-6 models with tools, cache key.
        auto spec=base(); spec.service="OpenAI"; spec.deepseek=false; spec.openai=true; spec.model="gpt-6-sol";
        spec.tools=oneTool(); spec.profileEffort="high"; spec.cacheAffinity=true; spec.cacheSeed="seed";
        const auto r=buildProviderRequest(spec);
        expect(r.request.url()==QUrl("https://api.openai.com/v1/chat/completions"),"OpenAI endpoint");
        expect(r.body["max_completion_tokens"].toInt()==4096 && !r.body.contains("max_tokens"),"OpenAI uses max_completion_tokens");
        expect(r.body["reasoning_effort"].toString()=="none" && r.effort=="none","gpt-6 with tools: effort none");
        expect(!r.body.contains("thinking"),"OpenAI has no thinking field");
        expect(r.body["tool_choice"].toString()=="required","OpenAI Master: tool_choice required");
        expect(r.cacheKey && r.body["prompt_cache_key"].toString().size()==64,"cache key is a SHA-256");
        auto other=spec; other.cacheSeed="other";
        expect(buildProviderRequest(other).body["prompt_cache_key"]!=r.body["prompt_cache_key"],"cache key depends on the seed");
        auto noCache=spec; noCache.cacheAffinity=false;
        expect(!buildProviderRequest(noCache).body.contains("prompt_cache_key"),"no cache key without affinity");
    }
    {   // ChatGPT: Responses endpoint, body converted before the cache key is added.
        auto spec=base(); spec.service="ChatGPT"; spec.deepseek=false; spec.plus=true; spec.toResponses=responses;
        spec.cacheAffinity=true;
        const auto r=buildProviderRequest(spec);
        expect(r.request.url()==QUrl("https://api.openai.com/v1/responses"),"ChatGPT endpoint");
        expect(r.body["converted"].toBool() && r.body.contains("prompt_cache_key"),"ChatGPT body converted, then cache key");
    }
    {   // Local server: loopback endpoint with autoload, no key, sampling settings, local effort, no parallel calls.
        auto spec=base(); spec.service="Locale"; spec.deepseek=false; spec.local=true; spec.localPort=51005;
        spec.tools=oneTool(); spec.localSampling=QJsonObject{{"temperature",0.2},{"top_k",40}}; spec.localEffort="low";
        spec.profileEffort="high";
        const auto r=buildProviderRequest(spec);
        expect(r.request.url()==QUrl("http://127.0.0.1:51005/v1/chat/completions?autoload=true"),"local endpoint: "+r.request.url().toString());
        expect(!r.request.hasRawHeader("Authorization"),"local server gets no key");
        expect(r.stream,"local server always streams");
        expect(r.body["temperature"].toDouble()==0.2 && r.body["top_k"].toInt()==40,"local sampling fields");
        expect(r.body["reasoning_effort"].toString()=="low","local effort replaces the profile effort");
        expect(r.body["parallel_tool_calls"]==QJsonValue(false),"local: one tool call at a time");
        expect(r.transferTimeoutMs==600000,"local transfer timeout 600 s");
        auto plain=spec; plain.localEffort="default";
        expect(!buildProviderRequest(plain).body.contains("reasoning_effort"),"local default effort sends none");
    }
    {   // Regression tests: DeepSeek requests go to the replay server with the actor and the operations.
        auto spec=base(); spec.replayServer=QUrl("http://127.0.0.1:40000"); spec.operations={"read_file=cmd_1"};
        spec.runActor="AgentCoder1";
        const auto r=buildProviderRequest(spec);
        expect(r.replay && r.request.url()==QUrl("http://127.0.0.1:40000/chat/completions"),"replay server endpoint");
        expect(r.request.rawHeader("X-ASM-Test-Actor")=="AgentCoder1","replay actor header");
        expect(r.request.rawHeader("X-ASM-Test-Operations")=="read_file=cmd_1","replay operations header");
        auto openai=spec; openai.deepseek=false; openai.openai=true;
        expect(!buildProviderRequest(openai).replay,"replay server only for DeepSeek");
    }

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
