#pragma once
#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <functional>

// Recurring tasks: an assignment the Manager queues by itself every N minutes while the project is open in the Manager.
// The rules here read no database and start nothing, so they can be checked on their own
// (tests/provider/RecurringScheduleTest.cpp); RecurringTasks.cpp stores the schedules and queues the runs.
namespace Recurring{

inline constexpr int minimumMinutes=5;              // shortest interval
inline constexpr int maximumMinutes=366*24*60;      // longest interval: one year
inline constexpr int startGraceSeconds=120;         // a first run set this recently in the past still runs now

struct Schedule{
    QString id;                 // empty for a new schedule
    QString name;
    QString markdown;           // the assignment sent at each run (to AgentMaster, or AgentWiki's research assignment)
    int everyMinutes=0;
    QDateTime nextUtc;          // next run
    bool enabled=true;
    int tokenBudget=0;          // 0: the project budget for new tasks
    QString agent=QStringLiteral("AgentMaster");  // AgentMaster: a task; AgentWiki: a web research of the Wiki
};

// The first run after `now` on the grid next + k*everyMinutes (k >= 1 when next <= now). Runs missed while the
// Manager was closed are not made up: only the next one on the grid follows.
QDateTime nextRun(const QDateTime &next,int everyMinutes,const QDateTime &now);

// A schedule from the API or dashboard fields: name, markdown, every_minutes, and optional id, start (ISO 8601; a time
// without offset is local time; default now), enabled, token_budget. A start in the past moves to the next run on its
// grid, except within startGraceSeconds, which runs at once. Returns an error message, empty when valid.
QString parse(const QJsonObject &input,const QDateTime &now,Schedule &out);

// "every 2 h", "every day"...: the interval for logs and lists.
QString describe(int everyMinutes);

// {{file TaskFiles/name.md}} in an assignment is replaced, at each run, by that file as it is then, so one task (for
// example a survey) can choose what a later run works on. At most maximumIncludes placeholders; each file is text of
// at most maximumIncludeCharacters, named inside TaskFiles (subfolders allowed, nothing above it). `read` gets the name
// relative to TaskFiles and returns false when the file is missing or cannot be read. Returns an error message, empty
// when `out` holds the assignment to send; a missing or empty file is an error, and the run is not started.
inline constexpr int maximumIncludes=5;
inline constexpr int maximumIncludeCharacters=20000;
QString includeFiles(const QString &markdown,const std::function<bool(const QString &name,QString &text)> &read,QString &out);

}
