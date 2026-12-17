// Checks the web research helpers of AgentWiki (WebResearch.cpp): search requests and results, the address check before a
// download, page text, file names.
// Usage: WebResearchTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../WebResearch.h"
#include <QFile>
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrlQuery>
#include <cstdio>

namespace{

int passed=0, failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

bool isPublic(const char *address){return WebResearch::publicAddress(QHostAddress(QString::fromLatin1(address)));}

bool accepted(const char *url){
    QString error;
    return WebResearch::acceptableUrl(QUrl(QString::fromLatin1(url)),error);
}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    using namespace WebResearch;
    // WebResearchTest page.html: print the text a saved page would get, to check the extraction on real pages.
    if(argc==2){
        QFile file(QString::fromLocal8Bit(argv[1]));
        if(!file.open(QIODevice::ReadOnly))return 2;
        std::fputs(pageText(file.readAll(),"text/html").toUtf8().constData(),stdout);
        return 0;
    }

    // Search requests.
    {
        auto r=searchRequest(tavily,"tvly-k","  chip   suppliers ",7,5);
        const auto body=QJsonDocument::fromJson(r.body).object();
        expect(r.error.isEmpty() && r.request.url()==QUrl("https://api.tavily.com/search"),"Tavily posts to /search");
        expect(r.request.rawHeader("Authorization")=="Bearer tvly-k","Tavily sends the key as a bearer token");
        expect(body["query"]=="chip suppliers" && body["max_results"]==5 && body["time_range"]=="week","Tavily body: query, count, week");
        r=searchRequest(tavily,"k","q",0,50);
        expect(!QJsonDocument::fromJson(r.body).object().contains("time_range") &&
               QJsonDocument::fromJson(r.body).object()["max_results"]==20,"Tavily: no date limit, at most 20 results");
        r=searchRequest(brave,"bk","copper price",30,10,"http://127.0.0.1:5000");
        const QUrlQuery query(r.request.url());
        expect(r.body.isEmpty() && r.request.url().path()=="/res/v1/web/search" && r.request.url().host()=="127.0.0.1",
               "Brave: GET, test base address");
        expect(query.queryItemValue("q")=="copper price" && query.queryItemValue("count")=="10" &&
               query.queryItemValue("freshness")=="pm","Brave: q, count, freshness month");
        expect(r.request.rawHeader("X-Subscription-Token")=="bk","Brave sends the key in X-Subscription-Token");
        expect(!searchRequest(tavily,"","q",0,5).error.isEmpty(),"no key: the query is not sent");
        expect(!searchRequest(tavily,"k","   ",0,5).error.isEmpty(),"empty query refused");
        expect(searchRequest(brave,"k","q",400,5).request.url().query().contains("freshness=py"),"more than a month: a year");
    }
    // Search results.
    {
        QString error;
        auto results=searchResults(tavily,R"({"results":[{"title":"A","url":"https://a.example/x","content":"  text  here ",)"
            R"("published_date":"2026-12-01"},{"title":"bad","url":"ftp://b"},{"title":"C","url":"http://c.example","content":"c"}]})",5,error);
        expect(error.isEmpty() && results.size()==2,"Tavily results without non-web addresses");
        expect(results[0].toObject()["snippet"]=="text here" && results[0].toObject()["date"]=="2026-12-01","Tavily snippet and date");
        results=searchResults(brave,R"({"web":{"results":[{"title":"<strong>Copper</strong> &amp; chips","url":"https://d.example",)"
            R"("description":"Price of <strong>copper</strong>","page_age":"2026-11-30T10:00:00"}]}})",5,error);
        expect(results.size()==1 && results[0].toObject()["title"]=="Copper & chips" &&
               results[0].toObject()["snippet"]=="Price of copper","Brave: markup removed, entities decoded");
        searchResults(tavily,"not json",5,error);
        expect(!error.isEmpty(),"a response that is not JSON is an error");
        results=searchResults(tavily,R"({"results":[{"url":"https://1.example"},{"url":"https://2.example"},{"url":"https://3.example"}]})",2,error);
        expect(results.size()==2,"at most the requested count");
    }
    // Addresses.
    {
        for(const char *address:{"127.0.0.1","10.1.2.3","172.16.0.1","172.31.255.255","192.168.1.10","169.254.169.254",
                                 "100.64.0.1","0.0.0.0","224.0.0.1","255.255.255.255","::1","fe80::1","fd00::1","::",
                                 "::ffff:127.0.0.1","::ffff:192.168.0.1","64:ff9b::7f00:1","2002:7f00:1::1","2001:db8::1"})
            expect(!isPublic(address),QString("not public: %1").arg(address));
        for(const char *address:{"8.8.8.8","1.1.1.1","172.32.0.1","151.101.1.69","2606:4700::1111","::ffff:8.8.8.8"})
            expect(isPublic(address),QString("public: %1").arg(address));
        expect(accepted("https://www.sec.gov/cgi-bin/browse-edgar?action=getcompany"),"https URL accepted");
        expect(accepted("http://example.com/a"),"http URL accepted");
        for(const char *url:{"file:///C:/x","ftp://example.com","https://localhost/","https://127.0.0.1/","https://[::1]/",
                             "https://user:pw@example.com/","https://example.com:8080/","https://intranet/","https://nas.local/",
                             "https://192.168.1.1/admin"})
            expect(!accepted(url),QString("refused: %1").arg(url));
    }
    // Page text.
    {
        const QByteArray html="<!DOCTYPE html><html><head><title>Acme &amp; Co</title><style>p{color:red}</style></head>"
            "<body><script>var x='<p>hidden</p>';</script><h1>Acme</h1><p>Makes <b>servers</b>.&nbsp;Uses&#160;copper &#x2014; a lot.</p>"
            "<ul><li>Chips</li><li>Cooling</li></ul><table><tr><td>Q1</td><td>10</td></tr></table><!-- note --></body></html>";
        const QString text=pageText(html,"text/html; charset=utf-8");
        expect(text=="Acme\n\nMakes servers. Uses copper \u2014 a lot.\n\n- Chips\n- Cooling\n\nQ1 | 10",
               "HTML text: "+QString(text).replace('\n',"\\n"));
        expect(pageTitle(html)=="Acme & Co","page title");
        expect(pageText("a,b\r\n1,2\r\n","text/csv")=="a,b\n1,2","CSV kept as it is");
        const QString body=QString("The quarterly results were strong. ").repeated(15);
        const QByteArray site=("<html><body><a href='#c'>Skip to main content</a><nav><ul><li>Home</li><li>Stocks</li></ul></nav>"
            "<header><p>Site header</p></header><main><h1>Results</h1><p>"+body+"</p><aside>Related: other news</aside>"
            "</main><footer><p>Copyright 2026</p></footer></body></html>").toUtf8();
        const QString cleaned=pageText(site,"text/html");
        expect(cleaned.startsWith("Results\n\nThe quarterly") && !cleaned.contains("Home") && !cleaned.contains("Site header") &&
               !cleaned.contains("Related") && !cleaned.contains("Copyright") &&
               !cleaned.contains("Skip to"),"main content without menus, sidebars and footers: "+QString(cleaned).left(80));
        const QByteArray articles=("<html><body><nav>Menu</nav><article><p>Short teaser.</p></article><article><h2>Story</h2><p>"+
            body+"</p></article><footer>Contacts</footer></body></html>").toUtf8();
        const QString story=pageText(articles,"text/html");
        expect(story.startsWith("Story") && !story.contains("teaser") && !story.contains("Contacts"),"the longest article");
        const QByteArray small="<html><body><nav>Menu</nav><main><p>Too short to trust.</p></main><p>Other text.</p></body></html>";
        const QByteArray webForms=("<html><body><form action='default.aspx'><nav>Web Menu</nav><div><h1>Q3 results</h1><p>"+body+
            "</p></div><footer>Contacts</footer></form></body></html>").toUtf8();
        const QString aspx=pageText(webForms,"text/html");
        expect(aspx.startsWith("Q3 results") && !aspx.contains("Web Menu") && !aspx.contains("Contacts"),"a page inside one form (ASP.NET)");
        const QString kept=pageText(small,"text/html");
        expect(kept.contains("Too short") && kept.contains("Other text") && !kept.contains("Menu"),"a short main keeps the whole page");
        const QByteArray filing=("<html><body><div style='display:none'><ix:header><ix:hidden>falseAugust302026FY</ix:hidden></ix:header></div>"
            "<p>"+QString("x").repeated(200)+"</p><p>Annual report text.</p></body></html>").toUtf8();
        const QString annual=pageText(filing,"text/html");
        expect(annual=="Annual report text.","XBRL header and machine strings dropped: "+annual.left(60));
        expect(textContent("text/html; charset=UTF-8") && textContent("application/json") && !textContent("application/pdf") &&
               !textContent("image/png"),"downloaded content types");
    }
    // File names.
    {
        const QString name=sourceFileName(QUrl("https://www.Example.com/Investors/Annual-Report.html?x=1"));
        expect(name.startsWith("example.com-investors-annual-report-html-") && name.endsWith(".md") && name.size()==QString("example.com-investors-annual-report-html-").size()+11,
               "web source file name: "+name);
        expect(sourceFileName(QUrl("https://a.example/x"))!=sourceFileName(QUrl("https://a.example/x?page=2")),"different URLs, different files");
        expect(topicFileName("NVDA - NVIDIA Corporation")=="NVDA - NVIDIA Corporation.md","topic file name");
        expect(topicFileName("a/b:c?")=="a-b-c-.md","unsafe characters replaced");
        expect(topicFileName("..")=="" && topicFileName("CON")=="" && topicFileName("   ")=="","names that cannot be files");
    }

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
