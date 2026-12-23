#include "CallValidation.h"
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <algorithm>

namespace Calls{

bool readOnly(const QString &operation){
    static const QSet<QString> operations{
        "read_file","read_progress","read_wiki","search_wiki","read_card","list_files","search_text","list_tools","tool_guide","recall",
        "verify_file","verify_html"};
    return operations.contains(operation);
}

QJsonObject arguments(const QJsonObject &function,bool local){
    const auto raw=function.value("arguments");
    auto fields=local && raw.isObject()?raw.toObject():QJsonDocument::fromJson(raw.toString().toUtf8()).object();
    if(local && !fields.contains("messaggio") && fields.value("message").isString())
        fields.insert("messaggio",fields.take("message"));
    return fields;
}

QString takeActionNote(QJsonObject &args){
    QString note=args.take("resoconto").toString().trimmed();
    if(note.size()>160 && !note.contains('\n') && !note.contains('\r')){
        qsizetype end=159;
        if(note.at(end-1).isHighSurrogate())--end;
        note=note.left(end)+QChar(0x2026);
    }
    return note;
}

bool validActionNote(const QString &note){
    return !note.isEmpty() && note.size()<=160 && !note.contains('\n') && !note.contains('\r');
}

static QString operationOf(const QJsonValue &call,const QHash<QString,QString> &commands,const QString &fallback=QString()){
    return commands.value(call.toObject().value("function").toObject().value("name").toString(),fallback);
}

bool endsSequence(const QString &operation){
    static const QSet<QString> operations{"finish_task","report_blocked","return_result","delegate_task","delegate_parallel","submit_python",
        "submit_script","submit_cpp_file","invia_script","submit_flow","node_done","finish_research"};
    return operations.contains(operation);
}

Selection select(const QJsonArray &calls,const QHash<QString,QString> &commands,const QString &actor,bool local,bool isolatedReview){
    Q_UNUSED(actor);
    Selection out;
    out.calls=calls;
    if(local || isolatedReview || calls.size()<2)return out;
    out.readOnlyBatch=std::all_of(calls.constBegin(),calls.constEnd(),[&](const QJsonValue &entry){return readOnly(operationOf(entry,commands));});
    if(out.readOnlyBatch)return out;
    static const QSet<QString> terminal{"finish_task","report_blocked","return_result"};
    for(qsizetype i=0;i+1<calls.size();++i)
        if(terminal.contains(operationOf(calls.at(i),commands)))return out;   // kept whole: rejected as before
    QJsonArray kept;
    for(qsizetype i=0;i<calls.size();++i){
        const QString operation=operationOf(calls.at(i),commands,"unknown");
        const bool closed=!kept.isEmpty() && (kept.size()>=maxSequence ||
            endsSequence(operationOf(kept.last(),commands)));
        if(closed)out.deferredOperations.append(operation);
        else kept.append(calls.at(i));
    }
    out.calls=QJsonArray{kept.first()};
    for(qsizetype i=1;i<kept.size();++i)out.sequence.append(kept.at(i));
    return out;
}

Verdict validate(const QString &alias,QJsonObject &args,const Context &context){
    Verdict out;
    const QString name=context.commands.value(alias);
    static const QStringList localActions{"recall","read_file","read_progress","record_progress","read_wiki","search_wiki","read_wiki_source","publish_wiki","write_file","list_files","search_text","apply_patch","verify_file","verify_html","check_package","install_package","submit_python","submit_script","submit_cpp_file","invia_script","run_python","run_cpp","list_tools","tool_guide","run_tool",
        "submit_flow","node_done",
        "web_search","fetch_url","read_web_page","publish_topic","finish_research","estimate","decide","read_card","write_card"};
    if(localActions.contains(name)){
        auto properties=QJsonObject{};
        for(const auto &descriptor:context.tools){
            auto f=descriptor.toObject()["function"].toObject();
            if(f["name"]==alias) properties=f["parameters"].toObject()["properties"].toObject();
        }
        properties.remove("da");
        properties.remove("resoconto");
        properties.remove("promemoria");
        if(name=="recall"){
            if(!args.contains("offset"))args["offset"]="0";
            if(!args.contains("length"))args["length"]="2048";
        }
        if(name=="read_progress" && !args.contains("offset"))args["offset"]="0";
        if((name=="read_wiki" || name=="search_wiki") && !args.contains("offset"))args["offset"]="0";
        if(name=="read_wiki" && !args.contains("path"))args["path"]="Wiki/Index.md";
        if(name=="read_wiki_source"){
            args.remove("offset"); // Older agent prompts may still send it.
            if(!args.contains("observations"))args["observations"]="";
        }
        if(name=="record_progress"){
            for(const QString &field:QStringList{"evidence","state","state_revision"})
                if(properties.contains(field) && !args.contains(field))args[field]="";
        }
        if(name=="list_files" || name=="search_text"){
            if(!args.contains("scope"))args["scope"]="all";
            if(!args.contains("filter"))args["filter"]="";
        }
        if(name=="search_text" && !args.contains("mode"))args["mode"]="literal";
        if(name=="run_tool" || name=="run_python" || name=="run_cpp" || name=="invia_script"){
            if(!args.contains("input"))args["input"]="";
            if(!args.contains("output"))args["output"]="";
        }
        if(name=="run_tool" && !args.contains("files"))properties.remove("files");
        if(name=="web_search" && !args.contains("recency_days"))args["recency_days"]="";
        if(name=="read_web_page" && !args.contains("page"))args["page"]="1";
        if(name=="estimate"){
            if(!args.contains("question"))args["question"]="";
            if(!args.contains("horizon_days"))args["horizon_days"]="";
            if(args.value("options").isString()){
                const auto parsed=QJsonDocument::fromJson(args.value("options").toString().toUtf8());
                if(parsed.isObject())args["options"]=parsed.object();
            }
        }
        if(name=="read_card" && !args.contains("title"))args["title"]="";
        // Lists sent as JSON text are accepted as the lists they encode; Cards::save checks what they contain.
        static const QStringList cardLists{"aliases","refs","sections","links","data"};
        if(name=="write_card")
            for(const auto &key:cardLists){
                if(!args.contains(key))args[key]=QJsonArray{};
                const auto parsed=QJsonDocument::fromJson(args.value(key).toString().toUtf8());
                if(parsed.isArray())args[key]=parsed.array();
            }
        if(name=="decide"){
            if(!args.contains("input"))args["input"]=QJsonObject{};
            if(args.value("input").isString()){
                const auto parsed=QJsonDocument::fromJson(args.value("input").toString().toUtf8());
                if(parsed.isObject())args["input"]=parsed.object();
            }
        }
        // Evidence sent as JSON text is accepted as the list it encodes.
        if(name=="publish_topic" && args.value("evidence").isString()){
            const auto parsed=QJsonDocument::fromJson(args.value("evidence").toString().toUtf8());
            if(parsed.isArray())args["evidence"]=parsed.array();
        }
        // A flow sent as JSON text is accepted as the object it encodes.
        if(name=="submit_flow" && args.value("flow").isString()){
            const auto parsed=QJsonDocument::fromJson(args.value("flow").toString().toUtf8());
            if(parsed.isObject())args["flow"]=parsed.object();
        }
        // run_tool.files and submit_flow.flow are objects, publish_topic.evidence a list; every other field is text.
        const auto fieldType=[&name](const QString &key,const QJsonValue &value){
            if(name=="run_tool" && key=="files")return value.isObject();
            if(name=="submit_flow" && key=="flow")return value.isObject();
            if(name=="estimate" && key=="options")return value.isObject();
            if(name=="write_card" && cardLists.contains(key))return value.isArray();
            if(name=="decide" && key=="input")return value.isObject();
            if(name=="publish_topic" && key=="evidence"){
                if(!value.isArray())return false;
                for(const auto &item:value.toArray())
                    if(!item.isObject() || !item.toObject().value("source").isString() || !item.toObject().value("quote").isString())return false;
                return true;
            }
            return value.isString();
        };
        bool valid=args.keys()==properties.keys();
        for(auto field=args.constBegin();field!=args.constEnd();++field)
            valid=valid && fieldType(field.key(),field.value());
        if(valid)out.action=name;
        else{
            QStringList missing,unexpected,wrongType;
            for(const QString &key:properties.keys())if(!args.contains(key))missing.append(key);
            for(auto field=args.constBegin();field!=args.constEnd();++field){
                if(!properties.contains(field.key())){unexpected.append(field.key());continue;}
                if(!fieldType(field.key(),field.value()))wrongType.append(field.key());
            }
            QStringList parts;
            if(!unexpected.isEmpty())parts.append("unexpected fields: "+unexpected.join(", "));
            if(!missing.isEmpty())parts.append("missing fields: "+missing.join(", "));
            if(!wrongType.isEmpty())parts.append("fields with wrong type: "+wrongType.join(", "));
            out.rejection=name+": "+parts.join("; ")+". Accepted fields: "+properties.keys().join(", ")+".";
            if((name=="submit_cpp_file" || name=="submit_script") && unexpected.contains("source")){
                const QString inlineCommand=name=="submit_cpp_file"?"compile_cpp":"submit_python";
                const QString inlineAlias=context.commands.key(inlineCommand);
                out.rejection+=" "+name+" submits a file already saved in the project. To pass the source inline, use "+
                    (inlineAlias.isEmpty()?inlineCommand:inlineAlias+" ("+inlineCommand+")")+
                    (inlineCommand=="compile_cpp"?" with name ending in .exe.":".");
            }
        }
    }
    if(name=="return_result" && args.size()==1 && !args.value("result").toString().trimmed().isEmpty())out.action=name;
    if(name=="report_blocked" && args.size()==1 && !args.value("reason").toString().trimmed().isEmpty())out.action=name;
    if(name=="finish_task" && context.actor=="AgentMaster" && args.size()==1 && !args.value("summary").toString().trimmed().isEmpty())out.action=name;
    if(name=="build_revision" && context.actor=="AgentMaster" && !context.approvedRevision.isEmpty() && context.approvedRevision==context.reviewRun &&
       args.size()==1 && args.value("revision").toString()==context.approvedRevision)out.action=name;
    if(name=="read_page" && args.size()==1){
        QUrl url(args.value("url").toString(),QUrl::StrictMode);
        if(url.isValid() && url.scheme()=="https" && url.port(443)==443 && url.userInfo().isEmpty() &&
           url.host().compare(context.allowedSite,Qt::CaseInsensitive)==0)out.action=name;
    }
    if(name=="compile_cpp"){
        const bool exeName=QRegularExpression(R"(\A[A-Za-z0-9_-][A-Za-z0-9_.-]*\.exe\z)",QRegularExpression::CaseInsensitiveOption).match(args["name"].toString()).hasMatch();
        const bool guide=!args.value("usage_md").toString().trimmed().isEmpty();
        const bool source=!args.value("source").toString().trimmed().isEmpty() && !args.value("source").toString().contains(QChar::Null);
        if(args.size()==3 && exeName && guide && source)out.action=name;
        else{
            QStringList problems;
            if(args.size()!=3)problems.append("expected exactly the fields name, source, usage_md");
            if(!exeName)problems.append("name must be an executable name ending in .exe");
            if(!source)problems.append("source is empty or invalid");
            if(!guide)problems.append("usage_md is empty");
            out.rejection="compile_cpp: "+problems.join("; ")+".";
        }
    }
    if(name=="review_source" && args.size()==3 && args.value("score").toInteger(-1)>=0 && args.value("score").toInteger(-1)<=100 &&
       args.value("violation").isBool() && !args.value("reason").toString().trimmed().isEmpty())out.action=name;
    const bool validDocuments=!args.contains("documents") ||
        (args.value("documents").isArray() && args.value("documents").toArray().size()<=16);
    if(name=="delegate_parallel" && args.size()==1 && args.value("assignments").isArray()){
        const auto list=args.value("assignments").toArray();
        QStringList problems;
        if(list.size()<2 || list.size()>8)problems.append("assignments must list 2 to 8 parts");
        for(qsizetype i=0;i<list.size();++i){
            const auto item=list.at(i).toObject();
            const QString agent=item.value("agent").toString();
            const bool documents=!item.contains("documents") ||
                (item.value("documents").isArray() && item.value("documents").toArray().size()<=16);
            if(!list.at(i).isObject() || item.size()!=2+int(item.contains("documents")) || !documents ||
               item.value("task").toString().trimmed().isEmpty() || (agent!="AgentCoder" && agent!="AgentWorker"))
                problems.append(QString("part %1 needs agent (AgentCoder or AgentWorker), task and optional documents").arg(i+1));
        }
        if(problems.isEmpty())out.action=name;
        else out.rejection="delegate_parallel: "+problems.join("; ")+".";
    }
    if(name=="delegate_task" && validDocuments && args.size()==2+int(args.contains("documents")) &&
       !args.value("task").toString().trimmed().isEmpty()){
        const QString target=args.value("agent").toString();
        if(context.recipients.contains(target) || context.eligibleCoders.contains(target))out.action=name;
    }
    return out;
}

Footer readFooter(QString &answer,const QString &runActor){
    Footer out;
    const int footerStart=answer.trimmed().lastIndexOf('\n')+1;
    answer=answer.trimmed();
    out.fields=QJsonDocument::fromJson(answer.mid(footerStart).toUtf8()).object();
    out.present=out.fields.contains("da") || out.fields.contains("destinatario_proposto");
    out.senderValid=!out.fields.contains("da") || out.fields.value("da").toString()==runActor;
    if(out.present && out.senderValid)answer=answer.left(footerStart).trimmed();
    return out;
}

bool footerValid(const Footer &footer,const QString &action,const QJsonObject &args){
    const bool hasRecipient=footer.fields.contains("destinatario_proposto");
    return !footer.present || (footer.senderValid &&
        footer.fields.size()==int(footer.fields.contains("da"))+int(hasRecipient) &&
        (!hasRecipient || (action=="delegate_task" &&
            footer.fields.value("destinatario_proposto").toString()==args.value("agent").toString())));
}

QString rateLimitDetail(const QJsonObject &error,bool validDelay,int seconds){
    const QString code=error.value("code").toString();
    const QString type=error.value("type").toString();
    QString detail="HTTP 429 | no reason provided";
    if(code=="insufficient_quota" || type=="insufficient_quota")
        detail="HTTP 429 | insufficient API quota";
    else if(code=="rate_limit_exceeded" || type=="rate_limit_exceeded")
        detail="HTTP 429 | temporary request or token limit";
    if(validDelay && seconds>=0)detail+=QString(" | retry after %1 s").arg(seconds);
    return detail;
}

}
