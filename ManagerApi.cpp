#include <QElapsedTimer>
#include "ManagerApi.h"
#include "RecurringSchedule.h"
#include "WebAddons.h"
#include "ManagerCommandQueue.h"
#include "ExperimentChecks.h"
#include "ManagerMcpScope.h"
#include "ProjectPanel.h"
#include "ui_ManagerApiSettings.h"
#include <QMessageAuthenticationCode>
#include <QUrl>
#include <QUrlQuery>
#include <utility>

namespace {
constexpr int defaultPort=52000;
constexpr int maxHeaderBytes=8192;
constexpr int maxBodyBytes=65536;
constexpr int maxConnections=32;
using Status=std::pair<int,QByteArray>;

QString newToken(){
    return QUuid::createUuid().toString(QUuid::Id128)+QUuid::createUuid().toString(QUuid::Id128);
}

QByteArray mcpToken(const QByteArray &adminToken){
    return QMessageAuthenticationCode::hash(managerMcpTokenContext,adminToken,QCryptographicHash::Sha256).toHex();
}

void reply(QTcpSocket &socket,const Status &status,const QJsonObject &data){
    const QByteArray body=QJsonDocument(data).toJson(QJsonDocument::Compact);
    const QByteArray authentication=status.first==401?"WWW-Authenticate: Bearer\r\n":"";
    socket.write("HTTP/1.1 "+QByteArray::number(status.first)+" "+status.second+
                 "\r\nContent-Type: application/json\r\nCache-Control: no-store\r\n"
                 +authentication+"Connection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body);
    socket.disconnectFromHost();
}

void reject(QTcpSocket &socket,const Status &status,const QString &message){
    reply(socket,status,{{"error",message}});
}

bool validMcpProjectName(const QString &name){
    static const QRegularExpression pattern(QString("\\A(?:%1)\\z").arg(managerMcpProjectNamePattern));
    static const QRegularExpression reserved(R"(\A(?:CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])\z)",
        QRegularExpression::CaseInsensitiveOption);
    return pattern.match(name).hasMatch() && !reserved.match(name).hasMatch();
}

bool realDirectory(const QFileInfo &info){
    return info.isDir() && !info.isSymLink() && !info.isJunction();
}

bool isMcpProject(const QString &current,const QDir &projects){
    const QFileInfo folder(current);
    if(!realDirectory(QFileInfo(projects.absolutePath())) || !realDirectory(folder))return false;
    const auto samePath=[](const QString &left,const QString &right){return left.compare(right,Qt::CaseInsensitive)==0;};
    if(samePath(folder.canonicalFilePath(),projects.filePath(managerMcpProject)))return true;
    const QFileInfo experiments(projects.filePath(managerMcpProjectsFolder));
    return realDirectory(experiments) && validMcpProjectName(folder.fileName()) &&
        samePath(QFileInfo(folder.canonicalFilePath()).absolutePath(),experiments.canonicalFilePath());
}

QString commandQueuePath(){return QCoreApplication::applicationDirPath()+"/CommandQueue";}

bool commandQueuePreference(const QSettings &legacy){
    const QString path=QDir(commandQueuePath()).filePath("Settings.json");
    QFile file(path);
    if(!QFileInfo(path).isSymLink() && file.open(QIODevice::ReadOnly)){
        const auto enabled=QJsonDocument::fromJson(file.read(1024)).object().value("enabled");
        if(enabled.isBool())return enabled.toBool();
    }
    return legacy.value("commandQueueEnabled",false).toBool();
}
}

ManagerApi::ManagerApi(ProjectPanel &project,QWidget *parent,bool loadSavedSettings):QObject(parent),project(project){
    if(!loadSavedSettings)return;
    QSettings settings("AgentSwarmManager","ManagerApi");
    token=settings.value("token").toByteArray();
    if(commandQueuePreference(settings))startCommandQueue(queueError);
    if(!settings.value("enabled",false).toBool())return;
    const auto address=settings.value("address","127.0.0.1").toString();
    const int port=settings.value("port",defaultPort).toInt();
    QHostAddress host;
    if(!host.setAddress(address) || port<1 || port>65535 || token.isEmpty()){
        startupError="Invalid Manager API settings.";
        return;
    }
    configure(true,host,quint16(port),startupError);
}

ManagerApi::~ManagerApi()=default;

bool ManagerApi::startCommandQueue(QString &error){
    if(commandQueue)return true;
    auto queue=std::make_unique<ManagerCommandQueue>(commandQueuePath(),
        [this](const QString &id,const QJsonObject &command){return executeQueuedCommand(id,command);},
        [this](const QString &message){project.log("Command queue | "+message);});
    if(!queue->start(error))return false;
    commandQueue=std::move(queue);
    queueError.clear();
    return true;
}

bool ManagerApi::saveCommandQueuePreference(bool enabled,QString &error){
    const bool wasActive=bool(commandQueue);
    // Validate the private directory before storing an opt-in or opt-out.
    if(!startCommandQueue(error))return false;
    QSaveFile file(QDir(commandQueue->path()).filePath("Settings.json"));
    const auto bytes=QJsonDocument(QJsonObject{{"enabled",enabled}}).toJson();
    if(!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()){
        error="Could not save command queue settings. "+file.errorString();
        if(!wasActive)commandQueue.reset();
        return false;
    }
    if(!enabled)commandQueue.reset();
    queueError.clear();
    return true;
}

bool ManagerApi::startForSession(const QString &address,const QString &port,const QByteArray &sessionToken,QString &error){
    QHostAddress host;
    bool validPort=false;
    const int number=port.toInt(&validPort);
    if(!host.setAddress(address) || !validPort || number<1 || number>65535){
        error="Use a numeric listen IP and a port between 1 and 65535.";
        return false;
    }
    static const QRegularExpression tokenFormat(R"(\A[A-Za-z0-9_-]{32,128}\z)");
    if(!tokenFormat.match(QString::fromLatin1(sessionToken)).hasMatch()){
        error="Set ASM_API_TOKEN to a random token with 32 to 128 letters, digits, underscores or hyphens.";
        return false;
    }
    if(!configure(true,host,quint16(number),error))return false;
    token=sessionToken;
    startupError.clear();
    return true;
}

QUrl ManagerApi::dashboardUrl() const{
    // The dashboard is offered only on this computer: a listener on another address is reached from the network.
    if(!listener || !listener->isListening() || !listener->serverAddress().isLoopback())return {};
    QUrl url;
    url.setScheme("http");
    url.setHost(listener->serverAddress().toString());
    url.setPort(listener->serverPort());
    return url;
}

QString ManagerApi::statusText() const{
    QString status=startupError.isEmpty()?QString("HTTP API disabled."):startupError;
    if(listener && startupError.isEmpty()){
        QUrl url;
        url.setScheme("http");
        url.setHost(listener->serverAddress().toString());
        url.setPort(listener->serverPort());
        status="Listening on "+url.toDisplayString();
    }
    if(commandQueue)status+="\nCommand queue: "+QDir::toNativeSeparators(commandQueue->path());
    else if(!queueError.isEmpty())status+="\n"+queueError;
    return status;
}

bool ManagerApi::configure(bool enabled,const QHostAddress &address,quint16 port,QString &error){
    if(!enabled){
        listener.reset();
        return true;
    }
    if(listener && listener->serverAddress()==address && listener->serverPort()==port)return true;
    auto candidate=std::make_unique<QTcpServer>();
    const bool reusePort=listener && listener->serverPort()==port;
    const auto previousAddress=listener ? listener->serverAddress() : QHostAddress{};
    if(reusePort)listener->close();
    if(!candidate->listen(address,port)){
        error="Could not listen on "+address.toString()+":"+QString::number(port)+". "+candidate->errorString();
        if(reusePort && !listener->listen(previousAddress,port)){
            error+=" The previous listener could not be restored. "+listener->errorString();
            listener.reset();
            startupError=error;
        }
        return false;
    }
    auto server=candidate.get();
    connect(server,&QTcpServer::newConnection,this,[this,server]{
        while(auto socket=server->nextPendingConnection()){
            if(server->findChildren<QTcpSocket*>(Qt::FindDirectChildrenOnly).size()>maxConnections){
                socket->abort();
                socket->deleteLater();
            }else{
                acceptConnection(socket);
            }
        }
    });
    listener=std::move(candidate);
    return true;
}

void ManagerApi::showSettings(QWidget *parent){
    QSettings settings("AgentSwarmManager","ManagerApi");
    QDialog dialog(parent);
    Ui::ManagerApiSettingsForm ui;
    ui.setupUi(&dialog);
    ui.enabled->setChecked(settings.value("enabled",false).toBool());
    bool savedQueueEnabled=commandQueuePreference(settings);
    ui.commandQueueEnabled->setChecked(savedQueueEnabled);
    ui.address->setText(settings.value("address","127.0.0.1").toString());
    ui.port->setValue(settings.value("port",defaultPort).toInt());
    ui.token->setText(token.isEmpty()?newToken():QString::fromLatin1(token));
    const bool savedHttpEnabled=ui.enabled->isChecked();
    const QString savedAddress=ui.address->text().trimmed(),savedToken=ui.token->text();
    const int savedPort=ui.port->value();
    ui.status->setText(statusText());
    ui.openDashboard->setEnabled(dashboardUrl().isValid());
    connect(ui.openDashboard,&QPushButton::clicked,&dialog,[this]{QDesktopServices::openUrl(dashboardUrl());});
    const auto updateNotice=[&]{
        QHostAddress host;
        ui.networkNotice->setVisible(ui.enabled->isChecked() &&
            host.setAddress(ui.address->text().trimmed()) && !host.isLoopback());
    };
    updateNotice();
    connect(ui.enabled,&QCheckBox::toggled,&dialog,updateNotice);
    connect(ui.address,&QLineEdit::textChanged,&dialog,updateNotice);
    connect(ui.newToken,&QPushButton::clicked,&dialog,[&]{ui.token->setText(newToken());});
    connect(ui.copyToken,&QPushButton::clicked,&dialog,[&]{QApplication::clipboard()->setText(ui.token->text());});
    connect(ui.copyMcpToken,&QPushButton::clicked,&dialog,[&]{
        if(!listener || listener->serverPort()!=managerMcpPort || token.isEmpty() || token!=ui.token->text().toLatin1()){
            ui.status->setText("Save and enable the HTTP API on port 9090 first.");
            return;
        }
        QApplication::clipboard()->setText(QString::fromLatin1(mcpToken(token)));
        ui.status->setText("MCP test token copied.");
    });
    connect(ui.buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(ui.buttons,&QDialogButtonBox::accepted,&dialog,[&]{
        QString error;
        const bool enableQueue=ui.commandQueueEnabled->isChecked();
        const bool queueChanged=enableQueue!=savedQueueEnabled || (enableQueue && !commandQueue);
        if(queueChanged){
            if(!saveCommandQueuePreference(enableQueue,error)){
                ui.status->setText(error);
                return;
            }
            savedQueueEnabled=enableQueue;
        }
        const bool httpChanged=ui.enabled->isChecked()!=savedHttpEnabled || ui.port->value()!=savedPort ||
            ui.address->text().trimmed()!=savedAddress || ui.token->text()!=savedToken;
        if(queueChanged && !httpChanged){dialog.accept();return;}
        const auto setError=[&](const QString &message){
            ui.status->setText(queueChanged?QString("Command queue settings saved.\n")+message:message);
        };
        QHostAddress address;
        if(!address.setAddress(ui.address->text().trimmed())){
            setError("Enter a numeric IPv4 or IPv6 address.");
            return;
        }
        const auto port=quint16(ui.port->value());
        const bool enabled=ui.enabled->isChecked();
        const bool wasListening=bool(listener);
        const auto previousAddress=listener?listener->serverAddress():QHostAddress{};
        const auto previousPort=listener?listener->serverPort():0;
        if(!configure(enabled,address,port,error)){
            setError(error);
            return;
        }
        settings.setValue("enabled",enabled);
        settings.setValue("address",address.toString());
        settings.setValue("port",port);
        settings.setValue("token",ui.token->text());
        settings.sync();
        if(settings.status()!=QSettings::NoError){
            configure(wasListening,previousAddress,previousPort,error);
            setError("Could not save Manager API settings. "+error);
            return;
        }
        token=ui.token->text().toLatin1();
        startupError.clear();
        dialog.accept();
    });
    dialog.exec();
}

// Validate the HTTP request and bearer scope before routing administration, OCR or test operations.
void ManagerApi::acceptConnection(QTcpSocket *socket){
    constexpr int maxRequestBytes=maxHeaderBytes+maxBodyBytes+1;
    socket->setReadBufferSize(maxRequestBytes);
    connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
    // The client has 5 s to send its request. Once it is read, the deadline only bounds the answer (a decision test
    // can take minutes): an abort there would drop a reply already written but not yet sent, as on a slow machine
    // where handling the request itself took longer than 5 s.
    auto *deadline=new QTimer(socket);
    deadline->setSingleShot(true);
    connect(deadline,&QTimer::timeout,socket,&QTcpSocket::abort);
    deadline->start(5000);
    QElapsedTimer accepted;
    accepted.start();
    const auto read=[this,socket,deadline,accepted,buffer=QByteArray{},handled=false]() mutable {
        if(handled || socket->state()!=QAbstractSocket::ConnectedState)return;
        buffer+=socket->read(qMax<qint64>(0,maxRequestBytes-buffer.size()));
        const auto end=buffer.indexOf("\r\n\r\n");
        if(end<0 && buffer.size()<=maxHeaderBytes)return;
        handled=true;
        deadline->start(15*60*1000);
        if(end<0 || end+4>maxHeaderBytes){
            reject(*socket,{431,"Request Header Fields Too Large"},"Request headers exceed the limit.");
            return;
        }
        const auto lines=buffer.first(end).split('\n');
        const auto request=lines.first().trimmed().split(' ');
        if(request.size()!=3 || (request[2]!="HTTP/1.1" && request[2]!="HTTP/1.0")){
            reject(*socket,{400,"Bad Request"},"Invalid HTTP request line.");
            return;
        }
        QHash<QByteArray,QByteArray> headers;
        for(qsizetype i=1;i<lines.size();++i){
            const auto &line=lines[i];
            const auto colon=line.indexOf(':');
            const auto name=line.left(colon).toLower();
            if(colon<=0 || name!=name.trimmed() || headers.contains(name)){
                reject(*socket,{400,"Bad Request"},"Invalid or duplicate HTTP header.");
                return;
            }
            headers.insert(name,line.mid(colon+1).trimmed());
        }
        const auto address=socket->localAddress();
        const auto port=QByteArray::number(socket->localPort());
        const auto host=headers.value("host").toLower();
        const auto ip=address.protocol()==QAbstractSocket::IPv6Protocol?
            "["+address.toString().toLatin1()+"]":address.toString().toLatin1();
        const auto suffix=socket->localPort()==80?QByteArray{}:":"+port;
        const bool dashboardLocal=address.isLoopback() && socket->peerAddress().isLoopback() &&
            (host==ip+suffix || host=="localhost"+suffix);
        // A web add-on page has an opaque origin, and Firefox sends "Origin: null" when it loads the add-on's own
        // files: those are served without the token anyway, so that origin is accepted for them and nothing else.
        const bool addonFile=dashboardLocal && request[0]=="GET" && request[1].startsWith("/addons/") &&
            headers.value("origin")=="null";
        if(headers.contains("origin") && !addonFile && (!dashboardLocal || headers.value("origin")!="http://"+host)){
            reject(*socket,{403,"Forbidden"},"Browser origins are denied.");
            return;
        }
        // Only these embedded public assets are served without a bearer token.
        if(dashboardLocal && request[0]=="GET"){
            const auto path=request[1];
            QByteArray asset,mime;
            if(path=="/"){asset="index.html";mime="text/html; charset=utf-8";}
            else if(path=="/dashboard.js"){asset="dashboard.js";mime="text/javascript; charset=utf-8";}
            else if(path=="/i18n.js"){asset="i18n.js";mime="text/javascript; charset=utf-8";}
            else if(path=="/dashboard.css"){asset="dashboard.css";mime="text/css; charset=utf-8";}
            if(!asset.isEmpty()){
                QFile file(":/web/"+QString::fromLatin1(asset));
                if(!file.open(QIODevice::ReadOnly)){reject(*socket,{500,"Internal Server Error"},"Dashboard resource unavailable.");return;}
                const auto bytes=file.readAll();
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: "+mime+"\r\nCache-Control: no-store\r\n"
                    "Content-Security-Policy: default-src 'self'; frame-ancestors 'none'; object-src 'none'; base-uri 'none'; form-action 'none'\r\n"
                    "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\nContent-Length: "+
                    QByteArray::number(bytes.size())+"\r\n\r\n"+bytes);
                socket->disconnectFromHost();
                return;
            }
            // A web add-on of the open project (WebAddons.h): installed by the user, served like the dashboard files but
            // inside a sandbox (opaque origin), so its scripts cannot reach the dashboard or call the API.
            if(path.startsWith("/addons/")){
                const QByteArray route=path.indexOf('?')<0?path:path.left(path.indexOf('?'));
                const QString rest=QString::fromUtf8(QByteArray::fromPercentEncoding(route.mid(8)));
                const auto slash=rest.indexOf('/');
                const QString name=slash<0?rest:rest.left(slash);
                const bool open=project.apiProjectReady && project.db.isOpen() && project.isEnabled();
                QByteArray bytes,mime;
                if(slash<0 && WebAddons::validName(name)){  // /addons/<name> without the final slash
                    socket->write("HTTP/1.1 308 Permanent Redirect\r\nLocation: /addons/"+name.toUtf8()+
                                  "/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    socket->disconnectFromHost();
                    return;
                }
                if(!open || !WebAddons::asset(QFileInfo(project.db.databaseName()).absolutePath(),name,rest.mid(slash+1),
                                              bytes,mime)){
                    reject(*socket,{404,"Not Found"},"Add-on file not found.");
                    return;
                }
                // The page has an opaque origin, which 'self' never matches in Firefox: the CSP names the address
                // instead (host is the dashboard's own loopback address, checked above).
                const QByteArray self="http://"+host;
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: "+mime+"\r\nCache-Control: no-store\r\n"
                    "Content-Security-Policy: default-src "+self+"; img-src "+self+" data:; frame-ancestors "+self+"; "
                    "object-src 'none'; base-uri 'none'; form-action 'none'; sandbox allow-scripts\r\n"
                    "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\nContent-Length: "+
                    QByteArray::number(bytes.size())+"\r\n\r\n"+bytes);
                socket->disconnectFromHost();
                return;
            }
        }
        const auto authorization=headers.value("authorization");
        const bool admin=!token.isEmpty() && authorization=="Bearer "+token;
        const bool mcpRequest=!admin && !headers.contains("origin") && !token.isEmpty() && socket->localPort()==managerMcpListenPort() &&
            socket->localAddress().isLoopback() && socket->peerAddress().isLoopback() &&
            authorization=="Bearer "+mcpToken(token);
        if(!admin && !mcpRequest){
            reject(*socket,{401,"Unauthorized"},"A valid Bearer token is required.");
            return;
        }
        const auto &method=request[0];
        const auto &path=request[1];
        const bool acceptsBody=(method=="POST" &&
            (path=="/api/v1/projects" || path=="/api/v1/projects/open" || path=="/api/v1/projects/close" ||
             path=="/api/v1/tasks" || path.startsWith("/api/v1/mcp/"))) ||
            (method=="PUT" && (path=="/api/v1/agents" || path=="/api/v1/credentials/deepseek" ||
             (dashboardLocal && (path=="/api/v1/web/credential" || path=="/api/v1/web/budget" || path=="/api/v1/web/options" ||
                                 path=="/api/v1/web/flow" || path=="/api/v1/web/schedules" ||
                                 path=="/api/v1/web/decisions" || path=="/api/v1/web/decisions/agents")))) ||
            (method=="POST" && dashboardLocal && (path=="/api/v1/web/flow/approve" || path=="/api/v1/web/flow/revise" ||
             path=="/api/v1/web/schedules/run" || path=="/api/v1/web/schedules/delete" || path=="/api/v1/web/decisions/test" ||
             path=="/api/v1/web/addons/preview" || path=="/api/v1/web/addons/run" || path=="/api/v1/web/addons/stop" ||
             path=="/api/v1/web/project/reset/preview" || path=="/api/v1/web/project/reset" ||
             (path.startsWith("/api/v1/web/flow/nodes/") && path.endsWith("/answer"))));
        const auto lengthHeader=headers.value("content-length","0");
        bool validLength=false;
        const auto length=lengthHeader.toULongLong(&validLength);
        const auto bodyBytes=buffer.size()-end-4;
        if(headers.contains("transfer-encoding") || !validLength || lengthHeader!=QByteArray::number(length) ||
           (!acceptsBody && length!=0) || qulonglong(bodyBytes)>length){
            reject(*socket,{400,"Bad Request"},"Invalid request framing or unexpected body.");
            return;
        }
        if(length>maxBodyBytes){
            reject(*socket,{413,"Content Too Large"},"The JSON body exceeds 65536 bytes.");
            return;
        }
        if(acceptsBody && headers.value("content-type").split(';').first().trimmed().toLower()!="application/json"){
            reject(*socket,{415,"Unsupported Media Type"},"Use Content-Type: application/json.");
            return;
        }
        if(qulonglong(bodyBytes)<length){
            handled=false;
            deadline->start(int(qMax<qint64>(1,5000-accepted.elapsed())));   // the rest of the body within the 5 s
            return;
        }
        const auto send=[socket](const Status &status,const QJsonObject &data){reply(*socket,status,data);};
        const auto body=buffer.mid(end+4);
        if(mcpRequest){
            handleScopedRequest(method,path,body,send);
            return;
        }
        const bool projectOpen=project.apiProjectReady && project.db.isOpen() && project.isEnabled();
        const bool loopback=socket->localAddress().isLoopback() && socket->peerAddress().isLoopback();
        if(dashboardLocal && path.startsWith("/api/v1/web/")){
            if(!projectOpen){reject(*socket,{409,"Conflict"},"Apri un progetto.");return;}
            if(method=="GET" && path=="/api/v1/web/progress"){
                QString document,error;
                if(!project.loadProjectProgress(document,error)){reject(*socket,{500,"Error"},error);return;}
                const int history=document.indexOf("\n\n## Aggiornamenti\n");
                send({200,"OK"},{{"state",document.left(history).section("## Stato attuale\n\n",1)},
                    {"history",document.mid(history+QString("\n\n## Aggiornamenti\n").size()).right(32000)}});
                return;
            }
            // Dashboard view of every task in the project, including tasks queued from the Manager window.
            if(method=="GET" && path=="/api/v1/web/tasks"){
                QSqlQuery rows(project.db);
                if(!project.sql("SELECT jobs.id,jobs.state,api_test_runs.task_id IS NOT NULL,"
                                "(SELECT MIN(utc) FROM task_events WHERE task_id=jobs.id),jobs.actor,"
                                "(SELECT COALESCE(SUM(used),0) FROM runs WHERE task_id=jobs.id),"
                                "(SELECT MAX(elapsed_ms) FROM task_events WHERE task_id=jobs.id),"
                                "COALESCE((SELECT json_extract(details_json,'$.name') FROM task_events "
                                "WHERE task_id=jobs.id AND type='recurring.started' LIMIT 1),"
                                "(SELECT title FROM job_titles WHERE task_id=jobs.id),'') "
                                "FROM jobs LEFT JOIN api_test_runs ON api_test_runs.task_id=jobs.id "
                                "ORDER BY jobs.rowid DESC LIMIT 50",{},&rows)){
                    reject(*socket,{500,"Error"},"Elenco dei task non disponibile.");return;
                }
                QJsonArray tasks;
                while(rows.next()){
                    const QString id=rows.value(0).toString();
                    const auto worker=project.active.value(id);
                    tasks.append(QJsonObject{{"id",id},{"origin",rows.value(2).toBool()?"api":"manager"},
                        {"started_utc",rows.value(3).toString()},{"role",rows.value(4).toString()},
                        {"tokens",rows.value(5).toLongLong()},{"elapsed_ms",rows.value(6).toLongLong()},
                        {"title",rows.value(7).toString()},
                        {"state",worker && worker->pausedRequest?"paused":project.displayTaskState(rows.value(1).toString()).toLower()}});
                }
                send({200,"OK"},{{"tasks",tasks}});
                return;
            }
            if(method=="POST" && path.startsWith("/api/v1/web/tasks/") && path.endsWith("/resume")){
                const QString id=QString::fromLatin1(path.mid(sizeof("/api/v1/web/tasks/")-1).chopped(sizeof("/resume")-1));
                const QUuid uuid(id);
                if(uuid.isNull() || uuid.toString(QUuid::WithoutBraces)!=id){reject(*socket,{404,"Not Found"},"Task non trovato.");return;}
                if(project.documentImport){reject(*socket,{409,"Conflict"},"Attendi la fine dell'importazione dei documenti.");return;}
                if(!project.resumeJobById(id)){reject(*socket,{409,"Conflict"},"Si possono riprendere solo i task interrotti.");return;}
                send({202,"Accepted"},{{"id",id}});
                return;
            }
            if(method=="GET" && path.startsWith("/api/v1/web/tasks/") && path.endsWith("/assignment")){
                // The assignment a task was started with, read from its protected snapshot, so the dashboard can show it
                // and start it again. Fetched once when a task is opened, not on every refresh.
                const QString id=QString::fromLatin1(path.mid(sizeof("/api/v1/web/tasks/")-1).chopped(sizeof("/assignment")-1));
                const QUuid uuid(id);
                QSqlQuery row(project.db);
                if(uuid.isNull() || uuid.toString(QUuid::WithoutBraces)!=id ||
                   !project.sql("SELECT actor FROM jobs WHERE id=?",{id},&row) || !row.next()){
                    reject(*socket,{404,"Not Found"},"Task non trovato nel progetto attivo.");return;
                }
                const QString role=row.value(0).toString();
                row.finish();
                QString text;
                if(!project.storeJob(id,text,false)){reject(*socket,{404,"Not Found"},"Istantanea del task non disponibile.");return;}
                const auto snapshot=QJsonDocument::fromJson(text.toUtf8()).object();
                QJsonObject out{{"id",id},{"role",role},{"source","api"}};
                QString assignment=snapshot.value("apiAssignment").toString();
                if(assignment.isEmpty() && role=="AgentMaster"){
                    // Tasks started from the Manager window carry the assignment in AgentMaster's Markdown.
                    const QString master=snapshot.value("profiles").toObject().value("AgentMaster").toObject().value("md").toString();
                    static const QRegularExpression section(R"((?m)^## Project assignment[ \t]*\r?$([\s\S]*?)(?=^#{1,2}[ \t]|\z))");
                    assignment=section.match(master).captured(1).trimmed();
                    out["source"]="master";
                }
                out["markdown"]=assignment;
                for(const auto check:snapshot.value("apiChecks").toArray())
                    if(check.toObject().value("type")=="summary_equals")out["expected"]=check.toObject().value("expected").toString();
                if(snapshot.contains("apiAssignment")){
                    const QString routing=snapshot.value("decisionConfiguration").toObject().value("mode").toString();
                    if(routing=="off" || routing=="route")out["routing_mode"]=routing;
                }
                send({200,"OK"},out);
                return;
            }
            if(method=="GET" && path.startsWith("/api/v1/web/tasks/")){
                const QString id=QString::fromLatin1(path.mid(sizeof("/api/v1/web/tasks/")-1));
                const QUuid uuid(id);
                if(uuid.isNull() || uuid.toString(QUuid::WithoutBraces)!=id){reject(*socket,{404,"Not Found"},"Task non trovato.");return;}
                QJsonObject task;
                if(!project.apiTaskStatus(id,task,true)){reject(*socket,{500,"Error"},"Stato del task non disponibile.");return;}
                if(task.isEmpty()){reject(*socket,{404,"Not Found"},"Task non trovato nel progetto attivo.");return;}
                QSqlQuery rows(project.db);
                if(!project.sql("SELECT seq,elapsed_ms,type,actor,details_json FROM task_events WHERE task_id=? "
                                "ORDER BY seq DESC LIMIT 300",{id},&rows)){
                    reject(*socket,{500,"Error"},"Eventi del task non disponibili.");return;
                }
                QJsonArray events;
                while(rows.next()){
                    const auto detail=QJsonDocument::fromJson(rows.value(4).toByteArray()).object();
                    QJsonObject shown;
                    for(const auto key:{"action","file","recipient","model","ok","reason","attempt","executed","deferred",
                                        "duration_ms","total_tokens","output_tokens","cached_input_tokens","finish_reason",
                                        "summary","stage","fallback","toolName"})
                        if(detail.contains(key))shown[key]=detail.value(key).isString()?
                            QJsonValue(detail.value(key).toString().left(300)):detail.value(key);
                    events.prepend(QJsonObject{{"seq",rows.value(0).toLongLong()},{"elapsed_ms",rows.value(1).toLongLong()},
                        {"type",rows.value(2).toString()},{"actor",rows.value(3).toString()},{"detail",shown}});
                }
                task["events"]=events;
                // Model requests of this task by agent and model, and the task's own token budget.
                if(!project.sql("SELECT agent,provider,model,COUNT(*),COALESCE(SUM(used),0) FROM runs WHERE task_id=? "
                                "GROUP BY agent,provider,model ORDER BY SUM(used) DESC",{id},&rows)){
                    reject(*socket,{500,"Error"},"Consumi del task non disponibili.");return;
                }
                QJsonArray usage;
                while(rows.next())usage.append(QJsonObject{{"agent",rows.value(0).toString()},
                    {"provider",project.displayProvider(rows.value(1).toString())},{"model",rows.value(2).toString()},
                    {"requests",rows.value(3).toLongLong()},{"tokens",rows.value(4).toLongLong()}});
                task["usage"]=usage;
                if(!project.sql("SELECT budget FROM job_budgets WHERE task_id=?",{id},&rows)){
                    reject(*socket,{500,"Error"},"Budget del task non disponibile.");return;
                }
                if(rows.next())task["token_budget"]=rows.value(0).toLongLong();
                QSqlQuery role(project.db);
                if(project.sql("SELECT state,actor FROM jobs WHERE id=?",{id},&role) && role.next()){
                    task["resumable"]=role.value(0).toString()=="interrotto";
                    task["role"]=role.value(1).toString();
                }
                send({200,"OK"},task);
                return;
            }
            if(method=="GET" && path=="/api/v1/web/overview"){
                QJsonObject out;
                QSqlQuery rows(project.db);
                QJsonObject states;
                if(!project.sql("SELECT state,COUNT(*) FROM jobs GROUP BY state",{},&rows)){
                    reject(*socket,{500,"Error"},"Riepilogo dei task non disponibile.");return;
                }
                while(rows.next())states[project.displayTaskState(rows.value(0).toString()).toLower()]=rows.value(1).toLongLong();
                int paused=0;
                for(const auto *worker:std::as_const(project.active))if(worker && worker->pausedRequest)++paused;
                out["tasks"]=QJsonObject{{"by_state",states},{"active",int(project.active.size())},{"paused",paused},
                    {"slots",project.slotLimit->value()}};
                QJsonArray providers,agents;
                if(!project.sql("SELECT provider,COUNT(*),COALESCE(SUM(used),0),SUM(CASE WHEN used IS NULL THEN 1 ELSE 0 END) "
                                "FROM runs GROUP BY provider ORDER BY SUM(used) DESC",{},&rows)){
                    reject(*socket,{500,"Error"},"Consumi non disponibili.");return;
                }
                while(rows.next())providers.append(QJsonObject{{"provider",project.displayProvider(rows.value(0).toString())},
                    {"local",rows.value(0).toString()=="Locale"},{"requests",rows.value(1).toLongLong()},
                    {"tokens",rows.value(2).toLongLong()},{"without_usage",rows.value(3).toLongLong()}});
                if(!project.sql("SELECT agent,COUNT(*),COALESCE(SUM(used),0),"
                                "COALESCE(SUM(CASE WHEN provider!='Locale' THEN used END),0) "
                                "FROM runs GROUP BY agent ORDER BY SUM(used) DESC",{},&rows)){
                    reject(*socket,{500,"Error"},"Consumi per agente non disponibili.");return;
                }
                while(rows.next())agents.append(QJsonObject{{"agent",rows.value(0).toString()},{"requests",rows.value(1).toLongLong()},
                    {"tokens",rows.value(2).toLongLong()},{"cloud_tokens",rows.value(3).toLongLong()}});
                out["usage"]=QJsonObject{{"providers",providers},{"agents",agents}};
                if(!project.sql("SELECT COALESCE((SELECT ceiling FROM project_token_limit WHERE id=1),0),"
                                "(SELECT COALESCE(SUM(used),0) FROM runs WHERE provider!='Locale')",{},&rows) || !rows.next()){
                    reject(*socket,{500,"Error"},"Budget non disponibile.");return;
                }
                out["budget"]=QJsonObject{{"ceiling",rows.value(0).toLongLong()},{"cloud_used",rows.value(1).toLongLong()},
                    {"task_budget",project.budget->value()}};
                // Provider figures the Manager already polls: DeepSeek balance, OpenAI usage and costs, rate-limit headroom.
                QJsonArray credit;
                for(auto it=project.providerTokenStatus.constBegin();it!=project.providerTokenStatus.constEnd();++it){
                    const QString text=it.value();
                    const auto split=text.indexOf(" · ");
                    credit.append(QJsonObject{{"label",it.key()},{"value",split<0?text:text.mid(split+3)}});
                }
                out["credit"]=credit;
                const auto decision=project.decisionConfiguration();
                out["services"]=QJsonObject{
                    {"local_model",QJsonObject{{"running",project.localModelState==ProjectPanel::LocalModel::Ready},
                                               {"loading",project.localModelPending()},
                                               {"status",project.localModelText()},
                                               {"port",project.port->value()}}},
                    {"decision_model",QJsonObject{{"mode",decision.value("mode")},{"port",decision.value("port")},
                                                  {"running",project.decisionServer && project.decisionServer->state()==QProcess::Running}}},
                    {"document_import",bool(project.documentImport)},
                    {"documents_status",project.projectDocumentsStatus->text()},
                    {"local_only",project.localOnly->isChecked()}};
                send({200,"OK"},out);
                return;
            }
            if(method=="GET" && path=="/api/v1/web/options"){
                send({200,"OK"},webOptions());
                return;
            }
            if(method=="POST" && path=="/api/v1/web/documents/index"){
                if(project.documentImport || !project.active.isEmpty()){
                    reject(*socket,{409,"Conflict"},"Attendi la fine dei task e delle importazioni in corso.");return;
                }
                project.readProjectDocuments();
                send({200,"OK"},{{"status",project.projectDocumentsStatus->text()}});
                return;
            }
            if(method=="GET" && path=="/api/v1/web/settings"){
                QJsonObject keys;
                for(const QString provider: {QString("OpenAI"),QString("DeepSeek"),QString("Claude")}){
                    QJsonObject record;
                    if(!project.credentials(provider,record)){reject(*socket,{500,"Error"},"Archivio credenziali illeggibile.");return;}
                    keys[provider]=!record.value("key").toString().trimmed().isEmpty();
                }
                QSqlQuery q(project.db);
                if(!q.exec("SELECT COALESCE((SELECT ceiling FROM project_token_limit WHERE id=1),0),"
                           "(SELECT COALESCE(SUM(used),0) FROM runs WHERE provider!='Locale')") || !q.next()){
                    reject(*socket,{500,"Error"},"Budget non disponibile.");return;
                }
                send({200,"OK"},{{"credentials",keys},{"ceiling",q.value(0).toLongLong()},{"used",q.value(1).toLongLong()}});
                return;
            }
            // The project flow (docs/FlowChartAgent_Progetto.md, section 9): definition and node states, revisions,
            // approval, the user's answers, a revision asked for the next task and the user's own definition.
            const QByteArray route=path.indexOf('?')<0?path:path.left(path.indexOf('?'));
            if(method=="GET" && route=="/api/v1/web/flow"){send({200,"OK"},project.flowOverview());return;}
            if(method=="GET" && route=="/api/v1/web/flow/revisions"){send({200,"OK"},{{"revisions",project.flowRevisionList()}});return;}
            if(method=="GET" && route=="/api/v1/web/addons"){
                send({200,"OK"},{{"addons",WebAddons::list(QFileInfo(project.db.databaseName()).absolutePath())}});return;
            }
            if(method=="GET" && route=="/api/v1/web/addons/data"){
                const QUrlQuery query(QString::fromUtf8(path.mid(route.size()+1)));
                QJsonObject out;
                QString error;
                if(!WebAddons::data(QFileInfo(project.db.databaseName()).absolutePath(),
                                    query.queryItemValue("name",QUrl::FullyDecoded),out,error)){
                    reject(*socket,{404,"Not Found"},error);return;
                }
                send({200,"OK"},out);return;
            }
            if(method=="GET" && route=="/api/v1/web/addons/runs"){
                const QUrlQuery query(QString::fromUtf8(path.mid(route.size()+1)));
                send({200,"OK"},{{"runs",project.addonRuns(query.queryItemValue("name",QUrl::FullyDecoded))}});return;
            }
            if(method=="GET" && route=="/api/v1/web/schedules"){
                send({200,"OK"},{{"schedules",project.recurringTaskList()},{"minimum_minutes",Recurring::minimumMinutes}});return;
            }
            if(method=="GET" && route=="/api/v1/web/decisions"){send({200,"OK"},project.decisionProfilesOverview());return;}
            const auto data=QJsonDocument::fromJson(body).object();
            const bool sameProject=data.value("project").toString()==QFileInfo(QFileInfo(project.db.databaseName()).absolutePath()).fileName();
            if(route.startsWith("/api/v1/web/flow") && (method=="POST" || method=="PUT")){
                if(!sameProject){reject(*socket,{409,"Conflict"},"Il progetto indicato non è quello aperto.");return;}
                QString error;
                if(method=="POST" && route=="/api/v1/web/flow/approve"){
                    if(!project.flowApprove(data.value("revision").toInt(-1),error)){reject(*socket,{409,"Conflict"},error);return;}
                    send({200,"OK"},project.flowOverview());return;
                }
                if(method=="POST" && route=="/api/v1/web/flow/revise"){
                    if(!project.flowRequestRevision(data.value("reason").toString(),error)){reject(*socket,{409,"Conflict"},error);return;}
                    send({200,"OK"},project.flowOverview());return;
                }
                static const QRegularExpression answerPath(R"(\A/api/v1/web/flow/nodes/([A-Za-z0-9_.-]{1,80})/answer\z)");
                const auto answer=answerPath.match(QString::fromLatin1(route));
                if(method=="POST" && answer.hasMatch()){
                    if(!data.value("approved").isBool()){reject(*socket,{400,"Bad Request"},"Indica approved: true o false.");return;}
                    if(!project.flowAnswer(answer.captured(1),data.value("approved").toBool(),data.value("comment").toString(),error)){
                        reject(*socket,{409,"Conflict"},error);return;
                    }
                    send({200,"OK"},project.flowOverview());return;
                }
                if(method=="PUT" && route=="/api/v1/web/flow"){
                    if(!project.active.isEmpty()){reject(*socket,{409,"Conflict"},"Attendi la fine del task in corso prima di modificare il flusso.");return;}
                    if(!data.value("flow").isObject()){reject(*socket,{400,"Bad Request"},"Manca il flusso (oggetto JSON).");return;}
                    QStringList issues;
                    QJsonObject saved;
                    if(!project.flowReplace(data.value("flow").toObject(),error,issues,saved)){
                        send({422,"Unprocessable Content"},{{"error",error},{"issues",QJsonArray::fromStringList(issues)}});return;
                    }
                    send({200,"OK"},saved);return;
                }
            }
            // Recurring tasks (RecurringTasks.cpp): create or update, start one run now, delete.
            if(route.startsWith("/api/v1/web/schedules") && (method=="POST" || method=="PUT")){
                if(!sameProject){reject(*socket,{409,"Conflict"},"Il progetto indicato non è quello aperto.");return;}
                QString error;
                if(method=="PUT" && route=="/api/v1/web/schedules"){
                    QJsonObject saved;
                    if(!project.saveRecurringTask(data,saved,error)){reject(*socket,{400,"Bad Request"},error);return;}
                    send({200,"OK"},saved);return;
                }
                const QString id=data.value("id").toString();
                if(method=="POST" && route=="/api/v1/web/schedules/run"){
                    QString task;
                    if(!project.startRecurringTask(id,true,error,&task)){reject(*socket,{409,"Conflict"},error);return;}
                    send({202,"Accepted"},{{"task_id",task},{"task_url","/api/v1/tasks/"+task}});return;
                }
                if(method=="POST" && route=="/api/v1/web/schedules/delete"){
                    if(!project.deleteRecurringTask(id)){reject(*socket,{404,"Not Found"},"Task ciclico non trovato.");return;}
                    send({200,"OK"},{{"deleted",true}});return;
                }
            }
            // Long runs of web add-ons (AddonRuns.cpp): what an action would run, start it after the user's confirmation, stop it.
            if(route.startsWith("/api/v1/web/addons/") && method=="POST"){
                if(!sameProject){reject(*socket,{409,"Conflict"},"Il progetto indicato non è quello aperto.");return;}
                QString error;
                const QString name=data.value("name").toString();
                if(route=="/api/v1/web/addons/preview"){
                    QJsonObject plan;
                    if(!project.prepareAddonRun(name,data.value("action").toString(),data.value("options").toObject(),plan,error)){
                        reject(*socket,{400,"Bad Request"},error);return;
                    }
                    send({200,"OK"},plan);return;
                }
                if(route=="/api/v1/web/addons/run"){
                    QJsonObject run;
                    if(!project.startAddonRun(name,data.value("action").toString(),data.value("options").toObject(),run,error)){
                        reject(*socket,{409,"Conflict"},error);return;
                    }
                    send({202,"Accepted"},run);return;
                }
                if(route=="/api/v1/web/addons/stop"){
                    if(!project.stopAddonRun(name,error)){reject(*socket,{409,"Conflict"},error);return;}
                    send({200,"OK"},{{"stopping",true}});return;
                }
            }
            // Project reset (ProjectReset.cpp): what a reset would delete and keep, then the reset itself. The dashboard asks
            // the user to type the project name, sent as "confirm"; without it nothing is deleted. Not offered to MCP clients.
            if(route.startsWith("/api/v1/web/project/reset") && method=="POST"){
                if(!sameProject){reject(*socket,{409,"Conflict"},"Il progetto indicato non è quello aperto.");return;}
                QString error;
                const bool wiki=data.value("wiki").toBool();
                if(route=="/api/v1/web/project/reset/preview"){
                    QJsonObject plan;
                    if(!project.projectResetPlan(wiki,plan,error)){reject(*socket,{500,"Error"},error);return;}
                    send({200,"OK"},plan);return;
                }
                if(route=="/api/v1/web/project/reset"){
                    if(data.value("confirm").toString()!=data.value("project").toString()){
                        reject(*socket,{400,"Bad Request"},"Per confermare il reset scrivi il nome del progetto in confirm.");return;
                    }
                    QJsonObject report;
                    if(!project.resetProject(wiki,report,error)){
                        if(report.isEmpty()){reject(*socket,{409,"Conflict"},error);return;}
                        report["error"]=error;
                        send({500,"Error"},report);return;
                    }
                    send({200,"OK"},report);return;
                }
            }
            // Decision profiles (DecisionProfilesPage.cpp): save, enable decide for an agent, test a profile with a sample input.
            if(route.startsWith("/api/v1/web/decisions") && (method=="POST" || method=="PUT")){
                if(!sameProject){reject(*socket,{409,"Conflict"},"Il progetto indicato non è quello aperto.");return;}
                QString error;
                if(method=="PUT" && route=="/api/v1/web/decisions"){
                    if(!data.value("profiles").isArray()){reject(*socket,{400,"Bad Request"},"Manca la lista profiles.");return;}
                    if(!project.saveDecisionProfiles(data.value("profiles").toArray(),error)){reject(*socket,{400,"Bad Request"},error);return;}
                    send({200,"OK"},project.decisionProfilesOverview());return;
                }
                if(method=="PUT" && route=="/api/v1/web/decisions/agents"){
                    if(!data.value("enabled").isBool()){reject(*socket,{400,"Bad Request"},"Indica enabled: true o false.");return;}
                    if(!project.setDecideEnabled(data.value("agent").toString(),data.value("enabled").toBool(),error)){
                        reject(*socket,{400,"Bad Request"},error);return;
                    }
                    send({200,"OK"},project.decisionProfilesOverview());return;
                }
                if(method=="POST" && route=="/api/v1/web/decisions/test"){
                    const QPointer<QTcpSocket> client(socket);
                    project.testDecisionProfile(data.value("profile").toObject(),data.value("input").toObject(),socket,
                        [client](const QString &text,const QString &failure){
                            if(!client)return;
                            if(!failure.isEmpty())reject(*client,{422,"Unprocessable Content"},failure);
                            else reply(*client,{200,"OK"},{{"report",text}});
                        });
                    return;
                }
            }
            if(method=="PUT" && sameProject){
                if(path=="/api/v1/web/options"){
                    QString error;
                    if(!applyWebOptions(data.value("options").toObject(),error)){reject(*socket,{409,"Conflict"},error);return;}
                    send({200,"OK"},webOptions());return;
                }
                if(path=="/api/v1/web/budget"){
                    const qint64 limit=data.value("ceiling").toInteger(-1);
                    if(limit<0 || limit>9007199254740991LL){reject(*socket,{400,"Bad Request"},"Limite token non valido.");return;}
                    if(!project.sql("INSERT OR REPLACE INTO project_token_limit VALUES(1,?)",{limit})){reject(*socket,{500,"Error"},"Salvataggio fallito.");return;}
                    send({200,"OK"},{{"ceiling",limit}});return;
                }
                if(path=="/api/v1/web/credential"){
                    const QString provider=data.value("provider").toString(),key=data.value("key").toString().trimmed();
                    if((provider!="OpenAI" && provider!="DeepSeek" && provider!="Claude") || key.isEmpty() || key.size()>1024 ||
                        key.contains(QRegularExpression("[\\s\\p{Cc}]"))){reject(*socket,{400,"Bad Request"},"Provider o chiave non validi.");return;}
                    QJsonObject record;
                    if(!project.credentials(provider,record)){reject(*socket,{500,"Error"},"Lettura credenziali fallita.");return;}
                    record["key"]=key;
                    if(!project.credentials(provider,record,true)){reject(*socket,{500,"Error"},"Salvataggio credenziale fallito.");return;}
                    project.scheduleTokenStatus();send({200,"OK"},{{"configured",true}});return;
                }
            }
            reject(*socket,{409,"Conflict"},"Operazione non disponibile per il progetto attivo.");return;
        }
        if(dashboardLocal && method=="GET" && path=="/api/v1/projects"){
            QJsonArray folders;
            const QDir root(QCoreApplication::applicationDirPath()+"/Progetti");
            const auto collect=[&](const QDir &dir,bool experiment){
                if(!realDirectory(QFileInfo(dir.absolutePath())))return;
                for(const auto &folder:dir.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name)){
                    const QFileInfo database(QDir(folder.absoluteFilePath()).filePath("AgentSwarmManager.sqlite"));
                    if(realDirectory(folder) && database.isFile() && !database.isSymLink())
                        folders.append(QJsonObject{{"name",folder.fileName()},{"experiment",experiment}});
                }
            };
            collect(root,false);
            collect(QDir(root.filePath(managerMcpProjectsFolder)),true);
            send({200,"OK"},{{"projects",folders}});
            return;
        }
        if(handleTestingRequest(method,path,body,projectOpen,false,loopback,send))return;
        if(method=="GET" && path=="/api/v1/status"){
            const QString folder=projectOpen?QFileInfo(project.db.databaseName()).absolutePath():QString();
            reply(*socket,{200,"OK"},{{"project_open",projectOpen},{"project",folder},
                                      {"project_name",projectOpen?QFileInfo(folder).fileName():QString()},
                                      {"active_tasks",int(project.active.size())},{"document_import_active",bool(project.documentImport)}});
        }else if(method=="POST" && path=="/api/v1/ocr/run"){
            if(!projectOpen || project.documentImport){
                reject(*socket,{409,"Conflict"},projectOpen?"Document conversion or OCR already running.":"Open a project in Manager.");
                return;
            }
            const QString id=QUuid::createUuid().toString(QUuid::Id128);
            project.apiOcrRun={{"id",id},{"state","running"},{"status_url","/api/v1/ocr/runs/"+id}};
            project.startDocumentImport(true,project.loadOcrSettings(),{},[panel=&project](bool ok,QString result){
                panel->apiOcrRun["state"]=ok?"completed":"failed";
                panel->apiOcrRun["result"]=result;
            });
            const Status status=project.apiOcrRun["state"]=="failed"?Status{422,"Unprocessable Content"}:Status{202,"Accepted"};
            reply(*socket,status,project.apiOcrRun);
        }else if(method=="GET" && path.startsWith("/api/v1/ocr/runs/") && projectOpen &&
                 !project.apiOcrRun.isEmpty() && path==project.apiOcrRun["status_url"].toString().toLatin1()){
            reply(*socket,{200,"OK"},project.apiOcrRun);
        }else{
            reject(*socket,{404,"Not Found"},"Unknown API operation or OCR run.");
        }
    };
    connect(socket,&QTcpSocket::readyRead,socket,read);
    if(socket->bytesAvailable())QMetaObject::invokeMethod(socket,"readyRead",Qt::QueuedConnection);
}

