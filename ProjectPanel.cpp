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

QString ProjectPanel::displayProvider(const QString &id){
    if(id=="Locale")return "Local";
    if(id=="Come Master")return "Same as Master";
    return id;
}

QString ProjectPanel::displayTaskState(const QString &state){
    static const QHash<QString,QString> labels{{"in coda","Queued"},{"attivo","Running"},
        {"interrotto","Interrupted"},{"annullato","Canceled"},{"concluso","Completed"},
        {"fallito","Failed"},{"bloccato","Blocked"}};
    return labels.value(state,state);
}

void ProjectPanel::refreshToolIndex(){
    if(!writeToolIndex(QFileInfo(db.databaseName()).absolutePath(),testedTools(),privateTools()))log("Could not write the tool index");
}

ProjectPanel::ProjectPanel(std::function<void(QString)> audit, std::function<bool(QString)> openLog, std::function<bool()> clearLog)
    : log(std::move(audit)), openProjectLog(std::move(openLog)), resetProjectLog(std::move(clearLog)) {
    Ui::ProjectPanelForm ui;
    ui.setupUi(this);
    localOnly=ui.localOnly;
    web=ui.web;
    port=ui.port;
    resource=ui.resource;
    agentWeb=ui.agentWeb;
    allowedSite=ui.allowedSite;
    agent=ui.agent;
    provider=ui.provider;
    model=ui.model;
    effort=ui.effort;
    cloudTurnMemory=ui.cloudTurnMemory;
    cloudOutputTokens=ui.cloudOutputTokens;
    cloudContextTokens=ui.cloudContextTokens;
    promptCacheAffinity=ui.promptCacheAffinity;
    md=ui.md;
    output=ui.output;
    summary=ui.summary;
    tokenStatus=ui.tokenStatus;
    taskOutcome=ui.taskOutcome;
    editor=ui.documents;
    open=ui.open;
    budget=ui.budget;
    reviewThreshold=ui.reviewThreshold;
    aliasLength=ui.aliasLength;
    useCondenser=ui.useCondenser;
    useFlow=ui.useFlow;
    useFlowApproval=ui.useFlowApproval;
    condenserTriggerTokens=ui.condenserTriggerTokens;
    condenserSummaryTokens=ui.condenserSummaryTokens;
    reviewHtml=ui.reviewHtml;
    enableInspector=ui.enableInspector;
    enableCoder=ui.enableCoder;
    connect(enableInspector,&QCheckBox::toggled,reviewHtml,&QWidget::setEnabled);
    pauseManagerRequests=ui.pauseManagerRequests;
    useMarkdownMemory=ui.useMarkdownMemory;
    reviewLimit=ui.reviewLimit;
    masterLimit=ui.masterLimit;
    projectDocumentsStatus=ui.projectDocumentsStatus;
    tabs=ui.tabs;
    history=ui.history;
    historyRows=ui.historyRows;
    historySummary=ui.historySummary;
    slotLimit=ui.slotLimit;
    jobs=ui.jobs;
    continueRequest=ui.continueRequest;
    auto form=ui.agentSettings;
    auto progress=ui.progress;
    ui.columns->setAlignment(Qt::AlignTop);
    taskOutcome->hide();
    connect(ui.wheels,&QPushButton::clicked,this,[this]{
        wheelDirectory=QFileDialog::getExistingDirectory(this,"Folder for approved Windows or universal wheels for this task");
        log(wheelDirectory.isEmpty()?"Python package installation disabled":"Selected local wheel catalog | "+wheelDirectory);
    });
    connect(ui.plusButton,&QPushButton::clicked,this,&ProjectPanel::plusLogin);
    connect(ui.credentialsButton,&QPushButton::clicked,this,&ProjectPanel::credentialsDialog);
    taskOutcome->hide();

    historyRows->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    historyRows->verticalHeader()->hide();
    connect(history,&QComboBox::currentIndexChanged,this,[this]{showHistory();});
    connect(tabs,&QTabWidget::currentChanged,this,[this,progress](int){if(tabs->currentWidget()==progress && db.isOpen()) loadHistory();});
    connect(ui.guides,&QPushButton::clicked,this,[this]{
        QString folder=QFileInfo(db.databaseName()).absolutePath()+"/GuideTool";
        if(QDir().mkpath(folder) && QDesktopServices::openUrl(QUrl::fromLocalFile(folder)))
            log("Opened the guides folder | "+folder);
        else log("Guides folder unavailable | "+folder);
    });
    connect(ui.importGuide,&QPushButton::clicked,this,[this]{
        QString tool=QFileDialog::getOpenFileName(this,"Select the local tool");
        if(tool.isEmpty()) return;
        QString path=QFileDialog::getOpenFileName(this,"Select the tool instructions",{},"Markdown (*.md)");
        if(path.isEmpty()) return;
        QFile input(path);
        if(!input.open(QIODevice::ReadOnly)){log("Could not read guide | "+path); return;}
        QString body=QString::fromUtf8(input.readAll());
        if(input.error()!=QFile::NoError || body.trimmed().isEmpty()){log("Guide empty or unreadable");return;}
        const QString name=QFileInfo(tool).fileName();
        QString error;
        if(!publishGuide(name,("# "+name+"\n\n"+body).toUtf8(),error)){
            log("Could not import guide | "+error);return;
        }
        log("Imported guide | "+name+".md");
        refreshToolIndex();
    });
    md->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    connect(ui.saveDocument,&QPushButton::clicked,this,[this]{ if(save()){followLocalModel();refresh();} });
    for(const QString &id:QStringList{"OpenAI","DeepSeek","Claude","Locale","ChatGPT Plus"})
        provider->addItem(displayProvider(id),id);
    connect(provider,&QComboBox::currentTextChanged,this,[this]{fillModels();});
    connect(model,&QComboBox::currentIndexChanged,this,[this]{fillLevels();});
    cloudTurnMemory->addItem("Project default",-1);
    cloudTurnMemory->addItem("Enabled",1);
    cloudTurnMemory->addItem("Disabled",0);
    const auto updateCloudMemory=[this,form]{
        const QString role=agent->currentText();
        const bool auxiliary=role=="FlowChartAgent" || role=="CondenserAgent" || role=="AgentWiki";
        form->setRowVisible(cloudTurnMemory,!auxiliary);
        const QString service=selectedProvider();
        cloudTurnMemory->setEnabled(service!="Locale");
        cloudOutputTokens->setEnabled(service!="Locale");
        cloudContextTokens->setEnabled(service!="Locale");
        promptCacheAffinity->setEnabled(service=="OpenAI" || service=="ChatGPT Plus" || service=="Come Master");
    };
    connect(provider,&QComboBox::currentTextChanged,this,updateCloudMemory);
    // Switching an agent to a cloud provider raises its limits (ProjectPanel.h); select() sets the saved values after this.
    connect(provider,&QComboBox::currentIndexChanged,this,[this]{
        if(!cloudProvider(selectedProvider()))return;
        cloudOutputTokens->setValue(qMax(cloudOutputTokens->value(),qMin(cloudSwitchOutputTokens,cloudOutputCeiling(selectedProvider()))));
        cloudContextTokens->setValue(qMax(cloudContextTokens->value(),cloudSwitchContextTokens));
    });
    connect(agent,&QComboBox::currentTextChanged,this,updateCloudMemory);
    auto reload=ui.reload;
    connect(provider,&QComboBox::currentIndexChanged,this,[this,reload]{
        const bool enabled=selectedProvider()!="Locale";
        model->setEnabled(enabled);
        effort->setEnabled(enabled);
        reload->setEnabled(enabled);
    });
    connect(reload,&QPushButton::clicked,this,[this]{
        if(!readCatalog())return;
        auto previous=effort->currentData().toString();
        fillModels(model->currentText());
        fillLevels(previous);
        log("Catalogs updated");
    });
    loopback.setProxy(QNetworkProxy::NoProxy);
    connect(ui.localConfig,&QPushButton::clicked,this,&ProjectPanel::localSettings);
    connect(ui.decisionConfig,&QPushButton::clicked,this,&ProjectPanel::showDecisionModels);
    connect(ui.ocrConfig,&QPushButton::clicked,this,&ProjectPanel::showOcrSettings);
    connect(web,&QCheckBox::toggled,resource,&QWidget::setEnabled);
    connect(agentWeb,&QCheckBox::toggled,allowedSite,&QWidget::setEnabled);
    connect(agent,&QComboBox::currentTextChanged,this,[=](const QString &id){
        const bool canUseWeb=id!="CondenserAgent" && id!="FlowChartAgent" && id!="AgentWiki";
        form->setRowVisible(agentWeb,canUseWeb);
        form->setRowVisible(allowedSite,canUseWeb);
    });
    connect(useCondenser,&QCheckBox::toggled,condenserTriggerTokens,&QWidget::setEnabled);
    connect(useCondenser,&QCheckBox::toggled,condenserSummaryTokens,&QWidget::setEnabled);
    connect(ui.cancel,&QPushButton::clicked,this,&ProjectPanel::cancelJob);
    connect(ui.resume,&QPushButton::clicked,this,&ProjectPanel::resumeJob);
    connect(continueRequest,&QPushButton::clicked,this,&ProjectPanel::continueManagerRequest);
    connect(slotLimit,&QSpinBox::valueChanged,this,[this](int n){
        if(!current.isEmpty() && !coordinator && sql("UPDATE scheduler SET capacity=?",{n})) pump();
    });
    connect(&tokenStatusTimer,&QTimer::timeout,this,&ProjectPanel::updateTokenStatus);
    connect(&recurringTimer,&QTimer::timeout,this,&ProjectPanel::runDueRecurringTasks);
    connect(&localModelTimer,&QTimer::timeout,this,&ProjectPanel::pollLocalModel);
    connect(ui.recurringButton,&QPushButton::clicked,this,&ProjectPanel::recurringTasksDialog);
    connect(ui.resetProject,&QPushButton::clicked,this,&ProjectPanel::resetProjectDialog);
    connect(open,&QPushButton::clicked,this,&ProjectPanel::choose);
    connect(ui.persist,&QPushButton::clicked,this,[this]{ if(save()){followLocalModel();refresh();} });
    connect(ui.run,&QPushButton::clicked,this,[this]{enqueue();});
    connect(ui.readDocuments,&QPushButton::clicked,this,&ProjectPanel::readProjectDocuments);
    connect(ui.updateWiki,&QPushButton::clicked,this,&ProjectPanel::enqueueWiki);
    connect(ui.browseWiki,&QPushButton::clicked,this,&ProjectPanel::showWikiBrowser);
    connect(ui.openWiki,&QPushButton::clicked,this,&ProjectPanel::openWikiFolder);
    connect(ui.wikiSettings,&QPushButton::clicked,this,&ProjectPanel::showWikiSettings);
    connect(ui.progressButton,&QPushButton::clicked,this,&ProjectPanel::showWorkflowProgress);
    connect(jobs,&QComboBox::currentIndexChanged,this,[this]{refresh();});
    connect(agent,&QComboBox::activated,this,[this](int index){
        auto id = agent->itemText(index);
        if(save()){followLocalModel();select(id);} else agent->setCurrentText(current);
    });
    connect(ui.add,&QPushButton::clicked,this,[this]{
        if(!save()) return;
        int number=1;
        while(agent->findText("AgentCoder"+QString::number(number))>=0)++number;
        auto id="AgentCoder"+QString::number(number);

        if(initializeAgent(id) && sql("INSERT INTO agents(id,md) VALUES(?,'')",{id})){
            agent->addItem(id);
            select(id);
            log("Creato " + id);
        }
    });
    // AgentWorker2, AgentWorker3…: copies of AgentWorker, with its instructions as a starting point.
    connect(ui.addWorker,&QPushButton::clicked,this,[this]{
        if(!save()) return;
        int number=2;
        while(agent->findText("AgentWorker"+QString::number(number))>=0)++number;
        const QString id="AgentWorker"+QString::number(number);
        QString instructions;
        const bool copied=privateText("AgentWorker",instructions,false) && !instructions.trimmed().isEmpty();
        if((copied?privateText(id,instructions,true):initializeAgent(id)) && sql("INSERT INTO agents(id,md,provider,model) "
            "SELECT ?,'',provider,model FROM agents WHERE id='AgentWorker' UNION ALL SELECT ?,'','Locale','' "
            "WHERE NOT EXISTS(SELECT 1 FROM agents WHERE id='AgentWorker') LIMIT 1",{id,id})){
            agent->addItem(id);
            select(id);
            log("Creato " + id);
        }
    });
}

