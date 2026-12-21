// Task flow between agents: delivering results, failing and blocking tasks, tool review and C++ builds.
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
#include "TaskToolsShared.h"
#include <QScopeGuard>

using namespace Prompt;

void ProjectPanel::deliver(const QString &agent,const QString &result){
    abandonCallSequences();
    delegated=false;
    snapshot.remove("delegatedAgent");
    const auto documents=snapshot.take("delegatedDocuments").toArray();
    QString references;
    if(!documents.isEmpty()){
        QJsonArray read,unread;
        for(const auto &item:documents)(item.toObject().value("read").toBool()?read:unread).append(item);
        if(!read.isEmpty())references+="\n\nPinned revisions read by "+agent+":\n"+documentReferences(read);
        if(!unread.isEmpty())references+="\n\nPinned revisions without a recorded read by "+agent+":\n"+documentReferences(unread);
    }
    auto deferred=snapshot.value("deferredCalls").toObject();
    const QString notExecuted=deferred.take(agent).toString();
    snapshot["deferredCalls"]=deferred;
    if(!notExecuted.isEmpty())
        references+="\n\nNot executed: "+agent+" also sent "+notExecuted+" together with the delivered operation. "
            "Request it again if it is still needed.";
    managerChatEvent("AgentMaster",true,"received");
    dispatch("AgentMaster","Assignment delegated to "+agent+": "+assignment+"\n[Manager result] Result from "+agent+": "+result+
        references+"\nEvaluate the result against the criteria and report any remaining work.");
}

void ProjectPanel::assignmentFailed(QString actor,QString run,QString reason){
    if(!delegated){
        blockTask(actor,run,reason);return;
    }
    const auto step=actionStep(actor,run);
    if(step)saveActionResult(actor,run,"[Manager result] Operation failed\n"+reason);
    approvedRevision.clear();
    reviewRun.clear();
    snapshot["restartGoal"]=true;
    timeline("assignment.failed",actor,run,{{"recipient","AgentMaster"},{"reason",reason}});
    const QString recipient=snapshot.value("delegatedAgent").toString(reviewAuthor.isEmpty()?actor:reviewAuthor);
    deliver(recipient,"Task incomplete | "+actor+(step?QString(" | #%1").arg(step):QString())+" | "+reason);
}

void ProjectPanel::blockTask(QString actor,QString run,QString reason){
    const auto step=actionStep(actor,run);
    if(step)saveActionResult(actor,run,"[Manager result] Operation blocked\n"+reason);
    log("AGENTS | Manager | task "+taskId+(step?QString(" | #%1").arg(step):QString())+" | Blocked | "+reason);
    taskBlocked=true;
    taskFailureReason=reason;
    timeline("task.blocked",actor,run,{{"reason",reason}});
    unlock();
}

void ProjectPanel::unlock(bool success){
    callSequences.clear();
    snapshot.remove("sequenceCondense");
    if(!taskId.isEmpty()){
        auto owner=coordinator?coordinator:this;
        const bool completed=success && !buildFailed && !cancelled;
        const QString state=cancelled?"annullato":taskBlocked?"bloccato":completed?"concluso":"fallito";
        if(owner->showActivity)owner->showActivity(taskId,{},{});
        if(owner->updateTaskTimer)owner->updateTaskTimer(taskId,false);
        const QString reason=!completed && !cancelled?taskFailureReason:QString();
        if(current=="AgentWiki"){
            const auto summary=QString("Wiki %1 | Published: %2 | Skipped: %3 | Pending: %4")
                .arg(displayTaskState(state)).arg(snapshot["wikiPublished"].toInt()).arg(snapshot["wikiSkipped"].toInt())
                .arg(qMax<qsizetype>(0,snapshot["wikiPending"].toArray().size()-snapshot["wikiPosition"].toInt())+
                     snapshot["wikiDeferred"].toInt());
            owner->finishWorkflowProgress("wiki",reason.isEmpty()?summary:summary+" | "+reason);
        }
        timeline("task.finished",current,{},{{"ok",completed},{"cancelled",cancelled},{"duration_ms",taskClock.elapsed()},{"reason",reason}});
        if(current!="AgentWiki" && !markdownPreview && !snapshot.contains("parentTask"))
            closeProjectProgress(completed,state,cancelled?QString("annullato dall'utente"):reason);
        owner->showTaskOutcome(taskId,state,reason);
        if(coordinator){
            sql("UPDATE jobs SET state=? WHERE id=?",{state,taskId});
            coordinator->removeTaskFolders(taskId);
            if(snapshot.contains("apiAssignment"))coordinator->saveApiTaskResult(taskId);
            coordinator->active.remove(taskId);
            if(snapshot.contains("parentTask"))coordinator->childTaskEnded(snapshot.value("parentTask").toString(),taskId,state,reason);
            coordinator->scheduleTokenStatus();
            coordinator->updateJobs();
            coordinator->loadHistory();
            coordinator->refresh();
            QTimer::singleShot(0,coordinator,[owner=coordinator]{owner->pump();});
            deleteLater();
        }
        taskId.clear();
    }
    agentWeb->setChecked(false);
    busy = false;
    lockInputs(false);
    refresh();
}