// The dashboard edits the same widgets as the Manager window, then saves them through ProjectPanel::save(),
// so the window, the database and the next queued task all see one set of values.
QJsonObject ManagerApi::webOptions() const{
    const auto spin=[](const QSpinBox *box){
        return QJsonObject{{"value",box->value()},{"min",box->minimum()},{"max",box->maximum()}};
    };
    return {{"coder",project.enableCoder->isChecked()},{"inspector",project.enableInspector->isChecked()},
            {"pause_requests",project.pauseManagerRequests->isChecked()},{"local_only",project.localOnly->isChecked()},
            {"condenser",project.useCondenser->isChecked()},{"markdown_memory",project.useMarkdownMemory->isChecked()},
            {"flow",project.useFlow->isChecked()},{"flow_approval",project.useFlowApproval->isChecked()},
            {"task_budget",spin(project.budget)},{"review_threshold",spin(project.reviewThreshold)},
            {"review_limit",spin(project.reviewLimit)},{"master_limit",spin(project.masterLimit)},
            {"slots",spin(project.slotLimit)}};
}

bool ManagerApi::applyWebOptions(const QJsonObject &options,QString &error){
    if(options.isEmpty()){error="Nessuna impostazione ricevuta.";return false;}
    if(project.md->document()->isModified()){
        error="Il Markdown dell'agente ha modifiche non salvate nella finestra del Manager: salvale o annullale prima.";
        return false;
    }
    const QHash<QString,QCheckBox*> checks{{"coder",project.enableCoder},{"inspector",project.enableInspector},
        {"pause_requests",project.pauseManagerRequests},{"local_only",project.localOnly},{"condenser",project.useCondenser},
        {"markdown_memory",project.useMarkdownMemory},{"flow",project.useFlow},{"flow_approval",project.useFlowApproval}};
    const QHash<QString,QSpinBox*> spins{{"task_budget",project.budget},{"review_threshold",project.reviewThreshold},
        {"review_limit",project.reviewLimit},{"master_limit",project.masterLimit},{"slots",project.slotLimit}};
    // Validate everything first, then apply: a rejected request changes nothing.
    for(auto it=options.constBegin();it!=options.constEnd();++it){
        if(checks.contains(it.key())){
            if(!it.value().isBool()){error="Valore non valido per "+it.key()+".";return false;}
        }else if(auto *box=spins.value(it.key())){
            const qint64 value=it.value().toInteger(std::numeric_limits<qint64>::min());
            if(!it.value().isDouble() || value<box->minimum() || value>box->maximum()){
                error=QString("%1 deve essere tra %2 e %3.").arg(it.key()).arg(box->minimum()).arg(box->maximum());
                return false;
            }
        }else{error="Impostazione sconosciuta: "+it.key()+".";return false;}
    }
    for(auto it=options.constBegin();it!=options.constEnd();++it){
        if(auto *box=checks.value(it.key()))box->setChecked(it.value().toBool());
        else spins.value(it.key())->setValue(int(it.value().toInteger()));
    }
    if(!project.save()){error="Salvataggio delle impostazioni non riuscito: controlla il log del Manager.";return false;}
    project.followLocalModel();
    return true;
}

