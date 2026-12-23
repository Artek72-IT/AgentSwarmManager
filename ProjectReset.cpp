// Project reset: the work done in a project goes, its structure stays. Before anything is deleted the Manager writes a
// backup in ResetBackups/<time>: a copy of the database (VACUUM INTO), an archive of the deleted files and folders with
// the project logs (cartelle.zip) and RESET.md, which lists what went and how to restore it. Refused while a task is
// queued or running, while documents are converted and while an add-on run is in progress. Started from the Manager
// window (Reset project...) or from the dashboard (POST /api/v1/web/project/reset, with the project name as confirmation);
// MCP clients cannot reset a project. The lists below are the whole rule: a new table or folder of the project goes in
// one of them (a table in neither is kept and reported as not classified).
#include "ProjectPanel.h"
#include "TaskToolsShared.h"
#include <QtCore/private/qzipwriter_p.h>
#include <windows.h>

using namespace TaskToolsShared;

namespace{
// Emptied: the record of the work. Tasks and their state, timeline events, agent steps and messages, model calls with
// their token use, resume points, files written by tasks, API test runs, add-on runs, the flow and its progress, the
// OCR results.
const QStringList clearedTables={"jobs","job_budgets","job_titles","parallel_children","task_events","context_steps",
    "runs","chat_outputs","task_effects","task_files","publication_journal","api_test_runs","api_test_requests",
    "api_experiments","api_test_artifacts","addon_runs","flow_revisions","flow_state","flow_user","flow_requests",
    "ocr_sources"};
// Kept: agents and their settings, project settings, recurring tasks (their last run is cleared), published tools,
// the project documents index, Wiki and OCR settings. wiki_sources goes only with the Wiki.
const QStringList keptTables={"agents","networking","web_access","agent_effort","agent_cloud_memory",
    "agent_prompt_cache","agent_cloud_output","agent_cloud_context","project_token_limit","memory_options",
    "condenser_settings","condenser_summary_settings","flow_options","flow_approval_options","html_review_options",
    "manager_pause_options","task_agent_roles","settings","review_policy","command_alias_settings","attempt_limits",
    "scheduler","recurring_tasks","published_tools","project_documents","document_revisions","project_document_index",
    "wiki_sources","wiki_settings","ocr_settings","artifact_migration"};
// Deleted whole: tool builds and drafts, Python environments, API test results, the tasks' private state (checkpoints,
// the agents' diaries and memories), the flow. TaskFiles is emptied except the published tools and their revisions.
const QStringList clearedFolders={"asm-build","PythonEnvs","TestRuns","PrivateJobs","Flusso"};
const QStringList projectLogs={"conversazione.log","operazioni.log"};
const QString backupRoot="ResetBackups";
constexpr qint64 archiveLimit=qint64(3)*1024*1024*1024;   // a zip without ZIP64 holds less than 4 GiB

DWORD attributes(const QString &path){
    return GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
}

// Regular files under path (or path itself), relative to root. Links and junctions are neither followed nor archived.
void collectFiles(const QString &root,const QString &relative,QStringList &files,qint64 &bytes){
    const QString path=root+"/"+relative;
    const DWORD attr=attributes(path);
    if(attr==INVALID_FILE_ATTRIBUTES || (attr&FILE_ATTRIBUTE_REPARSE_POINT))return;
    if(!(attr&FILE_ATTRIBUTE_DIRECTORY)){
        files.append(relative);
        bytes+=QFileInfo(path).size();
        return;
    }
    for(const auto &name:QDir(path).entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System,QDir::Name))
        collectFiles(root,relative+"/"+name,files,bytes);
}

