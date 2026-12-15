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
