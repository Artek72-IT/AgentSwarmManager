#pragma once
#include <QtCore>

namespace AgentContents {
inline bool isSourceFile(const QString &name){
    const QString extension=QFileInfo(name).suffix().toLower();
    return extension=="py" || extension=="cpp" || extension=="h" || extension=="hpp";
}

// Characters as a reader counts them: Unicode code points, line breaks included; carriage returns, a byte-order
// mark and leading or trailing blank space excluded.
inline qsizetype characters(QString text){
    text.remove('\r');
    if(text.startsWith(QChar(0xFEFF)))text.remove(0,1);
    return text.trimmed().toUcs4().size();
}

// The text without its first line when that line is a Markdown heading, such as a chapter title.
inline QString withoutTitle(QString text){
    text.remove('\r');
    if(text.startsWith(QChar(0xFEFF)))text.remove(0,1);
    text=text.trimmed();
    if(!text.startsWith('#'))return text;
    const qsizetype end=text.indexOf('\n');
    return end<0?QString():text.mid(end+1).trimmed();
}

inline void remember(QJsonObject &snapshot,const QString &actor,bool persistent,
                     const QString &key,const QString &exchange) {
    static const QString session=QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto actors=snapshot.value("agentContents").toObject();
    auto entries=actors.value(actor).toObject();
    const QString scope=persistent?QStringLiteral("task"):session;
    QJsonArray items;
    if(entries.value("scope").toString()==scope)items=entries.value("items").toArray();
    for(int i=0;i<items.size();++i){
        if(items[i].toObject().value("key").toString()==key){items.removeAt(i);break;}
    }
    if(!key.isEmpty())items.append(QJsonObject{{"key",key},{"exchange",exchange}});
    actors[actor]=QJsonObject{{"scope",scope},{"items",items}};
    snapshot["agentContents"]=actors;
}

inline QString markdown(const QJsonArray &items,const QString &current,int byteBudget,const QString &lastCall={}) {
    QString result;
    int omitted=0;
    for(int i=items.size()-1;i>=0;--i){
        const QString exchange=items[i].toObject().value("exchange").toString();
        if(i==items.size()-1 && exchange==current)continue;
        const int size=exchange.toUtf8().size()+2;
        if(size>byteBudget){++omitted;continue;}
        result.prepend("\n\n"+exchange);
        byteBudget-=size;
    }
    if(omitted)result.prepend(QString("\n\n%1 earlier results omitted to fit the context.").arg(omitted));
    if(!result.isEmpty())result.prepend("\n\n## Earlier content from the Manager");
    if(!lastCall.isEmpty())result+="\n\n## Last command sent to the Manager\n"+lastCall;
    if(!current.isEmpty())result+="\n\n## Latest Manager result\n"+current;
    return result;
}
}
