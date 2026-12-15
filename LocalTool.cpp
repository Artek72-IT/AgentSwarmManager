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
    if(action=="record_progress"){
        QString error;
        const bool ok=recordProjectProgress(actor,args["kind"].toString(),args["note"].toString(),
            args["evidence"].toString(),args["state"].toString(),args["state_revision"].toString(),error);
        finish(ok,ok?"Progress recorded in "+QString(progressDocument)+".":error);
        return;
    }
    if(action=="read_progress"){
        QString result,error;
        const bool ok=readProjectProgress(args["offset"].toString(),result,error);
        finish(ok,ok?result:error);
        return;
    }
    if(action=="read_wiki" || action=="search_wiki"){
        if(!agentToolAllowed(actor,action)){finish(false,"Wiki consultation is disabled for this agent.");return;}
        QString result,error;
        if(action=="read_wiki"){
            const bool ok=readWikiPage(args.value("path").toString("Wiki/Index.md"),args.value("offset").toString("0"),result,error);
            finish(ok,ok?result:error);
        }else{
            bool valid=false;
            const auto offset=args.value("offset").toString("0").toLongLong(&valid);
            if(!valid){finish(false,"Use a nonnegative Wiki search offset.");return;}
            QJsonArray matches;
            qint64 next=-1;
            const bool ok=searchWiki(args.value("query").toString(),offset,matches,next,error);
            if(ok)result=QString::fromUtf8(QJsonDocument(QJsonObject{{"matches",matches},
                {"next_offset",next>=0?QJsonValue(QString::number(next)):QJsonValue(QJsonValue::Null)}}).toJson(QJsonDocument::Compact));
            finish(ok,ok?result:error);
        }
        return;
    }
    if(action=="recall"){
        const auto request=Reads::recallRequest(args);
        if(!request.valid){finish(true,Reads::recallUsage());return;}
        const qint64 step=request.step;
        const QString assignmentId=actor.startsWith("AgentCoder")?snapshot["coderAssignmentId"].toString():QStringLiteral("");
        QSqlQuery row(db);
        if(!sql("SELECT command,result FROM context_steps WHERE step=? AND task_id=? AND actor=? AND assignment_id=? AND result<>'' AND command<>''",
                {step,taskId,actor,assignmentId},&row)){
            finish(false,"Could not read the step archive.");return;
        }
        if(!row.next()){finish(true,"Step unavailable for this agent and task.");return;}
        // A recalled page does not stay in the agent's prompt: an agent that keeps recalling the same step to assemble a
        // larger picture never gets there. After three recalls of a step the agent is told to work with what it has;
        // each refusal is a failed operation (it counts toward the agent's attempts), and after five refusals the task
        // is blocked before the next request even when the attempt limit is higher.
        auto recalls=snapshot.value("recallCounts").toObject();
        const QString recallKey=actor+"|"+assignmentId+"|"+QString::number(step);
        const int recalled=recalls.value(recallKey).toInt()+1;
        recalls[recallKey]=recalled;
        snapshot["recallCounts"]=recalls;
        if(recalled>3){
            const int refused=snapshot.value("recallRefusals").toInt()+1;
            snapshot["recallRefusals"]=refused;
            timeline("recall.repeated",actor,id,{{"step",step},{"count",recalled},{"refused",refused}});
            if(refused>=5)snapshot["recallLoop"]=actor;
            finish(false,"Step "+QString::number(step)+" was already recalled "+QString::number(recalled-1)+
                " times in this task and is not recalled again: a recalled page does not stay in your prompt. "
                "Work with what you have now: write the result, or save notes with write_file and continue from them.");
            return;
        }
        const QString details="Command: "+row.value(0).toString()+"\n\n"+row.value(1).toString();
        finish(true,Reads::recallPage(details,step,request.offset,request.length));return;
    }
    const bool indexRead=actor=="AgentMaster" && (action=="read_file" || action=="tool_guide") &&
        name.compare("TOOL_DEL_PROGETTO.md",Qt::CaseInsensitive)==0;
    if(indexRead && !agentToolAllowed(actor,"list_tools")){
        if(queuedResult){finish(false,"Direct catalog access is disabled for Master.");return;}
        timeline("tool.finished",actor,id,{{"action",action},{"ok",false},{"file",name}});
        dispatch(actor,payload.section("\n[Manager result]",0,0)+"\n[Manager result] "+action+" "+name+
            "\nDirect catalog access is disabled for Master. Use the approved tools named in the assignment or in the progress notes.");
        return;
    }
    if(action=="list_files" || action=="search_text"){
        const bool search=action=="search_text";
        const auto request=Reads::searchRequest(args,search);
        if(!request.error.isEmpty()){finish(false,request.error);return;}
        const QString &scope=request.scope,&filter=request.filter;
        QStringList paths;
        Reads::SearchCounts counts;
        qsizetype &count=counts.listed;
        int scanned=0;
        int &searched=counts.searched,&unreadable=counts.unreadable,&eligible=counts.eligible;
        bool &truncated=counts.truncated;
        auto add=[&](const QString &label,const QDir &dir,const QMap<QString,QString> &names,bool project){
            for(auto file=names.constBegin();file!=names.constEnd();++file){
                const QString shown=file.key(),relative=file.value();
                const QString searchPath=project?relative:"TaskFiles/"+relative;
                if(!shown.contains(filter,Qt::CaseInsensitive) && !relative.contains(filter,Qt::CaseInsensitive) &&
                   (!search || !searchPath.contains(filter,Qt::CaseInsensitive)))continue;
                const QFileInfo info(dir.filePath(relative));
                if(!info.isFile() || info.isSymLink())continue;
                if(search){
                    ++eligible;
                    if(generatedDocument(info.suffix().toLower())){++unreadable;continue;}
                    if(scanned>=200 || paths.size()>=40){truncated=true;return;}
                    ++scanned;
                    QString value,readError;
                    if(!taskFile(relative,value,false,readError,project)){++unreadable;continue;}
                    ++searched;
                    if(!Reads::matchLines(value,request.terms,label+" | "+searchPath,paths)){truncated=true;return;}
                    continue;
                }
                if(++count>120)continue;
                paths.append(label+" | "+shown+" | "+QString::number(info.size())+" bytes");
            }
        };
        const QDir root(QFileInfo(db.databaseName()).absolutePath());
        if(scope!="task")add("project",root,projectFileAliases(),true);
        if(scope!="project" && safeDirectory(root.absolutePath()) &&
           safeDirectory(root.filePath("TaskFiles")) && safeDirectory(taskDirectory())){
            const QDir task(taskDirectory());
            auto names=task.entryList(QDir::Files|QDir::NoSymLinks);
            QMap<QString,QString> pathsByName;
            for(const auto &name:names)pathsByName.insert(name,name);
            add("task",task,pathsByName,false);
        }
        QString report=Reads::searchReport(request,paths,counts);
        if(!search){
            const QJsonObject listing{{"actor",actor},{"scope",scope},{"filter",filter.toCaseFolded()},
                {"digest",QString::fromLatin1(QCryptographicHash::hash(report.toUtf8(),QCryptographicHash::Sha256).toHex())}};
            if(snapshot.value("lastFileListing").toObject()==listing){
                snapshot["repeatedFileListingActor"]=actor;
                report+="\nThe listing is unchanged. Use this result and choose the next operation.";
                timeline("tool.duplicate_listing",actor,id,{{"scope",scope}});
            }
            snapshot["lastFileListing"]=listing;
        }
        finish(true,report);return;
    }
    if(action=="verify_html"){
        const QString extension=QFileInfo(name).suffix().toLower();
        if(extension!="html" && extension!="htm"){finish(false,"An .html or .htm file from the task or project is required.");return;}
        QString source;
        const QString projectPath=projectReadPath(name);
        if(!taskFile(projectPath.isEmpty()?name:projectPath,source,false,error,!projectPath.isEmpty())){
            finish(false,error);return;
        }
        static const QRegularExpression ignored(
            R"(<!--[\s\S]*?-->|<(script|style)\b[^>]*>[\s\S]*?</\1\s*>)",
            QRegularExpression::CaseInsensitiveOption);
        source.remove(ignored);
        static const QRegularExpression document(
            R"(\A\s*(?:<!doctype\s+html\s*>\s*)?<html\b[^>]*>\s*<head\b[^>]*>[\s\S]*?</head\s*>\s*<body\b[^>]*>([\s\S]*?)</body\s*>\s*</html\s*>\s*\z)",
            QRegularExpression::CaseInsensitiveOption);
        const auto match=document.match(source);
        if(!match.hasMatch()){
            finish(false,"Unrecognized HTML structure. The check requires explicit html, head and body elements in that order.");
            return;
        }
        const QString expected=args["expected_text"].toString().simplified();
        if(!expected.isEmpty()){
            static const QRegularExpression tags(R"(<[^>]*>)");
            QString body=match.captured(1);
            body.replace(tags," ");
            const QString text=QTextDocumentFragment::fromHtml(body).toPlainText().simplified();
            if(!text.contains(expected)){finish(false,"Expected text is missing from the static page body.");return;}
        }
        finish(true,QString("Static HTML check passed: html, head and body are present")+
            (expected.isEmpty()?".":", expected text found.")+" Browser behavior was not tested.");
        return;
    }
    if(action=="apply_patch" || action=="verify_file"){
        const QString extension=QFileInfo(name).suffix().toLower();
        const bool source=AgentContents::isSourceFile(name);
        const QString projectPath=action=="verify_file"?projectReadPath(name):QString();
        if(action=="apply_patch"){
            // A refused patch is a correctable request, not a failed attempt or assignment: the agent is told what
            // to do instead. After three refusals in a task the refusal fails as before, so it cannot loop.
            auto refusePatch=[&](const QString &reason){
                const int refusals=snapshot.value("patchRefusals").toInt()+1;
                snapshot["patchRefusals"]=refusals;
                if(refusals>3){finish(false,reason);return;}
                timeline("file.patch_refused",actor,id,{{"file",name}});
                timeline("tool.finished",actor,id,{{"action",action},{"ok",false},{"file",name},{"source_run",reviewRun}});
                dispatch(actor,context+"\n[Manager result] apply_patch failed | "+reason);
            };
            if(source && actor=="AgentMaster"){finish(false,"Source is reserved for Coder and review.");return;}
            if(generatedDocument(extension) || (!source && !taskDocumentExtensions().contains("."+extension))){
                finish(false,"Edits are allowed for source drafts and enabled text formats.");return;
            }
            if(source){
                QSqlQuery row(db);
                if(!sql("SELECT 1 FROM task_events WHERE task_id=? AND type='review.requested' "
                        "AND json_extract(details_json,'$.file')=? COLLATE NOCASE LIMIT 1",{taskId,name},&row)){
                    finish(false,"Review status unavailable.");return;
                }
                if(row.next()){
                    refusePatch(name+" was already submitted for review, so it is not patched in place. Read it with "
                        "read_file if needed, then send the corrected complete source with "+
                        QString(name.endsWith(".cpp",Qt::CaseInsensitive)?"compile_cpp":"submit_python")+
                        " under the same name: it is reviewed again and replaces the earlier version.");
                    return;
                }
                const QString drafts=QFileInfo(db.databaseName()).absolutePath()+"/asm-build/"+taskId+"/drafts/";
                if(!QFileInfo::exists(drafts+name)){
                    finish(false,name+" is not a private draft of this task, so it cannot be patched. "
                        "An approved tool is never edited in place: read it with read_file, then send the corrected "
                        "complete source for review with "+QString(name.endsWith(".cpp",Qt::CaseInsensitive)?"compile_cpp":"submit_python")+
                        " under the same name; the approved version is replaced only after the new review.");
                    return;
                }
            }
            // A task edits only the text files it wrote itself; when the name belongs to an earlier task,
            // the edit goes to this task's numbered version of it, if there is one.
            QString target=name;
            if(!source){
                const auto owned=snapshot.value("ownedTaskFiles").toObject();
                const QString key=name.toCaseFolded();
                target=snapshot.value("taskFileNames").toObject().value(key).toString();
                if(target.isEmpty() || !owned.contains(target.toCaseFolded()))target=owned.value(key).toString();
                // An output of the open flow node keeps its name: an earlier task's version is edited in place.
                if(target.isEmpty() && flowOwnsOutput(name))target=name;
                if(target.isEmpty()){
                    refusePatch(name+" was not written in this task, "
                        "and files of earlier tasks are not edited in place. Read it with read_file and save the corrected "
                        "text with write_file: this task's version is kept under its own name and the earlier file stays unchanged.");
                    return;
                }
            }
            const QString before=args["before"].toString();
            QString after=args["after"].toString();
            // The patch is recorded before it is applied. A call resumed after a stop finds the record: when the file
            // already holds the new text, the patch is reported as done instead of refused (roadmap P1).
            const QString effect="apply_patch "+id+" "+name;
            QJsonObject patch;
            const bool resumedPatch=taskEffect(effect,patch);
            bool ok=resumedPatch && patch.value("done").toBool();
            if(!ok){
                QString current,readError;
                if(resumedPatch && !after.isEmpty() &&
                   taskFile(target,current,false,readError,false,nullptr,false,nullptr,nullptr,source) && current.contains(after))ok=true;
                else{
                    if(!resumedPatch && !recordTaskEffect(effect,{{"target",target}})){finish(false,"Could not record the patch");return;}
                    ok=taskFile(target,after,true,error,false,nullptr,true,&before,nullptr,source);
                    if(ok)testCrashPoint("patch.saved");
                }
                if(ok){
                    if(!source && target==name && flowOwnsOutput(name))flowClaimOutput(name);
                    captureApiOutput(target,target==name?QString():name);
                    timeline("file.modified",actor,id,{{"file",target},{"requested",name}});
                    if(!recordTaskEffect(effect,{{"target",target},{"done",true}})){finish(false,"Could not record the patch");return;}
                }
            }
            if(ok && requestHtmlReview(actor,id,target,context))return;
            finish(ok,ok?"File updated: "+target+(target==name?QString():" (this task's version of "+name+
                ", which belongs to an earlier task)")+(source?QString():flowMeasures(name,target)):error);return;
        }
        const QString expected=args["contains"].toString();
        const bool binary=generatedDocument(extension);
        if(binary && !expected.isEmpty()){finish(false,"For PDF, DOCX and ODT, leave contains empty.");return;}
        QString value;
        QByteArray raw;
        if(!taskFile(projectPath.isEmpty()?name:projectPath,value,false,error,!projectPath.isEmpty(),nullptr,false,nullptr,&raw)){
            finish(false,error);return;
        }
        if(!expected.isEmpty() && !value.contains(expected)){finish(false,"Expected snippet missing.");return;}
        QString check="UTF-8 read";
        bool ok=true;
        if(extension=="json"){
            QJsonParseError parseError;
            QJsonDocument::fromJson(raw,&parseError);
            ok=parseError.error==QJsonParseError::NoError;
            check=ok?"JSON syntax":parseError.errorString();
        }else if(extension=="xml"){
            QXmlStreamReader xml(raw);
            while(!xml.atEnd())xml.readNext();
            ok=!xml.hasError();
            check=ok?"XML syntax":xml.errorString();
        }else if(extension=="pdf"){
            ok=raw.startsWith("%PDF-") && raw.trimmed().endsWith("%%EOF");
            check="PDF header and end marker";
        }else if(extension=="docx" || extension=="odt"){
            QBuffer buffer(&raw);
            buffer.open(QIODevice::ReadOnly);
            QZipReader archive(&buffer);
            QSet<QString> entries;
            for(const auto &entry:archive.fileInfoList())
                if(entry.isFile)entries.insert(entry.filePath);
            ok=archive.status()==QZipReader::NoError && (extension=="docx"
                ? entries.contains("[Content_Types].xml") && entries.contains("_rels/.rels") && entries.contains("word/document.xml")
                : entries.contains("mimetype") && entries.contains("content.xml") && entries.contains("META-INF/manifest.xml"));
            check="Required ZIP components present";
        }else if(extension=="html" || extension=="htm"){
            static const QRegularExpression element(R"(<[a-z][a-z0-9:-]*(?:\s[^<>]*|/?)>)",QRegularExpression::CaseInsensitiveOption);
            ok=element.match(value).hasMatch();
            check="HTML markup present. Browser behavior was not tested";
        }
        if(ok && !expected.isEmpty())check+=". Expected snippet found";
        QString length;
        if(!binary){
            // Lets an agent check a length requirement without writing a counting tool.
            const qsizetype all=AgentContents::characters(value),body=AgentContents::characters(AgentContents::withoutTitle(value));
            length=QString("\nLength: %1 characters").arg(all);
            if(body!=all)length+=QString(", %1 without the title line").arg(body);
            length+=" (Unicode characters, line breaks included).";
        }
        finish(ok,(ok?"Check passed: ":"Check failed: ")+check+"."+length);return;
    }
    if(indexRead || action=="list_tools" || action=="tool_guide" || action=="run_tool"){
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
    if(action=="write_file" || action=="read_file"){
        QString value=args["text"].toString();
        bool write=action=="write_file";
        if(!write && delegated && snapshot.value("delegatedAgent").toString()==actor){
            auto documents=snapshot.value("delegatedDocuments").toArray();
            for(qsizetype index=0;index<documents.size();++index){
                auto document=documents.at(index).toObject();
                if(document["ref"].toString()!=name && document["path"].toString().compare(name,Qt::CaseInsensitive)!=0 &&
                   document["requested"].toString().compare(name,Qt::CaseInsensitive)!=0)continue;
                timeline("file.revision_read",actor,id,{{"file",document["path"].toString()},
                    {"document_id",document["id"].toString()},{"sha256",document["sha256"].toString()},{"pinned",true}});
                document["read"]=true;
                documents.replace(index,document);
                snapshot["delegatedDocuments"]=documents;
                finish(true,document["text"].toString(),document["ref"].toString());return;
            }
        }
        QString actual;
        if(write && !AgentContents::isSourceFile(name) &&
           !taskDocumentExtensions().contains("."+QFileInfo(name).suffix().toLower())){
            finish(false,"Format disabled in "+documentConfigName+": "+QFileInfo(name).suffix());
            return;
        }
        if(name.compare("TOOL_DEL_PROGETTO.md",Qt::CaseInsensitive)==0 && actor!="AgentMaster"){
            finish(false,"Index reserved for Master");return;
        }
        // A Coder can read back its own source drafts, including a draft saved after a rejected review.
        if(!write && actor.startsWith("AgentCoder") && AgentContents::isSourceFile(name) &&
           snapshot["draftNames"].toObject().contains(name.toCaseFolded())){
            const bool ok=taskFile(name,value,false,error,false,nullptr,false,nullptr,nullptr,true);
            finish(ok,ok?value:error);return;
        }
        const QString projectPath=write?QString():projectReadPath(name);
        const bool draft=write && AgentContents::isSourceFile(name);
        QByteArray bytes;
        const bool registerRead=!write && name.compare("TOOL_DEL_PROGETTO.md",Qt::CaseInsensitive)!=0 &&
            !generatedDocument(QFileInfo(name).suffix().toLower()) && !AgentContents::isSourceFile(name);
        // A call resumed after a stop whose file was already written (roadmap P1): the effect record gives the file and
        // this task owns it again, so the write is not repeated as a numbered copy.
        const QString effect="write_file "+id+" "+name;
        QJsonObject written;
        const bool resumedWrite=write && !draft && taskEffect(effect,written);
        bool ok=resumedWrite || taskFile(projectPath.isEmpty()?name:projectPath,value,write,error,!projectPath.isEmpty(),
                                         write?&actual:nullptr,write,nullptr,registerRead?&bytes:nullptr,draft);
        const bool replaced=resumedWrite?written.value("replaced").toBool():ok && write && lastTaskFileReplaced;
        if(ok && write && !resumedWrite)testCrashPoint("file.saved");
        if(resumedWrite){
            actual=written.value("actual").toString();
            auto owned=snapshot.value("ownedTaskFiles").toObject();
            owned[actual.toCaseFolded()]=actual;
            snapshot["ownedTaskFiles"]=owned;
            auto requested=snapshot.value("taskFileNames").toObject();
            requested[name.toCaseFolded()]=actual;
            snapshot["taskFileNames"]=requested;
        }else if(ok && write){
            if(!draft)captureApiOutput(actual,name);
            timeline(replaced?"file.replaced":"file.created",actor,id,{{"requested",name},{"actual",actual}});
            if(!draft && !recordTaskEffect(effect,{{"actual",actual},{"replaced",replaced}})){
                finish(false,"Could not record the written file");return;
            }
            testCrashPoint("file.written");
        }
        if(ok && write){
            if(requestHtmlReview(actor,id,actual,context))return;
            const bool source=AgentContents::isSourceFile(actual);
            const QString renamed=replaced && flowOwnsOutput(name)?". It replaces the earlier version: outputs of the current flow node keep their name"
                :replaced?". It replaces the version written earlier in this task"+
                (actual==name?QString():"; the name "+name+" belongs to an earlier task, so this task's version keeps the name "+actual):
                actual==name?QString():". The requested name was already in use by an earlier task";
            QString next=source?". Private draft awaiting review.":". Use this name for delivery.";
            if(draft){
                auto names=snapshot["draftNames"].toObject();
                names[actual.toCaseFolded()]=name;
                snapshot["draftNames"]=names;
            }
            if(actor.startsWith("AgentCoder")){
                const QString extension=QFileInfo(actual).suffix().toLower();
                const QString submission=extension=="py"?"submit_script":extension=="cpp"?"submit_cpp_file":QString();
                if(!submission.isEmpty() && agentToolAllowed(actor,submission))
                    next=". To submit the file to Inspector, call the alias for "+submission+
                        " with name="+actual+" and a short guide in usage_md.";
            }
            finish(true,(replaced?"File replaced: ":"File created: ")+actual+renamed+next+(source?QString():flowMeasures(name,actual)));
        }else{
            if(ok && registerRead){
                QJsonObject document;
                const QString path=projectPath.isEmpty()?"TaskFiles/"+name:projectPath;
                if(registerDocument(path,bytes,document))timeline("file.revision_read",actor,id,
                    {{"file",path},{"document_id",document["id"].toString()},{"sha256",document["sha256"].toString()}});
            }
            if(ok && actor=="AgentMaster"){
                const QString hint=progressHint(projectPath.isEmpty()?name:projectPath);
                if(!hint.isEmpty())value+="\n\n[Manager]"+hint;
            }
            finish(ok,ok && projectPath.startsWith("GuideTool/",Qt::CaseInsensitive)?toolGuideMarkdown(value):(ok?value:error),projectPath);
        }
        return;
    }
    if(action=="submit_python" || action=="submit_script" || action=="submit_cpp_file" || action=="invia_script"){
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
    // An execution request must refer to the current approved revision. Native execution also requires a matching build.
    const bool native=action=="run_cpp";
    const bool run=native || action=="run_python",install=action=="install_package";
    // A private tool (privateTools()) runs as the user installed it: no wrapper, its declared secrets, its data folder.
    const QJsonObject privateTool=snapshot.value("privateTool").toObject();
    const bool privateRun=run && !privateTool.isEmpty() && privateTool["revision"].toString()==approvedRevision;
    const QString privateProgram=privateRun?QDir(privateTool["dir"].toString()).filePath(privateTool["file"].toString()):QString();
    const QString package=args["package"].toString();
    const QString version=args["version"].toString();
    const QRegularExpression distribution(R"(\A[A-Za-z0-9][A-Za-z0-9._-]{0,100}\z)");
    const QRegularExpression release(R"(\A[0-9][A-Za-z0-9.+!_-]{0,60}\z)");
    if(run && (actor!="AgentMaster" || approvedRevision.isEmpty() || approvedRevision!=reviewRun ||
       args["revision"]!=approvedRevision || snapshot["reviewLanguage"]!=(native?"cpp":"python") || (native && snapshot["compiledRevision"]!=reviewRun))){
        finish(false,"Revision not authorized");return;
    }
    const QString outputName=args["output"].toString();
    if(run && !outputName.isEmpty()){
        // stdout can be saved in any enabled text format; generated documents and source files are excluded.
        const QString extension=QFileInfo(outputName).suffix().toLower();
        if(!validArtifactName(outputName) || AgentContents::isSourceFile(outputName) || generatedDocument(extension)){
            finish(false,"Invalid output name. Use a filename with an enabled text format, for example report.csv, "
                         "or omit output to receive stdout.");return;
        }
        if(extension!="txt" && !taskDocumentExtensions().contains("."+extension)){
            finish(false,"."+extension+" format disabled in "+documentConfigName+".");return;
        }
    }
    if(run && args["input"].toString().toUtf8().size()>limit){finish(false,"Input exceeds 64 KiB");return;}
    const bool manifest=run && args.contains("files");
    if(manifest && (!args["files"].isObject() || !args["input"].toString().isEmpty())){
        finish(false,"Pass the manifest as a files object and leave input empty.");return;
    }
    if(!run && (!distribution.match(package).hasMatch() || (install && !release.match(version).hasMatch()))){
        finish(false,"Invalid package name or version");return;
    }
    QByteArray input;
    const bool experiment=snapshot.contains("apiAssignment");
    QJsonObject resolved,inputHashes,stagedFiles;
    if(manifest && !toolFileManifest(args["files"].toObject(),input,resolved,error,experiment?&inputHashes:nullptr,&stagedFiles)){
        finish(false,error);return;
    }
    // Use a task-local venv outside the agent file namespace.
    const QString envDir=QFileInfo(db.databaseName()).absolutePath()+"/PythonEnvs/"+taskId;
    QString interpreter=envDir+"/Scripts/python.exe";
    if(!native && (!QFileInfo::exists(envDir+"/.asm-ready") || !QFileInfo::exists(interpreter))){
        const QString base=pythonExecutable();
        if(base.isEmpty()){finish(false,"Python not found. Set ASM_PYTHON to the path of python.exe.");return;}
        auto setup=new QProcess(this);
        QString jobError;
        if(!confineToJob(setup,ProcessJobPresets::pythonSetup,jobError)){
            setup->deleteLater();finish(false,"Could not confine the Python setup process | "+jobError);return;
        }
        auto setupEnv=QProcessEnvironment::systemEnvironment();
        setupEnv.remove("OPENAI_ADMIN_KEY");
        setup->setProcessEnvironment(setupEnv);
        pendingProcess=setup;
        connect(setup,&QProcess::errorOccurred,this,[=](QProcess::ProcessError e){
            if(e==QProcess::FailedToStart){setup->deleteLater();finish(false,"Could not start Python");}
        });
        connect(setup,&QProcess::finished,this,[=](int code,QProcess::ExitStatus status){
            setup->deleteLater();
            QSaveFile ready(envDir+"/.asm-ready");
            if(cancelled || code!=0 || status!=QProcess::NormalExit || !QFileInfo::exists(interpreter) ||
               !ready.open(QIODevice::WriteOnly) || !ready.commit()){
                finish(false,"Could not create the Python environment | "+QString::fromUtf8(setup->readAllStandardError().left(1200)));return;
            }
            localTool(action,actor,id,args,payload);
        });
        QTimer::singleShot(120000,setup,[setup]{if(setup->state()!=QProcess::NotRunning)setup->kill();});
        setup->start(base,{"-I","-m","venv",envDir});return;
    }
    if(!QDir().mkpath(taskDirectory())){finish(false,"Task folder unavailable");return;}
    if(manifest)timeline("tool.inputs",actor,id,{{"file",name},{"files",resolved},{"bytes",input.size()}});
    std::shared_ptr<QTemporaryDir> staging;
    // A tool runs in a folder of the task's build area: a resume after a stop removes what an interrupted run left there.
    const QString stagingRoot=QFileInfo(db.databaseName()).absolutePath()+"/asm-build/"+taskId;
    if(run && !QDir().mkpath(stagingRoot)){finish(false,"Temporary folder unavailable");return;}
    QStringList command{"-I","-X","utf8"};
    // Copy the binary into its working directory and check the staged bytes against the approved build digest.
    if(native){
        staging=std::make_shared<QTemporaryDir>(stagingRoot+"/run-XXXXXX");
        interpreter=staging->filePath("tool.exe");
        QFile candidate(privateRun?privateProgram:QDir(taskDirectory()).filePath(name));
        if(!staging->isValid() || !candidate.copy(interpreter)){finish(false,"Could not prepare the executable");return;}
        QFile staged(interpreter);
        QCryptographicHash digest(QCryptographicHash::Sha256);
        if(!staged.open(QIODevice::ReadOnly) || !digest.addData(&staged) ||
           QString::fromLatin1(digest.result().toHex())!=snapshot["compiledDigest"].toString()){
            finish(false,"Executable differs from the authorized build");return;
        }
        command.clear();
        if(!manifest)input=args["input"].toString().toUtf8();
    } else if(install){
        QString wheels=snapshot["wheels"].toString();
        if(!safeDirectory(wheels)){finish(false,"Approved wheel folder unavailable");return;}
        command<< "-m"<<"pip"<<"--isolated"<<"install"<<"--disable-pip-version-check"<<"--no-cache-dir"
               <<"--no-index"<<"--only-binary=:all:"<<"--find-links"<<wheels<<(package+"=="+version);
    } else if(!run){
        command<<"-c"<<"import sys,importlib.metadata as m\ntry: print(m.version(sys.argv[1]))\nexcept m.PackageNotFoundError: print('not installed')"<<package;
    } else {
        staging=std::make_shared<QTemporaryDir>(stagingRoot+"/run-XXXXXX");
        if(!staging->isValid() || !safeDirectory(staging->path())){finish(false,"Temporary folder unavailable");return;}
        if(privateRun){
            QFile program(privateProgram);
            QCryptographicHash digest(QCryptographicHash::Sha256);
            if(!program.open(QIODevice::ReadOnly) || !digest.addData(&program) ||
               QString::fromLatin1(digest.result().toHex())!=privateTool["digest"].toString()){
                finish(false,"The private tool changed while it was starting: run it again");return;
            }
            if(!manifest)input=args["input"].toString().toUtf8();
            command<<privateProgram;
        } else {
        const QString stdinText=manifest?QString::fromUtf8(input):args["input"].toString();
        QJsonObject texts;
        if(!manifest){
            const QStringList patterns={"*.txt","*.json","*.csv"};
            const QStringList taskFiles=QDir(taskDirectory()).entryList(patterns,QDir::Files|QDir::Hidden|QDir::System);
            for(const auto &file:taskFiles){
                QString value;
                if(!taskFile(file,value,false,error)){finish(false,"Input rejected | "+file+" | "+error);return;}
                texts.insert(file,value);
                if(experiment)inputHashes.insert("TaskFiles/"+file,sha256(value.toUtf8()));
            }
            const auto aliases=projectFileAliases();
            for(auto file=aliases.constBegin();file!=aliases.constEnd();++file){
                if(!QDir::match(patterns,file.value()))continue;
                QString value;
                if(!taskFile(file.value(),value,false,error,true)){finish(false,"Input rejected | "+file.key()+" | "+error);return;}
                texts.insert(file.key(),value);
                if(!texts.contains(file.value()))texts.insert(file.value(),value);
                if(experiment)inputHashes.insert(file.value(),sha256(value.toUtf8()));
            }
        }
        input=QJsonDocument(QJsonObject{{"source",reviewSource},{"inputs",texts},{"stdin",stdinText}}).toJson(QJsonDocument::Compact);
        // Reads come from the Manager's inputs or from plain names in the working folder; writes go only to plain names there.
        command<<"-S"<<"-B"<<"-c"<<R"PY(import io, json, os, pathlib, sys
sys.path.append(str(pathlib.Path(sys.executable).parents[1]/'Lib'/'site-packages'))
request = json.load(sys.stdin.buffer)
inputs = request['inputs']
input_text = request.get('stdin', '')
sys.stdin = io.TextIOWrapper(io.BytesIO(input_text.encode('utf-8')), encoding='utf-8')
if input_text in inputs:
    sys.argv.append(input_text)
real_open = open
# realpath gives one spelling of a folder: a short 8.3 name (C:\Users\RUNNER~1) and its long name compare equal.
working = os.path.normcase(os.path.realpath(os.getcwd()))
def plain_name(file):
    name = os.fspath(file) if not isinstance(file, int) else ''
    name = name.decode('utf-8') if isinstance(name, bytes) else str(name)
    if not name or name in ('.', '..'):
        return ''
    if not any(c in name for c in '/\\:'):
        return name
    # A path to a file of the working folder itself, absolute or built from the script's folder, names that file.
    full = os.path.abspath(name)
    base = os.path.basename(full)
    return base if os.path.normcase(os.path.realpath(os.path.dirname(full))) == working and base not in ('', '.', '..') else ''
def input_name(file):
    name = str(os.fspath(file)).replace('\\', '/') if not isinstance(file, int) else ''
    if name in inputs:
        return name
    local = plain_name(file)
    return local if local in inputs else ''
def manager_open(file, mode='r', buffering=-1, encoding=None, errors=None, newline=None):
    local = plain_name(file)
    if any(c in mode for c in 'wax+'):
        if not local:
            raise PermissionError('Write files by plain name in the working folder. The Manager saves them in TaskFiles.')
        return real_open(local, mode, buffering, encoding, errors, newline)
    known = input_name(file)
    if known:
        stream = io.BytesIO(inputs[known].encode('utf-8'))
        return stream if 'b' in mode else io.TextIOWrapper(stream, encoding=encoding or 'utf-8', errors=errors, newline=newline)
    if local and real_isfile(local):
        return real_open(local, mode, buffering, encoding, errors, newline)
    raise FileNotFoundError(str(file).replace('\\', '/'))
# The Manager's inputs exist for the tool's own checks too.
real_exists, real_isfile = os.path.exists, os.path.isfile
real_path_exists, real_path_is_file = pathlib.Path.exists, pathlib.Path.is_file
os.path.exists = lambda path: bool(input_name(path)) or real_exists(path)
os.path.isfile = lambda path: bool(input_name(path)) or real_isfile(path)
pathlib.Path.exists = lambda self, **options: bool(input_name(self)) or real_path_exists(self, **options)
pathlib.Path.is_file = lambda self, **options: bool(input_name(self)) or real_path_is_file(self, **options)
namespace = {'__name__':'__main__', '__file__':'tool.py', 'open':manager_open, 'task_inputs':inputs}
pathlib.Path.open = manager_open
exec(compile(request['source'], 'tool.py', 'exec'), namespace)
)PY";
        }
    }
    // Copy the declared input files into the working folder, read-only, so the tool can open them by plain name.
    QSet<QString> stagedNames{QStringLiteral("tool.exe")};
    if(run && staging){
        for(auto file=stagedFiles.constBegin();file!=stagedFiles.constEnd();++file){
            const QByteArray bytes=file.value().toString().toUtf8();
            QFile copy(staging->filePath(file.key()));
            if(!copy.open(QIODevice::WriteOnly|QIODevice::NewOnly) || copy.write(bytes)!=bytes.size()){
                finish(false,"Could not prepare the input file "+file.key()+" for the tool");return;
            }
            copy.close();
            copy.setPermissions(QFileDevice::ReadOwner|QFileDevice::ReadUser|QFileDevice::ReadGroup|QFileDevice::ReadOther);
            stagedNames.insert(file.key().toCaseFolded());
        }
    }
    auto proc=new QProcess(this);
    {
        // Every process started for an agent runs in a Windows job: limits, no leftover children, no breakaway.
        QString jobError;
        if(!confineToJob(proc,run?ProcessJobPresets::tool:ProcessJobPresets::pythonSetup,jobError)){
            proc->deleteLater();finish(false,"Could not confine the tool process | "+jobError);return;
        }
    }
    pendingProcess=proc;
    auto environment=QProcessEnvironment::systemEnvironment();
    if(run){
        QProcessEnvironment minimal;
        for(const auto &key:{"SystemRoot","WINDIR","TEMP","TMP"})if(environment.contains(key))minimal.insert(key,environment.value(key));
        if(native){  // a C++ tool finds Qt6Core.dll and the MinGW runtime beside the Manager, or in the compiler's folder
            const QString compiler=Toolchain::compilerBin(QCoreApplication::applicationDirPath());
            minimal.insert("PATH",(compiler.isEmpty()?QString():QDir::toNativeSeparators(compiler)+";")+
                QDir::toNativeSeparators(QCoreApplication::applicationDirPath())+";"+QDir(minimal.value("SystemRoot")).filePath("System32"));
        }
        environment=minimal;
    }
    environment.remove("OPENAI_API_KEY");environment.remove("DEEPSEEK_API_KEY");
    environment.remove("ANTHROPIC_API_KEY");environment.remove("OPENAI_ADMIN_KEY");
    if(privateRun){
        for(const auto &entry:privateTool["secrets"].toArray()){
            const QString value=qEnvironmentVariable(entry.toString().toLocal8Bit().constData());
            if(!value.isEmpty())environment.insert(entry.toString(),value);
        }
        const QString data=privateTool["dir"].toString()+"/data";
        if(!QDir().mkpath(data) || !safeDirectory(data)){finish(false,"Private tool data folder unavailable");return;}
        environment.insert("ASM_PRIVATE_DIR",QDir::toNativeSeparators(data));
        environment.insert("ASM_CALL_ID",id);
    }
    proc->setProcessEnvironment(environment);
    proc->setWorkingDirectory(run?staging->path():taskDirectory());
    if(staging)connect(proc,&QObject::destroyed,[staging]{});
    proc->setProgram(interpreter);proc->setArguments(command);
    auto out=std::make_shared<QByteArray>(),err=std::make_shared<QByteArray>();
    auto drain=[proc,out,err]{
        auto append=[proc](QByteArray &target,QByteArray addition){
            target+=addition.left(qMax<qsizetype>(0,limit+1-target.size()));
            if(target.size()>limit && proc->state()!=QProcess::NotRunning)proc->kill();
        };
        append(*out,proc->readAllStandardOutput());append(*err,proc->readAllStandardError());
    };
    connect(proc,&QProcess::readyReadStandardOutput,proc,drain);
    connect(proc,&QProcess::readyReadStandardError,proc,drain);
    if(run && experiment){
        const QString revision=approvedRevision;
        const QString digest=native?snapshot.value("compiledDigest").toString():sha256(reviewSource.toUtf8());
        connect(proc,&QProcess::started,this,[=]{
            timeline("tool.revision_used",actor,id,{{"file",name},{"revision",revision},{"sha256",digest}});
            timeline("tool.execution_input",actor,id,{{"file",name},{"files",resolved},
                {"file_content_sha256",inputHashes},{"stdin_sha256",sha256(input)},{"bytes",input.size()}});
        });
    }
    connect(proc,&QProcess::started,proc,[proc,input]{proc->write(input);proc->closeWriteChannel();});
    if(run)connect(proc,&QProcess::started,proc,[]{testCrashPoint("tool.started");});
    QTimer::singleShot(120000,proc,[proc]{if(proc->state()!=QProcess::NotRunning)proc->kill();});
    connect(proc,&QProcess::errorOccurred,this,[=](QProcess::ProcessError e){
        if(e==QProcess::FailedToStart){proc->deleteLater();finish(false,"Could not start | "+proc->errorString());}
    });
    connect(proc,&QProcess::finished,this,[=](int code,QProcess::ExitStatus status){
        drain();proc->deleteLater();
        if(run && !cancelled){
            // The latest run of each tool in this task, for the flow clauses tool_exit and output_contains.
            auto runs=snapshot.value("toolRuns").toObject();
            runs[name.toCaseFolded()]=QJsonObject{{"code",status==QProcess::NormalExit?code:-1},
                                                  {"stdout",QString::fromUtf8(out->left(65536)).replace("\r\n","\n")}};
            snapshot["toolRuns"]=runs;
        }

        if(cancelled || status!=QProcess::NormalExit || code!=0 || out->size()>limit || err->size()>limit){
            // A tool that runs to completion and returns a non-zero code produced data (e.g. an expected error case),
            // not a Manager failure: the caller must not count it as a failed Master attempt.
            if(run && !cancelled && status==QProcess::NormalExit && out->size()<=limit && err->size()<=limit)
                snapshot["toolNonZeroExit"]=true;
            const QString jobNote=processJobExitNote(code);
            finish(false,QString("Local tool | code %1%4\nStdout:\n%2\nStderr:\n%3").arg(code)
                .arg(QString::fromUtf8(out->left(limit)),QString::fromUtf8(err->left(limit)),jobNote.isEmpty()?QString():" | "+jobNote));return;
        }
        if(run){
            QString text=QString::fromUtf8(*out),failure;
            QString actual;
            if(!validText(*out)){finish(false,"Stdout is not valid UTF-8");return;}
            // Windows text-mode streams turn \n into \r\n: keep the line breaks the tool meant to write.
            text.replace("\r\n","\n");
            approvedRevision.clear();
            // Collect the tool's own files first: a file it wrote wins over a copy of stdout with the same name.
            QStringList created,skipped,collected;
            if(staging)collectToolFiles(staging->path(),stagedNames,actor,id,name,created,skipped,&collected);
            const bool toolWroteOutput=!outputName.isEmpty() && collected.contains(outputName,Qt::CaseInsensitive);
            bool outputReplaced=false;
            if(!outputName.isEmpty() && !toolWroteOutput){
                if(!taskFile(outputName,text,true,failure,false,&actual,true)){finish(false,"Output could not be saved | "+failure);return;}
                outputReplaced=lastTaskFileReplaced;
                captureApiOutput(actual,outputName);
                timeline(outputReplaced?"file.replaced":"file.created",actor,id,{{"requested",outputName},{"actual",actual}});
            }
            testCrashPoint("tool.outputs_saved");
            const QString evidence=!actual.isEmpty()?actual:created.isEmpty()?QString():QString(created.first()).section(' ',0,0);
            if(!evidence.isEmpty() &&
               !recordProjectProgress("Manager","execution","Esecuzione di "+name+" completata (codice 0)."+
                                      (created.isEmpty()?QString():" File creati: "+created.join(", ")+"."),
                                      "TaskFiles/"+evidence,{},{},failure))
                log("Could not record tool execution in project progress | "+failure);
            QString storage=actual.isEmpty()?QString():"\nFile saved in TaskFiles: "+actual+
                (outputReplaced?" (replaces the version written earlier in this task"+
                    (actual.compare(outputName,Qt::CaseInsensitive)==0?QString(")"):"; "+outputName+" belongs to an earlier task)"):
                 actual.compare(outputName,Qt::CaseInsensitive)==0?QString():" (requested "+outputName+", already in use by an earlier task)");
            if(toolWroteOutput)storage+="\nstdout was not saved as "+outputName+": the tool wrote that file itself.";
            if(!created.isEmpty())storage+="\nFiles created by the tool and saved in TaskFiles: "+created.join(", ");
            if(!skipped.isEmpty())storage+="\nFiles created by the tool and not saved: "+skipped.join("; ");
            if(storage.isEmpty())
                storage="\nNo file saved. If the task requires a file, call write_file with stdout and the requested filename.";
            finish(true,"Eseguito "+name+" | exit code 0"+storage+"\n\nStdout (tool data):\n"+text);
        } else finish(true,install?"Installato "+package+"=="+version:QString::fromUtf8(*out).trimmed());
    });
    proc->start();
}
