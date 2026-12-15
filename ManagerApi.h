#pragma once

#include <QTcpServer>
#include <QJsonObject>
#include <QUrl>
#include <functional>
#include <memory>
#include <utility>

class ProjectPanel;
class ManagerCommandQueue;
class QWidget;

class ManagerApi : public QObject {
public:
    explicit ManagerApi(ProjectPanel &project, QWidget *parent, bool loadSavedSettings=true);
    ~ManagerApi() override;
    bool startForSession(const QString &address, const QString &port, const QByteArray &sessionToken, QString &error);
    bool startCommandQueue(QString &error);
    void showSettings(QWidget *parent);
    QString statusText() const;
    // The web dashboard's address, or an invalid URL when the HTTP API is not listening on this computer.
    QUrl dashboardUrl() const;

private:
    using RequestReply=std::function<void(const std::pair<int,QByteArray> &,const QJsonObject &)>;
    bool saveCommandQueuePreference(bool enabled,QString &error);
    bool configure(bool enabled, const QHostAddress &address, quint16 port, QString &error);
    void acceptConnection(QTcpSocket *socket);
    void handleScopedRequest(const QByteArray &method,const QByteArray &path,const QByteArray &body,const RequestReply &send);
    bool handleTestingRequest(const QByteArray &method,const QByteArray &path,const QByteArray &body,
                              bool projectOpen,bool scoped,bool loopback,const RequestReply &send);
    // MCP experiment configuration (ManagerMcpConfig.cpp): POST /api/v1/mcp/<operation>, from handleScopedRequest.
    bool handleMcpConfigRequest(const QByteArray &path,const QByteArray &body,const RequestReply &send);
    using Status=std::pair<int,QByteArray>;
    QJsonObject executeQueuedCommand(const QString &id,const QJsonObject &command);
    // Task options of the open project, as shown and edited in the dashboard Settings tab.
    QJsonObject webOptions() const;
    bool applyWebOptions(const QJsonObject &options,QString &error);
    ProjectPanel &project;
    std::unique_ptr<QTcpServer> listener;
    std::unique_ptr<ManagerCommandQueue> commandQueue;
    QByteArray token;
    QString startupError;
    QString queueError;
};
