#include "ProjectPanel.h"
#include <windows.h>
#include <bcrypt.h>

namespace {
const QString providerName="ChatGPT Plus";
const QString issuer="https://auth.openai.com";
const QString apiResource="https://api.openai.com/v1";
QString randomValue(){
    return QUuid::createUuid().toString(QUuid::Id128)+QUuid::createUuid().toString(QUuid::Id128);
}
QNetworkRequest request(QString url){
    QNetworkRequest req{QUrl(url)};
    req.setTransferTimeout(30000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    return req;
}
using Result=std::function<void(QJsonObject)>;
void receive(QNetworkReply *reply,QObject *owner,Result done){
    QObject::connect(reply,&QNetworkReply::finished,owner,[reply,done]{
        auto value=QJsonDocument::fromJson(reply->readAll()).object();
        bool ok=reply->error()==QNetworkReply::NoError && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==200;
        reply->deleteLater();
        done(ok?value:QJsonObject{});
    });
}
void exchange(QNetworkAccessManager &network,QObject *owner,QUrlQuery fields,Result done){
    fields.addQueryItem("resource",apiResource);
    auto req=request(issuer+"/api/accounts/oauth/token");
    req.setHeader(QNetworkRequest::ContentTypeHeader,"application/x-www-form-urlencoded");
    QByteArray body;
    for(const auto &item:fields.queryItems(QUrl::FullyDecoded)){
        if(!body.isEmpty())body+='&';
        body+=QUrl::toPercentEncoding(item.first)+'='+QUrl::toPercentEncoding(item.second);
    }
    receive(network.post(req,body),owner,done);
}
QByteArray decode(QString text){return QByteArray::fromBase64(text.toLatin1(),QByteArray::Base64UrlEncoding|QByteArray::AbortOnBase64DecodingErrors);}
bool signedBy(QByteArray input,QByteArray signature,QJsonObject jwk){
    if(jwk["kty"]!="RSA")return false;
    auto n=decode(jwk["n"].toString()),e=decode(jwk["e"].toString());
    if(n.size()<256 || n.size()>1024 || e.isEmpty() || e.size()>8)return false;
    BCRYPT_RSAKEY_BLOB header{BCRYPT_RSAPUBLIC_MAGIC,ULONG(n.size()*8),ULONG(e.size()),ULONG(n.size()),0,0};
    QByteArray blob(reinterpret_cast<const char*>(&header),sizeof(header));
    blob+=e+n;
    BCRYPT_ALG_HANDLE alg{};
    BCRYPT_KEY_HANDLE key{};
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_RSA_ALGORITHM,nullptr,0)!=0)return false;
    bool ok=BCryptImportKeyPair(alg,nullptr,BCRYPT_RSAPUBLIC_BLOB,&key,reinterpret_cast<PUCHAR>(blob.data()),blob.size(),0)==0;
    if(ok){
        BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
        auto hash=QCryptographicHash::hash(input,QCryptographicHash::Sha256);
        ok=BCryptVerifySignature(key,&padding,reinterpret_cast<PUCHAR>(hash.data()),hash.size(),
             reinterpret_cast<PUCHAR>(signature.data()),signature.size(),BCRYPT_PAD_PKCS1)==0;
        BCryptDestroyKey(key);
    }
    BCryptCloseAlgorithmProvider(alg,0);
    return ok;
}
bool updateTokens(QJsonObject &record,QJsonObject tokens){
    if(tokens["access_token"].toString().isEmpty() || tokens["expires_in"].toInt()<=30)return false;
    if(tokens.contains("scope"))record["scope"]=tokens["scope"];
    if(!record["scope"].toString().split(' ').contains("chatgpt.tokens.use.direct"))return false;
    for(auto field:{"access_token","refresh_token","id_token"})
        if(!tokens[field].toString().isEmpty())record[field]=tokens[field];
    record["expires"]=QDateTime::currentSecsSinceEpoch()+tokens["expires_in"].toInt();
    return !record["refresh_token"].toString().isEmpty();
}
}

