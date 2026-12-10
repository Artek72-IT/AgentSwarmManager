#pragma once
#include <QtCore>
#include <functional>

// One accumulator per HTTP response. Keep UTF-8 bytes until a full SSE line arrives.
// Consumes successive local chat chunks and assembles the reply used by dispatch.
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
        for(const auto &call:calls)tools.append(call);
        if(!tools.isEmpty())message["tool_calls"]=tools;
        return {{"usage",usage},{"choices",QJsonArray{QJsonObject{{"message",message},{"finish_reason",finish}}}}};
    }
    QString problem;
private:
    QByteArray pending,event;
    QString role,content,thinking,finish;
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
};
