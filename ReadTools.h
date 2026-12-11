#pragma once
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QStringView>

// The text rules of the read-only operations the Manager runs for agents: recall pages, list_files and search_text
// arguments, line matching and reports, and how a file read by AgentWorker is fenced. Files and the step archive are
// read by the Manager; these functions only shape requests and results, so they can be checked on their own
// (tests/provider/ReadToolsTest.cpp).
namespace Reads{

// --- recall ---
struct RecallRequest{
    qint64 step=0, offset=0;
    int length=2048;
    bool valid=false;          // positive step, nonnegative offset, length 1..8192
};
RecallRequest recallRequest(const QJsonObject &args);
inline const char *recallUsage(){return "Use a positive step number, a nonnegative offset and a length from 1 to 8192.";}
// One page of an archived step ("Command: ...\n\n" + result), never splitting a surrogate pair, with how to continue.
QString recallPage(const QString &details,qint64 step,qint64 offset,int length);

// --- list_files and search_text ---
struct SearchRequest{
    bool search=false;         // search_text; otherwise list_files
    QString scope, filter, query, mode;
    QStringList terms;
    QString error;             // empty when the request is valid
};
SearchRequest searchRequest(const QJsonObject &args,bool search);
// Appends "prefix:line | excerpt" for each line holding every term (case-insensitive), at most maxPaths entries in
// paths; returns false when the limit was reached before the end of the text.
bool matchLines(QStringView text,const QStringList &terms,const QString &prefix,QStringList &paths,qsizetype maxPaths=40);
struct SearchCounts{
    qsizetype listed=0;        // list_files: files that matched the filter
    int eligible=0, searched=0, unreadable=0;
    bool truncated=false;
};
QString searchReport(const SearchRequest &request,const QStringList &paths,const SearchCounts &counts);

// --- read_file by AgentWorker ---
// A Markdown document can itself contain role headings and tool calls: the contents go inside a fence longer than any
// backtick run they contain.
QString fencedFileContents(const QString &text);

}
