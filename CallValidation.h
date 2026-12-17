#pragma once
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

// The rules the Manager applies to the calls in a model response before executing anything: which calls of a
// multi-call response run, how arguments and the one-line resoconto are read, the defaults and schema check of each
// operation, the checks specific to some operations, and the optional text signature. They send nothing and change no
// state, so they can be checked on their own (tests/provider/CallValidationTest.cpp).
namespace Calls{

// Operations that only read: several of them can be grouped in one response.
bool readOnly(const QString &operation);

// The arguments of a tool call. Local servers may send an object and "message" for "messaggio".
QJsonObject arguments(const QJsonObject &function,bool local);

// Takes resoconto from args, trimmed; a single line over 160 characters is cut to 159 plus an ellipsis.
QString takeActionNote(QJsonObject &args);
bool validActionNote(const QString &note);

// Several calls in one response (cloud models, outside isolated reviews):
// - only read-only operations: a batch, all run at once;
// - otherwise a sequence: the calls run one after the other, in order (calls holds the first, sequence the others), and
//   the agent receives all the results in one message. A call that hands the work over (delegate_task, a submission,
//   node_done, finish_research) ends the sequence: the calls after it are not executed (deferredOperations), nor are
//   those past maxSequence. finish_task, report_blocked and return_result are accepted only as the last call: anywhere
//   else the response is kept whole, to be rejected as before.
constexpr int maxSequence=10;
struct Selection{
    QJsonArray calls;
    QJsonArray sequence;       // the calls that run after the first one, in order
    bool readOnlyBatch=false;
    QStringList deferredOperations;
};
// Operations after which a sequence cannot continue: the work passes to another agent or the task ends.
bool endsSequence(const QString &operation);
Selection select(const QJsonArray &calls,const QHash<QString,QString> &commands,const QString &actor,bool local,bool isolatedReview);

struct Context{
    QString actor;
    QHash<QString,QString> commands;   // alias -> operation
    QJsonArray tools;                  // the function definitions offered this turn, by alias
    QString approvedRevision, reviewRun;
    QString allowedSite;               // read_page host
    QJsonArray recipients;             // delegate_task agents
    QStringList eligibleCoders;
};
struct Verdict{
    QString action;                    // the operation to execute, empty when rejected
    QString rejection;                 // why, when the Manager can say it precisely
};
// Checks one call (sender fields already removed) and fills the defaults of optional fields into args.
Verdict validate(const QString &alias,QJsonObject &args,const Context &context);

// The optional last line of a text answer: {"da": sender, "destinatario_proposto": agent}.
struct Footer{
    QJsonObject fields;
    bool present=false;
    bool senderValid=true;
};
// Reads the footer of answer and, when it is present and signed by runActor, removes it from answer (trimmed).
Footer readFooter(QString &answer,const QString &runActor);
// A footer is valid when signed by the sender, with no other fields, and a proposed recipient matches the delegation.
bool footerValid(const Footer &footer,const QString &action,const QJsonObject &args);

// HTTP 429: the reason the provider gives and the delay it asks for.
QString rateLimitDetail(const QJsonObject &error,bool validDelay,int seconds);

}
