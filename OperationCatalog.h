#pragma once
#include <QHash>
#include <QJsonArray>
#include <QString>

// The operations offered to an agent in one turn, under their aliases. A model never sees an operation's name as a
// callable function: each operation gets an opaque alias "cmd_" + the first characters of a SHA-256 of the project's
// protocol seed and the operation, stable across turns, distinct within the turn and from the aliases already quoted in
// the agent's saved prompt. The Manager resolves the alias back with `commands` before checking and executing a call.
// It reads no settings, so the alias rules can be checked on their own (tests/provider/OperationCatalogTest.cpp).
namespace OperationCatalog{

QString alias(const QByteArray &seed,int suffixLength);

// The alias Master uses for run_tool, also quoted in Coder's invocation examples, so both agents name it alike.
// reserved: aliases Master's saved prompt already uses; run_tool keeps its alias there when it has one.
QString runToolAlias(const QHash<QString,QString> &masterAliases,const QHash<QString,QString> &reserved,
                     const QString &protocolSeed,int suffixLength);

struct Context{
    QString actor;
    QString protocolSeed;
    int suffixLength=5;
    QHash<QString,QString> promptAliases;  // operation -> alias already used in the agent's saved prompt
    QString runToolAlias;
    bool handoffNote=false;                // local Master: delegate_task carries a private note for resuming
    QString actionNote;                    // when set, every call carries a one-line resoconto with this description
};

struct Result{
    QJsonArray tools;                      // function definitions named by alias, with da and the required fields
    QHash<QString,QString> commands;       // alias -> operation
    QString catalog;                       // "## Available operations" list and the tool_guide hint, or empty
};

Result build(const QJsonArray &tools,const Context &context);

}