// Delete one entry, a link itself and not its target. POSIX semantics take the name away at once even while another
// program (an antivirus, the search indexer) still holds the file open, so its folder is empty right after; without
// them (FAT, Windows before 10) the name stays "pending" until that program closes it. Read-only entries are deleted too.
bool deleteEntry(const QString &path){
    const HANDLE handle=CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()),
        DELETE|FILE_READ_ATTRIBUTES|FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return false;
    struct{DWORD flags;} posix{0x1|0x2|0x10};   // FILE_DISPOSITION_FLAG_DELETE | POSIX_SEMANTICS | IGNORE_READONLY_ATTRIBUTE
    bool ok=SetFileInformationByHandle(handle,FILE_INFO_BY_HANDLE_CLASS(21),&posix,sizeof posix);   // FileDispositionInfoEx
    if(!ok){
        FILE_BASIC_INFO basic{};
        if(GetFileInformationByHandleEx(handle,FileBasicInfo,&basic,sizeof basic) && (basic.FileAttributes&FILE_ATTRIBUTE_READONLY)){
            basic.FileAttributes&=~FILE_ATTRIBUTE_READONLY;
            SetFileInformationByHandle(handle,FileBasicInfo,&basic,sizeof basic);
        }
        FILE_DISPOSITION_INFO classic{TRUE};
        ok=SetFileInformationByHandle(handle,FileDispositionInfo,&classic,sizeof classic);
    }
    const DWORD code=GetLastError();
    CloseHandle(handle);
    SetLastError(code);
    return ok;
}

// Delete a file or a folder with its content; links and junctions are removed, never followed. A folder whose content
// is still pending deletion is tried again for up to two seconds. *failure gets the first item that could not be removed.
bool removeTree(const QString &path,QString *failure){
    const auto failed=[&]{
        const DWORD code=GetLastError();
        if(failure && failure->isEmpty())*failure=QDir::toNativeSeparators(path)+" (Windows error "+QString::number(code)+")";
        return false;
    };
    const DWORD attr=attributes(path);
    if(attr==INVALID_FILE_ATTRIBUTES)
        return GetLastError()==ERROR_FILE_NOT_FOUND || GetLastError()==ERROR_PATH_NOT_FOUND || failed();
    if((attr&FILE_ATTRIBUTE_REPARSE_POINT) || !(attr&FILE_ATTRIBUTE_DIRECTORY))return deleteEntry(path) || failed();
    bool ok=true;
    for(const auto &name:QDir(path).entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System))
        ok=removeTree(path+"/"+name,failure) && ok;
    if(!ok)return false;
    for(int attempt=0;attempt<40;++attempt){
        if(deleteEntry(path))return true;
        const DWORD code=GetLastError();
        if((code==ERROR_FILE_NOT_FOUND || code==ERROR_PATH_NOT_FOUND) && attributes(path)==INVALID_FILE_ATTRIBUTES)return true;
        if(code!=ERROR_DIR_NOT_EMPTY && code!=ERROR_ACCESS_DENIED && code!=ERROR_SHARING_VIOLATION)break;
        Sleep(50);
    }
    return failed();
}

QString sizeText(qint64 bytes){return QLocale().formattedDataSize(bytes,1,QLocale::DataSizeTraditionalFormat);}
}

QString ProjectPanel::projectResetBlocker(){
    if(coordinator || !db.isOpen() || !apiProjectReady)return "Open a project first.";
    if(!active.isEmpty() || busy)return "A task is running: wait for it to end or cancel it, then reset the project.";
    QSqlQuery q(db);
    if(!sql("SELECT COUNT(*) FROM jobs WHERE state IN ('in coda','attivo')",{},&q) || !q.next())
        return "Could not read the project's tasks.";
    if(q.value(0).toInt()>0)return "Tasks are queued: wait for them to start and end, or cancel them, then reset the project.";
    if(documentImport)return "Document conversion or OCR is running: wait for it to end.";
    if(addonProcess && addonProcess->state()!=QProcess::NotRunning)
        return "A run started from a web add-on is in progress: stop it or wait for it to end.";
    if(pendingProcess && pendingProcess->state()!=QProcess::NotRunning)return "A tool or a build is still running.";
    return {};
}

