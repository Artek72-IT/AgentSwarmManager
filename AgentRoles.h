#pragma once
#include <QRegularExpression>
#include <QString>

// Agents with numbered copies: AgentCoder1, AgentCoder2… and AgentWorker, AgentWorker2… Each copy has the role's
// permissions in TOOL_AGENTI.json and starts from the role's template; the Manager spreads delegations over them.
namespace AgentRoles{

inline bool isCoder(const QString &id){
    static const QRegularExpression pattern(R"(\AAgentCoder[1-9][0-9]*\z)");
    return pattern.match(id).hasMatch();
}

inline bool isWorker(const QString &id){
    static const QRegularExpression pattern(R"(\AAgentWorker(?:[2-9]|[1-9][0-9]+)?\z)");
    return pattern.match(id).hasMatch();
}

// The role an agent id belongs to: AgentCoder, AgentWorker, or the id itself.
inline QString role(const QString &id){
    if(isCoder(id))return QStringLiteral("AgentCoder");
    if(isWorker(id))return QStringLiteral("AgentWorker");
    return id;
}

}
