#include "ProjectPanel.h"
#include "RecurringSchedule.h"

// Recurring tasks: schedules stored in the project database (recurring_tasks). While the project is open, the Manager
// checks them every few seconds and queues each one that is due as an AgentMaster task with its assignment, as the
// dashboard does. A run that comes due while the previous run of the same schedule is still queued or running is skipped.
// {{file TaskFiles/name.md}} in the assignment is replaced by that file at each run (Recurring::includeFiles).

namespace{
const QString isoUtc(const QDateTime &time){return time.toUTC().toString(Qt::ISODate);}
QString localText(const QString &utc){
    const auto time=QDateTime::fromString(utc,Qt::ISODate);
    return time.isValid()?time.toLocalTime().toString("yyyy-MM-dd HH:mm"):QString();
}
}

void ProjectPanel::runDueRecurringTasks(){
    if(coordinator || !apiProjectReady || !db.isOpen() || current.isEmpty() || documentImport)return;
    QSqlQuery q(db);
    if(!sql("SELECT id FROM recurring_tasks WHERE enabled=1 AND next_utc<=? ORDER BY next_utc",
            {isoUtc(QDateTime::currentDateTimeUtc())},&q))return;
    QStringList due;
    while(q.next())due.append(q.value(0).toString());
    q.finish();
    for(const auto &id:due){
        QString error;
        startRecurringTask(id,false,error);
    }
}

bool ProjectPanel::startRecurringTask(const QString &id,bool manual,QString &error,QString *taskId){
    QSqlQuery q(db);
    if(!sql("SELECT name,markdown,every_minutes,next_utc,token_budget,last_task_id,agent FROM recurring_tasks WHERE id=?",{id},&q)){
        error="Could not read the recurring task.";return false;
    }
    if(!q.next()){error="Recurring task not found.";return false;}
    const QString name=q.value(0).toString(),source=q.value(1).toString(),last=q.value(5).toString(),agent=q.value(6).toString();
    const int every=q.value(2).toInt(),tokenBudget=q.value(4).toInt();
    const auto next=QDateTime::fromString(q.value(3).toString(),Qt::ISODate);
    q.finish();
    const auto now=QDateTime::currentDateTimeUtc();
    // A scheduled run moves the schedule to its next slot whatever happens; a manual run leaves it as it is.
    const auto finish=[&](const QString &outcome,const QString &task){
        QVariantList values{outcome,manual?QVariant():QVariant(isoUtc(Recurring::nextRun(next.isValid()?next:now,every,now)))};
        QString statement="UPDATE recurring_tasks SET last_outcome=?,next_utc=COALESCE(?,next_utc)";
        if(!task.isEmpty()){statement+=",last_task_id=?,last_run_utc=?";values<<task<<isoUtc(now);}
        values<<id;
        sql(statement+" WHERE id=?",values);
    };
    if(!last.isEmpty()){
        bool running=active.contains(last);
        if(!running && sql("SELECT 1 FROM jobs WHERE id=? AND state IN ('in coda','attivo')",{last},&q))running=q.next();
        q.finish();
        if(running){
            error="The previous run is still queued or running ("+last+").";
            finish("skipped: previous run still running",{});
            log("Recurring task | "+name+" | run skipped: the previous run "+last+" is still queued or running");
            return false;
        }
    }
    if(documentImport){error="Document conversion or OCR already running.";return false;}
    // {{file TaskFiles/...}} placeholders take the file as it is now: what an earlier task chose for this run.
    QString markdown;
    error=expandFilePlaceholders(source,markdown);
    if(!error.isEmpty()){
        finish("error: "+error,{});
        log("Recurring task | "+name+" | not started | "+error);
        return false;
    }
    if(agent=="AgentWiki"){
        QString queued;
        if(!queueWikiResearch(markdown,tokenBudget,error,&queued)){
            finish("error: "+error,{});
            log("Recurring task | "+name+" | web research not started | "+error);
            return false;
        }
        sql("INSERT INTO task_events(task_id,utc,elapsed_ms,type,actor,details_json) VALUES(?,?,0,'recurring.started','Manager',?)",
            {queued,QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),
             QString::fromUtf8(QJsonDocument(QJsonObject{{"schedule_id",id},{"name",name},{"manual",manual},{"agent",agent}}).toJson(QJsonDocument::Compact))});
        finish(manual?"started manually":"started",queued);
        log("Recurring task | "+name+" | web research | task "+queued);
        if(taskId)*taskId=queued;
        return true;
    }
    QJsonObject data;
    if(!prepareMasterJob(data,error)){
        if(error.isEmpty())error="Could not load the project configuration.";
        finish("error: "+error,{});
        log("Recurring task | "+name+" | not started | "+error);
        return false;
    }
    data["apiAssignment"]=markdown;
    data["recurringTask"]=QJsonObject{{"id",id},{"name",name},{"manual",manual}};
    QString queued;
    if(!queueProjectJob("AgentMaster",data,tokenBudget,&queued)){
        error="Could not save or queue the task.";
        finish("error: "+error,{});
        return false;
    }
    sql("INSERT INTO task_events(task_id,utc,elapsed_ms,type,actor,details_json) VALUES(?,?,0,'recurring.started','Manager',?)",
        {queued,QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),
         QString::fromUtf8(QJsonDocument(QJsonObject{{"schedule_id",id},{"name",name},{"manual",manual}}).toJson(QJsonDocument::Compact))});
    finish(manual?"started manually":"started",queued);
    log("Recurring task | "+name+" | "+(manual?QString("started manually"):Recurring::describe(every))+" | task "+queued);
    if(taskId)*taskId=queued;
    return true;
}