void ManagerApi::handleScopedRequest(const QByteArray &method,const QByteArray &path,const QByteArray &body,
                                     const RequestReply &send){
    static const QRegularExpression taskPath(R"(\A/api/v1/tasks/[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}\z)");
    const auto validTaskPath=[&](const QByteArray &value){return taskPath.match(QString::fromLatin1(value)).hasMatch();};
    const bool create=method=="POST" && path==managerMcpCreatePath;
    const bool config=method=="POST" && path.startsWith("/api/v1/mcp/") && !create;
    const bool allowed=create || config || (method=="POST" && path=="/api/v1/tasks") || (method=="GET" && validTaskPath(path)) ||
        (method=="POST" && path.endsWith("/cancel") && validTaskPath(path.chopped(7)));
    if(!allowed){
        send({403,"Forbidden"},{{"error","Only experiment creation, configuration and test tasks are allowed."}});
        return;
    }
    const bool projectOpen=project.apiProjectReady && project.db.isOpen() && project.isEnabled();
    const QDir projects(QCoreApplication::applicationDirPath()+"/Progetti");
    const QString current=QFileInfo(project.db.databaseName()).absolutePath();
    if(!create && (!projectOpen || !isMcpProject(current,projects))){
        send({409,"Conflict"},{{"error",QString("Call create_project or open %1 in Manager first.").arg(managerMcpProject)}});
        return;
    }
    if(config){handleMcpConfigRequest(path,body,send);return;}
    handleTestingRequest(method,path,body,projectOpen,true,false,send);
}

