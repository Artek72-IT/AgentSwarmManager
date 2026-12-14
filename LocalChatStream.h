#pragma once
#include <QtCore>
#include <functional>
#include "ProviderRequest.h"

// One accumulator per HTTP response. Keep UTF-8 bytes until a full SSE line arrives.
// Consumes successive local chat chunks and assembles the reply used by dispatch. Also reads the Claude (Anthropic
// Messages) event stream and assembles it in the same chat-completions shape.
class LocalChatStream {
public:
    std::function<void(QString,QString)> display;
    std::function<void(int,QString)> composing;
    void feed(QByteArray bytes,bool last=false){
        pending+=bytes;
        qsizetype start=0,end;
        while((end=pending.indexOf('\n',start))>=0){
            line(pending.mid(start,end-start));
            start=end+1;
        }
        pending.remove(0,start);
        if(last){line(pending);pending.clear();line({});}
    }
    QJsonObject result() const{
        if(!error.isEmpty())return {{"error",error}};
        QJsonObject message{{"role",role},{"content",content},{"reasoning_content",thinking}};
        QJsonArray tools;
        for(auto call:calls){
            auto fn=call["function"].toObject();
            if(claude && fn["arguments"].toString().trimmed().isEmpty()){fn["arguments"]="{}";call["function"]=fn;}
            tools.append(call);
        }
        if(!tools.isEmpty())message["tool_calls"]=tools;
        if(!refusal.isEmpty())message["refusal"]=refusal;
        return {{"usage",claude?claudeUsage(usage):usage},{"choices",QJsonArray{QJsonObject{{"message",message},{"finish_reason",finish}}}}};
    }
    QString problem;
private:
    QByteArray pending,event;
    QString role,content,thinking,finish,refusal;
    bool claude=false;
    QMap<int,QJsonObject> calls;
    QJsonObject usage,error;
    void line(QByteArray bytes){
        if(bytes.endsWith('\r'))bytes.chop(1);
        if(bytes.startsWith("data:")){event+=bytes.mid(5);event+='\n';return;}
        if(!bytes.isEmpty() || event.isEmpty())return;
        auto data=event.trimmed();event.clear();
        if(data=="[DONE]")return;
        auto doc=QJsonDocument::fromJson(data);
        if(!doc.isObject()){problem="Invalid local streaming event";return;}
        auto obj=doc.object();
        if(obj["error"].isObject()){error=obj["error"].toObject();problem=error["message"].toString("Local streaming error");}
        const QString type=obj["type"].toString();
        if(type.startsWith("message_") || type.startsWith("content_block_") || type=="ping"){claudeEvent(type,obj);return;}
        if(obj["usage"].isObject())usage=obj["usage"].toObject();
        for(const auto &entry:obj["choices"].toArray()){
            auto choice=entry.toObject();
            if(choice["index"].toInt()!=0)continue;
            if(choice["finish_reason"].isString())finish=choice["finish_reason"].toString();
            const auto delta=choice["delta"].toObject();
            if(delta["role"].isString())role=delta["role"].toString();
            auto thought=delta["reasoning_content"].toString(delta["reasoning"].toString());
            auto text=delta["content"].toString();
            thinking+=thought;content+=text;
            if(display && !thought.isEmpty())display("Thinking",thought);
            if(display && !text.isEmpty())display("Chat",text);
            for(const auto &value:delta["tool_calls"].toArray()){
                auto fragment=value.toObject();
                const int index=fragment["index"].toInt();
                const bool first=!calls.contains(index);
                auto &call=calls[index];
                for(const auto key:{"id","type"})if(fragment[key].isString())call[key]=fragment[key];
                auto fn=call["function"].toObject();
                const auto part=fragment["function"].toObject();
                for(const auto key:{"name","arguments"}){
                    auto piece=part[key].toString();
                    if(piece.isEmpty())continue;
                    fn[key]=fn[key].toString()+piece;
                }
                call["function"]=fn;
                if(first && composing)composing(index,fn.value("name").toString());
            }
        }
    }
    void mergeUsage(const QJsonObject &part){
        for(auto it=part.begin();it!=part.end();++it)if(!it.value().isNull())usage[it.key()]=it.value();
    }
    // One Anthropic Messages streaming event. Usage arrives in message_start and is updated by message_delta.
    void claudeEvent(const QString &type,const QJsonObject &obj){
        claude=true;
        const int index=obj["index"].toInt();
        if(type=="message_start"){
            const auto message=obj["message"].toObject();
            role=message["role"].toString("assistant");
            mergeUsage(message["usage"].toObject());
        }else if(type=="content_block_start"){
            const auto block=obj["content_block"].toObject();
            const QString kind=block["type"].toString();
            if(kind=="fallback"){
                // The fallback model takes over here: what the declined model wrote before is not part of the answer.
                content.clear();thinking.clear();calls.clear();
                if(display)display("Chat","\n[Provider fallback: "+block["to"].toObject()["model"].toString()+"]\n");
            }else if(kind=="tool_use"){
                QJsonObject call{{"id",block["id"]},{"type","function"},
                    {"function",QJsonObject{{"name",block["name"]},{"arguments",QString()}}}};
                calls.insert(index,call);
                if(composing)composing(int(calls.size())-1,block["name"].toString());
            }else if(kind=="text" && !block["text"].toString().isEmpty()){
                content+=block["text"].toString();
            }
        }else if(type=="content_block_delta"){
            const auto delta=obj["delta"].toObject();
            const QString kind=delta["type"].toString();
            if(kind=="text_delta"){
                const auto text=delta["text"].toString();
                content+=text;
                if(display && !text.isEmpty())display("Chat",text);
            }else if(kind=="thinking_delta"){
                const auto text=delta["thinking"].toString();
                thinking+=text;
                if(display && !text.isEmpty())display("Thinking",text);
            }else if(kind=="input_json_delta" && calls.contains(index)){
                auto &call=calls[index];
                auto fn=call["function"].toObject();
                fn["arguments"]=fn["arguments"].toString()+delta["partial_json"].toString();
                call["function"]=fn;
            }
        }else if(type=="message_delta"){
            const auto delta=obj["delta"].toObject();
            if(delta["stop_reason"].isString()){
                finish=claudeFinishReason(delta["stop_reason"].toString());
                if(delta["stop_reason"]=="refusal")
                    refusal=delta["stop_details"].toObject()["explanation"].toString("refusal");
            }
            mergeUsage(obj["usage"].toObject());
        }
    }
};