// Runs the browser sign-in flow for the Plus provider. The resulting session has its own refresh and response conversion paths.
void ProjectPanel::plusLogin(){
    if(findChild<QTcpServer*>("plusLogin")){log("ChatGPT authorization in progress");return;}
    QJsonObject existing;
    if(!credentials(providerName,existing))return;
    auto server=new QTcpServer(this);
    server->setObjectName("plusLogin");
    if(!server->listen(QHostAddress::LocalHost)){server->deleteLater();log("Local callback unavailable");return;}
    QSettings settings("AgentSwarmManager","ChatGPTPlus");
    QString host=settings.value("plus/host").toString();
    if(host.isEmpty()){host="urn:uuid:"+QUuid::createUuid().toString(QUuid::WithoutBraces);settings.setValue("plus/host",host);}
    QString redirect=QString("http://127.0.0.1:%1/auth/callback").arg(server->serverPort());
    QString verifier=randomValue(),state=randomValue(),nonce=randomValue();
    QString client=existing["client_id"].toString();
    QString challenge=QString::fromLatin1(QCryptographicHash::hash(verifier.toLatin1(),QCryptographicHash::Sha256).toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals));
    QUrlQuery query;
    query.addQueryItem("client_id",client.isEmpty()?"dynamic_agent_client":client);
    if(client.isEmpty())query.addQueryItem("agent_name_hint","AgentSwarmManager");
    query.addQueryItem("ext_agent_host_id",host);
    query.addQueryItem("response_type","code");
    query.addQueryItem("redirect_uri",redirect);
    query.addQueryItem("resource",apiResource);
    query.addQueryItem("scope","openid profile email offline_access resource.invoke chatgpt.tokens.use.direct");
    query.addQueryItem("state",state);query.addQueryItem("nonce",nonce);
    query.addQueryItem("code_challenge_method","S256");query.addQueryItem("code_challenge",challenge);
    connect(server,&QTcpServer::newConnection,this,[=]{
        auto socket=server->nextPendingConnection();
        socket->setParent(server);
        socket->setReadBufferSize(16384);
        connect(socket,&QTcpSocket::readyRead,server,[=]{
            if(!server->isListening() || !socket->canReadLine())return;
            auto line=socket->readLine().trimmed().split(' ');
            QUrl url=line.size()==3?QUrl::fromEncoded(line[1]):QUrl();
            QUrlQuery params(url);
            if(line.value(0)!="GET" || url.path()!="/auth/callback" || params.queryItemValue("state")!=state){socket->disconnectFromHost();return;}
            server->close();
            socket->write("HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\nReturn to AgentSwarmManager for the result.\n");
            socket->disconnectFromHost();
            QString issued=params.queryItemValue("client_id",QUrl::FullyDecoded);
            if(issued.isEmpty())issued=client;
            QString code=params.queryItemValue("code",QUrl::FullyDecoded);
            if(code.isEmpty() || issued.isEmpty() || (!client.isEmpty() && issued!=client) || params.hasQueryItem("error")){
                log("ChatGPT sign-in canceled or invalid callback");server->deleteLater();return;
            }
            QUrlQuery grant;
            grant.addQueryItem("client_id",issued);grant.addQueryItem("grant_type","authorization_code");
            grant.addQueryItem("code",code);grant.addQueryItem("code_verifier",verifier);grant.addQueryItem("redirect_uri",redirect);
            exchange(net,server,grant,[=](QJsonObject tokens){
                auto fail=[=]{log("ChatGPT authorization incomplete");server->deleteLater();};
                QJsonObject record{{"client_id",issued}};
                if(!updateTokens(record,tokens)){fail();return;}
                auto parts=tokens["id_token"].toString().toLatin1().split('.');
                if(parts.size()!=3){fail();return;}
                auto header=QJsonDocument::fromJson(decode(parts[0])).object();
                auto claims=QJsonDocument::fromJson(decode(parts[1])).object();
                auto aud=claims["aud"];
                if(header["alg"]!="RS256" || header["kid"].toString().isEmpty() || claims["iss"]!=issuer ||
                   !(aud==issued || aud.toArray().contains(issued)) || claims["exp"].toInteger()<=QDateTime::currentSecsSinceEpoch() ||
                   claims["nonce"]!=nonce || claims["sub"].toString().isEmpty() ||
                   (!client.isEmpty() && existing["sub"]!=claims["sub"])){fail();return;}
                record["sub"]=claims["sub"];
                receive(net.get(request(issuer+"/.well-known/openid-configuration")),server,[=](QJsonObject discovery){
                    QUrl jwks(discovery["jwks_uri"].toString());
                    if(discovery["issuer"]!=issuer || jwks.scheme()!="https" || jwks.host()!="auth.openai.com"){fail();return;}
                    receive(net.get(request(jwks.toString())),server,[=](QJsonObject keys) mutable {
                        bool valid=false;
                        for(auto key:keys["keys"].toArray())
                            if(key.toObject()["kid"]==header["kid"] && signedBy(parts[0]+'.'+parts[1],decode(parts[2]),key.toObject()))valid=true;
                        if(!valid){fail();return;}
                        auto req=request(apiResource+"/models");
                        req.setRawHeader("Authorization","Bearer "+record["access_token"].toString().toUtf8());
                        receive(net.get(req),server,[=](QJsonObject catalog) mutable {
                            QJsonArray models;
                            for(auto value:catalog["models"].toArray()){
                                auto item=value.toObject();
                                if(item["visibility"]=="list" && !item["slug"].toString().isEmpty())models.append(item["slug"]);
                            }
                            if(models.isEmpty()){log("ChatGPT model catalog empty or unavailable");server->deleteLater();return;}
                            record["models"]=models;
                            if(credentials(providerName,record,true)){
                                log("ChatGPT Plus connected");
                                if(selectedProvider()==providerName)fillModels(model->currentText());
                            }
                            server->deleteLater();
                        });
                    });
                });
            });
        });
    });
    QTimer::singleShot(300000,server,[=]{log("ChatGPT authorization timed out");server->deleteLater();});
    QUrl url(issuer+"/api/accounts/authorize");url.setQuery(query);
    if(!QDesktopServices::openUrl(url)){server->deleteLater();log("Could not open the browser");}
    else log("ChatGPT authorization opened in the browser");
}

