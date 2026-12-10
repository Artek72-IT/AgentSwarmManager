#include "ManagerMcpScope.h"

#include <QtCore>
#include <QtNetwork>
#include <iostream>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace {
QJsonObject schema(const QString &field,const QString &description){
    return {{"type","object"},{"properties",QJsonObject{{field,QJsonObject{
        {"type","string"},{"description",description}}}}},
        {"required",QJsonArray{field}},{"additionalProperties",false}};
}

QJsonObject tool(const QString &name,const QString &description,const QJsonObject &input){
    return {{"name",name},{"description",description},{"inputSchema",input}};
}

// The bridge exposes experiment creation and test operations within the Manager's MCP scope.
QJsonArray availableTools(){
    const auto taskId=schema("task_id","Task ID returned by submit_task.");
    auto experiment=schema("name","Name under Progetti/McpExperiments. Reuse the name to reopen the project.");
    auto experimentProperties=experiment.value("properties").toObject();
    auto name=experimentProperties.value("name").toObject();
    name["pattern"]=QString("^(?:%1)$").arg(managerMcpProjectNamePattern);
    experimentProperties["name"]=name;
    experiment["properties"]=experimentProperties;
    auto submission=schema("markdown","Complete assignment text for AgentMaster.");
    auto properties=submission.value("properties").toObject();
    properties["checks"]=QJsonObject{{"type","array"},{"maxItems",20},{"items",QJsonObject{{"type","object"}}},
        {"description","Optional deterministic checks evaluated by Manager. Types and required fields: "
                       "summary_equals (type, expected text); artifact_exists (type, file); "
                       "csv_number (type, file, column, row starting at 1 after the header, expected number, nonnegative tolerance). "
                       "Use only outputs created in this test."}};
    properties["request_id"]=QJsonObject{{"type","string"},{"pattern","^[A-Za-z0-9._-]{1,128}$"},
        {"description","Optional client-generated ID. Keep the same ID and payload when retrying an uncertain submission."}};
    properties["project"]=QJsonObject{{"type","string"},
        {"description","Optional experiment name. Defaults to the last project created or opened in this MCP session."}};
    submission["properties"]=properties;
    return {
        tool("create_project","Create and open a DeepSeek Flash experiment, or reopen it by name.",experiment),
        tool("submit_task","Replace AgentMaster's assignment with the supplied Markdown for a new test.",submission),
        tool("get_status","Check a test's current state and token usage.",taskId),
        tool("get_result","Read the outcome of a finished test, or its current state while pending.",taskId),
        tool("cancel_task","Request cancellation of a test.",taskId)
    };
}

void send(const QJsonValue &id,const QString &key,const QJsonObject &value){
    const QByteArray bytes=QJsonDocument(QJsonObject{{"jsonrpc","2.0"},{"id",id},{key,value}})
        .toJson(QJsonDocument::Compact);
    std::cout.write(bytes.constData(),bytes.size()) << '\n' << std::flush;
}

void rpcError(const QJsonValue &id,int code,const QString &message){
    send(id,"error",{{"code",code},{"message",message}});
}

QJsonObject toolResult(const QJsonObject &data,bool error=false){
    const auto text=QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
    return {{"content",QJsonArray{QJsonObject{{"type","text"},{"text",text}}}},{"isError",error}};
}

