#include "WebResearch.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrlQuery>

namespace WebResearch{

QStringList services(){return {tavily,brave};}

QString keyVariable(const QString &service){
    return service==brave?QStringLiteral("BRAVE_SEARCH_API_KEY"):QStringLiteral("TAVILY_API_KEY");
}

QString portal(const QString &service){
    return service==brave?QStringLiteral("https://api-dashboard.search.brave.com/"):QStringLiteral("https://app.tavily.com/");
}

namespace{
QString stripTags(QString text){
    text.remove(QRegularExpression("<[^>]*>"));
    return text.simplified();
}

QString decodeEntities(const QString &text){
    static const QHash<QString,QString> named{{"amp","&"},{"lt","<"},{"gt",">"},{"quot","\""},{"apos","'"},{"nbsp"," "},
        {"ndash",QString(QChar(0x2013))},{"mdash",QString(QChar(0x2014))},{"hellip",QString(QChar(0x2026))},
        {"rsquo",QString(QChar(0x2019))},{"lsquo",QString(QChar(0x2018))},{"rdquo",QString(QChar(0x201D))},
        {"ldquo",QString(QChar(0x201C))},{"euro",QString(QChar(0x20AC))},{"copy",QString(QChar(0xA9))},
        {"reg",QString(QChar(0xAE))},{"trade",QString(QChar(0x2122))},{"deg",QString(QChar(0xB0))},
        {"middot",QString(QChar(0xB7))},{"bull",QString(QChar(0x2022))},{"times",QString(QChar(0xD7))}};
    static const QRegularExpression entity("&(#[0-9]{1,7}|#[xX][0-9A-Fa-f]{1,6}|[A-Za-z]{2,8});");
    QString out;
    qsizetype last=0;
    auto matches=entity.globalMatch(text);
    while(matches.hasNext()){
        const auto match=matches.next();
        out+=QStringView(text).mid(last,match.capturedStart()-last);
        const QString name=match.captured(1);
        QString replacement=match.captured(0);
        if(name.startsWith('#')){
            bool ok=false;
            const uint code=name.at(1).toLower()=='x'?name.mid(2).toUInt(&ok,16):name.mid(1).toUInt(&ok,10);
            if(ok && code>0 && code<=0x10FFFF && (code<0xD800 || code>0xDFFF)){
                const char32_t value=code;
                replacement=QString::fromUcs4(&value,1);
            }
        } else if(named.contains(name))replacement=named.value(name);
        out+=replacement;
        last=match.capturedEnd();
    }
    out+=QStringView(text).mid(last);
    return out;
}
}

SearchRequest searchRequest(const QString &service,const QString &key,const QString &query,int recencyDays,int count,
                            const QString &baseUrl){
    SearchRequest out;
    const QString text=query.simplified();
    if(text.isEmpty()){out.error="Write a search query.";return out;}
    if(text.size()>400){out.error="Keep the search query under 400 characters.";return out;}
    if(key.isEmpty()){out.error="No "+service+" key: the user saves it in the Wiki settings or sets "+keyVariable(service)+".";return out;}
    count=qBound(1,count,20);
    const QString range=recencyDays<=0?QString():recencyDays<=1?"day":recencyDays<=7?"week":recencyDays<=31?"month":"year";
    if(service==brave){
        QUrl url(baseUrl.isEmpty()?QStringLiteral("https://api.search.brave.com/res/v1/web/search"):baseUrl+"/res/v1/web/search");
        QUrlQuery parameters;
        parameters.addQueryItem("q",text);
        parameters.addQueryItem("count",QString::number(count));
        if(!range.isEmpty())parameters.addQueryItem("freshness",range=="day"?"pd":range=="week"?"pw":range=="month"?"pm":"py");
        url.setQuery(parameters);
        out.request=QNetworkRequest(url);
        out.request.setRawHeader("Accept","application/json");
        out.request.setRawHeader("X-Subscription-Token",key.toUtf8());
    } else if(service==tavily){
        out.request=QNetworkRequest(QUrl(baseUrl.isEmpty()?QStringLiteral("https://api.tavily.com/search"):baseUrl+"/search"));
        out.request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
        out.request.setRawHeader("Authorization","Bearer "+key.toUtf8());
        QJsonObject body{{"query",text},{"max_results",count},{"search_depth","basic"},{"topic","general"},
                         {"include_answer",false},{"include_raw_content",false}};
        if(!range.isEmpty())body.insert("time_range",range);
        out.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
    } else {
        out.error="Unknown search service: "+service;return out;
    }
    out.request.setTransferTimeout(30000);
    out.request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    return out;
}

QJsonArray searchResults(const QString &service,const QByteArray &response,int count,QString &error){
    QJsonArray results;
    const auto document=QJsonDocument::fromJson(response);
    if(!document.isObject()){error="The search service did not return JSON.";return results;}
    const auto root=document.object();
    const QJsonArray items=service==brave?root["web"].toObject()["results"].toArray():root["results"].toArray();
    for(const auto &value:items){
        if(results.size()>=count)break;
        const auto item=value.toObject();
        const QString url=item["url"].toString();
        if(!url.startsWith("http://") && !url.startsWith("https://"))continue;
        const QString snippet=service==brave?decodeEntities(stripTags(item["description"].toString())):item["content"].toString().simplified();
        const QString date=service==brave?item["page_age"].toString(item["age"].toString()):item["published_date"].toString();
        results.append(QJsonObject{{"title",decodeEntities(stripTags(item["title"].toString())).left(300)},{"url",url},
            {"snippet",snippet.left(600)},{"date",date.left(40)}});
    }
    error.clear();
    return results;
}

bool acceptableUrl(const QUrl &url,QString &error){
    if(!url.isValid() || (url.scheme()!="https" && url.scheme()!="http") || url.host().isEmpty()){
        error="Use a complete http or https address.";return false;
    }
    if(!url.userInfo().isEmpty()){error="Addresses with a user name or password are not accepted.";return false;}
    const int port=url.port(url.scheme()=="https"?443:80);
    if(port!=443 && port!=80){error="Only the standard ports 80 and 443 are accepted.";return false;}
    QHostAddress literal;
    if(literal.setAddress(url.host()) && !publicAddress(literal)){
        error="This address belongs to this computer or a private network.";return false;
    }
    const QString host=url.host().toLower();
    if(host=="localhost" || host.endsWith(".localhost") || host.endsWith(".local") || host.endsWith(".internal") ||
       host.endsWith(".lan") || host.endsWith(".home.arpa") || !host.contains('.')){
        error="Local host names are not accepted.";return false;
    }
    return true;
}

bool publicAddress(const QHostAddress &address){
    if(address.isNull())return false;
    bool mapped=false;
    const quint32 v4=address.toIPv4Address(&mapped);
    if(address.protocol()==QAbstractSocket::IPv4Protocol || mapped){
        const auto in=[v4](quint32 network,int bits){return (v4>>(32-bits))==(network>>(32-bits));};
        return !(in(0x00000000,8) || in(0x0A000000,8) || in(0x64400000,10) || in(0x7F000000,8) || in(0xA9FE0000,16) ||
                 in(0xAC100000,12) || in(0xC0000000,24) || in(0xC0000200,24) || in(0xC0A80000,16) || in(0xC6120000,15) ||
                 in(0xC6336400,24) || in(0xCB007100,24) || in(0xE0000000,4) || in(0xF0000000,4));
    }
    if(address.protocol()!=QAbstractSocket::IPv6Protocol)return false;
    const Q_IPV6ADDR bytes=address.toIPv6Address();
    if(address.isLoopback() || address.isLinkLocal() || address.isMulticast() || address.isUniqueLocalUnicast() ||
       address.isSiteLocal() || address==QHostAddress::AnyIPv6)return false;
    if(bytes[0]==0x20 && bytes[1]==0x01 && bytes[2]==0x0d && bytes[3]==0xb8)return false;   // documentation
    if(bytes[0]==0x00 && bytes[1]==0x64 && bytes[2]==0xff && bytes[3]==0x9b)return false;   // NAT64 (maps IPv4)
    if(bytes[0]==0x20 && bytes[1]==0x02)return false;                                       // 6to4 (maps IPv4)
    return (bytes[0]&0xE0)==0x20;                                                           // global unicast 2000::/3
}

bool textContent(const QString &contentType){
    const QString type=contentType.section(';',0,0).trimmed().toLower();
    return type.startsWith("text/") || type=="application/xhtml+xml" || type=="application/json" ||
           type=="application/xml" || type=="application/rss+xml" || type=="application/atom+xml" || type.isEmpty();
}

QString pageTitle(const QByteArray &bytes){
    static const QRegularExpression title("<title[^>]*>(.*?)</title>",
        QRegularExpression::CaseInsensitiveOption|QRegularExpression::DotMatchesEverythingOption);
    const auto match=title.match(QString::fromUtf8(bytes.left(262144)));
    return match.hasMatch()?decodeEntities(stripTags(match.captured(1))).left(200):QString();
}

QString pageText(const QByteArray &bytes,const QString &contentType){
    const QString type=contentType.section(';',0,0).trimmed().toLower();
    QString text=QString::fromUtf8(bytes);
    text.replace("\r\n","\n");
    const bool html=type.contains("html") || (type.isEmpty() && text.left(2048).contains(QRegularExpression("<(!doctype html|html|body|p|div)\\b",QRegularExpression::CaseInsensitiveOption)));
    if(!html)return text.trimmed();
    static const QRegularExpression hidden("<(script|style|noscript|svg|template|head|iframe|canvas|ix:header)\\b.*?</\\1\\s*>",
        QRegularExpression::CaseInsensitiveOption|QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression comment("<!--.*?-->",QRegularExpression::DotMatchesEverythingOption);
    // The page's own content: its <main>, else its longest <article>, when it holds enough text; then the site's
    // menus, sidebars and footers are dropped wherever they are (not forms: ASP.NET pages put the whole page in one).
    static const QRegularExpression mainPart("<main\\b[^>]*>(.*)</main\\s*>",
        QRegularExpression::CaseInsensitiveOption|QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression articlePart("<article\\b[^>]*>(.*?)</article\\s*>",
        QRegularExpression::CaseInsensitiveOption|QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression chrome("<(nav|aside|footer|dialog)\\b.*?</\\1\\s*>",
        QRegularExpression::CaseInsensitiveOption|QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression anyTag("<[^>]*>");
    static const QRegularExpression item("<li\\b[^>]*>",QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression cell("</t[dh]\\s*>",QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression block("<(/?(p|div|section|article|header|footer|main|aside|nav|h[1-6]|ul|ol|tr|table|"
        "blockquote|pre|dl|dt|dd|figure|figcaption|form|address)\\b[^>]*|br\\s*/?|hr\\s*/?)>",QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tag("<[^>]*>");
    text.remove(comment);
    text.remove(hidden);
    const auto visibleLength=[](QString part){return part.remove(anyTag).simplified().size();};
    QString content;
    const auto main=mainPart.match(text);
    if(main.hasMatch())content=main.captured(1);
    else{
        for(auto it=articlePart.globalMatch(text);it.hasNext();){
            const QString part=it.next().captured(1);
            if(visibleLength(part)>visibleLength(content))content=part;
        }
    }
    if(visibleLength(content)>=400)text=content;
    text.remove(chrome);
    text.replace(item,"\n- ");
    text.replace(cell," | ");
    text.replace(block,"\n");
    text.remove(tag);
    text=decodeEntities(text);
    QStringList lines;
    for(QString line:text.split('\n')){
        line=line.simplified();
        if(line=="-" || line=="|")continue;
        // Machine data with no spaces (XBRL contexts, tracking strings) and skip links are not readable text.
        if(line.size()>160 && !line.contains(' '))continue;
        if(line.startsWith("Skip to ",Qt::CaseInsensitive) && line.size()<40)continue;
        if(line.endsWith(" |"))line.chop(2);
        if(line.isEmpty()){
            if(!lines.isEmpty() && !lines.last().isEmpty())lines.append(QString());
            continue;
        }
        lines.append(line);
    }
    while(!lines.isEmpty() && lines.last().isEmpty())lines.removeLast();
    return lines.join('\n');
}

QString sourceFileName(const QUrl &url){
    QString host=url.host().toLower();
    if(host.startsWith("www."))host=host.mid(4);
    host.replace(QRegularExpression("[^a-z0-9.-]"),"_");
    QString slug=url.path().toLower();
    slug.replace(QRegularExpression("[^a-z0-9]+"),"-");
    slug=slug.mid(slug.size()>40?slug.size()-40:0);
    while(slug.startsWith('-'))slug.remove(0,1);
    while(slug.endsWith('-'))slug.chop(1);
    const QString hash=QString::fromLatin1(QCryptographicHash::hash(url.toString(QUrl::FullyEncoded).toUtf8(),
        QCryptographicHash::Sha256).toHex().left(8));
    return host.left(60)+(slug.isEmpty()?QString():"-"+slug)+"-"+hash+".md";
}

QString topicFileName(const QString &title){
    QString name=title.simplified();
    name.replace(QRegularExpression(R"([<>:"/\\|?*\x00-\x1F#\[\]^])"),"-");
    name=name.simplified();
    while(name.endsWith('.') || name.endsWith(' '))name.chop(1);
    while(name.startsWith('.') || name.startsWith('-'))name.remove(0,1);
    name=name.left(80).trimmed();
    static const QRegularExpression reserved("^(con|prn|aux|nul|com[0-9]|lpt[0-9])$",QRegularExpression::CaseInsensitiveOption);
    if(name.isEmpty() || reserved.match(name).hasMatch())return {};
    return name+".md";
}

}