void ProjectPanel::plusRefresh(QString actor,QString payload){
    auto owner=coordinator?coordinator:this;
    if(owner->plusRefreshing){
        QTimer::singleShot(500,this,[=]{if(cancelled)unlock();else dispatch(actor,payload);});return;
    }
    QJsonObject record;
    if(!credentials(providerName,record)){unlock();return;}
    owner->plusRefreshing=true;
    QUrlQuery grant;
    grant.addQueryItem("grant_type","refresh_token");grant.addQueryItem("client_id",record["client_id"].toString());
    grant.addQueryItem("refresh_token",record["refresh_token"].toString());
    QPointer<ProjectPanel> worker=this;
    exchange(owner->net,owner,grant,[owner,worker,actor,payload,record](QJsonObject tokens) mutable {
        owner->plusRefreshing=false;
        bool ok=updateTokens(record,tokens) && owner->credentials(providerName,record,true);
        if(!worker)return;
        if(ok && !worker->cancelled)worker->dispatch(actor,payload);
        else {owner->log("ChatGPT session could not be renewed or the task was canceled");worker->unlock();}
    });
}

QJsonObject ProjectPanel::plusBody(QJsonObject body){
    auto messages=body["messages"].toArray();
    QString instructions=messages.takeAt(0).toObject()["content"].toString();
    QJsonObject result{{"input",messages},{"instructions",instructions},{"model",body["model"]},{"store",false},{"stream",true}};
    if(body.contains("max_tokens"))result["max_output_tokens"]=body["max_tokens"];
    QJsonArray tools;
    for(auto descriptor:body["tools"].toArray()){
        auto function=descriptor.toObject()["function"].toObject();
        function["type"]="function";tools.append(function);
    }
    if(!tools.isEmpty()){
        result["tools"]=QJsonArray{QJsonObject{{"type","namespace"},{"name","manager"},{"description","Manager operations"},{"tools",tools}}};
        // As with the other cloud providers: reading ten files one response at a time costs ten turns of the whole prompt.
        result["parallel_tool_calls"]=true;
    }
    if(body.contains("tool_choice"))result["tool_choice"]=body["tool_choice"];
    if(body.contains("reasoning_effort"))result["reasoning"]=QJsonObject{{"effort",body["reasoning_effort"]}};
    return result;
}

// Normalize the Plus stream into the reply shape consumed by the ordinary agent dispatch path.
QJsonObject ProjectPanel::plusResponse(QByteArray bytes){
    if(bytes.trimmed().startsWith('{'))return QJsonDocument::fromJson(bytes).object();
    for(auto line:bytes.split('\n')){
        if(!line.startsWith("data:"))continue;
        auto event=QJsonDocument::fromJson(line.mid(5).trimmed()).object();
        if(event["type"]!="response.completed" && event["type"]!="response.incomplete")continue;
        auto response=event["response"].toObject();
        auto usage=response["usage"].toObject();
        usage.insert("prompt_tokens",usage.value("input_tokens"));
        usage.insert("completion_tokens",usage.value("output_tokens"));
        if(response["status"]=="incomplete" && response["incomplete_details"].toObject()["reason"]=="max_output_tokens"){
            const QJsonObject message{{"role","assistant"},{"content",""}};
            return {{"usage",usage},{"choices",QJsonArray{QJsonObject{{"message",message},{"finish_reason","length"}}}}};
        }
        if(response["status"]!="completed")return {};
        QString text;
        QJsonArray calls;
        for(auto value:response["output"].toArray()){
            auto item=value.toObject();
            if(item["type"]=="message")
                for(auto part:item["content"].toArray())
                    if(part.toObject()["type"]=="output_text")text+=part.toObject()["text"].toString();
            if(item["type"]=="function_call")
                calls.append(QJsonObject{{"id",item["call_id"]},{"type","function"},{"function",QJsonObject{{"name",item["name"]},{"arguments",item["arguments"]}}}});
        }
        QJsonObject message{{"role","assistant"},{"content",text}};
        if(!calls.isEmpty())message["tool_calls"]=calls;
        return {{"usage",usage},{"choices",QJsonArray{QJsonObject{{"message",message},{"finish_reason",calls.isEmpty()?"stop":"tool_calls"}}}}};
    }
    return {};
}
