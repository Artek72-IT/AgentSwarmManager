#include "ProjectPanel.h"
#include "AgentChatSummary.h"
#include "ManagerApi.h"
#include "ui_Manager.h"
#include "ui_ManagerLog.h"
#include <QCommandLineParser>
#include <QDesktopServices>
#include <QMessageBox>
#include <QStylePainter>
#include <cstdio>

static QTextCharFormat chatFormat(const QPalette &palette,const QString &kind){
    const bool dark=palette.color(QPalette::Base).lightness()<128;
    QTextCharFormat format;
    if(kind=="Thinking")format.setForeground(QColor(dark?"#cfadff":"#663699"));
    else if(kind=="Tool" || kind=="Command")format.setForeground(QColor(dark?"#ffbd80":"#914300"));
    else if(kind=="Manager response" || kind=="Response")format.setForeground(QColor(dark?"#85dfbb":"#006746"));
    else format.setForeground(palette.brush(QPalette::Text));
    return format;
}

static QString chatRole(const QString &actor){
    if(actor.startsWith("AgentCoder"))return "Coder";
    return actor.startsWith("Agent")?actor.mid(5):actor;
}

static const QRegularExpression &managerCommandEvent(){
    static const QRegularExpression pattern(
        R"(\AAGENTS \| ([A-Za-z0-9]+) -> Manager \| task ([A-Za-z0-9-]+) \| Command summary: ([a-z_]+)\z)");
    return pattern;
}

static QJsonObject archivedCommandArguments(const QString &body,QString &operation){
    static const QRegularExpression operationLine(R"(\AOperation: ([a-z_]+)\z)");
    static const QRegularExpression argumentLine(R"(\A([a-z_]+) = (.*)\z)");
    const auto lines=body.split('\n');
    operation=lines.value(0).trimmed();
    QString key,value;
    QJsonObject args;
    const auto save=[&]{
        if(key.isEmpty())return;
        const auto text=value.trimmed();
        if(key=="documents" || key=="files"){
            const auto json=QJsonDocument::fromJson(text.toUtf8());
            if(json.isArray())args[key]=json.array();
            else if(json.isObject())args[key]=json.object();
        }else args[key]=text;
    };
    for(qsizetype i=1;i<lines.size();++i){
        const auto &line=lines.at(i);
        const auto command=operationLine.match(line);
        const auto argument=argumentLine.match(line);
        if(command.hasMatch() && key.isEmpty()){
            operation=command.captured(1);
        }else if(argument.hasMatch()){
            save();
            key=argument.captured(1);
            value=argument.captured(2);
        }else if(!key.isEmpty()){
            value+='\n'+line;
        }
    }
    save();
    return args;
}

class AgentChatTabBar : public QTabBar {
public:
    void setActiveRoles(QSet<QString> roles){
        activeRoles=std::move(roles);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QStylePainter painter(this);
        const auto drawTab=[&](int index){
            QStyleOptionTab option;
            initStyleOption(&option,index);
            if(!activeRoles.contains(tabText(index))){
                painter.drawControl(QStyle::CE_TabBarTab,option);
                return;
            }
            painter.drawControl(QStyle::CE_TabBarTabShape,option);
            const QRect label=style()->subElementRect(QStyle::SE_TabBarTabText,&option,this);
            painter.fillRect(label,QColor("#0049a8"));
            painter.setPen(QColor("#ffea00"));
            painter.drawText(label,Qt::AlignCenter | Qt::TextSingleLine,option.text);
        };
        for(int i=0;i<count();++i)
            if(isTabVisible(i) && i!=currentIndex())drawTab(i);
        if(currentIndex()>=0 && isTabVisible(currentIndex()))drawTab(currentIndex());
    }

private:
    QSet<QString> activeRoles;
};

class AgentChatTabs : public QTabWidget {
public:
    AgentChatTabs(){setTabBar(roles);}
    AgentChatTabBar *roles=new AgentChatTabBar;
};

