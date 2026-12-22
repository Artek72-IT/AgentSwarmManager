// Opening and closing a project folder, the default agent Markdown and the model catalog.
#include "AgentRoles.h"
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

void ProjectPanel::releaseProject(){
    apiProjectReady=false;
    if(!coordinator && !localServerRunning()){
        ++localModelGeneration;
        setLocalModel(LocalModel::Unused);
    }
    apiOcrRun={};
    tokenStatusTimer.stop();
    ++tokenStatusGeneration;
    providerTokenStatus.clear();
    tokenUsageText.clear();
    renderTokenStatus();
    current.clear();
    agent->clear();
    provider->setCurrentIndex(-1);
    QSignalBlocker jobSignals(jobs);
    jobs->clear();
    QSignalBlocker historySignals(history);
    history->clear();
    historyRows->setRowCount(0);
    historySummary->clear();
    md->clear();
    md->document()->setModified(false);
    output->clear();
    taskOutcome->hide();
    editor->setEnabled(false);
    summary->clear();
    projectDocumentsStatus->clear();
    initialPromptCache.clear();
    delete progressDialog.data();
    progressTabs=nullptr;
    workflowProgress.clear();
    db.close();
    if(openProjectLog)openProjectLog({});
    projectLock.reset();
}

// Acquire the project lock before migrating its database and loading agents, settings and document indexes.
bool ProjectPanel::openFolder(const QString &requestedFolder,bool saveCurrent,QString *error){
    const auto fail=[error](const QString &message){
        if(error)*error=message;
        return false;
    };
    if(!active.isEmpty() || documentImport || busy)return fail("Wait for active work before opening another project.");
    const QString folder=QDir(requestedFolder).canonicalPath();
    if(folder.isEmpty())return fail("The project folder could not be found.");
    if(saveCurrent && !save())return fail("The current project settings could not be saved.");
    if(!projectLock || db.databaseName()!=QDir(folder).filePath("AgentSwarmManager.sqlite")){
        auto candidate=std::make_unique<QLockFile>(QDir(folder).filePath("AgentSwarmManager.lock"));
        candidate->setStaleLockTime(0);
        if(!candidate->tryLock()){
            const QString reason=candidate->error()==QLockFile::LockFailedError?
                "Another Manager instance has this project open. Close it in that instance first.":
                "Manager could not lock the project folder. Check its write permissions.";
            log(reason);
            return fail(reason);
        }
        if(openProjectLog && !openProjectLog(folder))return fail("The project logs could not be opened for writing.");
        db.close();
        projectLock=std::move(candidate);
    }
    if(error)*error="The project database or settings could not be loaded. See Open log for details.";
    const auto releaseOnFailure=qScopeGuard([this]{if(!apiProjectReady)releaseProject();});
    current.clear(); md->clear(); output->clear();
    apiProjectReady=false;
    apiOcrRun={};
    delete progressDialog.data();
    progressTabs=nullptr;
    workflowProgress.clear();
    initialPromptCache.clear();
    projectDocumentsStatus->clear();
    tokenStatusTimer.stop();
    ++tokenStatusGeneration;
    providerTokenStatus.clear();
    tokenUsageText.clear();
    renderTokenStatus();
    editor->setEnabled(false);
    if(!db.isValid()) db = QSqlDatabase::addDatabase("QSQLITE","project");
    db.close();
    db.setDatabaseName(folder + "/AgentSwarmManager.sqlite");
    if(!readCatalog())return false;
    if(!db.open()){ log(db.lastError().text()); return false; }
    if(!sql("PRAGMA secure_delete=ON")) return false;
    if(!db.transaction()) return false;
    const QString cloudOutputFields="(id TEXT PRIMARY KEY,max_tokens INTEGER NOT NULL CHECK(max_tokens>0))";
    bool ok = sql("CREATE TABLE IF NOT EXISTS agents(id TEXT PRIMARY KEY, md TEXT NOT NULL, provider TEXT DEFAULT 'Locale', model TEXT DEFAULT '')")
        && sql("CREATE TABLE IF NOT EXISTS networking(port INTEGER,local_only INTEGER)")
        && sql("INSERT INTO networking SELECT 8080,0 WHERE NOT EXISTS(SELECT 1 FROM networking)")
        && sql("CREATE TABLE IF NOT EXISTS web_access(id TEXT PRIMARY KEY,enabled INTEGER NOT NULL,domain TEXT NOT NULL)")
        && sql("CREATE TABLE IF NOT EXISTS agent_effort(id TEXT PRIMARY KEY,effort TEXT)")
        && sql("CREATE TABLE IF NOT EXISTS agent_cloud_memory(id TEXT PRIMARY KEY,mode INTEGER NOT NULL CHECK(mode IN (-1,0,1)))")
        && sql("CREATE TABLE IF NOT EXISTS agent_prompt_cache(id TEXT PRIMARY KEY,enabled INTEGER NOT NULL CHECK(enabled IN (0,1)))")
        && sql("CREATE TABLE IF NOT EXISTS agent_cloud_output"+cloudOutputFields)
        && sql("CREATE TABLE IF NOT EXISTS agent_cloud_context(id TEXT PRIMARY KEY,max_tokens INTEGER NOT NULL CHECK(max_tokens BETWEEN 8192 AND 262144))")
        && sql("CREATE TABLE IF NOT EXISTS project_token_limit(id INTEGER PRIMARY KEY CHECK(id=1), ceiling INTEGER NOT NULL CHECK(ceiling>=0))")
        && sql("CREATE TABLE IF NOT EXISTS chat_outputs(seq INTEGER PRIMARY KEY,agent TEXT,run TEXT,body TEXT)")
        && sql("CREATE TABLE IF NOT EXISTS memory_options(condenser INTEGER NOT NULL,markdown INTEGER NOT NULL)")
        && sql("INSERT INTO memory_options SELECT 0,1 WHERE NOT EXISTS(SELECT 1 FROM memory_options)")
        && sql("CREATE TABLE IF NOT EXISTS condenser_settings(trigger_tokens INTEGER NOT NULL CHECK(trigger_tokens BETWEEN 0 AND 1000000))")
        && sql("INSERT INTO condenser_settings SELECT 0 WHERE NOT EXISTS(SELECT 1 FROM condenser_settings)")
        && sql("CREATE TABLE IF NOT EXISTS condenser_summary_settings(max_tokens INTEGER NOT NULL CHECK(max_tokens BETWEEN 0 AND 1000000))")
        && sql("INSERT INTO condenser_summary_settings SELECT 0 WHERE NOT EXISTS(SELECT 1 FROM condenser_summary_settings)")
        && sql("DROP TABLE IF EXISTS tool_agent_options")
        && sql("DROP TABLE IF EXISTS tool_agent_cache")
        && sql("CREATE TABLE IF NOT EXISTS flow_options(enabled INTEGER NOT NULL CHECK(enabled IN (0,1)))")
        && sql("CREATE TABLE IF NOT EXISTS flow_revisions(revision INTEGER PRIMARY KEY, task_id TEXT NOT NULL, author TEXT NOT NULL, "
               "reason TEXT NOT NULL, utc TEXT NOT NULL, sha256 TEXT NOT NULL)")
        // One row per expanded node of a flow revision: the point a later task resumes from.
        && sql("CREATE TABLE IF NOT EXISTS flow_state(revision INTEGER NOT NULL, node TEXT NOT NULL, state TEXT NOT NULL, "
               "attempts INTEGER NOT NULL DEFAULT 0, summary TEXT NOT NULL DEFAULT '', written TEXT NOT NULL DEFAULT '[]', "
               "task_id TEXT NOT NULL, utc TEXT NOT NULL, PRIMARY KEY(revision,node))")
        && sql("CREATE TABLE IF NOT EXISTS published_tools(name TEXT PRIMARY KEY COLLATE NOCASE,revision TEXT NOT NULL,job TEXT NOT NULL,digest TEXT NOT NULL)")
        // A publication in progress (roadmap P1): if the Manager stops before it is complete, the next publication of
        // the name does not archive the half-replaced pair as a revision.
        && sql("CREATE TABLE IF NOT EXISTS publication_journal(name TEXT PRIMARY KEY COLLATE NOCASE,revision TEXT NOT NULL)")
        // Effects on disk of a call, so a resumed call does not repeat them.
        && sql("CREATE TABLE IF NOT EXISTS task_effects(task_id TEXT NOT NULL,effect TEXT NOT NULL,result TEXT NOT NULL,PRIMARY KEY(task_id,effect))")
        // Files a task wrote in TaskFiles, recorded when each is created: after a stop the task still owns them.
        && sql("CREATE TABLE IF NOT EXISTS task_files(task_id TEXT NOT NULL,requested TEXT NOT NULL,actual TEXT NOT NULL,PRIMARY KEY(task_id,requested))")
        && sql("CREATE TABLE IF NOT EXISTS project_documents(path_key TEXT PRIMARY KEY, id TEXT NOT NULL UNIQUE, path TEXT NOT NULL, visibility TEXT NOT NULL)")
        && sql("CREATE TABLE IF NOT EXISTS document_revisions(document_id TEXT NOT NULL, sha256 TEXT NOT NULL, bytes INTEGER NOT NULL, observed_utc TEXT NOT NULL, PRIMARY KEY(document_id,sha256))")
        && sql("CREATE TABLE IF NOT EXISTS project_document_index(document_id TEXT PRIMARY KEY, sha256 TEXT NOT NULL)")
        && sql("CREATE TABLE IF NOT EXISTS wiki_sources(path TEXT PRIMARY KEY COLLATE NOCASE, sha256 TEXT NOT NULL, published_sha TEXT NOT NULL DEFAULT '', status TEXT NOT NULL)")
        && sql("CREATE TABLE IF NOT EXISTS wiki_settings(id INTEGER PRIMARY KEY CHECK(id=1), options TEXT NOT NULL)")
        && sql("CREATE TABLE IF NOT EXISTS ocr_settings(id INTEGER PRIMARY KEY CHECK(id=1), options TEXT NOT NULL)")
        && sql("CREATE TABLE IF NOT EXISTS ocr_sources(output_path TEXT PRIMARY KEY COLLATE NOCASE, source_path TEXT NOT NULL)")
        && sql("CREATE TABLE IF NOT EXISTS artifact_migration(done INTEGER NOT NULL)")
        && sql("INSERT INTO flow_options SELECT 0 WHERE NOT EXISTS(SELECT 1 FROM flow_options)")
        // Stage T6: approval of the flow before it runs (on by default), questions to the user and revisions they ask for.
        && sql("CREATE TABLE IF NOT EXISTS flow_approval_options(enabled INTEGER NOT NULL CHECK(enabled IN (0,1)))")
        && sql("INSERT INTO flow_approval_options SELECT 1 WHERE NOT EXISTS(SELECT 1 FROM flow_approval_options)")
        && sql("CREATE TABLE IF NOT EXISTS flow_user(revision INTEGER NOT NULL, node TEXT NOT NULL, kind TEXT NOT NULL, "
               "question TEXT NOT NULL, answer TEXT, comment TEXT NOT NULL DEFAULT '', summary TEXT NOT NULL DEFAULT '', "
               "passed TEXT NOT NULL DEFAULT '[]', asked_utc TEXT NOT NULL, answered_utc TEXT, PRIMARY KEY(revision,node))")
        && sql("CREATE TABLE IF NOT EXISTS flow_requests(id INTEGER PRIMARY KEY CHECK(id=1), reason TEXT NOT NULL, utc TEXT NOT NULL)")
        && sql("CREATE TABLE IF NOT EXISTS html_review_options(enabled INTEGER NOT NULL)")
        && sql("INSERT INTO html_review_options SELECT 0 WHERE NOT EXISTS(SELECT 1 FROM html_review_options)")
        && sql("CREATE TABLE IF NOT EXISTS manager_pause_options(enabled INTEGER NOT NULL CHECK(enabled IN (0,1)))")
        && sql("CREATE TABLE IF NOT EXISTS task_agent_roles(inspector INTEGER NOT NULL CHECK(inspector IN (0,1)), coder INTEGER NOT NULL CHECK(coder IN (0,1)))")
        && sql("INSERT INTO task_agent_roles SELECT 1,1 WHERE NOT EXISTS(SELECT 1 FROM task_agent_roles)")
        && sql("INSERT INTO manager_pause_options SELECT 0 WHERE NOT EXISTS(SELECT 1 FROM manager_pause_options)")
        // Step mode was replaced by flow mode (stage T7): its option table goes.
        && sql("DROP TABLE IF EXISTS step_mode_options")
        && sql("CREATE TABLE IF NOT EXISTS settings(budget INTEGER)")
        && sql("CREATE TABLE IF NOT EXISTS review_policy(threshold INTEGER NOT NULL CHECK(threshold BETWEEN 0 AND 100))")
        && sql("CREATE TABLE IF NOT EXISTS command_alias_settings(length INTEGER NOT NULL CHECK(length BETWEEN 2 AND 60))")
        && sql("INSERT INTO command_alias_settings SELECT 5 WHERE NOT EXISTS(SELECT 1 FROM command_alias_settings)")
        && sql("CREATE TABLE IF NOT EXISTS attempt_limits(reviews INTEGER NOT NULL CHECK(reviews BETWEEN 1 AND 1000),master INTEGER NOT NULL CHECK(master BETWEEN 1 AND 1000))")
        && sql("INSERT INTO attempt_limits SELECT 2,3 WHERE NOT EXISTS(SELECT 1 FROM attempt_limits)")
        && sql("INSERT INTO review_policy SELECT 70 WHERE NOT EXISTS(SELECT 1 FROM review_policy)")
        && sql("INSERT INTO settings SELECT 100000 WHERE NOT EXISTS(SELECT 1 FROM settings)")
        && sql("CREATE TABLE IF NOT EXISTS runs(id TEXT PRIMARY KEY, agent TEXT, provider TEXT, model TEXT, reserved INTEGER, used INTEGER, status TEXT, answer TEXT)");
    ok = ok && sql("CREATE TABLE IF NOT EXISTS task_events(seq INTEGER PRIMARY KEY, task_id TEXT NOT NULL, utc TEXT NOT NULL, elapsed_ms INTEGER NOT NULL, type TEXT NOT NULL, actor TEXT, operation_id TEXT, details_json TEXT NOT NULL)")
            && sql("CREATE INDEX IF NOT EXISTS task_events_by_task ON task_events(task_id,seq)")
            && sql("CREATE TABLE IF NOT EXISTS context_steps(step INTEGER PRIMARY KEY, task_id TEXT NOT NULL, actor TEXT NOT NULL, "
                   "assignment_id TEXT NOT NULL, run_id TEXT NOT NULL, operation TEXT NOT NULL, "
                   "command TEXT NOT NULL, result TEXT NOT NULL, UNIQUE(task_id,actor,run_id))")
            && sql("CREATE INDEX IF NOT EXISTS context_steps_scope ON context_steps(task_id,actor,assignment_id,step)");
    if(ok){
        QSqlQuery definition(db);
        ok=sql("SELECT sql FROM sqlite_master WHERE type='table' AND name='agent_cloud_output'",{},&definition) && definition.next();
        const bool hasLegacyLimit=ok && definition.value(0).toString().contains("BETWEEN",Qt::CaseInsensitive);
        definition.finish();
        if(hasLegacyLimit)
            ok=sql("ALTER TABLE agent_cloud_output RENAME TO agent_cloud_output_legacy")
                && sql("CREATE TABLE agent_cloud_output"+cloudOutputFields)
                && sql("INSERT INTO agent_cloud_output SELECT id,max_tokens FROM agent_cloud_output_legacy")
                && sql("DROP TABLE agent_cloud_output_legacy");
    }
    const QStringList defaults={"AgentMaster","AgentCoder1","AgentInspector","AgentWorker","AgentWiki","CondenserAgent","FlowChartAgent"};
    QSqlQuery version(db);
    if(ok) ok=sql("PRAGMA user_version",{},&version) && version.next();
    int schema=ok?version.value(0).toInt():-1;
    version.finish();
    ok=ok && sql("CREATE TABLE IF NOT EXISTS jobs(id TEXT PRIMARY KEY,actor TEXT NOT NULL,state TEXT NOT NULL)")
          && sql("CREATE TABLE IF NOT EXISTS api_test_runs(task_id TEXT PRIMARY KEY)")
          && sql("CREATE TABLE IF NOT EXISTS api_test_requests(request_id TEXT PRIMARY KEY NOT NULL, fingerprint TEXT NOT NULL, task_id TEXT NOT NULL UNIQUE)")
          && sql("CREATE TABLE IF NOT EXISTS api_experiments(task_id TEXT PRIMARY KEY, checks_json TEXT NOT NULL, verification_json TEXT)")
          && sql("CREATE TABLE IF NOT EXISTS api_test_artifacts(task_id TEXT, name TEXT COLLATE NOCASE, requested TEXT COLLATE NOCASE, sha256 TEXT, bytes INTEGER, PRIMARY KEY(task_id,name))")
          && sql("CREATE TABLE IF NOT EXISTS job_budgets(task_id TEXT PRIMARY KEY,budget INTEGER NOT NULL)")
          && sql("CREATE TABLE IF NOT EXISTS job_titles(task_id TEXT PRIMARY KEY,title TEXT NOT NULL)")
          && sql("CREATE TABLE IF NOT EXISTS parallel_children(child TEXT PRIMARY KEY,parent TEXT NOT NULL,position INTEGER NOT NULL,"
                 "agent TEXT NOT NULL,task TEXT NOT NULL,budget INTEGER NOT NULL,state TEXT NOT NULL DEFAULT 'pending',ok INTEGER,"
                 "result TEXT NOT NULL DEFAULT '')")
          && sql("INSERT OR IGNORE INTO job_budgets SELECT jobs.id,settings.budget FROM jobs CROSS JOIN settings")
          && sql("CREATE TABLE IF NOT EXISTS scheduler(capacity INTEGER NOT NULL)")
          && sql("CREATE TABLE IF NOT EXISTS recurring_tasks(id TEXT PRIMARY KEY,name TEXT NOT NULL,markdown TEXT NOT NULL,"
                 "every_minutes INTEGER NOT NULL,next_utc TEXT NOT NULL,enabled INTEGER NOT NULL DEFAULT 1,"
                 "token_budget INTEGER NOT NULL DEFAULT 0,last_task_id TEXT,last_run_utc TEXT,last_outcome TEXT)")
          && sql("CREATE TABLE IF NOT EXISTS addon_runs(id TEXT PRIMARY KEY,addon TEXT NOT NULL,action TEXT NOT NULL,"
                 "title TEXT NOT NULL,tool TEXT NOT NULL,options_json TEXT NOT NULL,state TEXT NOT NULL,started TEXT NOT NULL,"
                 "ended TEXT,exit_code INTEGER,output TEXT NOT NULL DEFAULT '')")
          // a run started from an add-on ends with the Manager (its job is closed)
          && sql("UPDATE addon_runs SET state='interrupted' WHERE state='running'")
          && sql("INSERT INTO scheduler SELECT 1 WHERE NOT EXISTS(SELECT 1 FROM scheduler)")
          && sql("UPDATE jobs SET state='interrotto' WHERE state='attivo'")
          // The Create_Master_md export was removed: a pending export would otherwise resume as a real Master task.
          && sql("UPDATE jobs SET state='annullato' WHERE actor='Create_Master_md' AND state IN ('in coda','interrotto')");
    if(ok){
        QSqlQuery columns(db);
        ok=sql("PRAGMA table_info(runs)",{},&columns);
        bool hasTaskId=false;
        while(ok && columns.next())hasTaskId|=columns.value(1).toString()=="task_id";
        columns.finish();
        if(ok && !hasTaskId){
            ok=sql("ALTER TABLE runs ADD COLUMN task_id TEXT")
                && sql("CREATE INDEX IF NOT EXISTS task_events_run ON task_events(operation_id,type)")
                && sql("UPDATE runs SET task_id=(SELECT task_id FROM task_events "
                       "WHERE operation_id=runs.id AND type='api.started' ORDER BY seq LIMIT 1) WHERE task_id IS NULL");
        }
        ok=ok && sql("CREATE INDEX IF NOT EXISTS runs_by_task ON runs(task_id)");
        // Flow revisions record the assignment they answer and the node that caused them (stage T5).
        QSqlQuery flowColumns(db);
        QSet<QString> present;
        ok=ok && sql("PRAGMA table_info(flow_revisions)",{},&flowColumns);
        while(ok && flowColumns.next())present.insert(flowColumns.value(1).toString());
        flowColumns.finish();
        if(ok && !present.contains("assignment"))ok=sql("ALTER TABLE flow_revisions ADD COLUMN assignment TEXT NOT NULL DEFAULT ''");
        if(ok && !present.contains("node"))ok=sql("ALTER TABLE flow_revisions ADD COLUMN node TEXT NOT NULL DEFAULT ''");
        QSqlQuery recurringColumns(db);
        QSet<QString> recurringPresent;
        ok=ok && sql("PRAGMA table_info(recurring_tasks)",{},&recurringColumns);
        while(ok && recurringColumns.next())recurringPresent.insert(recurringColumns.value(1).toString());
        recurringColumns.finish();
        // AgentMaster: the schedule starts a task; AgentWiki: a web research of the Wiki (WikiResearch.cpp).
        if(ok && !recurringPresent.contains("agent"))
            ok=sql("ALTER TABLE recurring_tasks ADD COLUMN agent TEXT NOT NULL DEFAULT 'AgentMaster'");
        // auto: no approval needed; pending: waits for the user; approved: approved, not yet run; started: running.
        if(ok && !present.contains("approval"))ok=sql("ALTER TABLE flow_revisions ADD COLUMN approval TEXT NOT NULL DEFAULT 'auto'");
    }
    if(schema>1){log("Unsupported project version");ok=false;}
    if(ok && schema==0){
        QSqlQuery rows(db);
        ok=sql("SELECT id,md FROM agents WHERE id<>'AgentManager'",{},&rows);
        while(ok && rows.next()){
            QString id=rows.value(0).toString(), legacy=rows.value(1).toString();
            QString check;
            ok=privateText(id,legacy,true) && privateText(id,check,false) && check==legacy;
        }
        rows.finish();
        if(ok) ok=sql("UPDATE agents SET md=''") && sql("PRAGMA user_version=1");
    }
    // FlowChartAgent replaced ToolAgent (docs/FlowChartAgent_Progetto.md): the old role and its settings are removed.
    for(const QString table:{"agents","web_access","agent_effort","agent_cloud_memory","agent_prompt_cache",
                             "agent_cloud_output","agent_cloud_context"})
        ok=ok && sql("DELETE FROM "+table+" WHERE id='ToolAgent'");
    if(ok){
        const QDir privateAgents(QFileInfo(db.databaseName()).absolutePath()+"/PrivateAgents");
        for(const QString name:{"ToolAgent.md","ToolAgent.md.dpapi"})
            if(privateAgents.exists(name) && !QFile::remove(privateAgents.filePath(name)))log("Could not remove "+name);
    }
    for(const auto &entry : defaults){
        QSqlQuery exists(db);
        if(ok) ok=sql("SELECT id FROM agents WHERE id=?",{entry},&exists);
        if(ok && !exists.next()){
            // FlowChartAgent starts with the Master's provider and model.
            const QString provider=entry=="FlowChartAgent"?QString("Come Master"):QString("Locale");
            ok=initializeAgent(entry) && sql("INSERT INTO agents(id,md,provider) VALUES(?,'',?)",{entry,provider});
        }
    }
    if(ok && schema==1){
        QSqlQuery agents(db);
        ok=sql("SELECT id FROM agents WHERE id<>'AgentManager'",{},&agents);
        while(ok && agents.next()){
            QString document;
            ok=privateText(agents.value(0).toString(),document,false);
        }
    }
    if(!ok || !db.commit()){ db.rollback(); return false; }
    if(schema==0){
        if(!sql("VACUUM") || !sql("PRAGMA wal_checkpoint(TRUNCATE)")) return false;
    }
    QSqlQuery q(db);
    if(!sql("SELECT id FROM agents WHERE id<>'AgentManager' ORDER BY rowid",{},&q)) return false;
    agent->clear();
    while(q.next()) agent->addItem(q.value(0).toString());
    if(!sql("SELECT budget FROM settings",{},&q) || !q.next()) return false;
    budget->setValue(q.value(0).toInt());
    if(!sql("SELECT threshold FROM review_policy",{},&q) || !q.next())return false;
    reviewThreshold->setValue(q.value(0).toInt());
    if(!sql("SELECT length FROM command_alias_settings",{},&q) || !q.next())return false;
    aliasLength->setValue(q.value(0).toInt());
    if(!sql("SELECT condenser,markdown FROM memory_options",{},&q) || !q.next())return false;
    useCondenser->setChecked(q.value(0).toBool());
    useMarkdownMemory->setChecked(q.value(1).toBool());
    if(!sql("SELECT trigger_tokens FROM condenser_settings",{},&q) || !q.next())return false;
    condenserTriggerTokens->setValue(q.value(0).toInt());
    if(!sql("SELECT max_tokens FROM condenser_summary_settings",{},&q) || !q.next())return false;
    condenserSummaryTokens->setValue(q.value(0).toInt());
    if(!sql("SELECT enabled FROM flow_options",{},&q) || !q.next())return false;
    useFlow->setChecked(q.value(0).toBool());
    if(!sql("SELECT enabled FROM flow_approval_options",{},&q) || !q.next())return false;
    useFlowApproval->setChecked(q.value(0).toBool());
    if(!sql("SELECT enabled FROM html_review_options",{},&q) || !q.next())return false;
    reviewHtml->setChecked(q.value(0).toBool());
    if(!sql("SELECT inspector,coder FROM task_agent_roles",{},&q) || !q.next())return false;
    enableInspector->setChecked(q.value(0).toBool());
    enableCoder->setChecked(q.value(1).toBool());
    if(!sql("SELECT enabled FROM manager_pause_options",{},&q) || !q.next())return false;
    pauseManagerRequests->setChecked(q.value(0).toBool());
    if(!sql("SELECT reviews,master FROM attempt_limits",{},&q) || !q.next())return false;
    reviewLimit->setValue(q.value(0).toInt());
    masterLimit->setValue(q.value(1).toInt());
    if(!sql("SELECT port,local_only FROM networking",{},&q) || !q.next()) return false;
    port->setValue(q.value(0).toInt());
    localOnly->setChecked(q.value(1).toBool());
    web->setChecked(false);
    resource->clear(); agentWeb->setChecked(false); allowedSite->clear();
    const QDir projectFolder(folder);
    if(!projectFolder.mkpath("OCRFiles"))log("Could not create OCRFiles.");
    if(!projectFolder.mkpath(projectDocumentsFolder))
        log("Could not create project documents folder | "+QDir::toNativeSeparators(projectFolder.filePath(projectDocumentsFolder)));
    else {
        QString progress,error;
        if(!loadProjectProgress(progress,error,true))log("Could not initialize project progress | "+error);
    }
    if(!refreshWikiNoteHeaders())log("Some Wiki source links could not be refreshed.");
    QStringList indexedDocuments;
    if(indexedProjectDocuments(indexedDocuments))
        projectDocumentsStatus->setText(QString("Project documents indexed: %1").arg(indexedDocuments.size()));
    if(!importLegacyArtifacts())log("Legacy file import incomplete. Check the project files.");
    refreshToolIndex();
    q.finish();
    QJsonObject data;
    QString configError;
    if(taskConfiguration(data,configError)){
        const auto profiles=data.value("profiles").toObject();
        for(auto it=profiles.begin();it!=profiles.end();++it)initialAgentMarkdown(it.key(),data);
    }else if(!configError.isEmpty())log(configError);
    editor->setEnabled(true);
    select("AgentMaster");
    if(current.isEmpty()) return false;
    updateTokenStatus();
    if(sql("SELECT agent,body FROM chat_outputs ORDER BY seq DESC LIMIT 1",{},&q) && q.next())
        output->setPlainText(q.value(0).toString()+" : "+q.value(1).toString());
    taskOutcome->hide();
    if(sql("SELECT e.task_id,j.state,COALESCE(json_extract(e.details_json,'$.reason'),"
           "(SELECT json_extract(b.details_json,'$.reason') FROM task_events b "
           "WHERE b.task_id=e.task_id AND b.type='task.blocked' AND b.seq<e.seq ORDER BY b.seq DESC LIMIT 1)) "
           "FROM task_events e JOIN jobs j ON j.id=e.task_id "
           "WHERE e.type='task.finished' AND j.state IN ('concluso','fallito','bloccato','annullato') ORDER BY e.seq DESC LIMIT 1",{},&q) && q.next())
        showTaskOutcome(q.value(0).toString(),q.value(1).toString(),q.value(2).toString());
    loadHistory();
    if(!sql("SELECT capacity FROM scheduler",{},&q) || !q.next())return false;
    {QSignalBlocker guard(slotLimit);slotLimit->setValue(q.value(0).toInt());}
    q.finish();
    updateJobs();
    if(!coordinator)removeFinishedTaskFolders();
    openLocalModel();
    startDocumentImport();
    QTimer::singleShot(0,this,[this]{pump();});
    log("Opened project | " + folder);
    QJsonArray documentExtensions;
    QString documentConfigError;
    if(!loadProjectDocumentExtensions(documentExtensions,documentConfigError))log(documentConfigError);
    QJsonObject toolOptions;
    if(!loadAgentToolOptions(toolOptions,documentConfigError))log(documentConfigError);
    apiProjectReady=true;
    if(!coordinator){
        recurringTimer.start(10000);
        QTimer::singleShot(0,this,[this]{runDueRecurringTasks();});
    }
    if(error)error->clear();
    return true;
}

