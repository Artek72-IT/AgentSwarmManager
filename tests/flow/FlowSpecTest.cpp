// Checks the flow schema, expansion and validator (FlowSpec.cpp) without the Manager or a model.
// Usage: FlowSpecTest.exe [cases folder] [name filter]   (default: tests/flow/cases from the current folder)
// Each case gives a flow, the project context and what the validator must answer; see tests/flow/README.md.
#include "../../FlowSpec.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <cstdio>

namespace{

QSet<QString> stringSet(const QJsonValue &value,bool fold){
    QSet<QString> out;
    for(const auto &entry:value.toArray())out.insert(fold?entry.toString().toCaseFolded():entry.toString());
    return out;
}

QStringList sorted(const QSet<QString> &set){
    QStringList list(set.begin(),set.end());
    list.sort();
    return list;
}

QStringList check(const QJsonObject &test){
    QStringList failures;
    const auto contextJson=test.value("context").toObject();
    FlowSpec::Context context;
    context.projectFiles=stringSet(contextJson.value("files"),true);
    context.executors=contextJson.contains("executors")?stringSet(contextJson.value("executors"),false):
        QSet<QString>{"AgentMaster","AgentCoder","AgentWorker","AgentInspector"};
    context.previous=contextJson.value("previous").toObject();
    context.closed=stringSet(contextJson.value("closed"),false);
    context.saved=contextJson.value("saved").toBool();
    const auto result=FlowSpec::validate(test.value("flow").toObject(),context);
    const auto expect=test.value("expect").toObject();
    QSet<QString> codes;
    for(const auto &issue:result.issues)codes.insert(issue.code);
    const auto expectedCodes=stringSet(expect.value("codes"),false);
    if(result.ok!=expect.value("ok").toBool())failures.append(QString("ok is %1, expected %2").arg(result.ok).arg(expect.value("ok").toBool()));
    if(codes!=expectedCodes)failures.append("codes "+sorted(codes).join(",")+", expected "+sorted(expectedCodes).join(","));
    for(const auto &text:expect.value("messages").toArray()){
        bool found=false;
        for(const auto &issue:result.issues)found=found || issue.message.contains(text.toString());
        if(!found)failures.append("no issue message contains: "+text.toString());
    }
    if(expect.contains("order")){
        QStringList wanted;
        for(const auto &id:expect.value("order").toArray())wanted.append(id.toString());
        if(result.order!=wanted)failures.append("order "+result.order.join(",")+", expected "+wanted.join(","));
    }
    const auto fields=expect.value("nodes").toObject();
    for(auto it=fields.begin();it!=fields.end();++it){
        QJsonObject node;
        for(const auto &entry:result.nodes)if(entry.toObject().value("id")==it.key())node=entry.toObject();
        if(node.isEmpty()){failures.append("missing expanded node "+it.key());continue;}
        const auto wanted=it.value().toObject();
        for(auto field=wanted.begin();field!=wanted.end();++field)
            if(node.value(field.key())!=field.value())
                failures.append(QString("%1.%2 is %3, expected %4").arg(it.key(),field.key(),
                    QString::fromUtf8(QJsonDocument(QJsonArray{node.value(field.key())}).toJson(QJsonDocument::Compact)),
                    QString::fromUtf8(QJsonDocument(QJsonArray{field.value()}).toJson(QJsonDocument::Compact))));
    }
    if(!failures.isEmpty())
        for(const auto &issue:result.issues)failures.append(QString("  issue %1 [%2] %3").arg(issue.code,issue.node,issue.message));
    return failures;
}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    const auto args=app.arguments();
    const QDir folder(args.value(1,"tests/flow/cases"));
    const QString filter=args.value(2);
    const auto files=folder.entryList({"*.json"},QDir::Files,QDir::Name);
    if(files.isEmpty()){fprintf(stderr,"No cases in %s\n",qPrintable(folder.absolutePath()));return 2;}
    int passed=0,run=0;
    for(const auto &name:files){
        if(!filter.isEmpty() && !name.contains(filter))continue;
        QFile file(folder.filePath(name));
        if(!file.open(QIODevice::ReadOnly)){fprintf(stderr,"Cannot read %s\n",qPrintable(name));return 2;}
        QJsonParseError error;
        const auto test=QJsonDocument::fromJson(file.readAll(),&error).object();
        if(error.error!=QJsonParseError::NoError){fprintf(stderr,"%s: %s\n",qPrintable(name),qPrintable(error.errorString()));return 2;}
        ++run;
        const auto failures=check(test);
        const QString base=QFileInfo(name).completeBaseName();
        printf("%s  %s  (%s)\n",failures.isEmpty()?"PASS":"FAIL",qPrintable(base),qPrintable(test.value("title").toString()));
        for(const auto &failure:failures)printf("      - %s\n",qPrintable(failure));
        if(failures.isEmpty())++passed;
    }
    printf("\n%d/%d cases passed\n",passed,run);
    return passed==run?0:1;
}