QString ProjectPanel::expandFilePlaceholders(const QString &assignment,QString &out){
    const QString folder=QFileInfo(db.databaseName()).absolutePath()+"/TaskFiles";
    const QString root=QFileInfo(folder).canonicalFilePath();
    return Recurring::includeFiles(assignment,[&](const QString &name,QString &text){
        const QFileInfo info(folder+"/"+name);
        const QString real=info.canonicalFilePath();
        if(root.isEmpty() || real.isEmpty() || !real.startsWith(root+"/") || !info.isFile() ||
           info.size()>qint64(Recurring::maximumIncludeCharacters)*4)return false;
        QFile file(real);
        if(!file.open(QIODevice::ReadOnly))return false;
        text=QString::fromUtf8(file.readAll());
        return true;
    },out);
}

QJsonArray ProjectPanel::recurringTaskList(){
    QJsonArray list;
    QSqlQuery q(db);
    if(!sql("SELECT id,name,markdown,every_minutes,next_utc,enabled,token_budget,last_task_id,last_run_utc,last_outcome,agent "
            "FROM recurring_tasks ORDER BY name COLLATE NOCASE",{},&q))return list;
    while(q.next()){
        const int every=q.value(3).toInt();
        list.append(QJsonObject{{"id",q.value(0).toString()},{"name",q.value(1).toString()},{"markdown",q.value(2).toString()},
            {"every_minutes",every},{"interval",Recurring::describe(every)},{"next_run",q.value(4).toString()},
            {"next_run_local",localText(q.value(4).toString())},{"enabled",q.value(5).toBool()},{"token_budget",q.value(6).toInt()},
            {"last_task_id",q.value(7).toString()},{"last_run",q.value(8).toString()},{"last_run_local",localText(q.value(8).toString())},
            {"last_outcome",q.value(9).toString()},{"agent",q.value(10).toString()}});
    }
    return list;
}