// All new tool submissions enter here. The task snapshot determines whether Manager requests an Inspector verdict.
void ProjectPanel::requestToolReview(){
    const QString name=snapshot.value("candidateName").toString();
    if(!snapshot.value("inspectorEnabled").toBool(true)){
        acceptToolSubmission("Manager",reviewRun,-1);
        return;
    }
    timeline("review.requested",reviewAuthor,reviewRun,{{"toolName",name},{"file",name},{"recipient","AgentInspector"}});
    dispatch("AgentInspector","Review of "+name+"\nCandidate guide:\n"+reviewGuide+"\nCandidate source:\n"+reviewSource);
}

// Publish Python source directly. C++ publication happens after compilation, with any requested launch retained in the snapshot.
void ProjectPanel::acceptToolSubmission(const QString &reviewer,const QString &verdictRun,int score){
    const QString name=snapshot.value("candidateName").toString();
    const bool python=snapshot.value("reviewLanguage")=="python";
    if(python){
        QString error;
        if(!publishTool(name,reviewRun,taskId,reviewSource.toUtf8(),reviewGuide.toUtf8(),error)){
            assignmentFailed(reviewAuthor,reviewRun,"Could not publish tool | "+error);
            return;
        }
    }
    timeline(score>=0?"review.approved":"review.skipped",reviewer,verdictRun,{{"source_run",reviewRun}});
    approvedRevision=reviewRun;
    timeline("message.routed",reviewer,verdictRun,{{"recipient","AgentMaster"},{"source_run",reviewRun}});
    if(!python){
        // Remember the delegation: a compile error goes back to the Coder, which reopens it.
        snapshot["buildDelegated"]=delegated && reviewAuthor.startsWith("AgentCoder");
        delegated=false;
        compileSource(reviewRun,reviewSource);
        return;
    }
    refreshToolIndex();
    const auto launch=snapshot.take("launchSubmittedScript").toObject();
    if(!launch.isEmpty()){
        runSubmittedTool("run_python",launch);
        return;
    }
    const QString verdict=score>=0?"AgentInspector verdict: approved ("+QString::number(score)+"/100).":
        "Inspector disabled for this task.";
    const QString result="Tool delivered: "+name+"\n"+verdict+
        "\nNext step: use the tool's guide and the current run_tool alias.";
    if(delegated && reviewAuthor.startsWith("AgentCoder")){
        saveActionResult(reviewAuthor,reviewRun,"[Manager result] "+result);
        deliver(reviewAuthor,result);
    }else{
        delegated=false;
        dispatch("AgentMaster","\n[Manager result] "+result);
    }
}

