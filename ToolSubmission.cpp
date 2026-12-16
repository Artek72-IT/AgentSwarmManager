// The tool catalog (list_tools, tool_guide, run_tool) and the submission of tool sources for review.
#include "TaskToolsShared.h"
#include "ProjectPanel.h"
#include "ReadTools.h"
#include "TestHooks.h"
#include "AgentContents.h"
#include "ExperimentChecks.h"
#include "ToolIndex.h"
#include "ProcessJob.h"
#include "Toolchain.h"
#include <QPdfWriter>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextDocumentWriter>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>
#include <windows.h>
#include <optional>

using namespace TaskToolsShared;

void ProjectPanel::toolCatalog(ToolCall &call){
    QString &action=call.action;
    QString &actor=call.actor;
    QString &id=call.id;
    QJsonObject &args=call.args;
    QString &payload=call.payload;
    QString &name=call.name;
    QString &error=call.error;
    const bool indexRead=call.indexRead;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
    const auto catalog=testedTools();
    const auto privates=privateTools();
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    if(indexRead || action=="list_tools" || (action=="tool_guide" && catalog.isEmpty() && privates.isEmpty())){
        snapshot["emptyCatalogSeen"]=catalog.isEmpty() && privates.isEmpty();
        finish(true,projectToolIndex(root,catalog,privates));return;
    }
    snapshot.remove("privateTool");
    for(const auto &entry:privates){
        const auto item=entry.toObject();
        if(item["file"].toString().compare(name,Qt::CaseInsensitive)!=0)continue;
        const QString guide=item["guide"].toString();
        if(action=="tool_guide"){finish(true,guide);return;}
        const bool native=name.endsWith(".exe",Qt::CaseInsensitive);
        const QString revision=item["revision"].toString();
        approvedRevision=reviewRun=revision;
        reviewSource.clear();reviewGuide=guide;
        snapshot["reviewLanguage"]=native?"cpp":"python";
        snapshot["privateTool"]=item;
        if(native){snapshot["compiledRevision"]=revision;snapshot["compiledDigest"]=item["digest"];}
        args["revision"]=revision;
        if(args["output"].toString().trimmed().compare("stdout",Qt::CaseInsensitive)==0)args["output"]="";
        timeline("tool.private_run",actor,id,{{"tool",item["file"].toString()},{"digest",item["digest"].toString()}});
        localTool(native?"run_cpp":"run_python",actor,id,args,payload);
        return;
    }
    for(const auto &entry:catalog){
        const auto item=entry.toObject();
        if(item["file"].toString().compare(name,Qt::CaseInsensitive)!=0)continue;
        const QString revision=item["revision"].toString();
        QString guide;
        if(!taskFile("GuideTool/"+item["file"].toString()+".md",guide,false,error,true)){
            finish(false,"Guide unavailable | "+error);return;
        }
        guide=toolGuideMarkdown(guide);
        if(action=="tool_guide"){finish(true,guide);return;}
        const bool native=name.endsWith(".exe",Qt::CaseInsensitive);
        QString source;
        if(!native){
            QByteArray raw;
            if(!taskFile(item["file"].toString(),source,false,error,false,nullptr,false,nullptr,&raw)){
                finish(false,error);return;
            }
            if(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()!=item["digest"].toString().toLatin1()){
                finish(false,"Source differs from the approved version. Submit a new revision.");return;
            }
        }
        approvedRevision=reviewRun=revision;
        reviewSource=source;reviewGuide=guide;
        snapshot["reviewLanguage"]=native?"cpp":"python";
        if(native){snapshot["compiledRevision"]=revision;snapshot["compiledDigest"]=item["digest"];}
        args["revision"]=revision;
        if(args["output"].toString().trimmed().compare("stdout",Qt::CaseInsensitive)==0)args["output"]="";
        localTool(native?"run_cpp":"run_python",actor,id,args,payload);
        return;
    }
    if(action=="tool_guide"){finish(true,"No tool named "+name+".");return;}
    finish(false,"Tool missing from the catalog: "+name);return;
}

void ProjectPanel::toolSubmitSource(ToolCall &call){
    QString &action=call.action;
    QString &actor=call.actor;
    QString &id=call.id;
    QJsonObject &args=call.args;
    QString &payload=call.payload;
    QString &name=call.name;
    QString &error=call.error;
    const QString &context=call.context;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
    const bool launch=action=="invia_script";
    const bool inlineSource=action=="submit_python" || launch;
    const bool inlineCpp=launch && name.endsWith(".cpp",Qt::CaseInsensitive);
    if(launch && !agentToolAllowed(actor,action)){
        finish(false,"Source submission and execution is disabled for this agent.");return;
    }
    if(inlineCpp && snapshot.value("coderEnabled").toBool(true)){
        finish(false,"AgentMaster can submit and run C++ only when AgentCoder is disabled.");return;
    }
    const bool python=action!="submit_cpp_file" && !inlineCpp;
    QString source,guide=args["usage_md"].toString().trimmed();
    QString publicName=snapshot["draftNames"].toObject().value(name.toCaseFolded()).toString(name);
    if(inlineSource){
        source=args["source"].toString();
        if(!name.isEmpty() && !name.contains('.'))name+=".py";
        publicName=name;
    }
    const QString extension=python?".py":".cpp";
    if(!validArtifactName(publicName) || !name.endsWith(extension,Qt::CaseInsensitive)){
        finish(false,"A filename with this extension is required: "+extension);return;
    }
    if(guide.isEmpty() || guide.toUtf8().size()>limit || guide.contains(QChar::Null)){finish(false,"usage_md guide is empty or invalid");return;}
    if(!inlineSource){
        const bool fromDraft=taskFile(name,source,false,error,false,nullptr,false,nullptr,nullptr,true);
        if(!fromDraft && (snapshot["draftNames"].toObject().contains(name.toCaseFolded()) ||
                          !taskFile(name,source,false,error))){
            finish(false,"Could not read source | "+error);return;
        }
    }
    if(source.trimmed().isEmpty() || source.toUtf8().size()>limit || source.contains(QChar::Null)){
        finish(false,"Source empty or invalid: "+name);return;
    }
    if(python){
        // Compile without running it: a syntax error goes back to the author before it reaches the Inspector. The
        // check runs in the background; when it ends, this same call is handled again with its result ready.
        const QByteArray key=QCryptographicHash::hash((publicName+'\n'+source).toUtf8(),QCryptographicHash::Sha256);
        if(!pythonSyntaxResults.contains(key)){
            checkPythonSyntax(publicName,source,[=](const QString &result){
                if(cancelled){finish(false,"Task cancelled during the Python syntax check");return;}
                pythonSyntaxResults.insert(key,result);
                localTool(action,actor,id,args,payload);
            });
            return;
        }
        const QString syntax=pythonSyntaxResults.take(key);
        if(!syntax.isEmpty()){
            timeline("review.syntax_error",actor,id,{{"file",publicName}});
            finish(false,"Python syntax check failed for "+publicName+" (the source was compiled, not run):\n"+syntax+
                   "\nCorrect the source and submit it again.");
            return;
        }
    }
    approvedRevision.clear();reviewAuthor=actor;reviewSource=source;reviewGuide=guide;reviewRun=id;
    snapshot["reviewLanguage"]=python?"python":"cpp";
    snapshot["candidateName"]=python?publicName:QFileInfo(publicName).completeBaseName()+".exe";
    if(launch)
        snapshot["launchSubmittedScript"]=QJsonObject{{"input",args["input"]},{"output",args["output"]},{"context",context}};
    requestToolReview();
    return;
}
