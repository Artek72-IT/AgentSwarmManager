#include "ManagerApi.h"
#include "ProjectPanel.h"
#include "McpFiles.h"
#include "RecurringSchedule.h"
#include "WebResearch.h"

// Configuration of an MCP experiment by an MCP client (ManagerMcpBridge.exe): project options, agent profiles and
// instructions, flow, recurring tasks and project files. Reached only through handleScopedRequest, so only with the MCP
// token and only while an MCP experiment is the open project. Keys and private files are never read or written here.

namespace{

bool plainFolder(const QFileInfo &info){return info.isDir() && !info.isSymLink() && !info.isJunction();}

// The absolute path of a relative project path, after refusing links and junctions on the way. For writing, missing
// folders are created one by one under the project folder.
bool resolve(const QString &root,const QString &relative,bool createFolders,QString &absolute,QString &error){
    QString current=QDir(root).absolutePath();
    const auto parts=relative.split('/');
    for(int i=0;i<parts.size();++i){
        current+="/"+parts.at(i);
        const QFileInfo info(current);
        const bool last=i==parts.size()-1;
        if(info.isSymLink() || info.isJunction()){error="Links and junctions are not followed.";return false;}
        if(!last && !info.exists()){
            if(!createFolders){error="Not found: "+relative;return false;}
            if(!QDir().mkdir(current)){error="Could not create the folder "+parts.mid(0,i+1).join('/');return false;}
        }else if(!last && !plainFolder(info)){error="Not a folder: "+parts.mid(0,i+1).join('/');return false;}
    }
    absolute=current;
    return true;
}

}

