#pragma once

#include <QRegularExpression>
#include <QString>

// Recognize explicit source directives before shortening the assignment for the local model.
// Both sources stay available when the wording does not match a supported directive.
struct DecisionSources {
    bool documents = true;
    bool wiki = true;
};

inline DecisionSources decisionSources(const QString &assignment){
    static const QRegularExpression documentsOnly(
        R"((?:^|[.!?\n])\s*(?:(?:usa|consulta) (?:solo|esclusivamente) i documenti (?:originali|di progetto)|non consultare la wiki|use (?:only (?:the )?(?:original|project) documents|(?:the )?(?:original|project) documents only)|do not consult the wiki)\s*(?=[.!?\n]|$))",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression wikiOnly(
        R"((?:^|[.!?\n])\s*(?:(?:usa|consulta) (?:solo|esclusivamente) la wiki|use (?:only the (?:project )?wiki|the (?:project )?wiki only))\s*(?=[.!?\n]|$))",
        QRegularExpression::CaseInsensitiveOption);
    return {!wikiOnly.match(assignment).hasMatch(), !documentsOnly.match(assignment).hasMatch()};
}