// Owns the visible shell, project panel and Manager API. Task workers live under the project panel.
class Manager : public QWidget {
    QPlainTextEdit *events = nullptr;
    QPlainTextEdit *conversation = nullptr;
    QHash<QString,QPlainTextEdit*> liveViews;
    QComboBox *markdownTurns = nullptr;
    QPlainTextEdit *sentMarkdown = nullptr;
    QHash<QString,QString> lastHeaders;
    std::unique_ptr<QFile> transcript;
    std::unique_ptr<QFile> log;
    ProjectPanel *project;
    ManagerApi *api;

    static QString conversationKind(const QString &header){
        if(header.startsWith("AGENTS | Manager -> ") || header.startsWith("AGENTI | Manager -> "))return "Manager response";
        if(header.endsWith(" | Thinking"))return "Thinking";
        if(header.endsWith(" | tool request") || header.endsWith(" | richiesta tool"))return "Tool";
        return "Chat";
    }

    bool showManagerSummary(const QString &header,const QString &source,const QString &details){
        static const QRegularExpression reply(
            R"(\AAGENTS \| Manager -> ([A-Za-z0-9]+) \| task [A-Za-z0-9-]+ \| Reply summary: ([a-z_]+)\z)");
        auto match=managerCommandEvent().match(header);
        if(match.hasMatch()){
            QString text=agentCommandSummary(match.captured(3));
            if(!details.trimmed().isEmpty())text+="\n"+details.trimmed();
            if(project->showLocalOutput)project->showLocalOutput(match.captured(1),source,"Command",text);
            return true;
        }
        match=reply.match(header);
        if(!match.hasMatch())return false;
        const auto text=managerReplySummary(match.captured(2));
        if(!text.isEmpty() && project->showLocalOutput)project->showLocalOutput(match.captured(1),source,"Response",text);
        return true;
    }

    void showAgentExchange(const QString &header,const QString &body){
        if(!project->showLocalOutput)return;
        static const QRegularExpression composing(
            R"(\AAGENTS \| ([A-Za-z0-9]+) -> Manager \| task [A-Za-z0-9-]+ \| Composing command\z)");
        static const QRegularExpression delivery(
            R"(\A(?:AGENTS|AGENTI) \| Manager -> ([A-Za-z0-9]+) \| task [A-Za-z0-9-]+(?: \| #[0-9]+)? \| (Message|Starting task from assigned Markdown)\z)");
        const auto call=composing.match(header);
        if(call.hasMatch()){
            project->showLocalOutput(call.captured(1),header,"Composing",body.trimmed());
            return;
        }
        const auto message=delivery.match(header);
        if(!message.hasMatch())return;
        QString text=body.trimmed();
        if(message.captured(2)!="Message")text="Avvio incarico dal Markdown assegnato.\n"+text;
        const qsizetype result=text.indexOf("[Manager result]");
        if(result>=0){
            text=text.mid(result);
            const QString heading=text.section('\n',0,0);
            if(heading.startsWith("[Manager result] read_file ") && !heading.contains(" failed"))
                text=heading+"\nContenuto inviato all'agente.";
            else if(text.contains("\nPublished note data:\n"))
                text=text.section("\nPublished note data:\n",0,0)+"\nContenuto della nota inviato all'agente.";
        }
        if(text.size()>1200)text=text.left(1200)+"\n[Anteprima; testo completo nel registro conversazione.]";
        project->showLocalOutput(message.captured(1),header,"Response",text.trimmed());
    }

    void appendConversation(const QString &line,const QString &kind){
        QTextCursor cursor(conversation->document());
        cursor.movePosition(QTextCursor::End);
        auto scroll=conversation->verticalScrollBar();
        const bool follow=scroll->value()==scroll->maximum();
        if(!conversation->document()->isEmpty())cursor.insertBlock();
        cursor.insertText(line,chatFormat(conversation->palette(),kind));
        if(follow)scroll->setValue(scroll->maximum());
    }