bool ProjectPanel::sql(QString statement,QVariantList values,QSqlQuery *result){
    QSqlQuery q(db);
    q.prepare(statement);
    for(const auto &value : values) q.addBindValue(value);
    if(!q.exec()){
        lastSqlError=q.lastError().text();
        log("Project database error | " + q.lastError().text());
        return false;
    }
    if(result) *result = std::move(q);
    return true;
}

bool ProjectPanel::save(){
    if(current.isEmpty()) return true;
    if(agentWeb->isChecked() && allowedSite->text().trimmed().isEmpty()){log("Specify the allowed domain for "+current);return false;}
    if(!db.transaction()) return false;
    QString text=md->toPlainText();
    if(initialPromptCache.contains(current) && agentPromptMessages(text).isEmpty()){
        db.rollback();
        QMessageBox::warning(this,"Agent Markdown","Keep the opening '## Message system' line followed by a blank line.");
        return false;
    }
    QHash<QString,QString> aliases;
    const QString aliasError=readPromptAliases(agentPromptMessages(text),aliases);
    if(!aliasError.isEmpty()){
        db.rollback();
        QMessageBox::warning(this,"Agent Markdown",aliasError);
        return false;
    }
    if(current=="CondenserAgent" && text.trimmed().isEmpty()){
        db.rollback();log("Enter the Markdown instructions for CondenserAgent.");return false;
    }
    if((md->document()->isModified() && !privateText(current,text,true)) || !sql("UPDATE agents SET provider=?, model=? WHERE id=?",
            {selectedProvider(),model->currentText(),current})
        || !sql("INSERT OR REPLACE INTO agent_effort(id,effort) VALUES(?,?)",{current,effort->currentData().toString()})
        || !sql("INSERT OR REPLACE INTO agent_cloud_memory(id,mode) VALUES(?,?)",{current,cloudTurnMemory->currentData().toInt()})
        || !sql("INSERT OR REPLACE INTO agent_prompt_cache(id,enabled) VALUES(?,?)",{current,promptCacheAffinity->isChecked()})
        || !sql("INSERT OR REPLACE INTO agent_cloud_output(id,max_tokens) VALUES(?,?)",{current,cloudOutputTokens->value()})
        || !sql("INSERT OR REPLACE INTO agent_cloud_context(id,max_tokens) VALUES(?,?)",{current,cloudContextTokens->value()})
        || !sql("INSERT OR REPLACE INTO web_access VALUES(?,?,?)",{current,agentWeb->isChecked(),allowedSite->text().trimmed()})
        || !sql("UPDATE networking SET port=?,local_only=?",{port->value(),localOnly->isChecked()?1:0})
        || !sql("UPDATE review_policy SET threshold=?",{reviewThreshold->value()})
        || !sql("UPDATE command_alias_settings SET length=?",{aliasLength->value()})
        || !sql("UPDATE memory_options SET condenser=?,markdown=?",{useCondenser->isChecked(),useMarkdownMemory->isChecked()})
        || !sql("UPDATE condenser_settings SET trigger_tokens=?",{condenserTriggerTokens->value()})
        || !sql("UPDATE condenser_summary_settings SET max_tokens=?",{condenserSummaryTokens->value()})
        || !sql("UPDATE flow_options SET enabled=?",{useFlow->isChecked()})
        || !sql("UPDATE flow_approval_options SET enabled=?",{useFlowApproval->isChecked()})
        || !sql("UPDATE html_review_options SET enabled=?",{reviewHtml->isChecked()})
        || !sql("UPDATE task_agent_roles SET inspector=?,coder=?",{enableInspector->isChecked(),enableCoder->isChecked()})
        || !sql("UPDATE manager_pause_options SET enabled=?",{pauseManagerRequests->isChecked()})
        || !sql("UPDATE attempt_limits SET reviews=?,master=?",{reviewLimit->value(),masterLimit->value()})
        || !sql("UPDATE settings SET budget=?",{budget->value()}) || !db.commit()){
        db.rollback();
        return false;
    }
    if(!agentPromptMessages(text).isEmpty())initialPromptCache.insert(current,text);
    md->document()->setModified(false);
    log("Saved instructions | " + current);
    return true;
}