QString ProjectPanel::initialAgentMarkdown(const QString &actor,const QJsonObject &data){
    const bool wiki=wikiPublishedPaths().size()>1,coder=data.value("coderEnabled").toBool(true);
    const int capabilities=int(wiki)+2*int(coder);
    if(promptCapabilities!=capabilities){initialPromptCache.clear();promptCapabilities=capabilities;}
    const QString saved=availableGuidance(data.value("profiles").toObject().value(actor).toObject().value("md").toString(),wiki,coder);
    if(!agentPromptMessages(saved).isEmpty()){
        initialPromptCache.insert(actor,saved);
        return saved;
    }
    if(initialPromptCache.contains(actor))return initialPromptCache.value(actor);
    QString preview;
    ProjectPanel generator(log);
    generator.db=db;
    generator.snapshot=data;
    generator.taskId=QUuid::createUuid().toString(QUuid::WithoutBraces);
    generator.localOnly->setChecked(data.value("localOnly").toBool());
    generator.delegated=AgentRoles::isWorker(actor);
    if(actor=="AgentInspector")generator.reviewRun="preview";
    generator.markdownPreview=&preview;
    generator.dispatch(actor,{});
    if(preview.isEmpty())return saved;
    initialPromptCache.insert(actor,preview);
    return preview;
}

