// Long runs that a web add-on starts: a private tool's command, chosen and confirmed by the user in the dashboard.
// The add-on declares the action and its options in addon.json (WebAddons::resolveAction checks them); the private tool
// declares in tool.json "long_runs" which commands may run this way and with which limits. The run uses no model: the
// Manager starts the tool's program with the options on stdin, in a Windows job (memory and process limits from
// tool.json, no CPU limit, a time limit in hours) and in the private tools' AppContainer, like run_tool. One run at a
// time per project; its state, the end of its output and its exit code are kept in addon_runs.
#include "ProjectPanel.h"
#include "ProcessJob.h"
#include "TaskToolsShared.h"
#include "WebAddons.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSqlQuery>
#include <QTimer>
#include <QUuid>

namespace{
constexpr qsizetype outputTail=16000;   // characters of output kept for the page

QString nowUtc(){return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);}
}

bool ProjectPanel::prepareAddonRun(const QString &addon,const QString &action,const QJsonObject &options,
                                   QJsonObject &plan,QString &error){
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    QJsonObject resolved;
    if(!WebAddons::resolveAction(root,addon,action,options,resolved,error))return false;
    const QString folder=resolved["tool"].toString();
    QJsonObject tool;
    for(const auto &entry:privateTools())
        if(QFileInfo(entry.toObject()["dir"].toString()).fileName()==folder)tool=entry.toObject();
    if(tool.isEmpty()){error="The private tool "+folder+" is not installed or not valid.";return false;}
    const auto longRuns=tool["long_runs"].toObject();
    const QString command=resolved["input"].toObject()["command"].toString();
    if(!longRuns["commands"].toArray().contains(command)){
        error="The private tool "+folder+" does not allow the command "+command+" as a long run (tool.json, long_runs).";
        return false;
    }
    plan=QJsonObject{{"addon",addon},{"action",action},{"title",resolved["title"]},{"tool",folder},
        {"program",tool["file"]},{"input",resolved["input"]},{"processes",longRuns["processes"]},
        {"memory_mb",longRuns["memory_mb"]},{"hours",longRuns["hours"]}};
    return true;
}