    void replayConversation(const QString &fileName){
        QFile history(fileName);
        if(!history.open(QIODevice::ReadOnly|QIODevice::Text)){
            events->appendPlainText("Conversation history unavailable | "+history.errorString());
            return;
        }
        static const QRegularExpression entry(R"(\A\d{4}-\d{2}-\d{2}T[^ ]+  ((?:AGENTS|AGENTI) \|[^\r\n]*))");
        static const QRegularExpression agentMessage(
            R"(\A(?:AGENTS|AGENTI) \| ([A-Za-z0-9]+) -> Manager \| task [A-Za-z0-9-]+(?: \| #[0-9]+)?(?: \| (Thinking|Chat|Chatting))?\z)");
        static const QRegularExpression oldCommand(
            R"(\A(?:AGENTS|AGENTI) \| ([A-Za-z0-9]+) -> Manager \| task ([A-Za-z0-9-]+)(?: \| #[0-9]+)? \| (?:tool request|richiesta tool)\z)");
        QString header,body;
        bool summariesPresent=false;
        QList<QRegularExpressionMatch> pendingCommands;
        auto replay=[&]{
            if(header.isEmpty())return;
            const auto event=entry.match(header).captured(1);
            showAgentExchange(event,body);
            if(body.trimmed().isEmpty()){
                const auto pending=managerCommandEvent().match(event);
                if(pending.hasMatch()){
                    pendingCommands.append(pending);
                    summariesPresent=true;
                    return;
                }
            }
            if(showManagerSummary(event,header,body)){summariesPresent=true;return;}
            appendConversation(body.isEmpty()?header:header+"\n"+body,conversationKind(event));
            if(!project->showLocalOutput)return;
            const auto message=agentMessage.match(event);
            if(message.hasMatch()){
                project->showLocalOutput(message.captured(1),header,message.captured(2)=="Thinking"?"Thinking":"Chat",body);
            }else{
                const auto command=oldCommand.match(event);
                if(command.hasMatch()){
                    QString name;
                    const auto args=archivedCommandArguments(body,name);
                    const auto pending=std::find_if(pendingCommands.begin(),pendingCommands.end(),[&](const auto &entry){
                        return entry.captured(1)==command.captured(1) && entry.captured(2)==command.captured(2) &&
                            entry.captured(3)==name;
                    });
                    if(!summariesPresent || pending!=pendingCommands.end()){
                        if(pending!=pendingCommands.end())pendingCommands.erase(pending);
                        QString text=agentCommandSummary(name);
                        const auto details=agentCommandDetails(args);
                        if(!details.isEmpty())text+="\n"+details;
                        project->showLocalOutput(command.captured(1),header,"Command",text);
                    }
                }
            }
        };
        while(!history.atEnd()){
            QString line=QString::fromUtf8(history.readLine());
            if(line.endsWith('\n'))line.chop(1);
            const auto match=entry.match(line);
            if(match.hasMatch()){
                replay();
                header=line;
                body.clear();
            }else if(!header.isEmpty()){
                if(!body.isEmpty())body+='\n';
                body+=line;
            }
        }
        replay();
        if(project->showLocalOutput)
            for(const auto &pending:std::as_const(pendingCommands))
                project->showLocalOutput(pending.captured(1),pending.captured(0),"Command",agentCommandSummary(pending.captured(3)));
    }
public:
    explicit Manager(bool apiOnly=false) {
        Ui::ManagerForm ui;
        ui.setupUi(this);
        setMaximumHeight(900);
        auto dialog=new QDialog(this);
        Ui::ManagerLogForm logUi;
        logUi.setupUi(dialog);
        events=logUi.events;
        conversation=logUi.conversation;
        markdownTurns=logUi.markdownTurns;
        sentMarkdown=logUi.sentMarkdown;
        project = new ProjectPanel([this](QString msg){
            auto line = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)+"  "+msg;
            events->appendPlainText(line);
            if(msg.startsWith("AGENTS | ")){
                const QString header=msg.section('\n',0,0);
                showAgentExchange(header,msg.section('\n',1));
                if(!showManagerSummary(header,line,msg.section('\n',1)))appendConversation(line,conversationKind(header));
                auto bytes=(line+"\n\n").toUtf8();
                if(transcript && (transcript->write(bytes)!=bytes.size() || !transcript->flush()))
                    events->appendPlainText("Could not write the conversation log | "+transcript->errorString());
            }
            if(!log)return;
            auto bytes = (line+"\n").toUtf8();
            if(log->write(bytes)!=bytes.size() || !log->flush()){
                events->appendPlainText("Log unavailable | "+log->fileName());
                project->setEnabled(false);
            }
        },[this](QString folder){
            if(folder.isEmpty()){
                log.reset();
                transcript.reset();
                return true;
            }
            auto file=std::make_unique<QFile>(QDir(folder).absoluteFilePath("operazioni.log"));
            if(!file->open(QIODevice::Append | QIODevice::Text)){
                events->appendPlainText("Log unavailable | "+file->fileName()+" | "+file->errorString());
                return false;
            }
            auto chat=std::make_unique<QFile>(QDir(folder).absoluteFilePath("conversazione.log"));
            if(!chat->open(QIODevice::Append | QIODevice::Text)){
                events->appendPlainText("Conversation unavailable | "+chat->errorString());
                return false;
            }
            transcript=std::move(chat);
            markdownTurns->clear();
            conversation->clear();
            for(auto view:liveViews)view->clear();
            lastHeaders.clear();
            conversation->setPlaceholderText("Waiting for the first agent message");
            log=std::move(file);
            events->appendPlainText("Registro: "+log->fileName());
            replayConversation(transcript->fileName());
            return true;
        },[this]{
            if(!log || !transcript || !transcript->resize(0) || !log->resize(0)){
                events->appendPlainText("Could not clear the project log");
                return false;
            }
            events->clear();
            markdownTurns->clear();
            sentMarkdown->clear();
            conversation->clear();
            for(auto view:liveViews)view->clear();
            lastHeaders.clear();
            events->appendPlainText("Registro: "+log->fileName());
            return true;
        });
        ui.projectLayout->addWidget(project);
        auto activityLabel=ui.activityLabel;
        auto elapsedLabel=ui.elapsedLabel;
        elapsedLabel->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        auto elapsedTimer=new QTimer(this);
        elapsedTimer->setInterval(200);
        auto clock=std::make_shared<QElapsedTimer>();
        auto displayElapsed=[elapsedLabel,clock]{
            const qint64 seconds=clock->isValid()?clock->elapsed()/1000:0;
            elapsedLabel->setText(QString("Elapsed time  %1 d  %2 h  %3 min  %4 s")
                .arg(seconds/86400,2,10,QChar('0')).arg(seconds/3600%24,2,10,QChar('0'))
                .arg(seconds/60%60,2,10,QChar('0')).arg(seconds%60,2,10,QChar('0')));
        };
        connect(elapsedTimer,&QTimer::timeout,this,displayElapsed);
        project->updateTaskTimer=[elapsedTimer,clock,displayElapsed,tracked=QString{}](const QString &id,bool start) mutable {
            if(start){
                tracked=id;
                clock->start();
                elapsedTimer->start();
                displayElapsed();
            }else if(id==tracked && elapsedTimer->isActive()){
                elapsedTimer->stop();
                displayElapsed();
            }
        };
        displayElapsed();
        auto liveTabs=new AgentChatTabs;
        project->showActivity=[activityLabel,liveTabs,states=QMap<QString,QPair<QString,QString>>{}](QString task,QString actor,QString phase) mutable {
            const bool activating=!phase.isEmpty() && states.value(task).first!=actor;
            if(phase.isEmpty())states.remove(task);
            else states[task]={actor,phase};
            QSet<QString> activeRoles;
            for(const auto &entry:std::as_const(states))activeRoles.insert(chatRole(entry.first));
            liveTabs->roles->setActiveRoles(std::move(activeRoles));
            if(activating){
                const QString role=chatRole(actor);
                for(int i=0;i<liveTabs->count();++i){
                    if(liveTabs->tabText(i)!=role)continue;
                    liveTabs->setCurrentIndex(i);
                    break;
                }
            }
            auto state=phase.isEmpty()?(states.isEmpty()?QPair<QString,QString>{}:states.last()):qMakePair(actor,phase);
            const QString color=state.second=="Thinking"?"#7946a8":state.second=="Chat"?"#1265a1":
                state.second=="Manager"?"#08764e":state.second=="Paused"?"#8c5008":"#666666";
            activityLabel->setStyleSheet("QLabel { color: white; background-color: "+color+"; padding: 4px 8px; border-radius: 4px; }");
            activityLabel->setText(state.second.isEmpty()?"● Idle":"● "+state.first+" · "+(state.second=="Chat"?"Chatting":state.second));
        };
        project->showActivity({},{},{});
        // The local model server: state and one button, Start or Stop. A server started by another program is only shown.
        project->autoStartLocalModel=!apiOnly;
        project->localModelChanged=[this,label=ui.localModelLabel,button=ui.localModelButton]{
            using State=ProjectPanel::LocalModel;
            const State state=project->localModelState;
            const bool own=project->localServerRunning();
            const QString color=state==State::Ready?"#08764e":project->localModelPending()?"#8c5008":state==State::Failed?"#b3261e":"#666666";
            label->setStyleSheet("QLabel { color: white; background-color: "+color+"; padding: 4px 8px; border-radius: 4px; }");
            label->setText("● Local model · "+project->localModelText());
            button->setText(own?"Stop":"Start");
            button->setVisible(own || state==State::Stopped || state==State::Failed);
        };
        project->localModelChanged();
        connect(ui.localModelButton,&QPushButton::clicked,this,[this]{
            if(project->localServerRunning())project->stopLocalServer();
            else project->startLocalServer();
        });
        sentMarkdown->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        logUi.liveLayout->addWidget(liveTabs);
        connect(markdownTurns,&QComboBox::currentIndexChanged,this,[this](int index){
            sentMarkdown->setPlainText(markdownTurns->itemData(index).toString());
        });
        project->showSentMarkdown=[this](QString actor,QString task,QString run,QString markdown){
            const bool follow=markdownTurns->currentIndex()==markdownTurns->count()-1;
            const QString label=QTime::currentTime().toString("HH:mm:ss")+" | "+actor+" | task "+task+" | request "+run;
            markdownTurns->addItem(label,markdown);
            if(follow)markdownTurns->setCurrentIndex(markdownTurns->count()-1);
        };
        for(QString role:{"Master","Coder","Inspector","Worker","Wiki","CondenserAgent","FlowChartAgent"}){
            auto view=new QPlainTextEdit;
            view->setReadOnly(true);
            view->setMaximumBlockCount(20000);
            view->setPlaceholderText("Waiting for messages from "+role);
            liveViews.insert(role,view);
            liveTabs->addTab(view,role);
        }
        project->showLocalOutput=[this](QString actor,QString source,QString kind,QString text){
            if((kind!="Thinking" && kind!="Chat" && kind!="Chatting" && kind!="Composing" && kind!="Command" && kind!="Response") || text.isEmpty())return;
            const QString role=chatRole(actor);
            auto localOutput=liveViews.value(role);
            if(!localOutput)return;
            auto &lastOutputHeader=lastHeaders[role];
            const QString label=kind=="Thinking"?"Thinking":kind=="Composing"?"Composizione comando":kind=="Command"?"Comando a Manager":
                kind=="Response"?"Risposta di Manager":"Chatting";
            const QString header=source.isEmpty()?label:source+" | "+label;
            auto scroll=localOutput->verticalScrollBar();
            const bool follow=scroll->value()==scroll->maximum();
            QTextCursor cursor(localOutput->document());
            cursor.movePosition(QTextCursor::End);
            const auto format=chatFormat(localOutput->palette(),kind);
            if(header!=lastOutputHeader || kind=="Command" || kind=="Composing" || kind=="Response"){
                if(!localOutput->document()->isEmpty())cursor.insertBlock();
                cursor.insertText(label,format);
                cursor.insertBlock();
                lastOutputHeader=header;
            }
            cursor.insertText(text,format);
            if(follow)scroll->setValue(scroll->maximum());
        };
        connect(ui.showLogs,&QPushButton::clicked,dialog,[dialog]{dialog->show();dialog->raise();dialog->activateWindow();});
        api=new ManagerApi(*project,this,!apiOnly);
        ui.managerApi->setToolTip(api->statusText());
        connect(ui.managerApi,&QPushButton::clicked,this,[this,button=ui.managerApi]{
            api->showSettings(this);
            button->setToolTip(api->statusText());
        });
        connect(ui.webDashboard,&QPushButton::clicked,this,[this]{
            const QUrl url=api->dashboardUrl();
            if(!url.isValid()){
                QMessageBox::information(this,"Web dashboard","The web dashboard is served by the HTTP API. Open Manager API, "
                    "enable the HTTP API on 127.0.0.1 and save, then press Web dashboard again. Sign in with the API token.");
                return;
            }
            if(!QDesktopServices::openUrl(url))
                QMessageBox::warning(this,"Web dashboard","Could not open the default browser. Open "+url.toString()+" by hand.");
        });
    }
    bool openFolder(const QString &folder,QString &error){return project->openFolder(folder,true,&error);}
    bool startApi(const QString &address,const QString &port,const QByteArray &token,QString &error){
        return api->startForSession(address,port,token,error);
    }
    bool startCommandQueue(QString &error){return api->startCommandQueue(error);}
