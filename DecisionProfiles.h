#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// Decision profiles: what the local decision model is asked, configured per project in DECISIONI.json.
//
// {"profiles": [{
//   "id": "notizia_titoli",                      lowercase id the agent names in decide
//   "description": "Which followed stocks a news item touches",
//   "agents": ["AgentMaster"],                   who may use it (decide must also be listed in TOOL_AGENTI.json)
//   "inputs": {"notizia": "News text"},          fields the agent passes, name to description
//   "for_each": {"wiki_notes": "^(?!Fattore)"},  optional: one question per published Wiki topic note whose title matches
//   "state": "News: {{notizia}}\n\n{{note.title}}\n{{note.section:Dipendenze}}",
//   "question": "Does the news affect this company?",
//   "options": {"direct": "...", "indirect": "...", "none": "..."},
//   "output": {"show": true, "score": ["direct", "indirect"], "min_score": 0.5, "top": 5,
//              "record": "TaskFiles/decisioni.csv"}
// }]}
//
// state placeholders: {{input name}}, {{file TaskFiles/x.md}} (the file, as in recurring tasks) and, with for_each,
// {{note.title}}, {{note.path}}, {{note.text}}, {{note.section:Heading}} (the "## Heading..." section of the note).
// output.show false records the answer without showing it to the agent, as estimate does.
namespace DecisionProfiles{

struct Output{
    bool show=true;
    QStringList score;      // options whose probabilities are summed into the score; empty: the chosen option's probability
    double minScore=0;      // with for_each, notes below this score are only counted
    int top=0;              // with for_each, at most this many notes are listed (0: all above min_score)
    QString record;         // TaskFiles/....csv to append each answer to, or empty
};

struct Profile{
    QString id, description, state, question, noteFilter;
    QStringList agents;
    QJsonObject inputs, options;
    bool forEachNote=false;
    Output output;
};

// Reads DECISIONI.json. A missing or empty "profiles" list is valid. error names the profile and the field.
bool parse(const QByteArray &json,QList<Profile> &profiles,QString &error);
bool parse(const QJsonArray &array,QList<Profile> &profiles,QString &error);

// The profiles an agent may use.
QList<Profile> forAgent(const QList<Profile> &profiles,const QString &actor);

// The input an agent passed: every field of the profile, as text, nothing else, at most 8000 characters in all.
QString checkInput(const Profile &profile,const QJsonObject &input);

struct Note{QString title, path, text;};
// The "## heading" section of a Markdown note, up to the next "## ", without the heading line; heading matches a prefix.
QString section(const QString &markdown,const QString &heading);
// The state sent to the model: placeholders replaced, {{file ...}} left for the caller, at most 6000 characters.
QString render(const Profile &profile,const QJsonObject &input,const Note *note);

struct Answer{
    QString label, path;    // the note (title and path) with for_each, empty otherwise
    QString choice, error;
    QJsonObject probabilities;
    double score=0;
};
double score(const Output &output,const QString &choice,const QJsonObject &probabilities);
// What the agent receives: the choice and its probabilities, or the notes ranked by score.
QString report(const Profile &profile,QList<Answer> answers);

// The decide tool description, listing the agent's profiles and their inputs.
QString toolDescription(const QList<Profile> &profiles);

}
