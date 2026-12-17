#pragma once
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>

// An agent's earlier steps in the prompt: the one-line list of its actions, the results the Manager returned and the
// pages it recalled, fitted into the context budget. The Manager reads the step rows and the action diary; these
// functions only decide what goes into the prompt, so the rules can be checked on their own
// (tests/provider/PromptHistoryTest.cpp).
namespace Prompt{

QString compactText(const QString &text,qsizetype limit);

struct StepRow{
    qint64 step=0;
    QString operation;
    QString result;
};

struct StepHistory{
    QStringList actions;                       // "- #N · heading · note · Result: ...", oldest first
    QStringList archived;                      // the same lines without the current step (and Wiki source step)
    qint64 latest=0;                           // newest archived step, or the step the summary covers
    QList<QPair<qint64,QString>> results;      // earlier results worth showing, newest first
    QList<QPair<qint64,QString>> recalled;     // pages the agent recalled, newest first
};

// Notes of the action diary: "- #N note" lines, by step.
QHash<qint64,QString> diaryNotes(const QStringList &lines);

// rows: the agent's steps after the summarized ones, newest first. A file read twice shows only its newest result,
// and never the one already shown as the current result.
StepHistory collectSteps(const QList<StepRow> &rows,const QHash<qint64,QString> &notes,const QString &currentResult,
                         qint64 currentStep,bool wiki,qint64 wikiSourceStep,qint64 summarizedThrough);

// The archived history handed to CondenserAgent: in full, and with each of the four newest results cut to 1,000 chars.
struct ArchivedHistory{QString full, compact;};
ArchivedHistory archivedHistory(const QString &summary,const StepHistory &history);

// Adds the summary of earlier steps, the action list (at most 2 KB), the earlier results within their share of the
// budget (all of them for AgentWiki) and, for AgentWiki, a note when some did not fit. visible receives the steps shown
// in full. summary is empty or starts with its heading.
// With wikiFloor (AgentWiki), the results come oldest first after the steps up to *wikiFloor, so the next turn only
// appends to them and the provider's prompt cache keeps the whole block. When they no longer fit, *wikiFloor moves
// forward until they take about 60% of the room: the block then stays the same again for several turns. reserve is kept
// free for what the turn adds after the history.
void addStepHistory(QJsonArray &messages,const QJsonArray &tools,qsizetype budget,qsizetype index,StepHistory history,
                    const QString &summary,bool wiki,bool local,bool canRecall,QSet<qint64> &visible,
                    qint64 *wikiFloor=nullptr,qsizetype reserve=0);

// The agent's earlier chat messages: the newest that fit, the last one shortened if alone.
void addAgentChats(QJsonArray &messages,const QJsonArray &tools,qsizetype budget,qsizetype index,QStringList chats);

}
