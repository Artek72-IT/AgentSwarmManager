// A stand-in for llama.exe in local_model_check.py: it answers 503 for a while, as llama.cpp does while it loads the
// model, then says it is ready. FAKE_LLAMA_LOG names a file where it writes its arguments and the chat requests.
#include <QtCore>
#include <QtNetwork>

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    const QStringList args=app.arguments();
    const auto option=[&args](const QString &name){return args.value(args.indexOf(name)+1);};
    const auto note=[](const QString &text){
        QFile file(qEnvironmentVariable("FAKE_LLAMA_LOG"));
        if(file.open(QIODevice::Append))file.write((text+"\n").toUtf8());
    };
    note("start "+args.mid(1).join(' '));
    if(option("-m").contains("unsupported")){
        fputs("llama_model_load: error loading model: unknown model architecture: 'test'\nsrv exiting due to model loading error\n",stderr);
        return 1;
    }
    QElapsedTimer clock;
    clock.start();
    QTcpServer server;
    if(!server.listen(QHostAddress::LocalHost,option("--port").toUShort()))return 2;
    QObject::connect(&server,&QTcpServer::newConnection,&app,[&]{
        auto socket=server.nextPendingConnection();
        QObject::connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
        QObject::connect(socket,&QTcpSocket::readyRead,socket,[&,socket]{
            if(!socket->canReadLine())return;
            const QByteArray line=socket->readLine();
            const bool ready=clock.hasExpired(2500);
            if(line.startsWith("POST"))note(ready?"chat ready":"chat loading");
            const QByteArray body=line.contains("/v1/models")?QJsonDocument(QJsonObject{{"data",QJsonArray{QJsonObject{{"id",option("--alias")}}}}}).toJson():"{}";
            socket->write(QByteArray(ready?"HTTP/1.1 200 OK":"HTTP/1.1 503 Service Unavailable")+"\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "+
                          QByteArray::number(body.size())+"\r\n\r\n"+body);
            socket->disconnectFromHost();
        });
    });
    return app.exec();
}
