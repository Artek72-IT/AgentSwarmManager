// Checks how PromptHistory.cpp puts an agent's earlier steps into the prompt, without the Manager or a database.
// Usage: PromptHistoryTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../PromptHistory.h"
#include "../../PromptContext.h"
#include <QCoreApplication>
#include <QJsonObject>
#include <cstdio>

using namespace Prompt;

namespace{

int passed=0, failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

QString content(const QJsonArray &messages,qsizetype i){return messages.at(i).toObject().value("content").toString();}
QJsonArray start(){return QJsonArray{QJsonObject{{"role","system"},{"content","Rules."}}};}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);

    {   // Diary notes by step.
        const auto notes=diaryNotes({"- #3 read the CSV\n","  - Manager result: ok","- #x bad","- #12 wrote report.md","text"});
        expect(notes.value(3)=="read the CSV" && notes.value(12)=="wrote report.md" && !notes.contains(1),"diary notes by step");
        expect(notes.value(0)=="bad","a malformed step number reads as 0, as before the extraction");
        expect(compactText("abcdef",4)==QString("abc")+QChar(0x2026) && compactText("abc",4)=="abc","compactText");
    }
    // Steps newest first, as the database returns them.
    const QList<StepRow> rows{
        {6,"read_file","[Manager result] read_file data.csv\nline 1"},
        {5,"recall","[Manager result] recall\nStep 2, characters 0-10 of 10.\npage"},
        {4,"read_file","[Manager result] read_file data.csv\nolder copy"},
        {3,"write_file","[Manager result] write_file report.md\nSaved report.md (10 characters)."},
        {2,"read_file","[Manager result] read_file notes.txt failed\nNot found."},
        {1,"list_files","[Esito Manager] list_files\n3 files"}};
    {   // Classification.
        const auto history=collectSteps(rows,{{3,"saved the report"}},"[Manager result] run_tool x\nok",7,false,0,0);
        expect(history.actions.size()==6 && history.actions.first().startsWith("- #1 · list_files"),"actions oldest first, legacy prefix read");
        expect(history.actions.at(2)=="- #3 · write_file report.md · saved the report · Result: Saved report.md (10 characters).","note and result on the action line");
        expect(history.actions.at(5)=="- #6 · read_file data.csv","a successful read shows no result line");
        expect(history.actions.at(1).endsWith("· Result: Not found."),"a failed read shows its result");
        expect(history.latest==6 && history.archived.size()==6,"latest archived step");
        QList<qint64> results;
        for(const auto &r:history.results)results.append(r.first);
        expect(results==QList<qint64>({6,3,2,1}),"the older read of the same file is dropped");
        expect(history.recalled.size()==1 && history.recalled.first().first==5,"recalled pages apart");
    }
    {   // The current step and the Wiki source step are not archived; a read already shown as current is not repeated.
        const auto history=collectSteps(rows,{},"[Manager result] read_file data.csv\ncurrent",6,true,3,0);
        expect(history.actions.size()==6 && history.archived.size()==4,"current and Wiki source steps not archived");
        QList<qint64> results;
        for(const auto &r:history.results)results.append(r.first);
        expect(results==QList<qint64>({2,1}),"reads of the current file are not repeated; source step skipped");
        expect(collectSteps({},{},"",0,false,0,9).latest==9,"latest starts at the summarized step");
    }
    {   // The steps listed in a message with the results of several calls are already in it: not repeated.
        const auto history=collectSteps(rows,{},"[Manager result] Operation results in order\nSteps: #2, #3\n\n### Step #2",0,false,0,0);
        QList<qint64> results;
        for(const auto &r:history.results)results.append(r.first);
        expect(!results.contains(2) && !results.contains(3) && results.contains(1),"listed steps are not repeated");
        expect(history.actions.size()==6,"listed steps stay among the actions");
        const auto excerpt=collectSteps(rows,{},"[Manager result] Operation results in order\nSteps: #2, #3\n\n### Step #3\n"
            "[Excerpt. Use recall(step=3, length=8192) for the archived result.]",0,false,0,0);
        QList<qint64> kept;
        for(const auto &r:excerpt.results)kept.append(r.first);
        expect(!kept.contains(2) && kept.contains(3),"a step shown as an excerpt stays in the history");
    }
    {   // Archived history for CondenserAgent.
        StepHistory history;
        history.archived={"- #1 · a","- #2 · b"};
        history.results={{2,QString(1500,'x')},{1,"short"}};
        const auto archived=archivedHistory("## Summary of earlier steps\nS\n\n",history);
        expect(archived.full.startsWith("## Summary of earlier steps\nS\n\n## Archived steps\n- #1 · a\n- #2 · b\n\n### Step #2\n"),"summary, then archived steps");
        expect(archived.full.contains(QString(1500,'x')) && archived.compact.contains(QString(999,'x')+QChar(0x2026)) && !archived.compact.contains(QString(1000,'x')),"compact cuts results to 1,000 characters");
    }
    {   // Into the prompt: summary, actions, results, visible steps.
        auto messages=start();
        QSet<qint64> visible;
        const auto history=collectSteps(rows,{},"",7,false,0,0);
        addStepHistory(messages,{},32768,1,history,"## Summary of earlier steps\nS",false,false,true,visible);
        expect(messages.size()==4,"summary, actions and results added");
        expect(content(messages,1).startsWith("## Earlier Manager responses\n\n### Step #5\n") ,"results: recalled pages first");
        expect(content(messages,2).startsWith("## Earlier agent actions\n- #1"),"actions list");
        expect(content(messages,3)=="## Summary of earlier steps\nS","summary");
        expect(visible.contains(6) && visible.contains(5) && visible.contains(2),"steps shown in full are visible");
    }
    {   // Long results are excerpted with a recall hint; at most four results with the default budget.
        QList<StepRow> many;
        for(int s=10;s>=1;--s)many.append({s,"run_tool",QString("[Manager result] run_tool t%1\n").arg(s)+QString(6000,'r')});
        auto messages=start();
        QSet<qint64> visible;
        addStepHistory(messages,{},32768,1,collectSteps(many,{},"",11,false,0,0),{},false,false,true,visible);
        const QString results=content(messages,1);
        expect(results.count("### Step #")<=4,"at most four results");
        expect(results.contains("[Excerpt. Use recall(step=10) for details.]") && visible.isEmpty(),"excerpt with recall hint, not visible");
        auto noRecall=start();
        addStepHistory(noRecall,{},32768,1,collectSteps(many,{},"",11,false,0,0),{},false,false,false,visible);
        expect(content(noRecall,1).contains("[Estratto.]"),"excerpt without recall");
    }
    {   // The action list keeps the newest actions within 2 KB.
        QList<StepRow> many;
        for(int s=100;s>=1;--s)many.append({s,"list_files",QString("[Manager result] list_files %1\nx").arg(s)});
        auto messages=start();
        QSet<qint64> visible;
        addStepHistory(messages,{},1000000,1,collectSteps(many,{},"",101,false,0,0),{},false,false,true,visible);
        QString actions;
        for(const auto &m:messages)if(m.toObject()["content"].toString().startsWith("## Earlier agent actions"))actions=m.toObject()["content"].toString();
        expect(actions.endsWith("- #100 · list_files 100 · Result: x") && !actions.contains("- #1 ·") &&
               actions.mid(QString("## Earlier agent actions\n").size()).toUtf8().size()<=2048,"newest actions within 2 KB");
    }
    {   // AgentWiki keeps whole results and says when some did not fit.
        QList<StepRow> big;
        for(int s=3;s>=1;--s)big.append({s,"read_wiki_source",QString("[Manager result] page %1\n").arg(s)+QString(3000,'w')});
        auto messages=start();
        QSet<qint64> visible;
        addStepHistory(messages,{},promptSize(start(),{})+7000,1,collectSteps(big,{},"",4,true,0,0),{},true,false,true,visible);
        bool note=false;
        for(const auto &m:messages)note|=m.toObject()["content"].toString().startsWith("Some archived exchanges exceed");
        expect(note,"Wiki: note when results do not fit");
    }
    {   // Chats: the newest that fit; a single long one is shortened.
        auto messages=start();
        addAgentChats(messages,{},100000,1,{"first","second"});
        expect(content(messages,1)=="## Earlier agent messages\n\nfirst\n\n---\n\nsecond","both chats fit");
        auto tight=start();
        const qsizetype budget=promptSize(start(),{})+QByteArray(R"(,{"content":"","role":"user"})").size()+60;
        addAgentChats(tight,{},budget,1,{"old "+QString(200,'o'),"new "+QString(200,'n')});
        expect(tight.size()==2 && content(tight,1).contains("new nnn") && content(tight,1).endsWith("[Chat shortened.]"),"newest chat, shortened");
        auto none=start();
        addAgentChats(none,{},100000,1,{});
        expect(none.size()==1,"no chats, nothing added");
    }

    {   // AgentWiki: results oldest first after a floor that moves in blocks, so each prompt extends the previous one.
        const auto rowsUpTo=[](int last){
            QList<StepRow> rows;
            for(int s=last;s>=1;--s)rows.append({s,"read_wiki",QString("[Manager result] read_wiki\nNote %1\n").arg(s)+QString(900,'n')});
            return rows;
        };
        const auto turn=[&](int last,qint64 &floor){
            auto messages=start();
            QSet<qint64> visible;
            addStepHistory(messages,{},12000,1,collectSteps(rowsUpTo(last),{},"",last+1,true,0,0),{},true,false,true,visible,&floor,1000);
            return content(messages,1);
        };
        qint64 floor=0;
        const QString first=turn(3,floor),second=turn(4,floor);
        expect(first.startsWith("## Earlier Manager responses\n\n### Step #1\n") && floor==0,"oldest first, nothing dropped");
        expect(second.startsWith(first) && second.contains("### Step #4"),"the next turn only appends");
        QString previous=second;
        int moves=0,kept=0;
        for(int last=5;last<=30;++last){
            const qint64 before=floor;
            const QString now=turn(last,floor);
            expect(now.size()+64<=12000-1000,QString("turn %1 within the budget").arg(last));
            if(floor!=before){
                ++moves;
                expect(now.contains(QString("results up to step #%1 are no longer shown").arg(floor)) &&
                       now.contains(QString("### Step #%1\n").arg(floor+1)) && !now.contains(QString("### Step #%1\n").arg(before+1)),
                       QString("turn %1: the floor moves past the oldest results").arg(last));
            }else if(now.startsWith(previous))++kept;
            previous=now;
        }
        expect(moves>=2 && moves<=8 && kept>=moves*2,QString("cut in blocks: %1 moves, %2 turns that only append").arg(moves).arg(kept));
    }

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