// What a reset would delete and keep, as the confirmations show it. "paths" are the files and folders deleted, with
// their size; "archived" is false for the Python environments, which are rebuilt when a task needs them.
bool ProjectPanel::projectResetPlan(bool wiki,QJsonObject &plan,QString &error){
    plan={};
    if(!db.isOpen() || coordinator){error="Open a project first.";return false;}
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    if(!safeDirectory(root)){error="The project folder is not available.";return false;}
    QSqlQuery q(db);
    QSet<QString> present;
    if(!sql("SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'",{},&q)){
        error="Could not read the project database.";return false;
    }
    while(q.next())present.insert(q.value(0).toString());
    q.finish();
    QJsonArray tables,unclassified;
    for(const auto &table:clearedTables+(wiki?QStringList{"wiki_sources"}:QStringList{})){
        if(!present.contains(table))continue;
        if(!sql("SELECT COUNT(*) FROM "+table,{},&q) || !q.next()){error="Could not read "+table+".";return false;}
        tables.append(QJsonObject{{"name",table},{"rows",q.value(0).toLongLong()}});
        q.finish();
    }
    for(const auto &table:present)
        if(!clearedTables.contains(table) && !keptTables.contains(table))unclassified.append(table);
    int tasks=0,interrupted=0,schedules=0;
    if(sql("SELECT COUNT(*),COALESCE(SUM(state='interrotto'),0) FROM jobs",{},&q) && q.next()){
        tasks=q.value(0).toInt();interrupted=q.value(1).toInt();
    }
    q.finish();
    if(sql("SELECT COUNT(*) FROM recurring_tasks",{},&q) && q.next())schedules=q.value(0).toInt();
    q.finish();
    // Published tools stay in TaskFiles beside their guides in GuideTool; TaskFiles/Revisions keeps their earlier
    // revisions, paired with GuideTool/Revisions.
    QStringList tools;
    QSet<QString> keptInTaskFiles{QString("revisions")};
    if(!sql("SELECT name FROM published_tools ORDER BY name",{},&q)){error="Could not read the published tools.";return false;}
    while(q.next()){
        const QString name=q.value(0).toString();
        if(!validArtifactName(name))continue;
        tools.append(name);
        keptInTaskFiles.insert(name.toCaseFolded());
    }
    q.finish();
    QStringList targets;
    for(const auto &folder:clearedFolders+(wiki?QStringList{"Wiki"}:QStringList{}))
        if(attributes(root+"/"+folder)!=INVALID_FILE_ATTRIBUTES)targets.append(folder);
    if(safeDirectory(root+"/TaskFiles"))
        for(const auto &name:QDir(root+"/TaskFiles").entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System,QDir::Name))
            if(!keptInTaskFiles.contains(name.toCaseFolded()))targets.append("TaskFiles/"+name);
    // The project progress written by the tasks (recreated empty when the project opens again) and the text the OCR
    // produced; the scans in OCRFiles stay.
    const QString documents=QString(projectDocumentsFolder)+"/";
    QStringList files{progressDocument};
    if(present.contains("ocr_sources") && sql("SELECT output_path FROM ocr_sources ORDER BY output_path",{},&q))
        while(q.next()){
            const QString path=q.value(0).toString();
            if(path.startsWith(documents,Qt::CaseInsensitive) && !path.contains("..") && !path.contains('\\'))files.append(path);
        }
    q.finish();
    for(const auto &file:files){
        const DWORD attr=attributes(root+"/"+file);
        if(attr!=INVALID_FILE_ATTRIBUTES && !(attr&FILE_ATTRIBUTE_DIRECTORY) && !targets.contains(file,Qt::CaseInsensitive))
            targets.append(file);
    }
    QJsonArray paths;
    qint64 totalFiles=0,totalBytes=0,archivedBytes=0;
    for(const auto &target:targets){
        QStringList found;
        qint64 bytes=0;
        collectFiles(root,target,found,bytes);
        const bool archived=target!="PythonEnvs";
        paths.append(QJsonObject{{"path",target},{"files",found.size()},{"bytes",bytes},{"archived",archived}});
        totalFiles+=found.size();
        totalBytes+=bytes;
        if(archived)archivedBytes+=bytes;
    }
    for(const auto &name:projectLogs)archivedBytes+=QFileInfo(root+"/"+name).size();
    QJsonArray kept;
    for(const QString item:{"PrivateAgents (agent profiles and instructions)","project Markdown files and settings files",
                            "ProjectDocuments","OCRFiles (the scanned sources)","PrivateTools","GuideTool",
                            "published tools in TaskFiles and TaskFiles/Revisions","WebAddons","Schede (project cards)","recurring tasks",
                            "agent and project settings"})
        kept.append(item);
    if(!wiki)kept.append("Wiki");
    plan=QJsonObject{{"project",QFileInfo(root).fileName()},{"blocked",projectResetBlocker()},{"wiki",wiki},
        {"wiki_present",attributes(root+"/Wiki")!=INVALID_FILE_ATTRIBUTES},
        {"tasks",tasks},{"interrupted",interrupted},{"schedules",schedules},{"tables",tables},
        {"unclassified_tables",unclassified},{"paths",paths},{"files",totalFiles},{"bytes",totalBytes},
        {"archive_bytes",archivedBytes},{"logs",QJsonArray::fromStringList(projectLogs)},
        {"kept_tools",QJsonArray::fromStringList(tools)},{"kept",kept},{"backup_folder",backupRoot}};
    return true;
}

