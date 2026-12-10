#pragma once

#include <QtCore>
#include <functional>
#include <memory>

class ManagerCommandQueue {
public:
    using Execute=std::function<QJsonObject(const QString &,const QJsonObject &)>;
    using ReportError=std::function<void(const QString &)>;
    ManagerCommandQueue(QString root,Execute execute,ReportError reportError);
    ~ManagerCommandQueue();
    bool start(QString &error);
    QString path() const{return root;}

private:
    struct DirectoryHandles;
    QString root;
    Execute execute;
    ReportError reportError;
    std::unique_ptr<DirectoryHandles> directories;
    std::unique_ptr<QLockFile> lock;
    QTimer timer;
    QString pendingName;
    QByteArray pendingReceipt;
    bool polling=false;
    void poll();
};