bool ProjectPanel::readCatalog(){
    QJsonObject objects[2];
    const QStringList files={"ModelliAI.json","LivelliCalcolo.json"};
    for(int i=0;i<files.size();++i){
        auto path=QCoreApplication::applicationDirPath()+"/"+files[i];
        QFile file(path);
        if(!file.exists()){
            QFile defaults(":/"+files[i]);
            QSaveFile dest(path);
            if(!defaults.open(QIODevice::ReadOnly) || !dest.open(QIODevice::WriteOnly)){log("Catalog unavailable | "+path);return false;}
            auto bytes=defaults.readAll();
            if(dest.write(bytes)!=bytes.size() || !dest.commit()){log("Could not write | "+path);return false;}
        }
        if(!file.open(QIODevice::ReadOnly)){log("Could not read | "+path);return false;}
        QJsonParseError error;
        auto doc=QJsonDocument::fromJson(file.readAll(),&error);
        if(!doc.isObject()){log("Invalid catalog | "+path+" | "+error.errorString());return false;}
        objects[i]=doc.object();
        file.close();
        // The file next to the executable is the user's copy: add what a newer build ships (a provider, a model, a
        // reasoning level) without changing the entries already there.
        QFile defaults(":/"+files[i]);
        if(defaults.open(QIODevice::ReadOnly)){
            const auto shipped=QJsonDocument::fromJson(defaults.readAll()).object();
            QStringList added;
            for(auto group=shipped.begin();group!=shipped.end();++group){
                auto local=objects[i].value(group.key()).toObject();
                if(!objects[i].value(group.key()).isObject() && objects[i].contains(group.key()))continue;
                const auto entries=group.value().toObject();
                for(auto entry=entries.begin();entry!=entries.end();++entry)
                    if(!local.contains(entry.key())){local.insert(entry.key(),entry.value());added.append(group.key()+"/"+entry.key());}
                objects[i][group.key()]=local;
            }
            if(!added.isEmpty()){
                QSaveFile update(path);
                const auto bytes=QJsonDocument(objects[i]).toJson(QJsonDocument::Indented);
                if(update.open(QIODevice::WriteOnly) && update.write(bytes)==bytes.size() && update.commit())
                    log("Catalog updated | "+files[i]+" | added "+added.join(", "));
                else log("Could not update | "+path);
            }
        }
        for(auto group:objects[i]){
            if(!group.isObject()){log("Invalid group | "+path);return false;}
            for(auto value:group.toObject())if(!value.isString() || value.toString().trimmed().isEmpty()){
                log("Invalid value | "+path);return false;
            }
        }
    }
    for(auto group:objects[0])for(auto profile:group.toObject())if(!objects[1].contains(profile.toString())){
        log("Reasoning profile missing | "+profile.toString());return false;
    }
    catalog=objects[0];levels=objects[1];
    return true;
}