// Translate a call without granting access to the Manager's administrative operations.
QJsonObject callTool(QNetworkAccessManager &network,const QByteArray &token,const QString &name,const QJsonObject &args,
                     QString &selectedProject){
    const auto failure=[](const QString &message){return toolResult({{"error",message}},true);};
    const bool create=name=="create_project",submit=name=="submit_task",status=name=="get_status",
        result=name=="get_result",cancel=name=="cancel_task";
    if(!create && !submit && !status && !result && !cancel)return failure("Unknown MCP tool.");
    QString path="/api/v1/tasks";
    QByteArray payload;
    if(create){
        const auto project=args.value("name").toString();
        static const QRegularExpression projectName(QString("\\A(?:%1)\\z").arg(managerMcpProjectNamePattern));
        if(args.size()!=1 || !projectName.match(project).hasMatch())return failure("Supply a valid experiment name.");
        path=managerMcpCreatePath;
        payload=QJsonDocument(QJsonObject{{"name",project}}).toJson(QJsonDocument::Compact);
    }else if(submit){
        const QString markdown=args.value("markdown").toString();
        const QString project=args.value("project").toString(selectedProject);
        if(args.size()!=1+int(args.contains("checks"))+int(args.contains("request_id"))+int(args.contains("project")) ||
           markdown.trimmed().isEmpty() || markdown.contains(QChar::Null) ||
           (args.contains("project") && (!args.value("project").isString() || project.isEmpty())))
            return failure("Supply nonempty Markdown for AgentMaster.");
        QJsonObject submission{{"project",project},{"markdown",markdown}};
        if(args.contains("checks"))submission["checks"]=args.value("checks");
        if(args.contains("request_id"))submission["request_id"]=args.value("request_id");
        payload=QJsonDocument(submission).toJson(QJsonDocument::Compact);
        if(payload.size()>65536)return failure("The submission exceeds Manager's 65536-byte JSON body limit.");
    }else{
        const QString id=args.value("task_id").toString();
        const QUuid uuid(id);
        if(args.size()!=1 || uuid.isNull() || uuid.toString(QUuid::WithoutBraces)!=id)
            return failure("Supply a task ID returned by submit_task.");
        path+="/"+id;
        if(cancel)path+="/cancel";
    }

    QUrl url;
    url.setScheme("http");
    url.setHost("127.0.0.1");
    url.setPort(managerMcpPort);
    url.setPath(path);
    QNetworkRequest request(url);
    request.setRawHeader("Authorization","Bearer "+token);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(8000);
    if(create || submit)request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    auto reply=create || submit || cancel?network.post(request,payload):network.get(request);
    QEventLoop wait;
    QObject::connect(reply,&QNetworkReply::finished,&wait,&QEventLoop::quit);
    if(!reply->isFinished())wait.exec();
    const int httpStatus=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto networkError=reply->error();
    const QString networkDetail=reply->errorString();
    const auto data=QJsonDocument::fromJson(reply->readAll()).object();
    reply->deleteLater();
    if(httpStatus==0)return toolResult({{"error","Manager API is unavailable at 127.0.0.1:9090."},
        {"network_error",int(networkError)},{"network_detail",networkDetail}},true);
    if(httpStatus==401)return toolResult({{"error","Manager rejected the MCP test token. Copy the current test token from Manager."},
        {"http_status",httpStatus}},true);
    if(httpStatus<200 || httpStatus>=300)
        return toolResult({{"error",data.value("error").toString(QString("Manager returned HTTP %1.").arg(httpStatus))},
            {"http_status",httpStatus}},true);
    if(create){
        if(data.value("name").toString()!=args.value("name").toString())
            return failure("Manager returned an unexpected experiment name.");
        selectedProject=data.value("name").toString();
        return toolResult(data);
    }
    if(status || result){
        QJsonObject response{{"id",data.value("id")},{"state",data.value("state")},
            {"terminal",data.value("terminal")},{"tokens_used",data.value("tokens_used")}};
        if(data.contains("progress"))response["progress"]=data.value("progress");
        if(data.value("terminal").toBool()){
            response["elapsed_ms"]=data.value("elapsed_ms");
            if(result){
                response["summary"]=data.value("summary");
                response["reason"]=data.value("reason");
                response["result_saved"]=data.value("result_saved");
                for(const auto key:{"verdict","checks","verification_reason","artifacts","manifest_file","execution_file","decisions"})
                    if(data.contains(key))response[key]=data.value(key);
            }
        }
        return toolResult(response);
    }
    QJsonObject response{{"id",data.value("id")},{"accepted",true}};
    if(data.contains("request_id")){
        response["request_id"]=data.value("request_id");
        response["replayed"]=data.value("replayed");
    }
    return toolResult(response);
}
}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
#ifdef Q_OS_WIN
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    const QByteArray token=qgetenv(managerMcpTokenVariable).trimmed();
    qunsetenv(managerMcpTokenVariable);
    if(!QRegularExpression(R"(\A[0-9a-f]{64}\z)").match(QString::fromLatin1(token)).hasMatch()){
        std::cerr << "Set ASM_MANAGER_MCP_TOKEN to the token from Manager's Copy MCP test token button.\n";
        return 2;
    }
    QNetworkAccessManager network;
    network.setProxy(QNetworkProxy::NoProxy);
    const QStringList versions{"2025-11-25","2025-06-18","2025-03-26","2024-11-05"};
    bool initialized=false;
    QString selectedProject=managerMcpProject;
    std::string line;
    while(std::getline(std::cin,line)){
        QJsonParseError error;
        const auto doc=QJsonDocument::fromJson(QByteArray(line.data(),line.size()),&error);
        if(error.error!=QJsonParseError::NoError){
            rpcError(QJsonValue::Null,-32700,"Invalid JSON.");
            continue;
        }
        const auto message=doc.object();
        const auto id=message.value("id");
        const auto method=message.value("method").toString();
        if(message.value("jsonrpc")!="2.0" || method.isEmpty() || (!id.isUndefined() && !id.isString() && !id.isDouble())){
            rpcError(QJsonValue::Null,-32600,"Invalid JSON-RPC request.");
            continue;
        }
        if(id.isUndefined())continue;
        const auto params=message.value("params").toObject();
        if(method=="initialize"){
            const auto requested=params.value("protocolVersion").toString();
            if(requested.isEmpty()){
                rpcError(id,-32602,"Missing protocol version.");
                continue;
            }
            initialized=true;
            send(id,"result",{{"protocolVersion",versions.contains(requested)?requested:versions.first()},
                {"capabilities",QJsonObject{{"tools",QJsonObject{}}}},
                {"serverInfo",QJsonObject{{"name","manager-test"},{"version","1.0"}}},
                {"instructions","Use create_project to open a scoped experiment, then submit and monitor tests. "
                                "The original 12-TestDeepSeekFlash project remains available when opened in Manager."}});
        }else if(method=="ping"){
            send(id,"result",{});
        }else if(!initialized){
            rpcError(id,-32000,"Initialize the MCP session first.");
        }else if(method=="tools/list"){
            send(id,"result",{{"tools",availableTools()}});
        }else if(method=="tools/call"){
            send(id,"result",callTool(network,token,params.value("name").toString(),
                params.value("arguments").toObject(),selectedProject));
        }else{
            rpcError(id,-32601,"Unknown MCP method.");
        }
    }
    return 0;
}
