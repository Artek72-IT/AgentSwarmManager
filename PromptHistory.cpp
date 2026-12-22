#include "PromptHistory.h"
#include <algorithm>
#include <QJsonDocument>
#include "PromptContext.h"
#include <QJsonObject>

namespace Prompt{

QString compactText(const QString &text,qsizetype limit){
    if(text.size()<=limit)return text;
    return text.left(limit-1)+QChar(0x2026);
}

QHash<qint64,QString> diaryNotes(const QStringList &lines){
    QHash<qint64,QString> notes;
    for(const auto &raw:lines){
        const QString line=raw.trimmed();
        if(!line.startsWith("- #"))continue;
        const qsizetype separator=line.indexOf(' ',3);
        if(separator>3)
            notes.insert(line.mid(3,separator-3).toLongLong(),line.mid(separator+1));
    }
    return notes;
}

StepHistory collectSteps(const QList<StepRow> &rows,const QHash<qint64,QString> &notes,const QString &currentResult,
                         qint64 currentStep,bool wiki,qint64 wikiSourceStep,qint64 summarizedThrough){
    StepHistory out;
    out.latest=summarizedThrough;
    QSet<QString> seenRecallResults;
    QSet<QString> readHeadings;
    readHeadings.insert(currentResult.section('\n',0,0));
    // A message with the results of several calls lists their steps ("Steps: #4, #5"): those it holds in full, or
    // summarized by CondenserAgent, are not repeated; a step it holds only as an excerpt stays in the history.
    QSet<qint64> currentSteps;
    for(const QString &line:currentResult.section('\n',0,3).split('\n'))
        if(line.startsWith("Steps: "))
            for(const QString &item:line.mid(7).split(", "))
                if(item.startsWith('#') && !currentResult.contains("[Excerpt. Use recall(step="+item.mid(1)+","))
                    currentSteps.insert(item.mid(1).toLongLong());
    for(const auto &row:rows){
        const QString &operation=row.operation;
        const QString &result=row.result;
        const qint64 step=row.step;
        QString marker=result.section('\n',0,0);
        const QString legacyPrefix="[Esito Manager] ";
        if(marker.startsWith(legacyPrefix))marker.replace(0,legacyPrefix.size(),"[Manager result] ");
        const QString heading=marker.mid(QString("[Manager result] ").size());
        const QString status=(operation=="read_file" || operation=="read_page") &&
            !heading.endsWith(" failed",Qt::CaseInsensitive) && !heading.endsWith(" fallita",Qt::CaseInsensitive)
            ?QString():result.section('\n',1,1).simplified();
        QString item=QString("- #%1 · ").arg(step)+(heading.isEmpty()?operation:compactText(heading,110));
        const QString note=notes.value(step);
        if(!note.isEmpty())item+=" · "+note;
        if(!status.isEmpty() && step!=currentStep)item+=" · Result: "+compactText(status,90);
        out.actions.prepend(item);
        if(step==currentStep || currentSteps.contains(step) || (wiki && step==wikiSourceStep))continue;
        out.archived.prepend(item);
        out.latest=qMax(out.latest,step);
        if(result.isEmpty())continue;
        if(operation=="recall"){
            if(result.startsWith("[Manager result] recall\nStep ") && !currentResult.contains(result) &&
               !seenRecallResults.contains(result)){
                seenRecallResults.insert(result);
                out.recalled.append({step,result});
            }
            continue;
        }
        const bool read=marker.startsWith("[Manager result] read_file ") || marker.startsWith("[Manager result] read_page ");
        if(read && readHeadings.contains(marker))continue;
        if(read)readHeadings.insert(marker);
        out.results.append({step,result});
    }
    return out;
}

ArchivedHistory archivedHistory(const QString &summary,const StepHistory &history){
    ArchivedHistory out;
    out.full=summary+"## Archived steps\n"+history.archived.join("\n");
    out.compact=out.full;
    for(qsizetype i=0;i<qMin(qsizetype(4),history.results.size());++i){
        const auto &[step,previousResult]=history.results.at(i);
        const QString section=QString("\n\n### Step #%1\n").arg(step);
        out.full+=section+previousResult;
        out.compact+=section+compactText(previousResult,1000);
    }
    return out;
}

namespace{
// AgentWiki: earlier results oldest first, cut in blocks (see addStepHistory).
void addChronologicalResults(QJsonArray &messages,const QJsonArray &tools,qsizetype budget,qsizetype index,
                             const StepHistory &history,QSet<qint64> &visible,qint64 &floor){
    QList<QPair<qint64,QString>> results=history.recalled+history.results;
    std::sort(results.begin(),results.end(),[](const auto &a,const auto &b){return a.first<b.first;});
    results.erase(std::remove_if(results.begin(),results.end(),[floor](const auto &r){return r.first<=floor;}),results.end());
    if(results.isEmpty())return;
    const auto block=[&floor](const QList<QPair<qint64,QString>> &shown){
        QString text="## Earlier Manager responses\n";
        if(floor>0)
            text+=QString("\nThe results up to step #%1 are no longer shown: what you published is in the Wiki notes, and "
                          "recall with the step number retrieves an earlier result.\n").arg(floor);
        for(const auto &[step,result]:shown)text+=QString("\n### Step #%1\n").arg(step)+result+"\n";
        return text.trimmed();
    };
    const qsizetype base=promptSize(messages,tools);
    const auto size=[](const QString &text){return QJsonDocument(QJsonArray{QJsonObject{{"role","user"},{"content",text}}})
        .toJson(QJsonDocument::Compact).size();};
    if(base+size(block(results))>budget){
        const qsizetype target=base+qMax<qsizetype>(0,budget-base)*6/10;
        while(!results.isEmpty() && base+size(block(results))>target){
            floor=results.first().first;
            results.removeFirst();
        }
    }
    if(results.isEmpty() || !addWithinBudget(messages,tools,budget,{{"role","user"},{"content",block(results)}},index))return;
    for(const auto &[step,result]:results)markVisibleSteps(visible,step,result);
}
}

void addStepHistory(QJsonArray &messages,const QJsonArray &tools,qsizetype budget,qsizetype index,StepHistory history,
                    const QString &summary,bool wiki,bool local,bool canRecall,QSet<qint64> &visible,
                    qint64 *wikiFloor,qsizetype reserve){
    if(!summary.isEmpty())
        addContext(messages,tools,budget,summary,"\n[Summary shortened.]",index);
    auto &steps=history.actions;
    if(!steps.isEmpty()){
        const QString head="## Earlier agent actions\n";
        while(!steps.isEmpty() && (steps.join("\n").toUtf8().size()>2048 ||
              !addWithinBudget(messages,tools,budget,{{"role","user"},{"content",head+steps.join("\n")}},index)))
            steps.removeFirst();
    }
    if(wiki && wikiFloor){
        addChronologicalResults(messages,tools,qMax<qsizetype>(0,budget-reserve),index,history,visible,*wikiFloor);
        return;
    }
    // Reuse recent pages of a recalled document across successive requests for its other pages.
    const bool retainMorePages=!history.recalled.isEmpty() && !local;
    // The default cloud budget (32 KB of prompt) keeps 8 KB of earlier results, 16 KB with recalled pages;
    // a larger configured context keeps proportionally more.
    const qsizetype scale=qMax<qsizetype>(1,budget/32768);
    const qsizetype retention=(retainMorePages?16384:8192)*scale;
    const qsizetype historyBudget=wiki?budget:qMin(budget,promptSize(messages,tools)+qMin(retention,budget/(retainMorePages?2:3)));
    QString text="## Earlier Manager responses\n";
    qsizetype included=0;
    const auto exchanges=history.recalled+history.results;
    for(const auto &[step,previousResult]:exchanges){
        const bool recalled=previousResult.startsWith("[Manager result] recall\nStep ");
        const QString excerpt=wiki?previousResult:limitSummary(previousResult,(recalled?9216:4096)*scale);
        QString entry=QString("\n### Step #%1\n").arg(step)+excerpt;
        if(excerpt!=previousResult)
            entry+=canRecall?QString("\n[Excerpt. Use recall(step=%1) for details.]\n").arg(step)
                            :QString("\n[Estratto.]\n");
        const QString candidate=text+entry;
        if(!addWithinBudget(messages,tools,historyBudget,{{"role","user"},{"content",candidate}},index))
            continue;
        text=candidate+"\n";
        messages.removeAt(index);
        ++included;
        if(excerpt==previousResult)markVisibleSteps(visible,step,previousResult);
        // A local model rereads what it no longer sees: many small results are worth their few bytes.
        if(!wiki && included==(local?16:4)*scale)break;
    }
    if(included>0)
        addWithinBudget(messages,tools,historyBudget,{{"role","user"},{"content",text.trimmed()}},index);
    if(wiki && included<exchanges.size())
        addWithinBudget(messages,tools,budget,{{"role","user"},{"content",
            "Some archived exchanges exceed the context limit. Use recall with the action step to retrieve the original text."}},index);
}

void addAgentChats(QJsonArray &messages,const QJsonArray &tools,qsizetype budget,qsizetype index,QStringList chats){
    const QString head="## Earlier agent messages\n\n";
    while(chats.size()>1 &&
          !addWithinBudget(messages,tools,budget,{{"role","user"},{"content",head+chats.join("\n\n---\n\n")}},index))
        chats.removeFirst();
    if(chats.size()==1)
        addContext(messages,tools,budget,head+chats.first(),"\n[Chat shortened.]",index);
}

}