void ProjectPanel::fillModels(QString selected){
    if(selectedProvider()=="Locale"){
        const QString path=QSettings("AgentSwarmManager","Locale").value("modelPath").toString();
        if(!path.isEmpty())selected=QFileInfo(path).completeBaseName();
    }
    QSignalBlocker block(model);
    model->clear();
    auto models=catalog.value(selectedProvider()).toObject();
    if(selectedProvider()=="ChatGPT Plus"){
        QJsonObject record;
        if(credentials("ChatGPT Plus",record))
            for(auto slug:record.value("models").toArray()) model->addItem(slug.toString());
    }
    for(auto it=models.begin();it!=models.end();++it)model->addItem(it.key(),it.value().toString());
    if(!selected.isEmpty() && model->findText(selected)<0)model->addItem(selected);
    if(selected.isEmpty() && selectedProvider()=="ChatGPT Plus" && model->count()>0)
        model->setCurrentIndex(0);
    else
        model->setCurrentIndex(selected.isEmpty()?-1:model->findText(selected));
    fillLevels();
}

void ProjectPanel::fillLevels(QString selected){
    effort->clear();
    effort->addItem("Model default",QString(""));
    auto group=levels.value(model->currentData().toString()).toObject();
    for(auto it=group.begin();it!=group.end();++it)effort->addItem(it.value().toString(),it.key());
    if(!selected.isEmpty() && effort->findData(selected)<0)effort->addItem(selected+" (saved)",selected);
    effort->setCurrentIndex(qMax(0,effort->findData(selected)));
}