bool ProjectPanel::resetProject(bool wiki,QJsonObject &report,QString &error){
    report={};
    error=projectResetBlocker();
    if(!error.isEmpty())return false;
    // Unsaved edits of the agent shown in the window are saved first: they are part of the structure.
    if(!save()){error="The current project settings could not be saved.";return false;}
    QJsonObject plan;
    if(!projectResetPlan(wiki,plan,error))return false;
    if(plan["archive_bytes"].toInteger()>archiveLimit){
        error="The files to delete are too large for the backup archive ("+sizeText(plan["archive_bytes"].toInteger())+
            ", at most "+sizeText(archiveLimit)+"). Move the largest ones out of the project first.";
        return false;
    }
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    // 1. Backup: the database, then an archive of everything that is about to be deleted, with the logs.
    if(attributes(root+"/"+backupRoot)!=INVALID_FILE_ATTRIBUTES && !safeDirectory(root+"/"+backupRoot)){
        error=backupRoot+" is not a folder.";return false;
    }
    const QString stamp=QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");
    QString name=stamp;
    for(int n=2;QFileInfo::exists(root+"/"+backupRoot+"/"+name);++n)name=stamp+"-"+QString::number(n);
    const QString relativeBackup=backupRoot+"/"+name,backup=root+"/"+relativeBackup;
    if(!QDir().mkpath(backup) || !safeDirectory(backup)){error="Could not create "+relativeBackup+".";return false;}
    const auto abandon=[&](const QString &message){
        removeTree(backup,nullptr);
        error=message;
        log("Project reset not done | "+message);
        return false;
    };
    if(!sql("VACUUM INTO ?",{QDir::toNativeSeparators(backup+"/AgentSwarmManager.sqlite")}))
        return abandon("Could not copy the project database | "+lastSqlError);
    QStringList archived;
    qint64 ignored=0;
    for(const auto &entry:plan["paths"].toArray())
        if(entry.toObject()["archived"].toBool())collectFiles(root,entry.toObject()["path"].toString(),archived,ignored);
    for(const auto &logName:projectLogs)if(QFileInfo(root+"/"+logName).isFile())archived.append(logName);
    QString zipError;
    {   // the archive is closed before a failed backup is removed
        QZipWriter zip(backup+"/cartelle.zip");
        zip.setCompressionPolicy(QZipWriter::AutoCompress);
        if(zip.status()!=QZipWriter::NoError)zipError="Could not create the backup archive.";
        for(const auto &file:archived){
            if(!zipError.isEmpty())break;
            QFile source(root+"/"+file);
            if(!source.open(QIODevice::ReadOnly)){zipError="Could not read "+file+" for the backup | "+source.errorString();break;}
            zip.addFile(file,&source);
            if(zip.status()!=QZipWriter::NoError)zipError="Could not add "+file+" to the backup archive.";
        }
        zip.close();
        if(zipError.isEmpty() && zip.status()!=QZipWriter::NoError)zipError="Could not write the backup archive.";
    }
    if(!zipError.isEmpty())return abandon(zipError);
    QString summary="# Reset del progetto "+plan["project"].toString()+"\n\n"
        "Eseguito il "+QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss")+".\n\n"
        "## Contenuto del backup\n\n"
        "- `AgentSwarmManager.sqlite`: il database com'era prima del reset.\n"
        "- `cartelle.zip`: i file e le cartelle cancellati e i log del progetto, con il percorso relativo alla cartella del progetto"
        " (le cartelle `PythonEnvs` non sono archiviate: il Manager le ricrea quando servono).\n\n"
        "Per tornare allo stato precedente: chiudi il Manager, copia `AgentSwarmManager.sqlite` nella cartella del progetto"
        " al posto di quello attuale ed estrai `cartelle.zip` nella cartella del progetto.\n\n## Tabelle svuotate\n\n";
    for(const auto &table:plan["tables"].toArray())
        summary+=QString("- `%1`: %2 righe\n").arg(table.toObject()["name"].toString()).arg(table.toObject()["rows"].toInteger());
    summary+="\n## File e cartelle cancellati\n\n";
    for(const auto &entry:plan["paths"].toArray()){
        const auto item=entry.toObject();
        summary+=QString("- `%1`: %2 file, %3%4\n").arg(item["path"].toString()).arg(item["files"].toInteger())
            .arg(sizeText(item["bytes"].toInteger()),item["archived"].toBool()?QString():QString(" (non archiviati)"));
    }
    summary+="\n## Conservati\n\n";
    for(const auto &item:plan["kept"].toArray())summary+="- "+item.toString()+"\n";
    QSaveFile notes(backup+"/RESET.md");
    const QByteArray noteBytes=summary.toUtf8();
    if(!notes.open(QIODevice::WriteOnly) || notes.write(noteBytes)!=noteBytes.size() || !notes.commit())
        return abandon("Could not write RESET.md in the backup.");
    // 2. The database: the work goes in one transaction; recurring tasks keep their schedule and forget their last run.
    if(!db.transaction())return abandon("Could not start the database transaction.");
    bool ok=true;
    for(const auto &table:plan["tables"].toArray())ok=ok && sql("DELETE FROM "+table.toObject()["name"].toString());
    ok=ok && sql("UPDATE recurring_tasks SET last_task_id=NULL,last_run_utc=NULL,last_outcome=NULL");
    if(!ok || !db.commit()){
        db.rollback();
        return abandon("Could not empty the project's history | "+lastSqlError);
    }
    if(!sql("VACUUM"))log("Project reset | the database could not be compacted | "+lastSqlError);
    // 3. Files and folders. The backup is complete: a file that cannot be deleted is reported, the rest goes on.
    QStringList left,failures;
    for(const auto &entry:plan["paths"].toArray()){
        const QString path=entry.toObject()["path"].toString();
        QString failure;
        if(!removeTree(root+"/"+path,&failure)){
            left.append(path);
            failures.append(failure);
        }
    }
    // 4. The logs start again: the views of the Manager window too.
    if(!resetProjectLog || !resetProjectLog())for(const auto &logName:projectLogs){
        QFile file(root+"/"+logName);
        if(file.exists() && !file.resize(0))left.append(logName);
    }
    // 5. Open the project again: history, task list, outputs and the project progress (recreated empty).
    QString reopenError;
    const bool reopened=openFolder(root,false,&reopenError);
    if(reopened && !documentImport)readProjectDocuments();
    log("Project reset | backup "+relativeBackup+(left.isEmpty()?QString():" | not deleted: "+failures.join(", ")));
    report=QJsonObject{{"backup",relativeBackup},{"tables",plan["tables"]},{"paths",plan["paths"]},
        {"not_deleted",QJsonArray::fromStringList(left)},{"errors",QJsonArray::fromStringList(failures)},{"kept_tools",plan["kept_tools"]},{"reopened",reopened}};
    if(!reopened){error="Project reset, but it could not be opened again: "+reopenError;return false;}
    return true;
}

