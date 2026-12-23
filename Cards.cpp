#include "Cards.h"
#include <QCryptographicHash>
#include <QHash>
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

QStringList save(QJsonObject &store,const QJsonObject &request,const QString &today,const Reader &read,QStringList *notes){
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

    // The passage behind a fact or a link, checked; the text is optional and says the same in other words.
    QHash<QString,QString> texts;
    const auto passage=[&](const QJsonObject &item,const QString &where){
        const QString source=item.value("source").toString().trimmed(),quote=clean(item.value("quote")),text=clean(item.value("text"));
        if(quote.size()<minQuote || quote.size()>maxQuote)problems.append(where+QString("quote must be %1 to %2 characters").arg(minQuote).arg(maxQuote));
        else{
            if(!texts.contains(source)){
                QString content;
                texts.insert(source,read(source,content)?plain(content):QString());
            }
            if(texts.value(source).isEmpty())problems.append(where+"\""+source+"\" is not a readable project file");
            else if(!texts.value(source).contains(plain(quote)))problems.append(where+"the quote is not in "+source+": copy it exactly");
        }
        if(text.size()>maxText)problems.append(where+QString("text of at most %1 characters").arg(maxText));
        QJsonObject out{{"source",source},{"quote",quote}};
        if(!text.isEmpty() && plain(text)!=plain(quote))out["text"]=text;
        return out;
    };
    QJsonArray facts;
    const auto givenFacts=request.value("facts").toArray();
    if(givenFacts.isEmpty() || givenFacts.size()>maxFacts)problems.append(QString("facts: 1 to %1").arg(maxFacts));
    for(const auto &value:givenFacts){
        const QString where=QString("fact %1: ").arg(facts.size()+1),section=clean(value.toObject().value("section"));
        if(!validName(section))problems.append(where+"section must be a heading of 2 to 80 characters");
        auto fact=passage(value.toObject(),where);
        fact["section"]=section;
        facts.append(fact);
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
    // Links that were waiting for this card, by its title or another name.
    for(qsizetype i=0;i<links.size();++i){
        auto link=links.at(i).toObject();
        const QString other=link.value("other").toString();
        if(other!=key && !cards.contains(other) && names(key,QJsonObject{{"aliases",aliases}}).contains(other,Qt::CaseInsensitive)){
            link["other"]=key;
            links.replace(i,link);
        }
    }
    const auto othersLinks=links;
    const auto givenLinks=request.value("links").toArray();
    if(givenLinks.size()>maxLinks)problems.append(QString("links: at most %1").arg(maxLinks));
    int number=0;
    for(const auto &value:givenLinks){
        const auto item=value.toObject();
        const QString name=clean(item.value("card")),known=find(store,name),other=known.isEmpty()?name:known,
            type=clean(item.value("type")),inverse=clean(item.value("inverse")),where=QString("link %1: ").arg(++number);
        const auto weight=item.value("weight").toInt();
        if(!validName(other) || other.compare(key,Qt::CaseInsensitive)==0)problems.append(where+"card must be the title of another card");
        if(type.isEmpty() || type.size()>40 || inverse.isEmpty() || inverse.size()>40)
            problems.append(where+"type and inverse of 1 to 40 characters, for example \"supplier\" and \"customer\"");
        if(weight<1 || weight>100)problems.append(where+"weight from 1 to 100");
        auto link=passage(item,where);
        const bool written=std::any_of(othersLinks.begin(),othersLinks.end(),[&](const QJsonValue &entry){
            const auto old=entry.toObject();
            return old.value("of").toString()==other && old.value("other").toString()==key &&
                old.value("type").toString().compare(inverse,Qt::CaseInsensitive)==0;
        });
        if(written)continue;   // the other card already has it, and it is shown on both
        if(known.isEmpty() && notes)notes->append("the link to \""+other+"\" waits for that card");
        for(const auto &field:{std::pair{"of",key},std::pair{"other",other},std::pair{"type",type},std::pair{"inverse",inverse}})
            link[QLatin1String(field.first)]=field.second;
        link["weight"]=weight;
        links.append(link);
    }
    if(!problems.isEmpty())return problems;
    const QJsonObject card{{"updated",today},{"aliases",aliases},{"facts",facts},{"data",data}};
    cards[key]=card;
    store["version"]=1;
    store["cards"]=cards;
    store["links"]=links;
    return {};
}

QStringList linked(const QJsonObject &store,const QString &title){
    QList<QPair<int,QString>> found;
    const auto cards=store.value("cards").toObject();
    for(const auto &value:store.value("links").toArray()){
        const auto link=value.toObject();
        const QString of=link.value("of").toString(),other=link.value("other").toString();
        const QString name=of==title?other:other==title?of:QString();
        if(cards.contains(name))found.append({link.value("weight").toInt(),name});
    }
    std::stable_sort(found.begin(),found.end(),[](const auto &a,const auto &b){return a.first>b.first;});
    QStringList out;
    for(const auto &item:found)out.append(item.second);
    out.removeDuplicates();
    return out;
}

QString render(const QJsonObject &store,const QString &title,const Reader &read,bool quotes){
    const auto card=store.value("cards").toObject().value(title).toObject();
    if(card.isEmpty())return {};
    QString out="# "+title+"\n\n";
    QStringList aliases,sources,sections;
    for(const auto &alias:card.value("aliases").toArray())aliases.append(alias.toString());
    out+="Updated "+card.value("updated").toString()+(aliases.isEmpty()?QString():" | also: "+aliases.join(", "))+"\n";
    // A fact is the passage itself, or the agent's wording of it.
    const auto line=[&](const QJsonObject &item){
        const QString source=item.value("source").toString(),quote=item.value("quote").toString(),text=item.value("text").toString();
        if(!sources.contains(source))sources.append(source);
        return (text.isEmpty()?quote:text)+QString(" [%1]\n").arg(sources.indexOf(source)+1)+
            (quotes && !text.isEmpty()?"  > "+quote+"\n":QString());
    };
    const auto facts=card.value("facts").toArray();
    for(const auto &fact:facts)sections.append(fact.toObject().value("section").toString());
    sections.removeDuplicates();
    for(const auto &name:std::as_const(sections)){
        out+="\n## "+name+"\n";
        for(const auto &fact:facts)if(fact.toObject().value("section").toString()==name)out+="- "+line(fact.toObject());
    }
    QList<QPair<int,QString>> links;
    for(const auto &value:store.value("links").toArray()){
        const auto link=value.toObject();
        const bool mine=link.value("of").toString()==title;
        if(!mine && link.value("other").toString()!=title)continue;
        const int weight=link.value("weight").toInt();
        links.append({weight,"- **"+link.value(mine?"other":"of").toString()+"**: "+link.value(mine?"type":"inverse").toString()+
            QString(", %1%. ").arg(weight)+line(link)});
    }
    std::stable_sort(links.begin(),links.end(),[](const auto &a,const auto &b){return a.first>b.first;});
    if(!links.isEmpty())out+="\n## Linked cards\n";
    for(const auto &link:links)out+=link.second;
    for(const auto &value:card.value("data").toArray()){
        const auto item=value.toObject();
        QString text;
        out+="\n## "+item.value("title").toString()+" (current, from "+item.value("file").toString()+")\n";
        if(!read(item.value("file").toString(),text)){out+="(file not available)\n";continue;}
        text=section(text,item.value("heading").toString()).trimmed();
        out+=text.left(3000)+(text.size()>3000?"\n[continues in the file]":"")+"\n";
    }
    out+="\nSources:";
    for(qsizetype i=0;i<sources.size();++i)out+=QString(" [%1] ").arg(i+1)+sources.at(i);
    return out+"\n";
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