bool ProjectPanel::saveRecurringTask(const QJsonObject &input,QJsonObject &saved,QString &error){
    Recurring::Schedule schedule;
    error=Recurring::parse(input,QDateTime::currentDateTimeUtc(),schedule);
    if(!error.isEmpty())return false;
    QSqlQuery q(db);
    if(schedule.id.isEmpty()){
        schedule.id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        if(!sql("INSERT INTO recurring_tasks(id,name,markdown,every_minutes,next_utc,enabled,token_budget,agent) VALUES(?,?,?,?,?,?,?,?)",
                {schedule.id,schedule.name,schedule.markdown,schedule.everyMinutes,isoUtc(schedule.nextUtc),schedule.enabled,schedule.tokenBudget,schedule.agent})){
            error="Could not save the recurring task.";return false;
        }
    }else{
        if(!sql("SELECT next_utc FROM recurring_tasks WHERE id=?",{schedule.id},&q)){error="Could not read the recurring task.";return false;}
        if(!q.next()){error="Recurring task not found.";return false;}
        // Without a new start the schedule keeps its next run.
        const QString next=input.contains("start")?isoUtc(schedule.nextUtc):q.value(0).toString();
        q.finish();
        if(!sql("UPDATE recurring_tasks SET name=?,markdown=?,every_minutes=?,next_utc=?,enabled=?,token_budget=?,agent=? WHERE id=?",
                {schedule.name,schedule.markdown,schedule.everyMinutes,next,schedule.enabled,schedule.tokenBudget,schedule.agent,schedule.id})){
            error="Could not save the recurring task.";return false;
        }
    }
    log("Recurring task saved | "+schedule.name+" | "+Recurring::describe(schedule.everyMinutes)+(schedule.enabled?QString():QString(" | disabled")));
    for(const auto &entry:recurringTaskList())
        if(entry.toObject().value("id")==schedule.id)saved=entry.toObject();
    QTimer::singleShot(0,this,[this]{runDueRecurringTasks();});
    return true;
}

bool ProjectPanel::deleteRecurringTask(const QString &id){
    QSqlQuery q(db);
    if(!sql("DELETE FROM recurring_tasks WHERE id=?",{id},&q))return false;
    const bool removed=q.numRowsAffected()==1;
    if(removed)log("Recurring task deleted | "+id);
    return removed;
}

