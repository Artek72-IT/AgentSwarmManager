#pragma once
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>

// Building blocks of the prompt sent to an agent: the saved prompt and its aliases, the context budget (messages and
// tool schemas measured as compact JSON) and the fixed texts the Manager adds to a turn. They read no settings and no
// database, so the budget and text rules can be checked on their own (tests/provider/PromptContextTest.cpp).
namespace Prompt{

// --- Saved prompt (the agent's Markdown with "## Message system" and "## Message user" sections) ---
QJsonArray agentPromptMessages(const QString &markdown);
QString renderSentMarkdown(const QJsonArray &messages);
QString messageDetail(const QJsonObject &message);
// Reads "operation = alias | purpose" rows of the "## Available operations" sections; returns an error or empty.
QString readPromptAliases(const QJsonArray &messages,QHash<QString,QString> &aliases);
// Removes guidance for the Wiki or for Coder from a saved prompt when they are off, keeping the project assignment.
QString availableGuidance(QString text,bool wiki,bool coder);
void removeDiaryInstructions(QString &markdown);

// --- Context budget ---
qsizetype promptSize(const QJsonArray &messages,const QJsonArray &tools);
// Inserts message at index when the prompt stays within budget.
bool addWithinBudget(QJsonArray &messages,const QJsonArray &tools,qsizetype budget,const QJsonObject &message,qsizetype index);
// Inserts text as a user message; if it does not fit, inserts the longest prefix followed by notice and returns false.
bool addContext(QJsonArray &messages,const QJsonArray &tools,qsizetype budget,const QString &text,const QString &notice,qsizetype index);
// The longest prefix of text whose JSON string encoding takes at most bytes, trimmed.
QString limitSummary(const QString &text,qsizetype bytes);

// --- Texts added to a turn ---
// Operations the saved prompt does not list yet (Wiki, invia_script, node_done) and Master's script path without Coder.
QString rolePolicy(const QString &actor,bool hasSavedPrompt,bool hasWiki,bool masterWithoutCoder,
                   const QHash<QString,QString> &commands,const QHash<QString,QString> &promptAliases);
// Appends policy to the system message, or puts it first when the prompt has none.
void addSystemPolicy(QJsonArray &messages,const QString &policy);
// Replaces the "## Project assignment" section of the first user message that has one, or appends the assignment.
void setProjectAssignment(QJsonArray &messages,const QString &assignment);
// Steps whose whole result a text shows: "### Step #N" headings and complete recalled pages.
void markVisibleSteps(QSet<qint64> &visible,qint64 step,const QString &text);
// After a DeepSeek response grouped an operation that changes something with others: what to send instead.
QString groupedCallsRetryNote(const QStringList &grouped,const QHash<QString,QString> &commands);
// "## Project Wiki" guidance for Master and Worker, or empty when neither Wiki operation is offered.
QString wikiGuidance(const QHash<QString,QString> &commands);
// AgentWiki: how to read the assigned source and publish its note.
QString wikiSourceInstructions(const QHash<QString,QString> &commands,int summaryTarget);
// AgentWiki's web research: how to search, read, publish topic notes with verified evidence and finish.
QString wikiResearchInstructions(const QHash<QString,QString> &commands,int topicChars,int quoteLimit);
// How many more requests a research run can make: the next one needs reserve tokens free, each costs about perRequest.
qint64 requestsLeft(qint64 left,qint64 reserve,qint64 perRequest);
// What AgentWiki is told about its token budget: tokens used, requests left and, when few remain, to publish and finish.
QString researchBudgetNote(qint64 budget,qint64 used,qint64 reserve,qint64 perRequest,const QString &publishAlias,
                           const QString &finishAlias);

}