void ProjectPanel::resetProjectDialog(){
    const QString blocker=projectResetBlocker();
    if(!blocker.isEmpty()){QMessageBox::information(this,"Reset project",blocker);return;}
    QJsonObject plan;
    QString error;
    if(!projectResetPlan(false,plan,error)){QMessageBox::warning(this,"Reset project",error);return;}
    QString details="Tables emptied (rows):\n";
    for(const auto &table:plan["tables"].toArray())
        details+=QString("  %1: %2\n").arg(table.toObject()["name"].toString()).arg(table.toObject()["rows"].toInteger());
    details+="\nFiles and folders deleted:\n";
    for(const auto &entry:plan["paths"].toArray()){
        const auto item=entry.toObject();
        details+=QString("  %1: %2 files, %3%4\n").arg(item["path"].toString()).arg(item["files"].toInteger())
            .arg(sizeText(item["bytes"].toInteger()),item["archived"].toBool()?QString():QString(" (not archived)"));
    }
    details+="  conversazione.log and operazioni.log: emptied\n\nKept:\n";
    for(const auto &item:plan["kept"].toArray())details+="  "+item.toString()+"\n";
    if(!plan["kept_tools"].toArray().isEmpty()){
        QStringList tools;
        for(const auto &tool:plan["kept_tools"].toArray())tools.append(tool.toString());
        details+="\nPublished tools kept: "+tools.join(", ")+"\n";
    }
    if(!plan["unclassified_tables"].toArray().isEmpty()){
        QStringList tables;
        for(const auto &table:plan["unclassified_tables"].toArray())tables.append(table.toString());
        details+="\nTables not classified, kept: "+tables.join(", ")+"\n";
    }
    QMessageBox box(QMessageBox::Warning,"Reset project",
        QString("Reset the project %1?\n\n"
                "Deleted: the history of %2 tasks%3 (timeline, messages, checkpoints, token use, add-on runs), the project "
                "logs and the work files: TaskFiles except the published tools, asm-build, PythonEnvs, TestRuns, PrivateJobs "
                "(the tasks' agent diaries and memories), Flusso, AVANZAMENTO.md and the OCR text. %4 files, %5.\n\n"
                "Kept: agent profiles and instructions, project settings and Markdown files, ProjectDocuments, private "
                "tools, published tools with their guides, web add-ons, %6 recurring tasks and the Wiki.\n\n"
                "A backup goes to %7 first. The project's cloud token count starts again from zero.")
            .arg(plan["project"].toString()).arg(plan["tasks"].toInt())
            .arg(plan["interrupted"].toInt()>0?QString(", %1 of them interrupted,").arg(plan["interrupted"].toInt()):QString())
            .arg(plan["files"].toInteger()).arg(sizeText(plan["bytes"].toInteger())).arg(plan["schedules"].toInt())
            .arg(backupRoot+"/<date>"),
        QMessageBox::Yes|QMessageBox::Cancel,this);
    box.setDetailedText(details);
    box.setDefaultButton(QMessageBox::Cancel);
    box.button(QMessageBox::Yes)->setText("Back up and reset");
    QCheckBox *wiki=nullptr;
    if(plan["wiki_present"].toBool()){
        wiki=new QCheckBox("Also delete the Wiki (the Wiki folder and its list of sources)");
        box.setCheckBox(wiki);
    }
    if(box.exec()!=QMessageBox::Yes)return;
    QJsonObject report;
    if(!resetProject(wiki && wiki->isChecked(),report,error)){QMessageBox::warning(this,"Reset project",error);return;}
    QString done="Project reset. Backup: "+report["backup"].toString();
    if(!report["not_deleted"].toArray().isEmpty()){
        QStringList left;
        for(const auto &path:report["not_deleted"].toArray())left.append(path.toString());
        done+="\n\nCould not delete: "+left.join(", ");
    }
    QMessageBox::information(this,"Reset project",done);
}