// Build the message that sends a rejected or uncompilable source back to its Coder. The source goes to a private
// draft: inline, a large source could leave no room for the result.
QString ProjectPanel::revisionRequest(const QString &result){
    QString request=assignment+"\n[Manager result] "+result;
    const bool cpp=snapshot["reviewLanguage"]=="cpp";
    const QString base=QFileInfo(snapshot["candidateName"].toString()).completeBaseName();
    const QString extension=cpp?".cpp":".py";
    const int revision=snapshot["revisionDrafts"].toInt()+1;
    QString draft,draftError,draftText=reviewSource;
    if(reviewAuthor.startsWith("AgentCoder") &&
       taskFile(base+"_rev"+QString::number(revision)+extension,draftText,true,draftError,false,&draft,false,nullptr,nullptr,true)){
        snapshot["revisionDrafts"]=revision;
        auto names=snapshot["draftNames"].toObject();
        names[draft.toCaseFolded()]=base+extension;
        snapshot["draftNames"]=names;
        timeline("file.created",reviewAuthor,reviewRun,{{"requested",draft},{"actual",draft},{"rejected_draft",true}});
        request+="\nThe source is saved as the private draft "+draft+
            ". Read it with read_file, correct it with apply_patch, then submit it with "+
            (cpp?"submit_cpp_file":"submit_script")+" name="+draft+". You can also send a complete new source.";
    }else request+="\nPrevious source:\n"+reviewSource;
    return request;
}

void ProjectPanel::runSubmittedTool(const QString &action,const QJsonObject &launch){
    const QString output=launch.value("output").toString();
    const QJsonObject args{{"name",snapshot.value("candidateName")},{"input",launch.value("input")},{"revision",reviewRun},
        {"output",output.trimmed().compare("stdout",Qt::CaseInsensitive)==0?QString():output}};
    localTool(action,"AgentMaster",reviewRun,args,launch.value("context").toString());
}

// After a build: record it, then launch the executable or report to the author. A resume after a published build
// continues here (phase "built").
void ProjectPanel::buildFinished(const QString &run,qint64 start,bool success,const QString &detail){
    buildFailed=!success;
    const bool reopen=snapshot.take("buildDelegated").toBool();
    timeline("build.finished",reviewAuthor,run,{{"ok",success},{"duration_ms",taskClock.elapsed()-start},{"digest",snapshot["compiledDigest"].toString()}});
    if(success)refreshToolIndex();
    QString status = success ? "compiled" : "compilation failed";
    QString result = status+" | "+detail;
    sql("UPDATE runs SET status=?,answer=? WHERE id=?",{status,result,run});
    log(run+" | "+result);
    if(cancelled){unlock();return;}
    if(!success){approvedRevision.clear();snapshot["restartGoal"]=true;}
    const auto launch=snapshot.take("launchSubmittedScript").toObject();
    if(!launch.isEmpty()){
        if(success)runSubmittedTool("run_cpp",launch);
        else dispatch(reviewAuthor,launch.value("context").toString()+
            "\n[Manager result] invia_script | "+result);
        return;
    }
    if(reviewAuthor.startsWith("AgentCoder")){
        // A delegated Coder fixes its own build errors, within the review limit, before the Master hears of it.
        if(!success && reopen){
            const int failures=snapshot["buildFailures"].toInt()+1;
            snapshot["buildFailures"]=failures;
            if(failures<snapshot["reviewLimit"].toInt(2)){
                delegated=true;
                snapshot["restartGoal"]=false;
                timeline("build.revision_requested",reviewAuthor,run,{{"recipient",reviewAuthor},{"attempt",failures}});
                dispatch(reviewAuthor,revisionRequest("compile_cpp failed: the source did not compile.\nCompiler diagnostics:\n"+detail));
                return;
            }
        }
        deliver(reviewAuthor,(snapshot.value("inspectorEnabled").toBool(true)?QString("AgentInspector verdict: approved."):
            QString("Inspector disabled for this task."))+"\nManager compilation: "+status+
            " | "+snapshot["candidateName"].toString()+(success?QString():"\nCompiler diagnostics:\n"+detail));
    }
    else
        deliver(reviewAuthor.isEmpty()?QString("Manager"):reviewAuthor,status+" | "+detail);
}

