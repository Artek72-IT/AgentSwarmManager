#include "OperationCatalog.h"
#include <QCryptographicHash>
#include <QJsonObject>

namespace OperationCatalog{

QString alias(const QByteArray &seed,int suffixLength){
    return "cmd_"+QString::fromLatin1(QCryptographicHash::hash(seed,QCryptographicHash::Sha256).toHex().left(suffixLength));
}

QString runToolAlias(const QHash<QString,QString> &masterAliases,const QHash<QString,QString> &reserved,
                     const QString &protocolSeed,int suffixLength){
    QString result=masterAliases.value("run_tool",alias((protocolSeed+"run_tool").toUtf8(),suffixLength));
    if(!reserved.contains("run_tool")){
        const QString seed=protocolSeed+"run_tool";
        int retry=0;
        while(reserved.values().contains(result))
            result=alias((seed+":"+QString::number(++retry)).toUtf8(),suffixLength);
    }
    return result;
}

Result build(const QJsonArray &tools,const Context &context){
    Result out;
    out.tools=tools;
    const bool master=context.actor=="AgentMaster";
    if(!out.tools.isEmpty())out.catalog+="## Available operations (name = alias to call | purpose)\n";
    for(int i=0;i<out.tools.size();++i){
        auto descriptor=out.tools.at(i).toObject();
        auto function=descriptor.value("function").toObject();
        const QString operation=function.value("name").toString();
        QString name=context.promptAliases.value(operation);
        if(name.isEmpty() && master && operation=="run_tool")name=context.runToolAlias;
        if(name.isEmpty()){
            const QByteArray seed=(context.protocolSeed+operation).toUtf8();
            name=alias(seed,context.suffixLength);
            int retry=0;
            while(out.commands.contains(name) || context.promptAliases.values().contains(name) ||
                  (master && name==context.runToolAlias))
                name=alias(seed+":"+QByteArray::number(++retry),context.suffixLength);
        }
        out.commands.insert(name,operation);
        auto parameters=function["parameters"].toObject();
        auto properties=parameters["properties"].toObject();
        properties.insert("da",QJsonObject{{"type","string"},{"enum",QJsonArray{context.actor}}});
        // Every schema field is required by default; these operations have optional fields.
        auto required=parameters["required"].toArray();
        if(operation=="run_tool")required=QJsonArray{"name"};
        if(operation=="invia_script")required=QJsonArray{"name","source","usage_md"};
        if(operation=="list_files")required=QJsonArray{};
        if(operation=="search_text")required=QJsonArray{"query"};
        if(operation=="recall")required=QJsonArray{"step"};
        if(operation=="read_progress")required=QJsonArray{};
        if(operation=="read_wiki")required=QJsonArray{};
        if(operation=="read_card")required=QJsonArray{};
        if(operation=="write_card")required=QJsonArray{"title","refs","sections"};
        if(operation=="search_wiki")required=QJsonArray{"query"};
        if(operation=="read_wiki_source")required=QJsonArray{};
        if(operation=="web_search")required=QJsonArray{"query"};
        if(operation=="estimate")required=QJsonArray{"subject","scenario","options"};
        if(operation=="decide")required=QJsonArray{"profile"};
        if(operation=="read_web_page")required=QJsonArray{"source"};
        if(operation=="record_progress")required=QJsonArray{"kind","note"};
        if(operation=="node_done")required=QJsonArray{"summary"};
        if(operation=="delegate_task")required=QJsonArray{"agent","task"};
        if(operation=="delegate_parallel")required=QJsonArray{"assignments"};
        if(context.handoffNote && operation=="delegate_task"){
            properties["promemoria"]=QJsonObject{{"type","string"},{"description","Your private Markdown note for resuming. State completed work and the next step in two sentences."},{"maxLength",1000}};
            required.append("promemoria");
        }
        if(!context.actionNote.isEmpty()){
            properties.insert("resoconto",QJsonObject{{"type","string"},{"description",context.actionNote},{"minLength",1},{"maxLength",160}});
            required.append("resoconto");
        }
        parameters.insert("properties",properties);
        parameters.insert("required",required);
        function.insert("parameters",parameters);
        const QString description=function.value("description").toString().section(". ",0,0);
        out.catalog+=operation+" = "+name+" | "+description+"\n";
        function.insert("name",name);
        descriptor.insert("function",function);
        out.tools[i]=descriptor;
    }
    const QString guideAlias=out.commands.key("tool_guide");
    if(!guideAlias.isEmpty())
        out.catalog+="To read the current guide, call `"+guideAlias+"`. Pass the exact tool name from the catalog in name.\n";
    return out;
}

}
