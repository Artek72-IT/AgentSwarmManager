#pragma once
// Includes and helpers shared by AgentDispatch.cpp (the request of an agent turn) and AgentReply.cpp (its answer).
#include "ProjectPanel.h"
#include "ProviderRequest.h"
#include "OperationCatalog.h"
#include "PromptContext.h"
#include "PromptHistory.h"
#include "CallValidation.h"
#include "AgentChatSummary.h"
#include "ui_ProjectPanel.h"
#include "AgentContents.h"
#include "LocalChatStream.h"
#include "ToolIndex.h"
#include "TestHooks.h"
#include "ProcessJob.h"
#include "Toolchain.h"
#include <QScopeGuard>

using namespace Prompt;

inline bool writeGuide(const QString &path, const QString &body){
    QSaveFile file(path);
    const auto bytes = body.toUtf8();
    return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit();
}

inline QString actionDiary(const QString &root,const QString &task,const QString &actor,bool persistent,const QString &assignmentId){
    static const QString session=QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString assignmentPath=QUuid(assignmentId).isNull()?QString():assignmentId+"/";
    return root+"/PrivateJobs/"+task+"/"+(persistent?QString():session+"/")+assignmentPath+actor+".resoconti.md";
}

inline bool appendAction(const QString &path,const QString &note,bool outcome=false){
    if(!QDir().mkpath(QFileInfo(path).absolutePath()))return false;
    QFile f(path);
    const QByteArray line=((outcome?"  - Manager result: ":"- ")+note+"\n").toUtf8();
    return f.open(QIODevice::WriteOnly|QIODevice::Append) && f.write(line)==line.size() && f.flush();
}

inline const QString actionNoteInstruction=
    "In one line of 1–160 characters, state the last verified fact and, if helpful for resuming, "
    "the next step after this call. If it depends on the outcome, state it as a condition. "
    "For the first command with no verified facts, use Task received.";

inline QJsonObject compactCommand(QJsonObject arguments){
    for(const QString &key:QStringList{"text","before","after","source"}){
        if(!arguments.value(key).isString())continue;
        const QString value=arguments.value(key).toString();
        const int size=value.toUtf8().size();
        if(size>256)arguments[key]=QString("[content omitted: %1 bytes]").arg(size);
    }
    return arguments;
}



inline QJsonObject functionTool(QString name, QString description, QJsonObject properties){
    QJsonArray required;
    for(const auto &key : properties.keys()) required.append(key);
    QJsonObject params{{"type","object"},{"properties",properties},{"required",required},{"additionalProperties",false}};
    return {{"type","function"},{"function",QJsonObject{{"name",name},{"description",description},{"parameters",params}}}};
}

// What the phases of one agent turn share (AgentDispatch.cpp, AgentTools.cpp, AgentContext.cpp): the values
// dispatch and each phase decide, under their original names.
struct ProjectPanel::TurnPlan{
    QString actor{};
    QString payload{};
    QJsonObject actorProfile{};
    bool isolatedReview{};
    bool coder{};
    bool handoff{};
    bool condensing{};
    QJsonObject runProfile{};
    QJsonObject profile{};
    std::function<void(const QString &)> skipAuxiliary{};
    bool memory{};
    bool actionDiaryEnabled{};
    QJsonObject profiles{};
    bool flowAgent{};
    bool wiki{};
    QRegularExpression coderId{};
    bool projectMarkdownMemory{};
    QString privateMd{};
    bool hasWiki{};
    bool hasCoder{};
    QJsonArray savedPrompt{};
    bool local{};
    bool localMaster{};
    bool deepseek{};
    QByteArray key{};
    QString previousAgent{};
    QString handoffKey{};
    bool condenserEnabled{};
    bool condenserAttempted{};
    QString segment{};
    QString runActor{};
    bool reviewMemory{};
    QString service{};
    QString memoryMd{};
    QString diary{};
    QString assignmentText{};
    QString currentResult{};
    QString lastCall{};
    QString contextAssignment{};
    qint64 currentStep{};
    bool currentStepArchived{};
    QString instructions{};
    bool deepSeekRetry{};
    bool lengthRetry{};
    QJsonArray tools{};
    bool masterWithoutCoder{};
    QHash<QString,QString> promptAliases{};
    QString commandCatalog{};
    OperationCatalog::Result operations{};
    QHash<QString,QString> commands{};
    QString projectCatalog{};
    QString toolCatalog{};
    QString modelId{};
    QString projectMemory{};
    bool openai{};
    bool plus{};
    bool claude{};
    QJsonArray recipients{};
    QStringList eligibleCoders{};
    QString protocolSeed{};
    int maxOutput{};
    qsizetype budget{};
    QString historyScope{};
    qsizetype condenserSummaryBytes{};
    QJsonArray messages{};
};