QJsonObject ManagerApi::executeQueuedCommand(const QString &id,const QJsonObject &request){
    if(request.size()!=2 || !request.value("command").isString() || !request.value("args").isObject())
        return {{"status",400},{"error","Supply command and args."}};
    const auto command=request.value("command").toString();
    auto args=request.value("args").toObject();
    QByteArray method="POST",path,body;
    if(command=="create_project"){
        path=managerMcpCreatePath;
    }else if(command=="submit_task"){
        if(args.contains("request_id") && args.value("request_id").toString()!=id)
            return {{"status",400},{"error","The submission request_id must match the command filename."}};
        args["request_id"]=id;
        path="/api/v1/tasks";
    }else if(command=="get_status" || command=="get_result" || command=="cancel_task"){
        const auto task=args.value("task_id").toString();
        const QUuid uuid(task);
        if(args.size()!=1 || uuid.isNull() || uuid.toString(QUuid::WithoutBraces)!=task)
            return {{"status",400},{"error","Supply the task_id returned by submit_task."}};
        path="/api/v1/tasks/"+task.toLatin1();
        if(command=="cancel_task")path+="/cancel";
        else method="GET";
        args={};
    }else return {{"status",403},{"error","Unknown or unauthorized command."}};
    if(!args.isEmpty())body=QJsonDocument(args).toJson(QJsonDocument::Compact);
    QJsonObject result;
    handleScopedRequest(method,path,body,[&result](const Status &status,const QJsonObject &data){
        result=data;
        result["status"]=status.first;
    });
    return result;
}

