// Operations the Manager executes for the agents (localTool) and the Python syntax check.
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

// Compile Python source with the system interpreter, without running it, and call done with the error, or with an empty
// string when the source compiles or the check cannot run (the review and the run still catch problems then). The check
// runs as pendingProcess, so the Manager keeps answering meanwhile and cancelling the task stops it.
void ProjectPanel::checkPythonSyntax(const QString &name,const QString &source,std::function<void(QString)> done){
    const QString python=pythonExecutable();
    if(python.isEmpty()){done({});return;}
    static const char *check=
        "import sys\n"
        "source=sys.stdin.buffer.read().decode('utf-8')\n"
        "try:\n"
        "    compile(source,sys.argv[1],'exec')\n"
        "except (SyntaxError,ValueError) as error:\n"
        "    line=getattr(error,'lineno',None)\n"
        "    text=(getattr(error,'text',None) or '').rstrip()\n"
        "    print(('line %s: ' % line if line else '')+str(getattr(error,'msg',error))+('\\n    '+text if text else ''))\n"
        "    sys.exit(3)\n";
    auto process=new QProcess(this);
    QProcessEnvironment environment;
    for(const auto &key:{"SystemRoot","WINDIR","TEMP","TMP"}){
        const QString value=qEnvironmentVariable(key);
        if(!value.isEmpty())environment.insert(key,value);
    }
    process->setProcessEnvironment(environment);
    process->setWorkingDirectory(QDir::tempPath());
    process->setProgram(python);
    process->setArguments({"-I","-S","-B","-X","utf8","-c",QString::fromLatin1(check),name});
    QString jobError;
    if(!confineToJob(process,ProcessJobPresets::tool,jobError)){
        log("Python syntax check not confined | "+jobError);
        process->deleteLater();done({});return;
    }
    // done runs once: after the process ends, or if it cannot start.
    auto called=std::make_shared<bool>(false);
    auto complete=[process,done,called](const QString &result){
        if(*called)return;
        *called=true;
        process->deleteLater();
        done(result);
    };
    connect(process,&QProcess::errorOccurred,this,[complete](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)complete({});
    });
    connect(process,&QProcess::started,process,[process,source]{
        process->write(source.toUtf8());
        process->closeWriteChannel();
    });
    connect(process,&QProcess::finished,this,[process,complete](int code,QProcess::ExitStatus status){
        complete(status==QProcess::NormalExit && code==3?
                 QString::fromUtf8(process->readAllStandardOutput()).trimmed().left(1000):QString());
    });
    QTimer::singleShot(30000,process,[process]{if(process->state()!=QProcess::NotRunning)process->kill();});
    pendingProcess=process;
    process->start();
}

