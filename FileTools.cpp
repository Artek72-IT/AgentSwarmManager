// File operations of the agents: list and search, read and write, patch and verify, HTML check.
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

void ProjectPanel::toolListFiles(ToolCall &call){
    QString &action=call.action;
    QString &actor=call.actor;
    QString &id=call.id;
    QJsonObject &args=call.args;
    QString &name=call.name;
    QString &error=call.error;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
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

void ProjectPanel::toolVerifyHtml(ToolCall &call){
    QJsonObject &args=call.args;
    QString &name=call.name;
    QString &error=call.error;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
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

void ProjectPanel::toolPatchOrVerify(ToolCall &call){
    QString &action=call.action;
    QString &actor=call.actor;
    QString &id=call.id;
    QJsonObject &args=call.args;
    QString &name=call.name;
    QString &error=call.error;
    const QString &context=call.context;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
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

void ProjectPanel::toolReadWriteFile(ToolCall &call){
    QString &action=call.action;
    QString &actor=call.actor;
    QString &id=call.id;
    QJsonObject &args=call.args;
    QString &name=call.name;
    QString &error=call.error;
    const QString &context=call.context;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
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