// Checkpoint the approved source before starting the compiler so the scheduler can resume an interrupted build.
void ProjectPanel::compileSource(QString run, QString source){
    if(!checkpoint("build",reviewAuthor,source)){unlock();return;}
    const QString folder = QFileInfo(db.databaseName()).absolutePath()+"/asm-build/"+run;
    const auto start=taskClock.elapsed();
    timeline("build.started",reviewAuthor,run);
    auto finish = [this,run,start](bool success,QString detail){buildFinished(run,start,success,detail);};
    if(!QDir().mkpath(folder)){finish(false,"Directory unavailable");return;}
    QSaveFile file(folder+"/main.cpp");
    auto bytes = source.toUtf8();
    if(!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()){
        finish(false,file.errorString());return;
    }
    const QString bin=Toolchain::compilerBin(QCoreApplication::applicationDirPath());
    const QString qtSdk=Toolchain::qtSdk(QCoreApplication::applicationDirPath());
    if(bin.isEmpty() || qtSdk.isEmpty()){finish(false,Toolchain::unavailableMessage());return;}
    auto proc = new QProcess(this);
    {
        // The compiler runs in a Windows job like every process started for an agent, and in the tools' AppContainer:
        // it reads only the compiler and the Qt headers and libraries, writes only the build folder, has no network.
        // An #include of a path outside them (a key file, another project) fails instead of ending up in the tool.
        AppContainerAccess container;
        container.readable={QDir(bin+"/..").absolutePath(),qtSdk+"/include",qtSdk+"/lib"};
        container.writable={folder};
        // A compiler installed by an administrator (C:\Qt\Tools, Program Files) cannot be shared with the container: the
        // Manager may not change the permissions of its folder. Then it runs in the job only, as before, and says so in
        // the log; the full package's compiler, beside the Manager, is always shared.
        QString jobError;
        if(!confineToJob(proc,ProcessJobPresets::compiler,jobError,&container)){
            log(run+" | compiler not isolated | "+jobError);
            jobError.clear();
            if(!confineToJob(proc,ProcessJobPresets::compiler,jobError)){
                proc->deleteLater();finish(false,"Could not confine the compiler process | "+jobError);return;
            }
        }
    }
    pendingProcess=proc;
    // A minimal environment: the compiler's folder and System32 on PATH, temporary files in the build folder.
    const auto system=QProcessEnvironment::systemEnvironment();
    QProcessEnvironment env;
    for(const auto &key:{"SystemRoot","WINDIR","USERPROFILE","LOCALAPPDATA"})
        if(system.contains(key))env.insert(key,system.value(key));
    env.insert("PATH",QDir::toNativeSeparators(bin)+";"+QDir(system.value("SystemRoot")).filePath("System32"));
    env.insert("TEMP",QDir::toNativeSeparators(folder));
    env.insert("TMP",QDir::toNativeSeparators(folder));
    proc->setProcessEnvironment(env);
    proc->setWorkingDirectory(folder);
    proc->setProcessChannelMode(QProcess::MergedChannels);
    auto diagnostics=std::make_shared<QString>();
    auto readDiagnostics=[this,proc,run,diagnostics]{
        QString chunk=QString::fromLocal8Bit(proc->readAllStandardOutput());
        if(!chunk.isEmpty()){
            *diagnostics+=chunk.left(4096-diagnostics->size());
            log(run+" | "+chunk.trimmed());
        }
    };
    connect(proc,&QProcess::readyReadStandardOutput,this,readDiagnostics);
    connect(proc,&QProcess::errorOccurred,this,[proc,finish](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart){finish(false,proc->errorString());proc->deleteLater();}
    });
    connect(proc,&QProcess::finished,this,[this,proc,finish,folder,run,guide=reviewGuide,readDiagnostics,diagnostics](int code,QProcess::ExitStatus exit){
        readDiagnostics();
        proc->deleteLater();
        bool success = code==0 && exit==QProcess::NormalExit;
        if(success){
            QFile binary(folder+"/tool.exe");
            QCryptographicHash digest(QCryptographicHash::Sha256);
            success=binary.open(QIODevice::ReadOnly) && digest.addData(&binary);
            if(success){
                snapshot["compiledRevision"]=run;
                snapshot["compiledDigest"]=QString::fromLatin1(digest.result().toHex());
            }
        }
        if(success){
            QFile binary(folder+"/tool.exe");
            QString publicationError;
            if(!binary.open(QIODevice::ReadOnly)){
                finish(false,"Publication failed | "+binary.errorString());return;
            }
            // publishTool's boolean is authoritative. The diagnostic string may retain a stage description after success.
            // A revised guide may already carry the heading: add it only once.
            QString body=guide.trimmed();
            while(body.startsWith("# Tool C++17"))body=body.mid(QString("# Tool C++17").size()).trimmed();
            if(!publishTool(snapshot["candidateName"].toString(),run,taskId,binary.readAll(),
                            ("# Tool C++17\n\n"+body+"\n").toUtf8(),publicationError)){
                finish(false,"Publication failed | "+publicationError);return;
            }
            // Compiled and published: a resume continues from here instead of compiling again (roadmap P1).
            snapshot["builtRevision"]=run;
            if(!checkpoint("built",reviewAuthor,reviewSource)){finish(false,"Could not save the resume point");return;}
            testCrashPoint("build.published");
        }
        const QString detail=snapshot.contains("launchSubmittedScript")?QString("Executable ready for execution"):
            QString("Use list_tools and run_tool with the executable name");
        const QString jobNote=processJobExitNote(code);
        finish(success,success?detail:QString("codice %1 | %2").arg(code).arg(jobNote.isEmpty()?diagnostics->trimmed():jobNote+"\n"+diagnostics->trimmed()));
    });
    log(run+" | compile_cpp | "+folder);
    proc->start(bin+"/g++.exe",{"-std=c++17","-isystem",qtSdk+"/include","-isystem",qtSdk+"/include/QtCore",
        "main.cpp","-o","tool.exe","-L"+qtSdk+"/lib","-lQt6Core"});
}

