// Checks the text rules of the read-only operations in ReadTools.cpp, without the Manager, files or a database.
// Usage: ReadToolsTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../ReadTools.h"
#include <QCoreApplication>
#include <cstdio>

using namespace Reads;

namespace{

int passed=0, failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);

    {   // recall arguments.
        const auto ok=recallRequest({{"step","3"},{"offset","0"}});
        expect(ok.valid && ok.step==3 && ok.offset==0 && ok.length==2048,"recall defaults to 2048 characters");
        expect(recallRequest({{"step","3"},{"offset","10"},{"length","8192"}}).valid,"length 8192 accepted");
        for(const QJsonObject &bad:{QJsonObject{{"step","0"},{"offset","0"}},QJsonObject{{"step","x"},{"offset","0"}},
                                    QJsonObject{{"step","1"},{"offset","-1"}},QJsonObject{{"step","1"},{"offset","0"},{"length","8193"}},
                                    QJsonObject{{"step","1"},{"offset","0"},{"length","0"}},QJsonObject{{"step",1},{"offset","0"}}})
            expect(!recallRequest(bad).valid,"recall refused: "+QString::number(bad.value("step").toInt())+"/"+bad.value("offset").toString()+"/"+bad.value("length").toString());
    }
    {   // recall pages.
        const QString details="Command: x\n\n"+QString(100,'a');
        const QString first=recallPage(details,4,0,50);
        expect(first.startsWith(QString("Step 4, characters 0–50 of %1.\nTo continue, use recall(step=4, offset=50, length=50).\n").arg(details.size())),"first page with continuation");
        const QString last=recallPage(details,4,100,50);
        expect(last.startsWith(QString("Step 4, characters 100–%1 of %1.\n").arg(details.size())) && !last.contains("To continue"),"last page without continuation");
        expect(recallPage(details,4,details.size(),10)=="End of step 4.","past the end");
        const QString emoji=QString::fromUtf8("\xF0\x9F\x98\x80");
        const QString pairs="ab"+emoji+emoji;
        const QString cut=recallPage(pairs,1,0,3);
        expect(cut.endsWith("\nab") && cut.contains("characters 0–2 of 6"),"a page never ends inside a pair");
        const QString inside=recallPage(pairs,1,3,2);
        expect(inside.contains("characters 4–6 of 6") && inside.endsWith(emoji),"a page never starts inside a pair");
        const QString single=recallPage(pairs,1,2,1);
        expect(single.contains("characters 2–4 of 6") && single.endsWith(emoji+QString()) ,"a one-character page takes the whole pair");
    }
    {   // list_files and search_text arguments.
        expect(!searchRequest({},false).error.isEmpty(),"list_files without scope refused (the call check fills scope=all)");
        const auto list=searchRequest({{"scope","all"}},false);
        expect(list.error.isEmpty() && list.scope=="all" && !list.search,"list_files scope=all");
        expect(searchRequest({{"scope","task"}},false).scope=="all","list_files scope=task lists everything");
        expect(searchRequest({{"scope","progetto"},{"query","x"}},true).scope=="project","Italian scope accepted");
        expect(searchRequest({{"scope","tutti"},{"query","x"}},true).scope=="all","tutti is all");
        expect(searchRequest({{"scope","disk"},{"query","x"}},true).error=="Use scope=project, task or all.","invalid scope");
        expect(searchRequest({{"filter","  a\\b  "},{"query","x"}},true).filter=="a/b","search filter trimmed, slashes normalized");
        expect(searchRequest({{"filter"," a "}},false).filter==" a ","list filter kept as is");
        expect(searchRequest({{"query"," "}},true).error.startsWith("query must contain"),"empty query refused");
        expect(searchRequest({{"query","a\nb"}},true).error.startsWith("query must contain"),"multi-line query refused");
        expect(searchRequest({{"query",QString(161,'q')}},true).error.startsWith("query must contain"),"long query refused");
        expect(searchRequest({{"query","x"},{"mode","regex"}},true).error=="Use mode=literal or mode=terms.","invalid mode");
        const auto terms=searchRequest({{"query","piece, value  A"},{"mode","terms"}},true);
        expect(terms.terms==QStringList({"piece","value","A"}),"terms split on spaces and commas");
        expect(searchRequest({{"query",",,"},{"mode","terms"}},true).error=="Include at least one search term.","no terms");
        expect(searchRequest({{"query","a b"}},true).terms==QStringList{"a b"},"literal keeps the query");
    }
    {   // Line matching.
        QStringList paths;
        expect(matchLines(u"x\npiece,10\nPIECE value,20\nvalue",QStringList{"piece","value"},"task | data.csv",paths) &&
               paths==QStringList{"task | data.csv:3 | PIECE value,20"},"every term on the same line, case-insensitive");
        QStringList longLine;
        matchLines(QString(100,'a')+"needle"+QString(300,'b'),QStringList{"needle"},"p",longLine);
        expect(longLine.first().startsWith("p:1 | "+QString(40,'a')+"needle") && longLine.first().size()==QString("p:1 | ").size()+200,"excerpt starts 40 before the match, 200 long");
        QStringList full;
        for(int i=0;i<40;++i)full.append("x");
        expect(!matchLines(u"hit",QStringList{"hit"},"p",full) && full.size()==40,"limit reached");
    }
    {   // Reports.
        const auto search=searchRequest({{"query","x"},{"scope","task"}},true);
        Reads::SearchCounts none;
        expect(searchReport(search,{},none)=="No files in scope=task. ProjectDocuments is in scope=project.","no files in scope");
        const auto filtered=searchRequest({{"query","x"},{"scope","project"},{"filter","abc"}},true);
        expect(searchReport(filtered,{},none)=="No files matched filter 'abc' in scope=project. TaskFiles is in scope=task.","no files match the filter");
        Reads::SearchCounts some; some.eligible=3; some.searched=2; some.unreadable=1;
        expect(searchReport(search,{},some)=="No matches in 2 searched files. Literal mode requires consecutive text. For separate terms or CSV columns, use mode=terms.\nFiles skipped due to format, size or access: 1.","no matches, literal hint, skipped files");
        Reads::SearchCounts unreadable; unreadable.eligible=2; unreadable.unreadable=2;
        expect(searchReport(search,{},unreadable).startsWith("No matching files could be searched."),"nothing searchable");
        Reads::SearchCounts cut; cut.truncated=true;
        expect(searchReport(search,{"a:1 | x"},cut)=="a:1 | x\nPartial search. Narrow the filter.","partial search");
        const auto list=searchRequest({{"scope","all"}},false);
        Reads::SearchCounts many; many.listed=125;
        QStringList listed;
        for(int i=0;i<120;++i)listed.append("f");
        expect(searchReport(list,listed,many).endsWith("\n5 files omitted. Narrow the filter."),"list_files omits beyond 120");
        expect(searchReport(list,{},Reads::SearchCounts{})=="No matching files.","empty listing");
    }
    {   // Fenced contents.
        expect(fencedFileContents("hello")=="File contents for the assigned task:\n```text\nhello\n```\nEnd of file contents.","default fence");
        expect(fencedFileContents("a\n`````\nb").contains("\n``````text\n"),"fence longer than any run inside");
    }

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