bool ManagerApi::handleMcpConfigRequest(const QByteArray &path,const QByteArray &body,const RequestReply &send){
    const auto fail=[&send](int code,const QByteArray &reason,const QString &message){
        send({code,reason},{{"error",message}});
        return true;
    };
    const auto json=QJsonDocument::fromJson(body);
    if(!json.isObject())return fail(400,"Bad Request","Send a JSON object.");
    const auto input=json.object();
    const QString root=QFileInfo(project.db.databaseName()).absolutePath();
    const QString name=QFileInfo(root).fileName();
    if(input.value("project").toString().compare(name,Qt::CaseInsensitive)!=0)
        return fail(409,"Conflict","The requested project is not the open MCP experiment ("+name+").");
    const QString route=QString::fromLatin1(path.mid(sizeof("/api/v1/mcp/")-1));
    QString error;
    // Calls into the shared handlers capture their reply instead of sending it.
    const auto capture=[this](const QByteArray &method,const QByteArray &target,const QJsonObject &payload,QJsonObject &out){
        int status=0;
        handleTestingRequest(method,target,payload.isEmpty()?QByteArray():QJsonDocument(payload).toJson(QJsonDocument::Compact),
                             true,true,false,[&](const Status &s,const QJsonObject &data){status=s.first;out=data;});
        return status;
    };

    if(route=="project"){
        QJsonObject agents;
        capture("GET","/api/v1/agents",{},agents);
        QJsonObject credentials;
        const QHash<QString,QByteArray> variables{{"OpenAI","OPENAI_API_KEY"},{"DeepSeek","DEEPSEEK_API_KEY"},{"Claude","ANTHROPIC_API_KEY"}};
        for(auto it=variables.constBegin();it!=variables.constEnd();++it){
            QJsonObject record;
            const bool stored=project.credentials(it.key(),record) && !record.value("key").toString().trimmed().isEmpty();
            credentials[it.key()]=stored || !qgetenv(it.value()).trimmed().isEmpty();
        }
        QSqlQuery rows(project.db);
        QJsonArray agentIds;
        if(project.sql("SELECT id FROM agents WHERE id<>'AgentManager' ORDER BY id",{},&rows))
            while(rows.next())agentIds.append(rows.value(0).toString());
        send({200,"OK"},{{"project",name},{"options",webOptions()},{"agent_ids",agentIds},
            {"agents",agents.value("agents")},{"catalog",agents.value("catalog")},{"levels",agents.value("levels")},
            {"credentials_configured",credentials},{"schedules",project.recurringTaskList()},
            {"active_tasks",int(project.active.size())}});
        return true;
    }
    if(route=="options"){
        if(!input.value("options").isObject())return fail(400,"Bad Request","Supply options as an object.");
        if(!applyWebOptions(input.value("options").toObject(),error))return fail(409,"Conflict",error);
        send({200,"OK"},{{"options",webOptions()}});
        return true;
    }
    if(route=="agents"){
        QJsonObject out;
        const int status=capture("PUT","/api/v1/agents",QJsonObject{{"project",name},{"agents",input.value("agents")}},out);
        send({status?status:500,status==200?"OK":"Error"},out);
        return true;
    }
    if(route=="tasks"){
        QJsonObject out;
        const int status=capture("GET","/api/v1/tasks",{},out);
        send({status?status:500,status==200?"OK":"Error"},out);
        return true;
    }
    if(route=="instructions/read" || route=="instructions/write"){
        const QString agent=input.value("agent").toString();
        QSqlQuery rows(project.db);
        if(!project.sql("SELECT 1 FROM agents WHERE id=? AND id<>'AgentManager'",{agent},&rows) || !rows.next())
            return fail(404,"Not Found","Unknown agent: "+agent+". See agent_ids in get_project.");
        rows.finish();
        QString text;
        if(route=="instructions/read"){
            if(!project.privateText(agent,text,false))return fail(500,"Error","Could not read the instructions of "+agent+".");
            send({200,"OK"},{{"agent",agent},{"markdown",text}});
            return true;
        }
        text=input.value("markdown").toString();
        if(text.trimmed().isEmpty() || text.size()>McpFiles::maxWriteChars || text.contains(QChar::Null))
            return fail(400,"Bad Request",QString("Supply the Markdown instructions (at most %1 characters).").arg(McpFiles::maxWriteChars));
        if(project.current==agent && project.md->document()->isModified())
            return fail(409,"Conflict",agent+" has unsaved changes in the Manager window.");
        if(!project.privateText(agent,text,true))return fail(500,"Error","Could not save the instructions of "+agent+".");
        project.initialPromptCache.remove(agent);
        if(project.current==agent)project.select(agent);
        project.log("MCP | instructions saved | "+agent);
        send({200,"OK"},{{"agent",agent},{"saved",true},{"characters",int(text.size())}});
        return true;
    }
    if(route=="flow"){send({200,"OK"},project.flowOverview());return true;}
    if(route=="flow/set"){
        if(!project.active.isEmpty())return fail(409,"Conflict","Wait for the running task to end before changing the flow.");
        if(!input.value("flow").isObject())return fail(400,"Bad Request","Supply the flow as a JSON object.");
        QStringList issues;
        QJsonObject saved;
        if(!project.flowReplace(input.value("flow").toObject(),error,issues,saved)){
            send({422,"Unprocessable Content"},{{"error",error},{"issues",QJsonArray::fromStringList(issues)}});
            return true;
        }
        send({200,"OK"},saved);
        return true;
    }
    if(route=="flow/approve"){
        if(!project.flowApprove(input.value("revision").toInt(-1),error))return fail(409,"Conflict",error);
        send({200,"OK"},project.flowOverview());
        return true;
    }
    if(route=="schedules"){send({200,"OK"},{{"schedules",project.recurringTaskList()},{"minimum_minutes",Recurring::minimumMinutes}});return true;}
    if(route=="schedules/save"){
        QJsonObject saved;
        if(!project.saveRecurringTask(input,saved,error))return fail(400,"Bad Request",error);
        send({200,"OK"},saved);
        return true;
    }
    if(route=="schedules/run"){
        QString task;
        if(!project.startRecurringTask(input.value("id").toString(),true,error,&task))return fail(409,"Conflict",error);
        send({202,"Accepted"},{{"task_id",task}});
        return true;
    }
    if(route=="schedules/delete"){
        if(!project.deleteRecurringTask(input.value("id").toString()))return fail(404,"Not Found","Recurring task not found.");
        send({200,"OK"},{{"deleted",true}});
        return true;
    }
    if(route=="files/list"){
        QString folder,absolute;
        error=McpFiles::checkFolder(input.value("folder").toString(),folder);
        if(!error.isEmpty())return fail(400,"Bad Request",error);
        QJsonArray files;
        bool truncated=false;
        if(resolve(root,folder,false,absolute,error) && plainFolder(QFileInfo(absolute))){
            QDirIterator it(absolute,QDir::Files|QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDirIterator::Subdirectories);
            while(it.hasNext()){
                it.next();
                const auto info=it.fileInfo();
                if(info.isJunction() || info.isSymLink())continue;
                if(files.size()>=McpFiles::maxListed){truncated=true;break;}
                files.append(QJsonObject{{"path",folder+"/"+QDir(absolute).relativeFilePath(info.absoluteFilePath())},
                    {"folder",info.isDir()},{"size",info.isDir()?0:info.size()},
                    {"modified",info.lastModified().toUTC().toString(Qt::ISODate)}});
            }
        }
        send({200,"OK"},{{"folder",folder},{"files",files},{"truncated",truncated}});
        return true;
    }
    if(route=="files/read"){
        QString relative,absolute;
        error=McpFiles::check(input.value("path").toString(),McpFiles::Access::Read,relative);
        if(!error.isEmpty())return fail(400,"Bad Request",error);
        if(!resolve(root,relative,false,absolute,error))return fail(404,"Not Found",error);
        QFile file(absolute);
        if(!QFileInfo(absolute).isFile() || !file.open(QIODevice::ReadOnly))return fail(404,"Not Found","Not found: "+relative);
        const auto bytes=file.read(McpFiles::maxReadBytes+1);
        const bool truncated=bytes.size()>McpFiles::maxReadBytes;
        send({200,"OK"},{{"path",relative},{"size",QFileInfo(absolute).size()},{"truncated",truncated},
            {"text",QString::fromUtf8(truncated?bytes.left(McpFiles::maxReadBytes):bytes)}});
        return true;
    }
    if(route=="files/write"){
        QString relative,absolute;
        error=McpFiles::check(input.value("path").toString(),McpFiles::Access::Write,relative);
        if(!error.isEmpty())return fail(400,"Bad Request",error);
        const QString text=input.value("text").toString();
        if(!input.value("text").isString() || text.size()>McpFiles::maxWriteChars || text.contains(QChar::Null))
            return fail(400,"Bad Request",QString("Supply the file text (at most %1 characters).").arg(McpFiles::maxWriteChars));
        if(!resolve(root,relative,true,absolute,error))return fail(409,"Conflict",error);
        if(QFileInfo(absolute).isDir())return fail(409,"Conflict","A folder has that name: "+relative);
        QSaveFile file(absolute);
        if(!file.open(QIODevice::WriteOnly) || file.write(text.toUtf8())<0 || !file.commit())
            return fail(500,"Error","Could not write "+relative+".");
        project.log("MCP | file written | "+relative);
        if(relative.startsWith("ProjectDocuments/"))project.readProjectDocuments();
        send({200,"OK"},{{"path",relative},{"written",true},{"bytes",int(text.toUtf8().size())}});
        return true;
    }
    // The project Wiki: settings (never the search key itself), notes, and the runs of AgentWiki.
    if(route=="wiki"){
        ProjectPanel::WikiSettings settings;
        if(!project.loadWikiSettings(settings))return fail(500,"Error","Could not read the Wiki settings.");
        QJsonArray notes;
        for(const QString &note:project.wikiPublishedPaths())
            notes.append(QJsonObject{{"path",note},
                {"modified",QFileInfo(QDir(root).filePath(note)).lastModified().toUTC().toString(Qt::ISODate)}});
        QJsonArray runs;
        QSqlQuery rows(project.db);
        if(project.sql("SELECT id,state FROM jobs WHERE actor=? ORDER BY rowid DESC LIMIT 10",{QStringLiteral("AgentWiki")},&rows))
            while(rows.next()){
                QJsonObject task;
                project.apiTaskStatus(rows.value(0).toString(),task,true);
                task["id"]=rows.value(0).toString();
                runs.append(task);
            }
        send({200,"OK"},{{"settings",settings.toJson()},
            {"search_key_configured",!project.searchKey(settings.searchService).isEmpty()},
            {"search_services",QJsonArray::fromStringList(WebResearch::services())},
            {"notes",notes},{"runs",runs}});
        return true;
    }
    if(route=="wiki/set"){
        const auto changes=input.value("settings").toObject();
        if(changes.isEmpty())return fail(400,"Bad Request","Send settings: an object with the keys get_wiki shows.");
        ProjectPanel::WikiSettings current;
        if(!project.loadWikiSettings(current))return fail(500,"Error","Could not read the Wiki settings.");
        auto merged=current.toJson();
        for(auto it=changes.begin();it!=changes.end();++it){
            if(!merged.contains(it.key()))return fail(400,"Bad Request","Unknown Wiki setting: "+it.key()+".");
            const auto now=merged.value(it.key());
            const bool sameType=(now.isBool() && it.value().isBool()) || (now.isString() && it.value().isString()) ||
                                (now.isDouble() && it.value().isDouble());
            if(!sameType)return fail(400,"Bad Request","Wrong type for "+it.key()+".");
            merged[it.key()]=it.value();
        }
        const auto settings=ProjectPanel::WikiSettings::fromJson(merged);   // numbers kept within their ranges
        if(changes.contains("searchService") && settings.searchService!=changes.value("searchService").toString())
            return fail(400,"Bad Request","searchService must be one of: "+WebResearch::services().join(", ")+".");
        if(!project.saveWikiSettings(settings))return fail(500,"Error","Could not save the Wiki settings.");
        project.log("MCP | Wiki settings saved");
        send({200,"OK"},{{"settings",settings.toJson()}});
        return true;
    }
    if(route=="wiki/research"){
        ProjectPanel::WikiSettings settings;
        if(!project.loadWikiSettings(settings))return fail(500,"Error","Could not read the Wiki settings.");
        const QString brief=input.contains("brief")?input.value("brief").toString():settings.researchBrief;
        const int budget=input.value("token_budget").toInt(0);
        if(budget<0)return fail(400,"Bad Request","token_budget must be 0 or more.");
        QString expanded,task;
        error=project.expandFilePlaceholders(brief,expanded);
        if(!error.isEmpty())return fail(400,"Bad Request",error);
        if(!project.queueWikiResearch(expanded,budget,error,&task))return fail(409,"Conflict",error);
        project.log("MCP | Wiki web research queued | "+task);
        send({202,"Accepted"},{{"task_id",task}});
        return true;
    }
    if(route=="wiki/update"){
        QString task;
        const int queued=project.queueWikiUpdate(error,&task);
        if(queued<0)return fail(500,"Error",error);
        if(queued==0)return fail(409,"Conflict",error);
        project.log("MCP | Wiki update queued | "+task);
        send({202,"Accepted"},{{"task_id",task},{"message",error}});
        return true;
    }
    return fail(404,"Not Found","Unknown MCP configuration operation.");
}
