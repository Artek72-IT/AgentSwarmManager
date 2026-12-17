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
        auto openai=spec; openai.deepseek=false; openai.openai=true; openai.service="OpenAI";
        const auto o=buildProviderRequest(openai);
        expect(o.replay && o.request.url()==QUrl("http://127.0.0.1:40000/openai/chat/completions") &&
               o.request.rawHeader("X-ASM-Test-Actor")=="AgentCoder1","OpenAI replay endpoint and headers");
        auto local=spec; local.deepseek=false; local.local=true; local.service="Locale"; local.localPort=40002;
        local.replayServer=QUrl("http://127.0.0.1:40002");
        const auto l=buildProviderRequest(local);
        expect(l.replay && l.request.url()==QUrl("http://127.0.0.1:40002/v1/chat/completions?autoload=true") &&
               l.request.rawHeader("X-ASM-Test-Operations")=="read_file=cmd_1","local replay endpoint and headers");
        auto plus=openai; plus.openai=false; plus.plus=true; plus.service="ChatGPT Plus";
        expect(!buildProviderRequest(plus).replay,"no replay server for ChatGPT Plus");
        auto none=openai; none.replayServer=QUrl();
        expect(!buildProviderRequest(none).replay && buildProviderRequest(none).request.url()==QUrl("https://api.openai.com/v1/chat/completions"),
               "without the hook OpenAI keeps its address");
    }

    {   // Claude: Messages API, x-api-key and version headers, system blocks with a cache breakpoint, Anthropic tools.
        auto spec=base(); spec.service="Claude"; spec.deepseek=false; spec.claude=true; spec.model="claude-opus-5-5";
        spec.messages=QJsonArray{QJsonObject{{"role","system"},{"content","rules"}},QJsonObject{{"role","user"},{"content","hello"}}};
        spec.tools=QJsonArray{QJsonObject{{"type","function"},{"function",QJsonObject{{"name","cmd_abc"},{"description","does"},
            {"parameters",QJsonObject{{"type","object"},{"properties",QJsonObject{}}}}}}}};
        spec.profileEffort="high";
        const auto r=buildProviderRequest(spec);
        expect(r.request.url()==QUrl("https://api.anthropic.com/v1/messages"),"Claude endpoint: "+r.request.url().toString());
        expect(r.request.rawHeader("x-api-key")=="test_key" && !r.request.hasRawHeader("Authorization"),"Claude key in x-api-key");
        expect(r.request.rawHeader("anthropic-version")==claudeApiVersion,"Claude anthropic-version header");
        expect(r.stream && r.body["stream"].toBool() && !r.body.contains("stream_options"),"Claude always streams");
        expect(r.body["max_tokens"].toInt()==4096,"Claude max_tokens");
        expect(json(r.body["system"])=="[{\"cache_control\":{\"type\":\"ephemeral\"},\"text\":\"rules\",\"type\":\"text\"}]",
               "system block with cache breakpoint: "+json(r.body["system"]));
        expect(json(r.body["messages"])=="[{\"content\":[{\"text\":\"hello\",\"type\":\"text\"}],\"role\":\"user\"}]",
               "messages without the system turn: "+json(r.body["messages"]));
        const auto tool=r.body["tools"].toArray().first().toObject();
        expect(tool["name"]=="cmd_abc" && tool["description"]=="does" && tool["input_schema"].toObject()["type"]=="object" &&
               tool["eager_input_streaming"].toBool() && !tool.contains("function"),"Anthropic tool shape: "+json(tool));
        expect(json(r.body["tool_choice"])=="{\"type\":\"auto\"}","Master tool choice auto: "+json(r.body["tool_choice"]));
        expect(json(r.body["thinking"])=="{\"type\":\"adaptive\"}","adaptive thinking");
        expect(json(r.body["output_config"])=="{\"effort\":\"high\"}" && r.effort=="high","effort in output_config");
        expect(!r.body.contains("reasoning_effort") && !r.body.contains("temperature"),"no OpenAI or sampling fields");
        expect(r.body["fallbacks"]=="default" && r.request.rawHeader("anthropic-beta")=="server-side-fallback-2026-07-01",
               "refusal fallback on Claude Opus 5.5");
        auto haiku=spec; haiku.model="claude-haiku-4-5"; haiku.profileEffort.clear();
        const auto h=buildProviderRequest(haiku);
        expect(!h.body.contains("thinking") && !h.body.contains("output_config") && !h.body.contains("fallbacks") &&
               !h.request.hasRawHeader("anthropic-beta"),"Claude Haiku 4.5: no adaptive thinking, effort or fallback");
        auto worker=spec; worker.actor="AgentWorker";
        expect(!buildProviderRequest(worker).body.contains("tool_choice"),"Claude worker: default tool choice");
        auto replay=spec; replay.replayServer=QUrl("http://127.0.0.1:40001"); replay.operations={"read_file=cmd_1"};
        const auto rr=buildProviderRequest(replay);
        expect(rr.replay && rr.request.url()==QUrl("http://127.0.0.1:40001/v1/messages") &&
               rr.request.rawHeader("X-ASM-Test-Operations")=="read_file=cmd_1","Claude replay server endpoint");
    }
    {   // Claude: tool calls and results become tool_use / tool_result blocks; same-role turns merge; ends on a user turn.
        auto spec=base(); spec.claude=true; spec.deepseek=false; spec.model="claude-sonnet-5-5";
        spec.messages=QJsonArray{
            QJsonObject{{"role","system"},{"content","a"}},QJsonObject{{"role","system"},{"content","b"}},
            QJsonObject{{"role","user"},{"content","task"}},
            QJsonObject{{"role","assistant"},{"content",""},{"tool_calls",QJsonArray{QJsonObject{{"id","call_1"},{"type","function"},
                {"function",QJsonObject{{"name","cmd_r"},{"arguments","{\"name\":\"x.md\"}"}}}}}}},
            QJsonObject{{"role","tool"},{"tool_call_id","call_1"},{"content","file text"}},
            QJsonObject{{"role","user"},{"content","next"}},
            QJsonObject{{"role","assistant"},{"content","draft"}}};
        const auto r=buildProviderRequest(spec);
        const auto messages=r.body["messages"].toArray();
        expect(r.body["system"].toArray().size()==2,"two system blocks");
        expect(messages.size()==5,"user, assistant, user (tool result + text), assistant, user: "+json(messages));
        expect(json(messages.at(1).toObject()["content"])==
               "[{\"id\":\"call_1\",\"input\":{\"name\":\"x.md\"},\"name\":\"cmd_r\",\"type\":\"tool_use\"}]","tool_use block: "+json(messages.at(1)));
        expect(json(messages.at(2).toObject()["content"])==
               "[{\"content\":\"file text\",\"tool_use_id\":\"call_1\",\"type\":\"tool_result\"},{\"text\":\"next\",\"type\":\"text\"}]",
               "tool_result and text merged in one user turn: "+json(messages.at(2)));
        expect(messages.last().toObject()["role"]=="user","no assistant prefill at the end");
    }
    {   // Claude replies in the chat-completions shape: text, tool calls, finish reason, usage with cached tokens.
        const QJsonObject reply{{"type","message"},{"role","assistant"},{"stop_reason","max_tokens"},
            {"content",QJsonArray{QJsonObject{{"type","thinking"},{"thinking",""}},QJsonObject{{"type","text"},{"text","hi"}},
                QJsonObject{{"type","tool_use"},{"id","toolu_1"},{"name","cmd_x"},{"input",QJsonObject{{"a",1}}}}}},
            {"usage",QJsonObject{{"input_tokens",10},{"cache_creation_input_tokens",20},{"cache_read_input_tokens",30},{"output_tokens",5}}}};
        const auto chat=claudeChatResult(reply);
        const auto choice=chat["choices"].toArray().first().toObject();
        expect(choice["finish_reason"]=="length","max_tokens is length");
        expect(choice["message"].toObject()["content"]=="hi","text content");
        expect(json(choice["message"].toObject()["tool_calls"])==
               "[{\"function\":{\"arguments\":\"{\\\"a\\\":1}\",\"name\":\"cmd_x\"},\"id\":\"toolu_1\",\"type\":\"function\"}]","tool call");
        const auto usage=chat["usage"].toObject();
        expect(usage["prompt_tokens"].toInt()==60 && usage["completion_tokens"].toInt()==5 && usage["total_tokens"].toInt()==65 &&
               usage["prompt_tokens_details"].toObject()["cached_tokens"].toInt()==30,"usage: "+json(usage));
        expect(claudeFinishReason("tool_use")=="tool_calls" && claudeFinishReason("end_turn")=="stop" &&
               claudeFinishReason("refusal")=="content_filter","finish reasons");
        const QJsonObject error{{"type","error"},{"error",QJsonObject{{"type","overloaded_error"},{"message","Overloaded"}}}};
        expect(claudeChatResult(error)==error,"errors pass through");
    }

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