// Project operations and task operations share the active project. Submission idempotency is scoped to the project's database.
bool ManagerApi::handleTestingRequest(const QByteArray &method,const QByteArray &path,
                                      const QByteArray &body,bool projectOpen,bool mcpRequest,bool loopback,
                                      const RequestReply &send){
    const bool experiment=method=="POST" && path==managerMcpCreatePath;
    const bool create=method=="POST" && (path=="/api/v1/projects" || experiment);
    const bool open=method=="POST" && path=="/api/v1/projects/open";
    const bool close=method=="POST" && path=="/api/v1/projects/close";
    const bool submit=method=="POST" && path=="/api/v1/tasks";
    const bool list=method=="GET" && path=="/api/v1/tasks";
    const bool agentList=method=="GET" && path=="/api/v1/agents";
    const bool agentUpdate=method=="PUT" && path=="/api/v1/agents";
    const bool credentialUpdate=method=="PUT" && path=="/api/v1/credentials/deepseek";
    const bool taskRoute=path.startsWith("/api/v1/tasks/");
    if(!create && !open && !close && !submit && !list && !taskRoute && !agentList && !agentUpdate && !credentialUpdate)return false;
    const auto fail=[&send](const Status &status,const QString &message){
        send(status,{{"error",message}});
        return true;
    };
    const Status invalid{400,"Bad Request"},missing{404,"Not Found"},conflict{409,"Conflict"},
        internal{500,"Internal Server Error"};
    QJsonObject input;
    if(create || open || close || submit || agentUpdate || credentialUpdate){
        const auto json=QJsonDocument::fromJson(body);
        if(!json.isObject())return fail(invalid,"Send a JSON object.");
        input=json.object();
    }

    if(create || open || close){
        static const QRegularExpression projectName(R"(\A[A-Za-z0-9][A-Za-z0-9_-]{0,79}\z)");
        const QString name=input["name"].toString();
        if(input.size()!=1 || !(experiment?validMcpProjectName(name):projectName.match(name).hasMatch()))
            return fail(invalid,"Use a project name of up to 80 letters, digits, underscores or hyphens.");
        if(close && (!projectOpen || QFileInfo(QFileInfo(project.db.databaseName()).absolutePath()).fileName()
                     .compare(name,Qt::CaseInsensitive)!=0))
            return fail(conflict,"The requested project is not the active project.");
        if(!project.active.isEmpty() || project.documentImport || project.busy || project.md->document()->isModified())
            return fail(conflict,"Finish the current operation or save the Markdown editor before closing or switching projects.");
        if(projectOpen){
            QSqlQuery queued(project.db);
            if(!project.sql("SELECT 1 FROM jobs WHERE state IN ('in coda','attivo') LIMIT 1",{},&queued))
                return fail(internal,"Could not check the current project queue.");
            if(queued.next())return fail(conflict,"The current project still has queued or active tasks.");
        }
        if(close){
            project.releaseProject();
            send({200,"OK"},{{"closed",name}});
            return true;
        }
        QDir root(QCoreApplication::applicationDirPath()+"/Progetti");
        if(create && !QDir().mkpath(root.absolutePath()))return fail(internal,"Could not create the projects folder.");
        if(!realDirectory(QFileInfo(root.absolutePath())))
            return fail(missing,"The projects folder is unavailable.");
        const QDir projects(root);
        if(experiment){
            const QString current=QFileInfo(project.db.databaseName()).absolutePath();
            if(mcpRequest && projectOpen && !isMcpProject(current,projects))
                return fail(conflict,"Close the active non-MCP project in Manager before creating an experiment.");
            const QString experiments=root.filePath(managerMcpProjectsFolder);
            if(!QFileInfo::exists(experiments) && !root.mkdir(managerMcpProjectsFolder) && !QFileInfo::exists(experiments))
                return fail(internal,"Could not create the MCP experiments folder.");
            if(!realDirectory(QFileInfo(experiments)))return fail(conflict,"The MCP experiments folder is unavailable.");
            root=QDir(experiments);
        }
        const QString folder=root.filePath(name);
        const QFileInfo target(folder);
        const bool existingExperiment=experiment && target.exists();
        const bool created=create && !existingExperiment;
        if(created){
            if(target.exists() || target.isSymLink() || target.isJunction())return fail(conflict,"The project name already exists.");
            if(!root.mkdir(name))return fail(internal,"Could not create the project folder.");
        }else{
            const QFileInfo database(QDir(folder).filePath("AgentSwarmManager.sqlite"));
            if(!realDirectory(target) || !database.isFile() || database.isSymLink())
                return fail(missing,"Project not found.");
        }
        QString error;
        const bool alreadyOpen=projectOpen &&
            QDir(QFileInfo(project.db.databaseName()).absolutePath()).canonicalPath().compare(
                QDir(folder).canonicalPath(),Qt::CaseInsensitive)==0;
        if(!alreadyOpen && !project.openFolder(folder,false,&error))return fail(conflict,error);
        if(experiment && created){
            if(!project.db.transaction())return fail(internal,"Could not initialize the experiment profiles.");
            if(!project.sql("UPDATE agents SET provider='DeepSeek',model='deepseek-v4-flash' WHERE id<>'AgentManager'") ||
               !project.sql("INSERT OR REPLACE INTO agent_effort(id,effort) "
                            "SELECT id,'none' FROM agents WHERE id LIKE 'AgentCoder%'") || !project.db.commit()){
                project.db.rollback();
                return fail(internal,"Could not initialize the experiment profiles.");
            }
            project.initialPromptCache.clear();
            if(!project.current.isEmpty())project.select(project.current);
        }
        if(experiment){
            QJsonObject credential;
            bool configured=project.credentials("DeepSeek",credential) && !credential["key"].toString().trimmed().isEmpty();
            if(!configured && created){
                const QDir legacy(projects.filePath(managerMcpProject));
                const QFileInfo agents(legacy.filePath("PrivateAgents"));
                const QFileInfo source(legacy.filePath("PrivateAgents/DeepSeek.dpapi"));
                QString protectedRecord;
                if(realDirectory(QFileInfo(legacy.absolutePath())) && realDirectory(agents) &&
                   source.isFile() && !source.isSymLink() && source.size()<=maxBodyBytes &&
                   project.protectedFile("credentials/DeepSeek",source.absoluteFilePath(),protectedRecord,false)){
                    const QString key=QJsonDocument::fromJson(protectedRecord.toUtf8()).object().value("key").toString();
                    configured=!key.trimmed().isEmpty() && project.setProjectDeepSeekKey(key);
                }
            }
            configured=configured || !qgetenv("DEEPSEEK_API_KEY").trimmed().isEmpty();
            project.scheduleTokenStatus();
            send(created?Status{201,"Created"}:Status{200,"OK"},
                  {{"name",name},{"created",created},{"deepseek_configured",configured}});
            return true;
        }
        send(create?Status{201,"Created"}:Status{200,"OK"},{{"name",name},{"project",folder}});
        return true;
    }

    if(!projectOpen)return fail(conflict,"Open a project in Manager.");
    if(agentList || agentUpdate || credentialUpdate){
        if(agentUpdate || credentialUpdate){
            const QString name=QFileInfo(QFileInfo(project.db.databaseName()).absolutePath()).fileName();
            if(input.value("project").toString().compare(name,Qt::CaseInsensitive)!=0)
                return fail(conflict,"The requested project is not the active project.");
            if(!project.active.isEmpty() || project.documentImport || project.md->document()->isModified())
                return fail(conflict,"Finish the current operation or save the Markdown editor before changing project settings.");
        }
        if(credentialUpdate){
            if(!loopback)
                return fail({403,"Forbidden"},"Configure project credentials from loopback only.");
            const QString key=input.value("key").toString().trimmed();
            static const QRegularExpression format(R"(\A[A-Za-z0-9_-]{16,256}\z)");
            if(input.size()!=2 || !format.match(key).hasMatch())return fail(invalid,"Supply a project and a valid DeepSeek key.");
            if(!project.setProjectDeepSeekKey(key))return fail(internal,"Could not save the project credential.");
            project.scheduleTokenStatus();
            send({200,"OK"},{{"configured",true}});
            return true;
        }
        QSqlQuery rows(project.db);
        const auto readProfiles=[&]{
            return project.sql("SELECT agents.id,provider,model,COALESCE(effort,''),agent_cloud_output.max_tokens,agent_cloud_context.max_tokens FROM agents "
                "LEFT JOIN agent_effort USING(id) LEFT JOIN agent_cloud_output USING(id) LEFT JOIN agent_cloud_context USING(id) "
                "WHERE agents.id<>'AgentManager' ORDER BY agents.id",{},&rows);
        };
        if(!readProfiles())return fail(internal,"Could not read agent profiles.");
        auto catalog=project.catalog;
        QJsonObject plus,plusRecord;
        if(project.credentials("ChatGPT Plus",plusRecord))
            for(const auto model:plusRecord.value("models").toArray())plus.insert(model.toString(),"standard");
        catalog["ChatGPT Plus"]=plus;
        const QString localPath=QSettings("AgentSwarmManager","Locale").value("modelPath").toString();
        if(!localPath.isEmpty()){
            auto models=catalog.value("Locale").toObject();models[QFileInfo(localPath).completeBaseName()]="standard";catalog["Locale"]=models;
        }
        if(agentUpdate){
            QSet<QString> known,seen;
            QHash<QString,QStringList> savedProfiles;
            while(rows.next()){
                const auto id=rows.value(0).toString();
                known.insert(id);
                savedProfiles[id]={rows.value(1).toString(),rows.value(2).toString(),rows.value(3).toString()};
            }
            rows.finish();
            const auto updates=input.value("agents").toArray();
            if(input.size()!=2 || updates.isEmpty() || updates.size()>known.size())
                return fail(invalid,"Supply a project and a nonempty agents array.");
            for(const auto &value:updates){
                const auto profile=value.toObject();
                const QString id=profile.value("id").toString();
                const auto provider=profile.value("provider").toString();
                const auto model=profile.value("model").toString();
                const auto effort=profile.value("reasoning").toString();
                const bool inherit=provider=="Come Master" && model.isEmpty() &&
                    (id=="AgentWiki" || id=="CondenserAgent" || id=="FlowChartAgent");
                const auto group=catalog.value(provider).toObject().value(model).toString();
                const auto old=savedProfiles.value(id);
                const bool existing=old.value(0)==provider && old.value(1)==model;
                const auto output=profile.value("max_output_tokens");
                const auto context=profile.value("context_tokens");
                if(profile.size()!=4+int(!output.isUndefined())+int(!context.isUndefined()) ||
                   (!output.isUndefined() && (output.toInteger()<1 || output.toInteger()>2147483647)) ||
                   (!context.isUndefined() && (context.toInteger()<8192 || context.toInteger()>262144)) ||
                   !profile.value("reasoning").isString() || !known.contains(id) ||
                   seen.contains(id) || (group.isEmpty() && !inherit && !existing) ||
                   (!effort.isEmpty() && !project.levels.value(group).toObject().contains(effort) && !(existing && old.value(2)==effort)))
                    return fail(invalid,"Each entry needs a unique agent id, catalog provider and model, and a valid reasoning value. Use an empty string for model default. "
                        "Optional: max_output_tokens (at least 1) and context_tokens (8192-262144).");
                seen.insert(id);
            }
            if(!project.db.transaction())return fail(internal,"Could not start the agent profile update.");
            bool saved=true;
            for(const auto &value:updates){
                const auto profile=value.toObject();
                const auto id=profile.value("id").toString();
                saved=project.sql("UPDATE agents SET provider=?,model=? WHERE id=?",
                    {profile.value("provider").toString(),profile.value("model").toString(),id}) &&
                    project.sql("INSERT OR REPLACE INTO agent_effort(id,effort) VALUES(?,?)",
                    {id,profile.value("reasoning").toString()});
                // Switched to a cloud provider without limits given: they rise at least to cloudSwitch*Tokens, never lower.
                const QString newProvider=profile.value("provider").toString();
                if(saved && ProjectPanel::cloudProvider(newProvider) && savedProfiles.value(id).value(0)!=newProvider){
                    QSqlQuery limits(project.db);
                    if(!profile.contains("max_output_tokens"))
                        saved=project.sql("SELECT max_tokens FROM agent_cloud_output WHERE id=?",{id},&limits) &&
                            project.sql("INSERT OR REPLACE INTO agent_cloud_output(id,max_tokens) VALUES(?,?)",{id,
                                qMax(limits.next()?limits.value(0).toInt():0,ProjectPanel::cloudSwitchOutputTokens)});
                    if(saved && !profile.contains("context_tokens"))
                        saved=project.sql("SELECT max_tokens FROM agent_cloud_context WHERE id=?",{id},&limits) &&
                            project.sql("INSERT OR REPLACE INTO agent_cloud_context(id,max_tokens) VALUES(?,?)",{id,
                                qMax(limits.next()?limits.value(0).toInt():0,ProjectPanel::cloudSwitchContextTokens)});
                }
                if(saved && profile.contains("max_output_tokens"))saved=project.sql("INSERT OR REPLACE INTO agent_cloud_output(id,max_tokens) VALUES(?,?)",
                    {id,profile.value("max_output_tokens").toInt()});
                if(saved && profile.contains("context_tokens"))saved=project.sql("INSERT OR REPLACE INTO agent_cloud_context(id,max_tokens) VALUES(?,?)",
                    {id,profile.value("context_tokens").toInt()});
                if(!saved)break;
            }
            if(!saved || !project.db.commit()){
                project.db.rollback();
                return fail(internal,"Could not save the agent profiles.");
            }
            const auto selected=project.current;
            project.initialPromptCache.clear();
            if(!selected.isEmpty())project.select(selected);
            project.scheduleTokenStatus();
            project.followLocalModel();
            if(!readProfiles())return fail(internal,"Could not verify the saved agent profiles.");
        }
        QJsonArray profiles;
        while(rows.next())profiles.append(QJsonObject{{"id",rows.value(0).toString()},
            {"provider",rows.value(1).toString()},{"model",rows.value(2).toString()},{"reasoning",rows.value(3).toString()},
            {"max_output_tokens",rows.value(4).isNull()?project.defaultCloudOutputTokens(rows.value(0).toString(),rows.value(1).toString()):rows.value(4).toInt()},
            {"context_tokens",rows.value(5).isNull()?ProjectPanel::defaultCloudContextTokens:rows.value(5).toInt()}});
        send({200,"OK"},{{"agents",profiles},{"catalog",catalog},{"levels",project.levels},
            {"cloud_switch",QJsonObject{{"max_output_tokens",ProjectPanel::cloudSwitchOutputTokens},
                                        {"context_tokens",ProjectPanel::cloudSwitchContextTokens}}}});
        return true;
    }
    if(list){
        QSqlQuery rows(project.db);
        if(!project.sql("SELECT id,state FROM jobs JOIN api_test_runs ON task_id=id ORDER BY jobs.rowid DESC LIMIT 50",{},&rows))
            return fail(internal,"Could not list the tasks.");
        QJsonArray tasks;
        while(rows.next()){
            const QString id=rows.value(0).toString();
            const auto worker=project.active.value(id);
            tasks.append(QJsonObject{{"id",id},{"state",worker && worker->pausedRequest?"paused":
                project.displayTaskState(rows.value(1).toString()).toLower()},{"task_url","/api/v1/tasks/"+id}});
        }
        send({200,"OK"},{{"tasks",tasks}});
        return true;
    }
    if(submit){
        const QString currentName=QFileInfo(QFileInfo(project.db.databaseName()).absolutePath()).fileName();
        if(input["project"].toString().compare(currentName,Qt::CaseInsensitive)!=0)
            return fail(conflict,"The requested project is not the active project.");
        const auto checks=input.value("checks");
        const bool hasRequestId=input.contains("request_id");
        const QString requestId=input.value("request_id").toString();
        static const QRegularExpression requestIdFormat(R"(\A[A-Za-z0-9._-]{1,128}\z)");
        if(hasRequestId && !requestIdFormat.match(requestId).hasMatch())
            return fail(invalid,"request_id must contain 1-128 ASCII letters, digits, hyphens, underscores or periods.");
        if(mcpRequest && (input.size()!=2+int(input.contains("checks"))+int(hasRequestId) ||
                          !input.value("markdown").isString()))
            return fail(invalid,"MCP submissions accept only project, markdown, checks and request_id.");
        const auto checkError=ExperimentChecks::validate(checks);
        if(!checkError.isEmpty())return fail(invalid,checkError);
        const QString markdown=input["markdown"].toString();
        const auto modelPort=input.value("model_port").toInt();
        const QString localModel=input.value("local_model").toString().trimmed();
        const auto tokenBudget=input.value("token_budget").toInt();
        const auto routing=input.value("routing_mode");
        if(!routing.isUndefined() && routing.toString()!="off" && routing.toString()!="route")
            return fail(invalid,"Use off or route for routing_mode.");
        const auto saveAssignment=input.value("save_assignment");
        if(!saveAssignment.isUndefined() && !saveAssignment.isBool())
            return fail(invalid,"save_assignment must be true or false.");
        const int fields=2+int(!routing.isUndefined())+int(input.contains("checks"))+int(input.contains("model_port"))+
            int(input.contains("local_model"))+int(input.contains("token_budget"))+int(hasRequestId)+
            int(!saveAssignment.isUndefined());
        static const QRegularExpression modelName(R"(\A[^\p{Cc}]{1,256}\z)");
        if(input.size()!=fields || markdown.trimmed().isEmpty() || markdown.contains(QChar::Null) ||
           (input.contains("model_port") && (modelPort<1 || modelPort>65535)) ||
           (input.contains("local_model") && !modelName.match(localModel).hasMatch()) ||
           (input.contains("token_budget") && (tokenBudget<1 || tokenBudget>10000000)))
            return fail(invalid,"Supply project and nonempty markdown. Optional fields: checks, request_id, local_model, model_port, token_budget, save_assignment.");
        const auto accepted=[&](const QString &id,bool replayed,const QJsonObject &extra=QJsonObject{}){
            QJsonObject response{{"id",id},{"task_url","/api/v1/tasks/"+id},{"task_file","TestRuns/"+id+"/Task.md"}};
            for(auto it=extra.begin();it!=extra.end();++it)response.insert(it.key(),it.value());
            if(hasRequestId){
                response["request_id"]=requestId;
                response["replayed"]=replayed;
            }
            send({202,"Accepted"},response);
            return true;
        };
        QString fingerprint;
        if(hasRequestId){
            QJsonObject content{{"markdown",markdown},{"checks",checks.toArray()},
                {"local_model",localModel},{"model_port",modelPort},{"token_budget",tokenBudget}};
            if(!routing.isUndefined())content["routing_mode"]=routing;
            fingerprint=QString::fromLatin1(QCryptographicHash::hash(
                QJsonDocument(content).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
            QSqlQuery previous(project.db);
            if(!project.sql("SELECT fingerprint,task_id FROM api_test_requests WHERE request_id=?",{requestId},&previous))
                return fail(internal,"Could not check the request ID.");
            if(previous.next()){
                if(previous.value(0).toString()!=fingerprint)
                    return fail(conflict,"request_id already belongs to a different submission.");
                return accepted(previous.value(1).toString(),true);
            }
        }
        if(project.documentImport)return fail(conflict,"Document conversion or OCR already running.");
        QJsonObject data;
        QString error,id;
        if(!project.prepareMasterJob(data,error))
            return fail({422,"Unprocessable Content"},error.isEmpty()?"Could not load the project configuration.":error);
        if(modelPort)data["port"]=modelPort;
        if(!localModel.isEmpty())data["apiLocalModel"]=localModel;
        if(!routing.isUndefined()){
            auto config=data.value("decisionConfiguration").toObject();
            config["mode"]=routing;
            data["decisionConfiguration"]=config;
        }
        data["apiAssignment"]=markdown;
        if(!checks.isUndefined())data["apiChecks"]=checks;
        if(hasRequestId)data["apiRequest"]=QJsonObject{{"id",requestId},{"fingerprint",fingerprint}};
        if(!project.queueProjectJob("AgentMaster",data,tokenBudget,&id))
            return fail(internal,"Could not save or queue the task.");
        QJsonObject extra;
        if(saveAssignment.toBool()){
            QString saveError;
            const bool saved=project.saveMasterAssignment(markdown,saveError);
            extra["assignment_saved"]=saved;
            if(!saved){
                extra["assignment_error"]=saveError;
                project.log("Dashboard assignment not saved in AgentMaster Markdown | "+saveError);
            }
        }
        return accepted(id,false,extra);
    }

    const auto segments=path.mid(sizeof("/api/v1/tasks/")-1).split('/');
    const auto id=QString::fromLatin1(segments.first());
    const QUuid uuid(id);
    if(uuid.isNull() || uuid.toString(QUuid::WithoutBraces)!=id)
        return fail(missing,"Task not found.");
    QJsonObject task;
    // The administrator may also cancel or resume tasks queued from the Manager window; MCP stays limited to its own tasks
    // and the runs of AgentWiki in its experiment, which it can start with start_wiki_research and start_wiki_update.
    bool wikiRun=false;
    if(mcpRequest){
        QSqlQuery actor(project.db);
        wikiRun=project.sql("SELECT 1 FROM jobs WHERE id=? AND actor='AgentWiki'",{id},&actor) && actor.next();
    }
    const bool anyTask=(!mcpRequest && method=="POST") || wikiRun;
    if(!project.apiTaskStatus(id,task,anyTask))return fail(internal,"Could not read the task.");
    if(task.isEmpty())return fail(missing,"Task not found in the active project.");
    if(method=="POST" && segments.size()==2 && segments[1]=="cancel"){
        const QString state=task["state"].toString();
        if(task["terminal"].toBool() && state!="interrupted")return fail(conflict,"The task has already finished.");
        project.cancelJobById(id);
        send({202,"Accepted"},{{"id",id},{"task_url","/api/v1/tasks/"+id}});
    }else if(method=="POST" && segments.size()==2 && segments[1]=="continue"){
        if(task["state"]!="paused")return fail(conflict,"The task is not awaiting a Manager command.");
        project.continueManagerRequestFor(id);
        send({202,"Accepted"},{{"id",id},{"task_url","/api/v1/tasks/"+id}});
    }else if(method=="GET" && segments.size()==1){
        // A test's result is saved in TestRuns once it ends; an AgentWiki run has none.
        if(task["terminal"].toBool() && !task["result_saved"].toBool() && !wikiRun){
            project.saveApiTaskResult(id);
            if(!project.apiTaskStatus(id,task,anyTask))return fail(internal,"Could not read the task.");
        }
        send({200,"OK"},task);
    }else{
        return fail(missing,"Unknown task operation.");
    }
    return true;
}