bool ProjectPanel::canClose(){
    if(!save() && QMessageBox::question(this,"Close Manager",
        "Could not save settings. Close without saving?",
        QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return false;
    if(documentImport && documentImport->state()!=QProcess::NotRunning){
        documentImport->kill();
        if(!documentImport->waitForFinished(2000))return false;
    }
    if(!active.isEmpty()){
        // The scheduler resumes from the last checkpoint only on explicit request.
        sql("UPDATE jobs SET state='interrotto' WHERE state='attivo'");
        for(auto worker:std::as_const(active)){
            if(showActivity)showActivity(worker->taskId,{},{});
            worker->cancelled=true;
            if(auto reply=worker->pendingReply.data()){
                reply->disconnect(worker);
                if(!reply->isFinished())reply->abort();
            }
            if(auto process=worker->pendingProcess.data()){
                process->disconnect(worker);
                if(process->state()!=QProcess::NotRunning)process->kill();
            }
            delete worker;
        }
        active.clear();
    }
    localModelTimer.stop();
    if(localServer){
        localServer->disconnect(this);
        if(localServer->state()!=QProcess::NotRunning)localServer->kill();
        delete localServer;
        localServer=nullptr;
    }
    return true;
}

void ProjectPanel::choose(){
    auto folder = QFileDialog::getExistingDirectory(this,"Project folder");
    if(folder.isEmpty())return;
    QString error;
    if(!openFolder(folder,true,&error))QMessageBox::warning(this,"Project unavailable",error);
}

void ProjectPanel::select(QString id){
    QSqlQuery q(db);
    if(!sql("SELECT md,provider,model FROM agents WHERE id=?",{id},&q) || !q.next()) return;
    QString plain;
    if(!privateText(id,plain,false)){
        current.clear(); md->clear(); output->clear(); editor->setEnabled(false); return;
    }
    QSqlQuery access(db);
    if(!sql("SELECT enabled,domain FROM web_access WHERE id=?",{id},&access))return;
    bool configured=access.next();
    agentWeb->setChecked(configured && access.value(0).toBool());
    allowedSite->setText(configured?access.value(1).toString():QString());
    current = id;
    agent->setCurrentText(id);
    const bool auxiliary=id=="CondenserAgent" || id=="FlowChartAgent" || id=="AgentWiki";
    const int inherited=provider->findData("Come Master");
    if(auxiliary && inherited<0)provider->addItem(displayProvider("Come Master"),"Come Master");
    if(!auxiliary && inherited>=0)provider->removeItem(inherited);
    const QString savedProvider=q.value(1).toString();
    selectProvider(auxiliary && savedProvider=="OpenAI" && q.value(2).toString().isEmpty()?"Come Master":savedProvider);
    fillModels(q.value(2).toString());
    if(sql("SELECT mode FROM agent_cloud_memory WHERE id=?",{id},&q))
        cloudTurnMemory->setCurrentIndex(q.next()?cloudTurnMemory->findData(q.value(0).toInt()):0);
    if(sql("SELECT enabled FROM agent_prompt_cache WHERE id=?",{id},&q))
        promptCacheAffinity->setChecked(q.next() && q.value(0).toBool());
    if(sql("SELECT max_tokens FROM agent_cloud_output WHERE id=?",{id},&q))
        cloudOutputTokens->setValue(q.next()?q.value(0).toInt():defaultCloudOutputTokens(id,savedProvider));
    if(sql("SELECT max_tokens FROM agent_cloud_context WHERE id=?",{id},&q))
        cloudContextTokens->setValue(q.next()?q.value(0).toInt():defaultCloudContextTokens);
    if(sql("SELECT effort FROM agent_effort WHERE id=?",{id},&q) && q.next()) fillLevels(q.value(0).toString());
    q.finish();
    QJsonObject data;
    QString error;
    if(taskConfiguration(data,error))plain=initialAgentMarkdown(id,data);
    else if(!error.isEmpty())log(error);
    md->setPlainText(plain);
    refresh();
}

void ProjectPanel::publishChat(const QString &actor,const QString &run,const QString &text){
    if(text.trimmed().isEmpty())return;
    sql("INSERT INTO chat_outputs(agent,run,body) VALUES(?,?,?)",{actor,run,text});
    auto owner=coordinator?coordinator:this;
    owner->output->setPlainText(actor+" : "+text);
}

void ProjectPanel::refresh(){
    if(coordinator){coordinator->refresh();return;}
    if(!db.isOpen())return;
    const QString selected=jobs->currentData().toString();
    const auto worker=active.value(selected);
    continueRequest->setEnabled(worker && bool(worker->pausedRequest));
    QSqlQuery q(db);
    if(sql("SELECT COALESCE(SUM(used),0),COALESCE(SUM(CASE WHEN used IS NULL THEN reserved ELSE 0 END),0),"
           "COALESCE((SELECT budget FROM job_budgets WHERE task_id=?),?) "
           "FROM runs WHERE task_id=? AND provider IS NOT 'Locale' AND agent IS NOT 'CondenserAgent'",
           {selected,budget->value(),selected},&q) && q.next()){
        auto used = q.value(0).toLongLong(), held = q.value(1).toLongLong();
        summary->setText(QString("Task budget · Used %1   Reserved %2   Available %3")
            .arg(used).arg(held).arg(q.value(2).toLongLong()-used-held));
    }
}

void ProjectPanel::lockInputs(bool locked){
    open->setEnabled(!locked);
    agent->setEnabled(!locked);
    tabs->widget(0)->setEnabled(!locked);
    tabs->widget(1)->setEnabled(!locked);
}