bool ProjectPanel::startAddonRun(const QString &addon,const QString &action,const QJsonObject &options,
                                 QJsonObject &run,QString &error){
    if(addonProcess && addonProcess->state()!=QProcess::NotRunning){
        error="A run started from an add-on is already in progress: stop it or wait for it to end.";return false;
    }
    QJsonObject plan;
    if(!prepareAddonRun(addon,action,options,plan,error))return false;
    QJsonObject tool;
    for(const auto &entry:privateTools())
        if(QFileInfo(entry.toObject()["dir"].toString()).fileName()==plan["tool"].toString())tool=entry.toObject();
    const QString dir=tool["dir"].toString(),data=dir+"/data";
    const QString id=QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString work=data+"/runs/"+id;
    if(!QDir().mkpath(work) || !TaskToolsShared::safeDirectory(data)){error="The tool's data folder is not available.";return false;}
    const QString program=tool["file"].toString();
    const bool python=program.endsWith(".py",Qt::CaseInsensitive);
    QString executable=dir+"/"+program;
    QStringList arguments;
    AppContainerAccess container;
    container.network=true;
    container.writable={data};
    container.readable={dir};
    if(python){
        executable=pythonExecutable();
        if(executable.isEmpty()){error="Python not found. Set ASM_PYTHON to the path of python.exe.";return false;}
        container.readable<<QFileInfo(executable).absolutePath();
        arguments={"-I","-u",QDir::toNativeSeparators(dir+"/"+program)};
    }
    auto *process=new QProcess(this);
    const ProcessJobLimits limits{qint64(plan["memory_mb"].toInt())*1024*1024,0,plan["processes"].toInt()};
    if(!confineToJob(process,limits,error,&container)){process->deleteLater();error="Could not confine the run | "+error;return false;}
    const auto system=QProcessEnvironment::systemEnvironment();
    QProcessEnvironment environment;
    for(const auto &key:{"SystemRoot","WINDIR","USERPROFILE","LOCALAPPDATA"})
        if(system.contains(key))environment.insert(key,system.value(key));
    environment.insert("PATH",QDir(system.value("SystemRoot")).filePath("System32"));
    for(const auto &secret:tool["secrets"].toArray()){
        const QString value=qEnvironmentVariable(secret.toString().toLocal8Bit().constData());
        if(!value.isEmpty())environment.insert(secret.toString(),value);
    }
    environment.insert("ASM_PRIVATE_DIR",QDir::toNativeSeparators(data));
    environment.insert("ASM_RUN_ID",id);
    environment.insert("TEMP",QDir::toNativeSeparators(work));
    environment.insert("TMP",QDir::toNativeSeparators(work));
    process->setProcessEnvironment(environment);
    process->setWorkingDirectory(work);
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setProgram(executable);
    process->setArguments(arguments);
    const QString started=nowUtc();
    if(!sql("INSERT INTO addon_runs(id,addon,action,title,tool,options_json,state,started) VALUES(?,?,?,?,?,?,'running',?)",
            {id,addon,plan["action"].toString(),plan["title"].toString(),plan["tool"].toString(),
             QString::fromUtf8(QJsonDocument(plan["input"].toObject()).toJson(QJsonDocument::Compact)),started})){
        process->deleteLater();error="Could not record the run.";return false;
    }
    addonProcess=process;
    addonRunId=id;
    addonOutput.clear();
    addonStopRequested=false;
    const QByteArray input=QJsonDocument(plan["input"].toObject()).toJson(QJsonDocument::Compact);
    connect(process,&QProcess::started,process,[process,input]{process->write(input);process->closeWriteChannel();});
    connect(process,&QProcess::readyRead,this,[this,process]{
        addonOutput+=QString::fromUtf8(process->readAll());
        if(addonOutput.size()>outputTail*2)addonOutput=addonOutput.right(outputTail);
    });
    auto timer=new QTimer(process);
    timer->setSingleShot(true);
    connect(timer,&QTimer::timeout,process,[this,process]{
        addonOutput+="\n[Manager] Time limit reached: the run was stopped.\n";
        addonTimedOut=true;
        process->kill();
    });
    timer->start(int(qMin<qint64>(qint64(plan["hours"].toInt())*3600*1000,std::numeric_limits<int>::max())));
    addonTimedOut=false;
    auto finish=[this,process,id](const QString &state,int code){
        addonOutput+=QString::fromUtf8(process->readAll());
        const QString note=processJobExitNote(code);
        if(!note.isEmpty())addonOutput+="\n[Manager] "+note+"\n";
        sql("UPDATE addon_runs SET state=?,ended=?,exit_code=?,output=? WHERE id=?",
            {state,nowUtc(),code,addonOutput.right(outputTail),id});
        log("Add-on run ended | "+id+" | "+state);
        if(addonProcess==process)addonProcess=nullptr;
        process->deleteLater();
    };
    connect(process,&QProcess::errorOccurred,this,[this,process,finish](QProcess::ProcessError e){
        if(e!=QProcess::FailedToStart)return;
        addonOutput+="[Manager] Could not start: "+process->errorString()+"\n";
        finish("failed",-1);
    });
    connect(process,&QProcess::finished,this,[this,finish](int code,QProcess::ExitStatus status){
        const QString state=addonStopRequested?"stopped":addonTimedOut?"timeout":
            (status==QProcess::NormalExit && code==0)?"finished":"failed";
        finish(state,status==QProcess::NormalExit?code:-1);
    });
    process->start();
    log("Add-on run started | "+id+" | "+addon+" | "+plan["action"].toString()+" | "+plan["tool"].toString());
    // keep only the working folders of the last 10 runs
    QSqlQuery old(db);
    if(sql("SELECT id FROM addon_runs WHERE tool=? ORDER BY started DESC LIMIT -1 OFFSET 10",{plan["tool"].toString()},&old))
        while(old.next()){
            const QString folder=data+"/runs/"+old.value(0).toString();
            if(QFileInfo(folder).isDir() && !QFileInfo(folder).isSymLink())QDir(folder).removeRecursively();
        }
    run=QJsonObject{{"id",id},{"addon",addon},{"action",plan["action"]},{"title",plan["title"]},{"tool",plan["tool"]},
                    {"options",plan["input"]},{"state","running"},{"started",started}};
    return true;
}

bool ProjectPanel::stopAddonRun(const QString &addon,QString &error){
    QSqlQuery q(db);
    if(!addonProcess || addonProcess->state()==QProcess::NotRunning ||
       !sql("SELECT addon FROM addon_runs WHERE id=?",{addonRunId},&q) || !q.next() || q.value(0).toString()!=addon){
        error="No run of this add-on is in progress.";return false;
    }
    addonStopRequested=true;
    addonOutput+="\n[Manager] Stopped by the user.\n";
    addonProcess->kill();
    return true;
}

QJsonArray ProjectPanel::addonRuns(const QString &addon){
    QJsonArray runs;
    QSqlQuery q(db);
    if(!sql("SELECT id,action,title,tool,options_json,state,started,ended,exit_code,output FROM addon_runs "
            "WHERE addon=? ORDER BY started DESC LIMIT 10",{addon},&q))return runs;
    while(q.next()){
        const QString id=q.value(0).toString();
        const bool live=id==addonRunId && addonProcess && addonProcess->state()!=QProcess::NotRunning;
        QJsonObject run{{"id",id},{"action",q.value(1).toString()},{"title",q.value(2).toString()},
            {"tool",q.value(3).toString()},{"options",QJsonDocument::fromJson(q.value(4).toByteArray()).object()},
            {"state",q.value(5).toString()},{"started",q.value(6).toString()},
            {"output",live?addonOutput.right(outputTail):q.value(9).toString()}};
        if(!q.value(7).isNull())run["ended"]=q.value(7).toString();
        if(!q.value(8).isNull())run["exit_code"]=q.value(8).toInt();
        runs.append(run);
    }
    return runs;
}
