#include "ProjectPanel.h"
#include "TestHooks.h"
#include <windows.h>
#include <dxgi.h>

// The local model server (llama.cpp) of the agents. With the Manager window open, a project whose agents use the local
// provider starts it by itself, unless a server already answers on the project's port. The window shows its state, and
// queued tasks wait while the model loads. The decision model has its own server (DecisionModels.cpp).

namespace {
constexpr int loadLimitMs=600000;

// The size of a GGUF, with all its parts when it is split.
qint64 modelBytes(const QString &path){
    static const QRegularExpression part("-00001-of-([0-9]{5})\\.gguf$",QRegularExpression::CaseInsensitiveOption);
    const QFileInfo first(path);
    if(!part.match(first.fileName()).hasMatch())return first.size();
    qint64 total=0;
    const QString stem=first.fileName().left(first.fileName().size()-QString("-00001-of-00001.gguf").size());
    for(const auto &file:first.dir().entryInfoList({stem+"-*-of-*.gguf"},QDir::Files))total+=file.size();
    return total;
}

qint64 freeRam(){
    MEMORYSTATUSEX ram{};
    ram.dwLength=sizeof(ram);
    return GlobalMemoryStatusEx(&ram)?qint64(ram.ullAvailPhys):0;
}

// Memory a model can be loaded in: the free RAM and the dedicated memory of the graphics cards. An integrated card uses
// the RAM and has next to none of its own.
qint64 modelMemory(){
    qint64 total=freeRam();
    IDXGIFactory1 *factory=nullptr;
    if(SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),reinterpret_cast<void**>(&factory)))){
        IDXGIAdapter1 *adapter=nullptr;
        for(UINT i=0;factory->EnumAdapters1(i,&adapter)==S_OK;++i){
            DXGI_ADAPTER_DESC1 description{};
            if(SUCCEEDED(adapter->GetDesc1(&description)) && !(description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
                total+=qint64(description.DedicatedVideoMemory);
            adapter->Release();
        }
        factory->Release();
    }
    return total;
}

// The server ends with the Manager also when the Manager crashes: a model left in memory would hold many gigabytes.
void endWithManager(qint64 processId){
    static const HANDLE job=[]{
        HANDLE created=CreateJobObjectW(nullptr,nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if(created)SetInformationJobObject(created,JobObjectExtendedLimitInformation,&limits,sizeof(limits));
        return created;
    }();
    const HANDLE process=job?OpenProcess(PROCESS_SET_QUOTA|PROCESS_TERMINATE,FALSE,DWORD(processId)):nullptr;
    if(!process)return;
    AssignProcessToJobObject(job,process);
    CloseHandle(process);
}

QString gigabytes(qint64 bytes){return QString::number(double(bytes)/(1024.0*1024*1024),'f',1)+" GB";}

// llama.cpp keeps in RAM the prompts it has read, so agents taking turns do not make it read theirs again: up to 8 GB,
// which together with the model can fill the PC. A quarter of what the model leaves free, in MiB.
QString promptCacheMiB(const QString &path){
    return QString::number(qBound(qint64(512),(freeRam()-modelBytes(path))/4/(1024*1024),qint64(8192)));
}

// Why llama.cpp ended, from the end of its output.
QString exitReason(const QByteArray &output){
    static const QRegularExpression loading("error loading model: ([^\\r\\n]{1,200})");
    const QString text=QString::fromUtf8(output);
    const auto match=loading.match(text);
    if(match.hasMatch())return match.captured(1).trimmed();
    const auto lines=text.split('\n',Qt::SkipEmptyParts);
    for(auto line=lines.crbegin();line!=lines.crend();++line)
        if(line->contains("error",Qt::CaseInsensitive))return line->trimmed().right(200);
    return {};
}
}

bool ProjectPanel::localServerRunning() const{return localServer && localServer->state()!=QProcess::NotRunning;}

bool ProjectPanel::localModelPending() const{return localModelState==LocalModel::Checking || localModelState==LocalModel::Loading;}

// The enabled agents of the open project that use the local provider.
QStringList ProjectPanel::localAgents(){
    QStringList names;
    QSqlQuery rows(db);
    if(!db.isOpen() || !sql("SELECT id FROM agents WHERE provider='Locale' AND id<>'AgentManager' ORDER BY rowid",{},&rows))return names;
    while(rows.next()){
        const QString id=rows.value(0).toString();
        if((id=="AgentInspector" && !enableInspector->isChecked()) || (id.startsWith("AgentCoder") && !enableCoder->isChecked()) ||
           (id=="CondenserAgent" && !useCondenser->isChecked()) || (id=="FlowChartAgent" && !useFlow->isChecked()))continue;
        names.append(id);
    }
    return names;
}

void ProjectPanel::setLocalModel(LocalModel state,const QString &detail){
    const bool wasPending=localModelPending();
    if(state!=localModelState || detail!=localModelDetail){
        localModelState=state;
        localModelDetail=detail;
        if(state!=LocalModel::Unused)log("Local model | "+localModelText());
    }
    if(state==LocalModel::Unused)localModelTimer.stop();
    else localModelTimer.start(localModelPending()?1000:10000);
    if(localModelChanged)localModelChanged();
    if(wasPending && !localModelPending())QTimer::singleShot(0,this,[this]{pump();});
}

QString ProjectPanel::localModelText() const{
    switch(localModelState){
    case LocalModel::Unused: return "not used by this project";
    case LocalModel::Checking: return "checking port "+QString::number(port->value());
    case LocalModel::Loading: return "loading "+localModelDetail;
    case LocalModel::Ready: return "ready · "+localModelDetail+" · port "+QString::number(port->value());
    case LocalModel::Stopped: return "not running";
    case LocalModel::Failed: return "not available · "+localModelDetail;
    }
    return {};
}

// Ask the project's port who is there. /health tells when llama.cpp has loaded its model (503 before); other servers may
// not have it, so the model list decides.
void ProjectPanel::probeLocalModel(std::function<void(LocalProbe,const QString &)> found){
    const int generation=localModelGeneration;
    // A free port is recognised by taking it for a moment: connecting to one takes Windows several seconds to refuse.
    // Exclusive and on every address, so a server listening on 0.0.0.0 is noticed too. Nothing listens meanwhile.
    QTcpSocket taken;
    if(taken.bind(QHostAddress::AnyIPv4,quint16(port->value()),QAbstractSocket::DontShareAddress)){
        taken.abort();
        QTimer::singleShot(0,this,[this,generation,found]{if(generation==localModelGeneration)found(LocalProbe::Nobody,{});});
        return;
    }
    const QString base=QString("http://127.0.0.1:%1").arg(port->value());
    const auto get=[this,generation](const QString &url,std::function<void(QNetworkReply*,int)> done){
        QNetworkRequest request{QUrl(url)};
        request.setTransferTimeout(15000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        auto reply=loopback.get(request);
        connect(reply,&QNetworkReply::finished,this,[this,generation,reply,done]{
            reply->deleteLater();
            if(generation==localModelGeneration)done(reply,reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
        });
    };
    get(base+"/health",[get,base,found](QNetworkReply *health,int status){
        if(status==503){found(LocalProbe::Loading,{});return;}
        // A port just left can still count as taken: a refused connection says that nobody is there.
        if(!status){
            found(health->error()==QNetworkReply::ConnectionRefusedError?LocalProbe::Nobody:LocalProbe::Other,{});
            return;
        }
        get(base+"/v1/models",[found](QNetworkReply *list,int listStatus){
            QStringList names;
            for(const auto &entry:QJsonDocument::fromJson(list->readAll()).object().value("data").toArray())
                names.append(entry.toObject().value("id").toString().left(120));
            if(listStatus!=200 || names.isEmpty())found(LocalProbe::Other,{});
            else found(LocalProbe::Ready,names.size()>1?QString("%1 models available").arg(names.size()):names.first());
        });
    });
}

// Called when a project opens. Queued tasks wait from here on, so the state changes before the first of them starts.
void ProjectPanel::openLocalModel(){
    if(coordinator || (!autoStartLocalModel && testLocalModel().isEmpty()))return;
    ++localModelGeneration;
    if(localAgents().isEmpty()){
        if(!localServerRunning())setLocalModel(LocalModel::Unused);
        return;
    }
    if(localServerRunning()){
        if(localServer->property("port").toInt()==port->value())return;
        stopLocalServer();  // the agents of this project look for it on another port
    }
    setLocalModel(LocalModel::Checking);
    probeLocalModel([this](LocalProbe probe,const QString &name){
        if(probe!=LocalProbe::Nobody){showLocalProbe(probe,name);return;}
        QSettings settings("AgentSwarmManager","Locale");
        if(testLocalModel().isEmpty() && !settings.value("autoStart",true).toBool()){setLocalModel(LocalModel::Stopped);return;}
        const QString path=localModelPath();
        const qint64 needed=modelBytes(path),available=modelMemory();
        if(needed>available){
            setLocalModel(LocalModel::Failed,QString("%1 needs %2 and %3 are free: close other programs, then press Start")
                .arg(QFileInfo(path).completeBaseName(),gigabytes(needed),gigabytes(available)));
            return;
        }
        startLocalServer();
    });
}

// Called when the settings of the open project are saved: an agent switched on, or moved to the local provider, starts the
// server as if the project had just opened. A server stopped by hand, or that failed, waits for the Start button.
void ProjectPanel::followLocalModel(){
    if(coordinator || !apiProjectReady)return;
    if(localModelState==LocalModel::Unused || localAgents().isEmpty())openLocalModel();
}

void ProjectPanel::showLocalProbe(LocalProbe probe,const QString &name){
    if(probe==LocalProbe::Ready)setLocalModel(LocalModel::Ready,name);
    else if(probe==LocalProbe::Loading)setLocalModel(LocalModel::Loading,"the server already on port "+QString::number(port->value()));
    else if(probe==LocalProbe::Other)setLocalModel(LocalModel::Failed,QString("port %1 is used by another program").arg(port->value()));
    else setLocalModel(LocalModel::Stopped);
}

// Follows the server: ready when its model is loaded, not running when a server started elsewhere goes away.
void ProjectPanel::pollLocalModel(){
    if(localModelState==LocalModel::Checking)return;
    const bool own=localServerRunning();
    if(own && localModelState==LocalModel::Ready)return;  // its end is reported by the process
    if(own && localServerClock.hasExpired(loadLimitMs)){
        stopLocalServer();
        setLocalModel(LocalModel::Failed,"the model did not load within 10 minutes");
        return;
    }
    probeLocalModel([this,own](LocalProbe probe,const QString &name){
        if(own!=localServerRunning())return;
        if(localModelState==LocalModel::Ready && probe==LocalProbe::Other)return;  // busy with a request: it answers later
        if(own){
            if(probe==LocalProbe::Ready)setLocalModel(LocalModel::Ready,QFileInfo(localServer->property("model").toString()).completeBaseName());
        }else if(probe!=LocalProbe::Nobody || localModelState==LocalModel::Ready || localModelState==LocalModel::Loading)
            showLocalProbe(probe,name);
    });
}

// How many bytes of the prompt just answered did not need the tokens the estimate gives them (two bytes a token). The least
// seen in the task counts: it belongs to the fixed part, whatever the results of the steps contain. A request the server
// refuses, or a count that cannot be true, brings the plain estimate back.
void ProjectPanel::measureLocalPrompt(const QString &actor,int http,qint64 promptTokens){
    auto room=snapshot.value("localPromptRoom").toObject();
    if(http>=400)room[actor]=0;
    else if(http==200 && promptTokens>0){
        const qint64 spare=promptTokens*6<localPromptBytes?0:qMax<qint64>(0,localPromptBytes-2*promptTokens);
        room[actor]=room.contains(actor)?qMin(room.value(actor).toInteger(),spare):spare;
    }else return;
    snapshot["localPromptRoom"]=room;
}

QString ProjectPanel::localModelPath() const{
    const QString test=testLocalModel();
    return test.isEmpty()?QSettings("AgentSwarmManager","Locale").value("modelPath").toString():test;
}

// Start llama.cpp with the saved model and settings, on the port the project's agents use.
bool ProjectPanel::startLocalServer(){
    if(localServerRunning())return true;
    ++localModelGeneration;
    const QString path=localModelPath(),program=QStandardPaths::findExecutable("llama.exe");
    const QString name=QFileInfo(path).completeBaseName();
    const QString problem=path.isEmpty()?"choose a model in Local AI settings":!QFileInfo(path).isFile()?name+".gguf was not found":
        program.isEmpty()?"llama.exe is not on PATH":QString();
    if(!problem.isEmpty()){setLocalModel(LocalModel::Failed,problem);return false;}
    if(!localServer){
        localServer=new QProcess(this);
        auto environment=QProcessEnvironment::systemEnvironment();
        for(const auto secret:{"OPENAI_ADMIN_KEY","ASM_API_TOKEN"})environment.remove(secret);
        localServer->setProcessEnvironment(environment);
        localServer->setProcessChannelMode(QProcess::MergedChannels);
        connect(localServer,&QProcess::readyReadStandardOutput,this,[this]{
            const QByteArray chunk=localServer->readAllStandardOutput();
            localServer->setProperty("tail",(localServer->property("tail").toByteArray()+chunk).right(8000));
            log("llama | "+QString::fromUtf8(chunk).trimmed());
        });
        connect(localServer,&QProcess::started,this,[this]{endWithManager(localServer->processId());});
        connect(localServer,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
            log("Local server | "+localServer->errorString());
            if(error==QProcess::FailedToStart)setLocalModel(LocalModel::Failed,localServer->errorString());
        });
        connect(localServer,&QProcess::finished,this,[this](int code){
            log("Local server exited | code "+QString::number(code));
            ++localModelGeneration;
            if(localServer->property("stopping").toBool()){setLocalModel(LocalModel::Stopped);return;}
            const QString reason=exitReason(localServer->property("tail").toByteArray());
            setLocalModel(LocalModel::Failed,reason.isEmpty()?QString("the server ended with code %1").arg(code):reason);
        });
    }
    const QSettings settings("AgentSwarmManager","Locale");
    const auto value=[&settings](const char *key,const QVariant &fallback){return settings.value(key,fallback).toString();};
    const auto number=[&settings](const char *key,double fallback){return QString::number(settings.value(key,fallback).toDouble());};
    QStringList args{"serve","--host","127.0.0.1","--port",QString::number(port->value()),"-m",path,"--alias",name,
        "--cache-ram",promptCacheMiB(path),"-c",value("context",16384),"-np",value("slots",1),"--jinja","--reasoning-format","deepseek",
        "--temp",number("temp",0.8),"--top-k",value("topK",40),"--top-p",number("topP",0.95),"--min-p",number("minP",0.05),
        "--seed",value("seed",-1),"--repeat-penalty",number("repeatPenalty",1.0),"--reasoning-effort",value("reasoningEffort","default"),
        settings.value("noPreserve",true).toBool()?"--no-reasoning-preserve":"--reasoning-preserve"};
    // Without a limit a model that reasons can spend the whole response, minutes on a slow PC, before its first operation.
    if(const int reasoning=settings.value("reasoningBudget").toInt();reasoning>0)
        args<<"--reasoning-budget"<<QString::number(reasoning)<<"--reasoning-budget-message"
            <<" I have thought enough: I act now with the next single operation.";
    const QString draft=settings.value("draftFile").toString();
    if(draft==ngramDrafter)args<<"--spec-type"<<draft;
    else if(!draft.isEmpty() && testLocalModel().isEmpty()){
        const QFileInfo file(QDir(QCoreApplication::applicationDirPath()+"/AIModels").filePath(draft));
        if(file.fileName()!=draft || !file.isFile()){setLocalModel(LocalModel::Failed,"the drafter "+draft+" was not found");return false;}
        args<<"--model-draft"<<file.absoluteFilePath()<<"--spec-type"<<value("draftMode","draft-simple");
        if(settings.value("draftTokens").toInt()>0)args<<"--spec-draft-n-max"<<value("draftTokens",0);
    }
    localServer->setProperty("tail",QByteArray{});
    localServer->setProperty("stopping",false);
    localServer->setProperty("port",port->value());
    localServer->setProperty("model",path);
    localServerClock.start();
    log("Starting local AI | "+args.join(" "));
    localServer->start(program,args);
    if(!localServerRunning())return false;  // errorOccurred has set the reason
    setLocalModel(LocalModel::Loading,name);
    return true;
}

void ProjectPanel::stopLocalServer(){
    if(!localServerRunning())return;
    localServer->setProperty("stopping",true);
    localServer->kill();
    localServer->waitForFinished(5000);
}
