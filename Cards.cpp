#include "Cards.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <algorithm>

namespace Cards{

namespace{

QString clean(const QJsonValue &value){return value.toString().simplified();}

// Quotes are compared without regard to line breaks, spacing, quote marks and Markdown emphasis.
QString plain(QString text){
    static const QRegularExpression marks("[*_`]|^[ \\t]*>",QRegularExpression::MultilineOption);
    text.remove(marks);
    text.replace(QChar(0x2019),'\'').replace(QChar(0x2018),'\'').replace(QChar(0x201C),'"').replace(QChar(0x201D),'"');
    return text.simplified();
}

QStringList names(const QString &title,const QJsonObject &card){
    QStringList out{title};
    for(const auto &alias:card.value("aliases").toArray())out.append(alias.toString());
    return out;
}

bool validName(const QString &name){
    return name.size()>=2 && name.size()<=80 && !name.contains(QRegularExpression("[\\[\\]<>|#*`\\\\]"));
}

}

QString find(const QJsonObject &store,const QString &name){
    const QString wanted=name.simplified();
    const auto cards=store.value("cards").toObject();
    for(auto it=cards.begin();it!=cards.end();++it)
        for(const auto &known:names(it.key(),it.value().toObject()))
            if(known.compare(wanted,Qt::CaseInsensitive)==0)return it.key();
    return {};
}

QStringList save(QJsonObject &store,const QJsonObject &request,const QString &today,const Reader &read){
    QStringList problems;
    const QString title=clean(request.value("title"));
    if(!validName(title))return {"title must be 2 to 80 characters, without Markdown marks"};
    auto cards=store.value("cards").toObject();
    const QString existing=find(store,title);
    if(!existing.isEmpty() && existing.compare(title,Qt::CaseInsensitive)!=0)
        return {"\""+title+"\" is an alias of the card \""+existing+"\": use that title"};
    const QString key=existing.isEmpty()?title:existing;
    if(existing.isEmpty() && cards.size()>=maxCards)return {QString("the project already has %1 cards").arg(maxCards)};

    QJsonArray aliases;
    const auto givenAliases=request.value("aliases").toArray();
    if(givenAliases.size()>maxAliases)problems.append(QString("aliases: at most %1").arg(maxAliases));
    for(const auto &value:givenAliases){
        const QString alias=clean(value),owner=find(store,alias);
        if(!validName(alias))problems.append("alias \""+alias+"\": 2 to 80 characters, without Markdown marks");
        else if(!owner.isEmpty() && owner!=key)problems.append("alias \""+alias+"\" belongs to the card \""+owner+"\"");
        else if(alias.compare(key,Qt::CaseInsensitive)!=0)aliases.append(alias);
    }

    QJsonArray refs;
    const auto givenRefs=request.value("refs").toArray();
    if(givenRefs.isEmpty() || givenRefs.size()>maxRefs)problems.append(QString("refs: 1 to %1 references").arg(maxRefs));
    int number=0;
    for(const auto &value:givenRefs){
        const auto item=value.toObject();
        const QString source=item.value("source").toString().trimmed(),quote=clean(item.value("quote")),where=QString("ref %1: ").arg(++number);
        QString text;
        if(quote.size()<15 || quote.size()>maxQuote)problems.append(where+QString("quote must be 15 to %1 characters").arg(maxQuote));
        else if(!read(source,text))problems.append(where+"\""+source+"\" is not a readable project file");
        else if(!plain(text).contains(plain(quote)))problems.append(where+"the quote is not in "+source+": copy it exactly");
        refs.append(QJsonObject{{"source",source},{"quote",quote}});
    }
    const auto validRef=[&refs](const QJsonValue &value){return value.isDouble() && value.toInt()==value.toDouble() && value.toInt()>=1 && value.toInt()<=refs.size();};

    QJsonArray sections;
    const auto givenSections=request.value("sections").toArray();
    if(givenSections.isEmpty() || givenSections.size()>maxSections)problems.append(QString("sections: 1 to %1").arg(maxSections));
    for(const auto &value:givenSections){
        const auto item=value.toObject();
        const QString name=clean(item.value("title"));
        const auto givenRows=item.value("rows").toArray();
        if(!validName(name))problems.append("every section needs a title of 2 to 80 characters");
        if(givenRows.isEmpty() || givenRows.size()>maxRows)problems.append("section \""+name+QString("\": 1 to %1 rows").arg(maxRows));
        QJsonArray rows;
        for(const auto &rowValue:givenRows){
            const auto row=rowValue.toObject();
            const QString text=clean(row.value("text")),where="section \""+name+QString("\" row %1: ").arg(rows.size()+1);
            const auto used=row.value("refs").toArray();
            if(text.isEmpty() || text.size()>maxText)problems.append(where+QString("text of 1 to %1 characters").arg(maxText));
            if(used.isEmpty() || !std::all_of(used.begin(),used.end(),validRef))problems.append(where+"refs must list the numbers of its references");
            rows.append(QJsonObject{{"text",text},{"refs",used}});
        }
        sections.append(QJsonObject{{"title",name},{"rows",rows}});
    }

    QJsonArray data;
    const auto givenData=request.value("data").toArray();
    if(givenData.size()>maxData)problems.append(QString("data: at most %1 files").arg(maxData));
    for(const auto &value:givenData){
        const auto item=value.toObject();
        const QString name=clean(item.value("title")),file=item.value("file").toString().trimmed(),heading=clean(item.value("heading"));
        QString text;
        if(!validName(name))problems.append("every data entry needs a title of 2 to 80 characters");
        if(!read(file,text))problems.append("data \""+name+"\": \""+file+"\" is not a readable project file");
        else if(section(text,heading).trimmed().isEmpty())problems.append("data \""+name+"\": no heading \""+heading+"\" in "+file);
        data.append(QJsonObject{{"title",name},{"file",file},{"heading",heading}});
    }

    QJsonArray links;
    for(const auto &value:store.value("links").toArray())
        if(value.toObject().value("of").toString()!=key)links.append(value);
    const auto givenLinks=request.value("links").toArray();
    if(givenLinks.size()>maxLinks)problems.append(QString("links: at most %1").arg(maxLinks));
    number=0;
    for(const auto &value:givenLinks){
        const auto item=value.toObject();
        const QString other=find(store,item.value("card").toString()),type=clean(item.value("type")),inverse=clean(item.value("inverse")),
            text=clean(item.value("text")),where=QString("link %1: ").arg(++number);
        const auto weight=item.value("weight").toInt();
        if(other.isEmpty() || other==key)problems.append(where+"\""+clean(item.value("card"))+"\" is not another existing card: write that card first");
        if(type.isEmpty() || type.size()>40 || inverse.isEmpty() || inverse.size()>40)
            problems.append(where+"type and inverse of 1 to 40 characters, for example \"supplier\" and \"customer\"");
        if(text.isEmpty() || text.size()>maxText)problems.append(where+QString("text of 1 to %1 characters").arg(maxText));
        if(weight<1 || weight>100)problems.append(where+"weight from 1 to 100");
        for(const auto &known:store.value("links").toArray()){
            const auto link=known.toObject();
            if(!other.isEmpty() && link.value("of")==other && link.value("other")==key &&
               link.value("type").toString().compare(inverse,Qt::CaseInsensitive)==0)
                problems.append(where+"already written on the card \""+other+"\" and shown on both: leave it out");
        }
        if(!validRef(item.value("ref")))problems.append(where+"ref must be the number of its reference");
        else links.append(QJsonObject{{"of",key},{"other",other},{"type",type},{"inverse",inverse},{"weight",weight},{"text",text},
            {"ref",refs.at(item.value("ref").toInt()-1)}});
    }
    if(!problems.isEmpty())return problems;
    cards[key]=QJsonObject{{"updated",today},{"aliases",aliases},{"sections",sections},{"refs",refs},{"data",data}};
    store["version"]=1;
    store["cards"]=cards;
    store["links"]=links;
    return {};
}

QString render(const QJsonObject &store,const QString &title,const Reader &read){
    const auto card=store.value("cards").toObject().value(title).toObject();
    if(card.isEmpty())return {};
    auto refs=card.value("refs").toArray();
    QString out="# "+title+"\n\n";
    QStringList aliases;
    for(const auto &alias:card.value("aliases").toArray())aliases.append(alias.toString());
    out+="Updated "+card.value("updated").toString()+(aliases.isEmpty()?QString():" | also: "+aliases.join(", "))+"\n";
    const auto numbers=[](const QJsonArray &used){QString text;for(const auto &n:used)text+=QString(" [%1]").arg(n.toInt());return text;};
    for(const auto &value:card.value("sections").toArray()){
        const auto item=value.toObject();
        out+="\n## "+item.value("title").toString()+"\n";
        for(const auto &row:item.value("rows").toArray())
            out+="- "+row.toObject().value("text").toString()+numbers(row.toObject().value("refs").toArray())+"\n";
    }
    QList<QPair<int,QString>> links;
    for(const auto &value:store.value("links").toArray()){
        const auto link=value.toObject();
        const bool mine=link.value("of").toString()==title;
        if(!mine && link.value("other").toString()!=title)continue;
        auto index=std::find(refs.begin(),refs.end(),link.value("ref"))-refs.begin();
        if(index==refs.size())refs.append(link.value("ref"));
        links.append({link.value("weight").toInt(),QString("- **%1**: %2, %3%. %4 [%5]\n").arg(link.value(mine?"other":"of").toString(),
            link.value(mine?"type":"inverse").toString()).arg(link.value("weight").toInt()).arg(link.value("text").toString()).arg(index+1)});
    }
    std::stable_sort(links.begin(),links.end(),[](const auto &a,const auto &b){return a.first>b.first;});
    if(!links.isEmpty())out+="\n## Linked cards\n";
    for(const auto &link:links)out+=link.second;
    for(const auto &value:card.value("data").toArray()){
        const auto item=value.toObject();
        QString text;
        out+="\n## "+item.value("title").toString()+"\n";
        if(!read(item.value("file").toString(),text)){out+="(file not available: "+item.value("file").toString()+")\n";continue;}
        text=section(text,item.value("heading").toString()).trimmed();
        out+=text.left(3000)+(text.size()>3000?"\n[continues in "+item.value("file").toString()+"]":"")+"\n";
    }
    out+="\n## References\n";
    int number=0;
    for(const auto &value:refs){
        const auto ref=value.toObject();
        out+=QString("%1. ").arg(++number)+ref.value("source").toString()+": \""+ref.value("quote").toString()+"\"\n";
    }
    return out;
}

QString listing(const QJsonObject &store){
    const auto cards=store.value("cards").toObject();
    if(cards.isEmpty())return "The project has no cards yet.";
    QHash<QString,int> links;
    for(const auto &value:store.value("links").toArray()){
        ++links[value.toObject().value("of").toString()];
        ++links[value.toObject().value("other").toString()];
    }
    QString out="Project cards:\n";
    for(auto it=cards.begin();it!=cards.end();++it){
        const auto all=names(it.key(),it.value().toObject());
        out+="- "+it.key()+(all.size()>1?" ("+all.mid(1).join(", ")+")":QString())+QString(" | %1 links\n").arg(links.value(it.key()));
    }
    return out;
}

QStringList mentioned(const QJsonObject &store,const QString &text){
    QList<QPair<qsizetype,QString>> found;
    const auto cards=store.value("cards").toObject();
    for(auto it=cards.begin();it!=cards.end();++it){
        qsizetype first=-1;
        for(const auto &name:names(it.key(),it.value().toObject())){
            // Short names are often ordinary words in small letters: they count only as written on the card.
            const QRegularExpression whole("(?<![\\p{L}\\p{N}_])"+QRegularExpression::escape(name)+"(?![\\p{L}\\p{N}_])",
                QRegularExpression::UseUnicodePropertiesOption|
                (name.size()<=4?QRegularExpression::NoPatternOption:QRegularExpression::CaseInsensitiveOption));
            const auto match=whole.match(text);
            if(match.hasMatch() && (first<0 || match.capturedStart()<first))first=match.capturedStart();
        }
        if(first>=0)found.append({first,it.key()});
    }
    std::sort(found.begin(),found.end());
    QStringList out;
    for(const auto &item:found)out.append(item.second);
    return out;
}

QString fileName(const QString &title){
    QString slug=title.left(60);
    slug.replace(QRegularExpression("[^A-Za-z0-9_-]+"),"-");
    // The digest keeps apart titles that differ only in the characters replaced.
    return slug+"-"+QString::fromLatin1(QCryptographicHash::hash(title.toCaseFolded().toUtf8(),QCryptographicHash::Sha256).toHex().left(8))+".md";
}

QString section(const QString &markdown,const QString &heading){
    if(heading.trimmed().isEmpty())return markdown;
    static const QRegularExpression mark("^(#{1,6})\\s+(.*?)\\s*#*\\s*$");
    QStringList out;
    int level=0;
    for(const auto &line:markdown.split('\n')){
        const auto match=mark.match(line);
        if(level && match.hasMatch() && match.capturedLength(1)<=level)break;
        if(level)out.append(line);
        else if(match.hasMatch() && match.captured(2).compare(heading.simplified(),Qt::CaseInsensitive)==0)level=int(match.capturedLength(1));
    }
    return out.join('\n');
}

}
