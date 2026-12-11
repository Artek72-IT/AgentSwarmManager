#include "ReadTools.h"
#include <QRegularExpression>

namespace Reads{

RecallRequest recallRequest(const QJsonObject &args){
    RecallRequest out;
    bool validStep=false,validOffset=false,validLength=false;
    out.step=args.value("step").toString().toLongLong(&validStep);
    out.offset=args.value("offset").toString().toLongLong(&validOffset);
    out.length=args.value("length").toString("2048").toInt(&validLength);
    out.valid=validStep && out.step>=1 && validOffset && out.offset>=0 && validLength && out.length>=1 && out.length<=8192;
    return out;
}

QString recallPage(const QString &details,qint64 step,qint64 offset,int length){
    if(offset>=details.size())return "End of step "+QString::number(step)+".";
    qsizetype start=offset;
    if(start>0 && details.at(start).isLowSurrogate())++start;
    qsizetype end=qMin(start+length,details.size());
    if(end>start && end<details.size() && details.at(end-1).isHighSurrogate()){
        if(end==start+1)++end;
        else --end;
    }
    QString text=QString("Step %1, characters %2–%3 of %4.\n").arg(step).arg(start).arg(end).arg(details.size());
    if(end<details.size())text+=QString("To continue, use recall(step=%1, offset=%2, length=%3).\n").arg(step).arg(end).arg(length);
    return text+details.mid(start,end-start);
}

SearchRequest searchRequest(const QJsonObject &args,bool search){
    SearchRequest out;
    out.search=search;
    out.scope=args.value("scope").toString(search?"all":QString());
    out.filter=args.value("filter").toString();
    if(search)out.filter=out.filter.trimmed().replace('\\','/');
    if(out.scope=="progetto")out.scope="project";
    if(out.scope=="tutti" || (!search && out.scope=="task"))out.scope="all";
    if(out.scope!="project" && out.scope!="task" && out.scope!="all"){out.error="Use scope=project, task or all.";return out;}
    out.query=args.value("query").toString();
    if(search && (out.query.trimmed().isEmpty() || out.query.size()>160 || out.query.contains('\n') || out.query.contains('\r'))){
        out.error="query must contain 1 to 160 characters on one line.";return out;
    }
    out.mode=args.value("mode").toString("literal");
    if(search && out.mode!="literal" && out.mode!="terms"){out.error="Use mode=literal or mode=terms.";return out;}
    static const QRegularExpression termSeparators(R"([\s,]+)");
    out.terms=out.mode=="terms"?out.query.split(termSeparators,Qt::SkipEmptyParts):QStringList{out.query};
    if(search && out.terms.isEmpty())out.error="Include at least one search term.";
    return out;
}

bool matchLines(QStringView text,const QStringList &terms,const QString &prefix,QStringList &paths,qsizetype maxPaths){
    const auto lines=text.split(u'\n');
    for(qsizetype line=0;line<lines.size();++line){
        qsizetype match=lines[line].size();
        for(const auto &term:terms){
            const auto found=lines[line].indexOf(term,0,Qt::CaseInsensitive);
            if(found<0){match=-1;break;}
            match=qMin(match,found);
        }
        if(match<0)continue;
        if(paths.size()>=maxPaths)return false;
        const qsizetype start=qMax<qsizetype>(0,match-40);
        const QString snippet=lines[line].mid(start,200).trimmed().toString();
        paths.append(prefix+":"+QString::number(line+1)+" | "+snippet);
    }
    return true;
}

QString searchReport(const SearchRequest &request,const QStringList &paths,const SearchCounts &counts){
    const bool search=request.search;
    QString report=paths.isEmpty()?QString("No matching files."):paths.join("\n");
    if(search && paths.isEmpty()){
        if(!counts.eligible){
            report=request.filter.isEmpty()?"No files in scope="+request.scope+".":
                "No files matched filter '"+request.filter+"' in scope="+request.scope+".";
            if(request.scope=="task")report+=" ProjectDocuments is in scope=project.";
            else if(request.scope=="project")report+=" TaskFiles is in scope=task.";
        }else if(!counts.searched)report="No matching files could be searched.";
        else{
            report=QString("No matches in %1 searched files.").arg(counts.searched);
            if(request.mode=="literal")report+=" Literal mode requires consecutive text. For separate terms or CSV columns, use mode=terms.";
        }
    }
    if(search && counts.unreadable)report+="\nFiles skipped due to format, size or access: "+QString::number(counts.unreadable)+".";
    if(counts.truncated)report+="\nPartial search. Narrow the filter.";
    if(counts.listed>paths.size())report+="\n"+QString::number(counts.listed-paths.size())+" files omitted. Narrow the filter.";
    return report;
}

QString fencedFileContents(const QString &text){
    static const QRegularExpression fences("`{3,}");
    qsizetype width=3;
    auto matches=fences.globalMatch(text);
    while(matches.hasNext())width=qMax(width,matches.next().capturedLength()+1);
    const QString fence(width,QChar('`'));
    return "File contents for the assigned task:\n"+fence+"text\n"+text+"\n"+fence+"\nEnd of file contents.";
}

}
