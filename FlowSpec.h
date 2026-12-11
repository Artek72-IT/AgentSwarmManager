#pragma once
// Project flow definition (docs/FlowChartAgent_Progetto.md, sections 5-7): schema, expansion of per_ogni nodes and
// validation. Pure functions on JSON, with no Manager state, so they are checked by tests/flow/FlowSpecTest.
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>

namespace FlowSpec {

struct Issue {
    QString code;     // V1-V10 for the flow, R1-R3 for a revision
    QString node;     // node id, empty for the whole flow
    QString message;  // English, sent back to FlowChartAgent as is
};

struct Context {
    QSet<QString> projectFiles;   // case-folded names of the files already in the project
    QSet<QString> executors;      // enabled roles: AgentMaster, AgentCoder, AgentWorker, AgentInspector
    QJsonObject previous;         // previous definition, empty for the first flow of the project
    QSet<QString> closed;         // expanded ids of the nodes closed under the previous definition
    bool saved=false;             // a definition already accepted and read back: revision and reopen are not rechecked
};

struct Result {
    bool ok=false;
    QList<Issue> issues;
    QJsonArray nodes;   // expanded nodes; a per_ogni keeps a group node whose `after` lists its children
    QStringList order;  // expanded ids in execution order (topological, stable in declaration order)
};

Result validate(const QJsonObject &flow,const Context &context);
QJsonObject toJson(const Result &result);

// Clauses the Manager checks itself, as opposed to review (Inspector) and approval (user).
bool deterministicClause(const QString &name);

}