// Per-task working folders: PythonEnvs/<task> holds the task's virtual environment, asm-build/<task> its tool runs and
// drafts. Once the task is over (it is not resumed) they are of no use: the environment is removed, and the build folder
// too when it holds no file (a compiled tool kept there is still needed to publish it).
void ProjectPanel::removeTaskFolders(const QString &task){
    if(QUuid::fromString(task).isNull() || !db.isOpen())return;
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    const QString environment=root+"/PythonEnvs/"+task;
    if(TaskToolsShared::safeDirectory(root+"/PythonEnvs") && TaskToolsShared::safeDirectory(environment) && !QDir(environment).removeRecursively())
        log("Could not remove the Python environment of task "+task);
    const QString build=root+"/asm-build/"+task;
    if(TaskToolsShared::safeDirectory(root+"/asm-build") && TaskToolsShared::safeDirectory(build) &&
       !QDirIterator(build,QDir::Files|QDir::Hidden|QDir::System,QDirIterator::Subdirectories).hasNext())
        QDir(build).removeRecursively();
}

// At project open: the folders left by tasks that ended before this cleanup existed, by tasks removed from the history,
// or while the Manager was stopping. Folders of queued, running or interrupted tasks stay.
void ProjectPanel::removeFinishedTaskFolders(){
    if(!db.isOpen())return;
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    QSet<QString> names;
    for(const QString folder:{QString("PythonEnvs"),QString("asm-build")})
        if(TaskToolsShared::safeDirectory(root+"/"+folder))
            for(const auto &name:QDir(root+"/"+folder).entryList(QDir::Dirs|QDir::NoDotAndDotDot))names.insert(name);
    QSqlQuery q(db);
    for(const auto &name:names){
        if(QUuid::fromString(name).isNull() ||
           !sql("SELECT 1 FROM jobs WHERE id=? AND state IN ('in coda','attivo','interrotto')",{name},&q))continue;
        const bool pending=q.next();
        q.finish();
        if(!pending)removeTaskFolders(name);
    }
}