protected:
    void showEvent(QShowEvent *event) override{
        QWidget::showEvent(event);
        QTimer::singleShot(0,this,[this]{
            const int frameHeight=qMax(0,frameGeometry().height()-height());
            setMaximumHeight(900-frameHeight);
        });
    }
    void closeEvent(QCloseEvent *event) override{
        if(!project->canClose()) event->ignore();
        else{
            QWidget::closeEvent(event);
            QCoreApplication::quit();
        }
    }
};

// Starts the desktop runtime and applies any session-specific API configuration.
int main(int argc,char **argv){
    for(int i=1;i<argc;++i){
        if(QByteArray(argv[i])=="--api-only" || QByteArray(argv[i])=="--queue-only"){
            qputenv("QT_QPA_PLATFORM","offscreen");
            break;
        }
    }
    QApplication app(argc,argv);
    QCommandLineParser parser;
    const auto help=parser.addHelpOption();
    const QCommandLineOption projectOption("project","Open a project folder.","folder");
    const QCommandLineOption apiOnlyOption("api-only","Start without a visible window. Read the API token from ASM_API_TOKEN.");
    const QCommandLineOption queueOnlyOption("queue-only","Start the local command queue without a window or HTTP listener.");
    const QCommandLineOption addressOption("api-listen","Listen IP for --api-only.","ip","127.0.0.1");
    const QCommandLineOption portOption("api-port","Listen port for --api-only.","port","52000");
    parser.addOptions({projectOption,apiOnlyOption,queueOnlyOption,addressOption,portOption});
    const auto fail=[](const QString &message,int code){
        fprintf(stderr,"%s\n",qPrintable(message));
        return code;
    };
    if(!parser.parse(app.arguments()))return fail(parser.errorText(),2);
    if(parser.isSet(help)){
        fputs(qPrintable(parser.helpText()),stdout);
        return 0;
    }
    const bool apiOnly=parser.isSet(apiOnlyOption);
    const bool queueOnly=parser.isSet(queueOnlyOption);
    if(apiOnly && queueOnly)return fail("Choose either --api-only or --queue-only.",2);
    if(!parser.positionalArguments().isEmpty())return fail("Unexpected positional arguments.",2);
    if(!apiOnly && (parser.isSet(addressOption) || parser.isSet(portOption)))
        return fail("--api-listen and --api-port require --api-only.",2);
    Manager manager(apiOnly || queueOnly);
    if(apiOnly){
        const auto token=qgetenv("ASM_API_TOKEN");
        qunsetenv("ASM_API_TOKEN");
        QString error;
        if(!manager.startApi(parser.value(addressOption),parser.value(portOption),token,error))return fail(error,1);
    }
    QString projectError;
    if(parser.isSet(projectOption) && !manager.openFolder(parser.value(projectOption),projectError))
        return fail(projectError,1);
    if(queueOnly){
        QString error;
        if(!manager.startCommandQueue(error))return fail(error,1);
    }
    if(!apiOnly && !queueOnly)manager.show();
    return app.exec();
}