// The GUI: a list of the project's recurring tasks with new, edit, run now and delete.
void ProjectPanel::recurringTasksDialog(){
    if(!apiProjectReady || !db.isOpen()){QMessageBox::information(this,"Recurring tasks","Open a project first.");return;}
    QDialog dialog(this);
    dialog.setWindowTitle("Recurring tasks");
    dialog.resize(860,380);
    auto layout=new QVBoxLayout(&dialog);
    auto note=new QLabel("The Manager queues each recurring task as an AgentMaster task with its assignment while this project is open. "
                         "A run is skipped while the previous run of the same task is still queued or running; "
                         "runs missed while the project was closed are not made up.",&dialog);
    note->setWordWrap(true);
    layout->addWidget(note);
    auto table=new QTableWidget(0,6,&dialog);
    table->setHorizontalHeaderLabels({"Name","Interval","Next run","Enabled","Last run","Last outcome"});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->hide();
    layout->addWidget(table);
    auto buttons=new QHBoxLayout;
    auto add=new QPushButton("New...",&dialog),edit=new QPushButton("Edit...",&dialog),run=new QPushButton("Run now",&dialog),
        remove=new QPushButton("Delete",&dialog),close=new QPushButton("Close",&dialog);
    for(auto button:{add,edit,run,remove})buttons->addWidget(button);
    buttons->addStretch();
    buttons->addWidget(close);
    layout->addLayout(buttons);
    QJsonArray schedules;
    const auto reload=[&]{
        schedules=recurringTaskList();
        table->setRowCount(schedules.size());
        for(int row=0;row<schedules.size();++row){
            const auto s=schedules.at(row).toObject();
            const QStringList cells{s["name"].toString(),s["interval"].toString(),s["next_run_local"].toString(),
                s["enabled"].toBool()?"Yes":"No",s["last_run_local"].toString(),s["last_outcome"].toString()};
            for(int column=0;column<cells.size();++column)table->setItem(row,column,new QTableWidgetItem(cells[column]));
        }
        table->resizeColumnsToContents();
        const bool selected=table->currentRow()>=0;
        edit->setEnabled(selected);run->setEnabled(selected);remove->setEnabled(selected);
    };
    connect(table,&QTableWidget::itemSelectionChanged,&dialog,[&]{
        const bool selected=table->currentRow()>=0;
        edit->setEnabled(selected);run->setEnabled(selected);remove->setEnabled(selected);
    });
    const auto editor=[&](const QJsonObject &existing){
        QDialog form(&dialog);
        form.setWindowTitle(existing.isEmpty()?"New recurring task":"Edit recurring task");
        form.resize(620,460);
        auto fields=new QFormLayout(&form);
        auto name=new QLineEdit(existing["name"].toString(),&form);
        name->setMaxLength(80);
        auto amount=new QSpinBox(&form);
        auto unit=new QComboBox(&form);
        unit->addItem("minutes",1);unit->addItem("hours",60);unit->addItem("days",24*60);
        const int every=existing.isEmpty()?24*60:existing["every_minutes"].toInt();
        const int factor=every%(24*60)==0?24*60:every%60==0?60:1;
        unit->setCurrentIndex(unit->findData(factor));
        amount->setRange(1,Recurring::maximumMinutes);
        amount->setValue(every/factor);
        auto interval=new QHBoxLayout;
        interval->addWidget(amount);interval->addWidget(unit);interval->addStretch();
        auto start=new QDateTimeEdit(&form);
        start->setDisplayFormat("yyyy-MM-dd HH:mm");
        start->setCalendarPopup(true);
        const auto next=QDateTime::fromString(existing["next_run"].toString(),Qt::ISODate);
        start->setDateTime(next.isValid()?next.toLocalTime():QDateTime::currentDateTime());
        auto enabled=new QCheckBox("Enabled",&form);
        enabled->setChecked(existing.isEmpty() || existing["enabled"].toBool());
        auto tokens=new QSpinBox(&form);
        tokens->setRange(0,10000000);
        tokens->setSingleStep(10000);
        tokens->setSpecialValueText("Project budget for new tasks");
        tokens->setValue(existing["token_budget"].toInt());
        auto markdown=new QPlainTextEdit(existing["markdown"].toString(),&form);
        markdown->setPlaceholderText("Assignment for AgentMaster: result, input files, constraints and how to check it is done. "
                                     "{{file TaskFiles/name.md}} is replaced by that file at each run.");
        fields->addRow("Name",name);
        fields->addRow("Every",interval);
        fields->addRow("Next run",start);
        fields->addRow("",enabled);
        fields->addRow("Token budget per run",tokens);
        fields->addRow("Assignment (Markdown)",markdown);
        auto status=new QLabel(&form);
        status->setWordWrap(true);
        fields->addRow(status);
        auto box=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel,&form);
        fields->addRow(box);
        connect(box,&QDialogButtonBox::rejected,&form,&QDialog::reject);
        const QDateTime shown=start->dateTime();
        connect(box,&QDialogButtonBox::accepted,&form,[&]{
            QJsonObject input{{"name",name->text()},{"markdown",markdown->toPlainText()},
                {"every_minutes",amount->value()*unit->currentData().toInt()},{"enabled",enabled->isChecked()},
                {"token_budget",tokens->value()}};
            if(!existing.isEmpty())input["id"]=existing["id"];
            // An unchanged next run keeps the schedule's own (it may be seconds in the past by now).
            if(existing.isEmpty() || start->dateTime()!=shown)
                input["start"]=start->dateTime().toString(Qt::ISODate);  // local time, no offset
            QJsonObject saved;
            QString error;
            if(saveRecurringTask(input,saved,error))form.accept();
            else status->setText(error);
        });
        if(form.exec()==QDialog::Accepted)reload();
    };
    const auto selected=[&]{
        const int row=table->currentRow();
        return row>=0 && row<schedules.size()?schedules.at(row).toObject():QJsonObject();
    };
    connect(add,&QPushButton::clicked,&dialog,[&]{editor({});});
    connect(edit,&QPushButton::clicked,&dialog,[&]{if(!selected().isEmpty())editor(selected());});
    connect(table,&QTableWidget::cellDoubleClicked,&dialog,[&]{if(!selected().isEmpty())editor(selected());});
    connect(run,&QPushButton::clicked,&dialog,[&]{
        const auto s=selected();
        if(s.isEmpty() || !save())return;
        QString error,task;
        if(!startRecurringTask(s["id"].toString(),true,error,&task))QMessageBox::warning(&dialog,"Recurring tasks",error);
        reload();
    });
    connect(remove,&QPushButton::clicked,&dialog,[&]{
        const auto s=selected();
        if(s.isEmpty())return;
        if(QMessageBox::question(&dialog,"Recurring tasks","Delete the recurring task \""+s["name"].toString()+
            "\"? Tasks it already started are kept.")!=QMessageBox::Yes)return;
        deleteRecurringTask(s["id"].toString());
        reload();
    });
    connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);
    reload();
    dialog.exec();
}