// Execute a Manager-mediated operation. Batched reads can return results to their caller without dispatching another model turn.
void ProjectPanel::localTool(QString action,QString actor,QString id,QJsonObject args,QString payload,QString *queuedResult,
                            const QStringList &prefetchOperations){
    QString name=args["name"].toString(),error;
    const qsizetype previousResult=payload.indexOf("\n[Manager result]",
        actor.startsWith("AgentCoder") && delegated && payload.startsWith(assignment)?assignment.size():0);
    const QString context=previousResult<0?payload:payload.left(previousResult);
    auto finish=[=](bool ok,QString result,const QString &readIdentity=QString()){
        const QString deferred=args["_deferredReads"].toString();
        if(!deferred.isEmpty())
            result+="\n\nRead-only calls deferred: "+deferred+". Send them separately if still needed.";
        timeline("tool.finished",actor,id,{{"action",action},{"ok",ok},{"file",name},{"source_run",reviewRun}});
        if(queuedResult && !ok){
            *queuedResult="[Manager result] "+action+(name.isEmpty()?QString():" "+name)+
                " failed\n"+result;
            return;
        }
        if(action=="run_python" && ok)refreshToolIndex();
        if(cancelled){unlock();return;}
        if(!ok){
            const bool toolNonZeroExit=snapshot.take("toolNonZeroExit").toBool();
            if(action=="record_progress" || action=="read_progress" || action=="read_wiki" || action=="search_wiki"){
                dispatch(actor,context+"\n[Manager result] "+action+" failed | "+result);
                return;
            }
            if(action=="read_file" && (name.contains('/') || name.contains('\\')) &&
               !snapshot["pathCorrectionActors"].toArray().contains(actor)){
                auto actors=snapshot["pathCorrectionActors"].toArray();
                actors.append(actor);
                snapshot["pathCorrectionActors"]=actors;
                dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] Read rejected: "+result+". Use the name shown by list_files.");
                return;
            }
            if(actor=="AgentMaster"){
                if(action=="run_python" || action=="run_cpp")approvedRevision.clear();
                if(toolNonZeroExit){
                    timeline("tool.nonzero_exit",actor,id,{{"action",action},{"file",name}});
                    dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] "+action+
                        " completed with a non-zero exit code. This is the tool's own result, not a Manager error. "
                        "Compare it with the expected behaviour.\n"+result);
                }else{
                    snapshot["restartGoal"]=true;
                    dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] "+action+" failed | "+result);
                }
            } else if(delegated && actor.startsWith("AgentCoder") &&
                      (action=="submit_python" || action=="submit_script" || action=="submit_cpp_file")){
                const int failures=snapshot["reviewRefusals"].toInt()+1;
                snapshot["reviewRefusals"]=failures;
                if(failures>=snapshot["reviewLimit"].toInt(2)){
                    assignmentFailed(actor,id,"Submission attempts exhausted | "+result);
                } else {
                    log("AGENTS | Manager -> "+actor+" | task "+taskId+" | Submission corrections | "+result);
                    dispatch(actor,assignment+"\n[Manager result] "+result+"\nCorrect and resubmit to AgentInspector.");
                }
            } else assignmentFailed(actor,id,result);
            return;
        }
        auto reads=snapshot["localReads"].toObject();
        QString readNotice;
        bool unchangedRead=false;
        if(action=="read_file"){
            const QString key=(readIdentity.isEmpty()?name:readIdentity).toCaseFolded();
            const QString digest=QString::fromLatin1(QCryptographicHash::hash(result.toUtf8(),QCryptographicHash::Sha256).toHex());
            const auto previous=reads.value(key).toObject();
            const auto previousStep=previous.value("step").toInteger();
            const auto step=actionStep(actor,id);
            auto rememberedStep=step;
            // Point back to an earlier read only if the agent's last prompt still showed it in full;
            // otherwise the content has left its context and this read is a fresh one.
            bool previousVisible=false;
            for(const auto &seen:snapshot.value("visibleSteps").toObject().value(actor).toArray())
                if(seen.toInteger()==previousStep)previousVisible=true;
            if(previousVisible && (previous.value("digest").toString()==digest || reads.value(key).toString()==digest ||
               (reads.contains(key) && reads.value(key).toString()==result))){
                unchangedRead=true;
                auto warned=snapshot["duplicateReadWarnings"].toObject();
                const QString entry=actor+"/"+key;
                if(warned.contains(entry)){
                    if(actor!="AgentMaster"){
                        if(queuedResult)*queuedResult="[Manager result] read_file "+name+" failed\nRepeated reads without progress.";
                        else assignmentFailed(actor,id,"Repeated reads without progress | "+name);
                        return;
                    }
                    snapshot["restartGoal"]=true;
                }
                warned.insert(entry,true);
                snapshot["duplicateReadWarnings"]=warned;
                timeline("tool.duplicate_read",actor,id,{{"file",name}});
                QSqlQuery archive(db);
                if(previousStep>0 && sql("SELECT 1 FROM context_steps WHERE step=? AND task_id=? AND actor=? "
                        "AND command<>'' AND result<>''",{previousStep,taskId,actor},&archive) && archive.next()){
                    result=QString("The file is unchanged. Use the content from step %1. Use recall for a specific missing excerpt.").arg(previousStep);
                    if(actor=="AgentMaster")result+=progressHint(name)+" If the assignment's results are ready, call finish_task.";
                    rememberedStep=previousStep;
                }else readNotice="\n\n[Manager] The file is unchanged. Use the returned content for the next step and avoid reading it again.";
            }
            reads.insert(key,QJsonObject{{"digest",digest},{"step",rememberedStep}});
            snapshot["localReads"]=reads;
        }
        QString continuation=context+"\n[Manager result] "+((action=="run_python" || action=="run_cpp")?QString("run_tool"):action);
        if(!name.isEmpty())continuation+=" "+name;
        if(action=="read_file" && actor=="AgentWorker"){
            result=Reads::fencedFileContents(result);
        }
        continuation+="\n"+result+readNotice;
        if(queuedResult){
            *queuedResult=continuation.mid(context.size()+1);
            return;
        }
        if(action=="read_file" && snapshot.contains("lastReadReceipt")){
            auto receipt=snapshot["lastReadReceipt"].toObject();
            receipt["digest"]=QString::fromLatin1(QCryptographicHash::hash(continuation.mid(context.size()+1).toUtf8(),QCryptographicHash::Sha256).toHex());
            snapshot["lastReadReceipt"]=receipt;
        }
        if(unchangedRead && !prefetchOperations.isEmpty() && prefetchMasterConsultation(name,prefetchOperations,continuation))return;
        if(!prefetchOperations.isEmpty()){
            if(action=="search_wiki" && prefetchOperations.contains("read_wiki") &&
               args.value("offset").toString("0").toLongLong()==0 &&
               consultWikiMatches(args.value("query").toString(),QJsonDocument::fromJson(result.toUtf8()).object(),continuation))return;
            const bool noTextMatch=action=="search_text" && result.startsWith("No matches in ");
            const bool noWikiMatch=action=="search_wiki" &&
                QJsonDocument::fromJson(result.toUtf8()).object().value("matches").toArray().isEmpty();
            if((noTextMatch || noWikiMatch) &&
               routeMasterDecision("empty_search",continuation,prefetchOperations,action,args.value("query").toString()))return;
        }
        dispatch(actor,continuation);
    };
    timeline("tool.started",actor,id,{{"action",action},{"file",name},{"package",args["package"].toString()}});
    // Each operation has its own handler (MemoryTools, FileTools, ToolSubmission, ToolExecution.cpp).
    ToolCall call{action,actor,id,args,payload,queuedResult,prefetchOperations,name,error,context,finish,false};
    if(action=="record_progress"){toolRecordProgress(call);return;}
    if(action=="read_progress"){toolReadProgress(call);return;}
    if(action=="read_wiki" || action=="search_wiki"){toolWiki(call);return;}
    if(action=="recall"){toolRecall(call);return;}
    const bool indexRead=actor=="AgentMaster" && (action=="read_file" || action=="tool_guide") &&
        name.compare("TOOL_DEL_PROGETTO.md",Qt::CaseInsensitive)==0;
    if(indexRead && !agentToolAllowed(actor,"list_tools")){
        if(queuedResult){finish(false,"Direct catalog access is disabled for Master.");return;}
        timeline("tool.finished",actor,id,{{"action",action},{"ok",false},{"file",name}});
        dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] "+action+" "+name+
            "\nDirect catalog access is disabled for Master. Use the approved tools named in the assignment or in the progress notes.");
        return;
    }
    if(action=="list_files" || action=="search_text"){toolListFiles(call);return;}
    if(action=="verify_html"){toolVerifyHtml(call);return;}
    if(action=="apply_patch" || action=="verify_file"){toolPatchOrVerify(call);return;}
    call.indexRead=indexRead;
    if(indexRead || action=="list_tools" || action=="tool_guide" || action=="run_tool"){toolCatalog(call);return;}
    if(action=="write_file" || action=="read_file"){toolReadWriteFile(call);return;}
    if(action=="submit_python" || action=="submit_script" || action=="submit_cpp_file" || action=="invia_script"){toolSubmitSource(call);return;}
    toolExecute(call);
}
