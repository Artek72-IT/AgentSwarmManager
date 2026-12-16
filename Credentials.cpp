#include "ProjectPanel.h"
#include "ui_Credentials.h"
#include "TestHooks.h"
#include "WebResearch.h"
#include "ProviderRequest.h"

void ProjectPanel::pollProviderStatus(bool deepSeek,bool openai){
    const auto get=[this](const QString &label,const QUrl &url,const QByteArray &key,
                          std::function<QString(const QJsonObject &)> format){
        QNetworkRequest request(url);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        request.setTransferTimeout(15000);
        request.setRawHeader("Authorization","Bearer "+key);
        auto reply=net.get(request);
        connect(reply,&QNetworkReply::finished,this,[this,reply,label,format,generation=tokenStatusGeneration]{
            reply->deleteLater();
            if(generation!=tokenStatusGeneration || localOnly->isChecked())return;
            const int status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            QString value;
            if(reply->error()==QNetworkReply::NoError && status==200)
                value=format(QJsonDocument::fromJson(reply->readAll()).object());
            if(value.isEmpty())
                value=status && status!=200?QString("unavailable (HTTP %1)").arg(status):"unavailable";
            providerTokenStatus[label]=label+" · "+value;
            renderTokenStatus();
        });
    };
    if(deepSeek){
        QJsonObject record;
        QByteArray key;
        if(credentials("DeepSeek",record)){
            key=record.value("key").toString().trimmed().toUtf8();
            if(key.isEmpty())key=qgetenv("DEEPSEEK_API_KEY").trimmed();
        }
        if(!testDeepSeekUrl().isEmpty()){
            providerTokenStatus["DeepSeek balance"]="DeepSeek balance · test replay server";
        }else if(!key.isEmpty()){
            get("DeepSeek balance",QUrl("https://api.deepseek.com/user/balance"),key,[](const QJsonObject &data){
                QStringList balances;
                for(const auto &entry:data.value("balance_infos").toArray()){
                    const auto balance=entry.toObject();
                    const QString currency=balance.value("currency").toString();
                    const QString amount=balance.value("total_balance").toString();
                    bool numeric=false;
                    amount.toDouble(&numeric);
                    if(numeric && (currency=="USD" || currency=="CNY"))balances.append(amount+" "+currency);
                }
                if(balances.isEmpty())return QString();
                return balances.join(" / ")+(data.value("is_available").toBool()?"":" · insufficient funds");
            });
        }else{
            providerTokenStatus["DeepSeek balance"]="DeepSeek balance · credential unavailable";
        }
    }else providerTokenStatus.remove("DeepSeek balance");

    const QByteArray adminKey=openai?qgetenv("OPENAI_ADMIN_KEY").trimmed():QByteArray();
    if(adminKey.isEmpty()){
        providerTokenStatus.remove("OpenAI usage");
        providerTokenStatus.remove("OpenAI costs");
        renderTokenStatus();
        return;
    }
    const QDateTime now=QDateTime::currentDateTimeUtc();
    const auto start=now.date().startOfDay(QTimeZone::utc()).toSecsSinceEpoch();
    const QString query="?start_time="+QString::number(start)+"&bucket_width=1d&limit=1";
    get("OpenAI usage",QUrl("https://api.openai.com/v1/organization/usage/completions"+query),adminKey,[](const QJsonObject &body){
        if(!body.value("data").isArray())return QString();
        qint64 input=0,output=0,cached=0;
        for(const auto &entry:body.value("data").toArray())
            for(const auto &value:entry.toObject().value("results").toArray()){
                const auto result=value.toObject();
                input+=result.value("input_tokens").toInteger();
                output+=result.value("output_tokens").toInteger();
                cached+=result.value("input_cached_tokens").toInteger();
            }
        const QLocale format;
        return QString("Organization, today (UTC): %1 input (%2 cached), %3 output")
            .arg(format.toString(input),format.toString(cached),format.toString(output));
    });
    get("OpenAI costs",QUrl("https://api.openai.com/v1/organization/costs"+query),adminKey,[](const QJsonObject &body){
        if(!body.value("data").isArray())return QString();
        QMap<QString,double> totals;
        for(const auto &entry:body.value("data").toArray())
            for(const auto &value:entry.toObject().value("results").toArray()){
                const auto amount=value.toObject().value("amount").toObject();
                const auto currency=amount.value("currency").toString().toUpper();
                if(currency.size()==3 && amount.value("value").isDouble())
                    totals[currency]+=amount.value("value").toDouble();
            }
        QStringList values;
        for(auto it=totals.constBegin();it!=totals.constEnd();++it)
            values.append(QLocale().toString(it.value(),'f',4)+" "+it.key());
        return "Organization, today (UTC): "+(values.isEmpty()?QString("No costs reported"):values.join(" / "));
    });
    renderTokenStatus();
}

// Keep provider credential storage separate from project prompts and job configuration.
bool ProjectPanel::credentials(QString service,QJsonObject &record,bool write){
    if(service!="OpenAI" && service!="DeepSeek" && service!="Claude" && service!="ChatGPT Plus" &&
       !WebResearch::services().contains(service))return false;
    QString dir=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QString file=dir+"/Credentials/"+service+".dpapi";
    if(service=="DeepSeek" && db.isOpen()){
        const QDir root(QFileInfo(db.databaseName()).absolutePath());
        const QFileInfo target(root.filePath("PrivateAgents/DeepSeek.dpapi"));
        if(target.exists() || target.isSymLink()){
            const QFileInfo directory(target.absolutePath());
            if(directory.isSymLink() || directory.isJunction() || target.isSymLink())return false;
            file=target.absoluteFilePath();
        }
    }
    if(!write && !QFileInfo::exists(file)){record={};return true;}
    QString data;
    if(write)data=QString::fromUtf8(QJsonDocument(record).toJson(QJsonDocument::Compact));
    if(!protectedFile("credentials/"+service,file,data,write))return false;
    if(!write){
        auto doc=QJsonDocument::fromJson(data.toUtf8());
        if(!doc.isObject()){log("Invalid credential format | "+service);return false;}
        record=doc.object();
    }
    return true;
}

bool ProjectPanel::setProjectDeepSeekKey(const QString &key){
    if(!db.isOpen())return false;
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    const QFileInfo directory(root.filePath("PrivateAgents"));
    const QFileInfo target(root.filePath("PrivateAgents/DeepSeek.dpapi"));
    if(!directory.isDir() || directory.isSymLink() || directory.isJunction() || target.isSymLink())return false;
    QString record=QString::fromUtf8(QJsonDocument(QJsonObject{{"key",key}}).toJson(QJsonDocument::Compact));
    if(!protectedFile("credentials/DeepSeek",target.absoluteFilePath(),record,true))return false;
    QJsonObject check;
    return credentials("DeepSeek",check) && check.value("key").toString()==key;
}

void ProjectPanel::credentialsDialog(){
    QDialog dialog(this);
    Ui::CredentialsForm ui;
    ui.setupUi(&dialog);
    auto &service=*ui.service;
    auto &user=*ui.user;
    auto &password=*ui.password;
    auto &key=*ui.key;
    auto &reveal=*ui.reveal;
    auto &status=*ui.status;
    auto &portal=*ui.portal;
    auto &save=*ui.save;
    auto &verify=*ui.verify;
    auto &useProvider=*ui.useProvider;
    service.addItems({"OpenAI","DeepSeek","Claude"});
    QSettings preferences("AgentSwarmManager","Credentials");
    const QString initial=preferences.value("ultimoProvider",selectedProvider()).toString();
    service.setCurrentText(initial=="DeepSeek" || initial=="Claude"?initial:QString("OpenAI"));
    connect(&reveal,&QCheckBox::toggled,&dialog,[&](bool visible){
        password.setEchoMode(visible?QLineEdit::Normal:QLineEdit::Password);
    });
    useProvider.setText("Assign this provider to "+current);
    ui.form->setRowVisible(&useProvider,!current.isEmpty());
    auto load=[&]{
        QJsonObject entry;
        bool ok=credentials(service.currentText(),entry);
        reveal.setChecked(false);
        user.setText(entry.value("user").toString());
        password.setText(entry.value("password").toString());
        key.setText(entry.value("key").toString());
        save.setEnabled(ok);
        status.setText(ok?"Save the key for the selected provider. Use the assignment button to set the agent's provider.":"Could not read the credential store.");
    };
    connect(&service,&QComboBox::currentTextChanged,&dialog,load);
    connect(&portal,&QPushButton::clicked,&dialog,[&]{
        const QString selected=service.currentText();
        auto url=selected=="OpenAI"?"https://platform.openai.com/api-keys":selected=="Claude"?
            "https://platform.claude.com/settings/keys":"https://platform.deepseek.com/api_keys";
        bool ok=QDesktopServices::openUrl(QUrl(url));
        log((ok?QString("Opened portal | "):QString("Could not open portal | "))+service.currentText());
    });
    connect(&save,&QPushButton::clicked,&dialog,[&]{
        QJsonObject entry{{"user",user.text()},{"password",password.text()},{"key",key.text().trimmed()}};
        bool ok=credentials(service.currentText(),entry,true);
        if(ok)preferences.setValue("ultimoProvider",service.currentText());
        status.setText(ok?"Credentials for "+service.currentText()+" saved.":"Save failed.");
        log(status.text()+" | "+service.currentText());
    });
    connect(&useProvider,&QPushButton::clicked,&dialog,[&]{
        selectProvider(service.currentText());
        if(this->save()){
            preferences.setValue("ultimoProvider",service.currentText());
            if(model->currentIndex()<0)model->setFocus(Qt::OtherFocusReason);
            dialog.accept();
        }else status.setText("Could not save agent settings. See the log.");
    });
    QNetworkAccessManager connection;
    connect(&verify,&QPushButton::clicked,&dialog,[&]{
        if(key.text().trimmed().isEmpty()){status.setText("Enter an API key to test.");return;}
        const bool openai=service.currentText()=="OpenAI";
        const bool claude=service.currentText()=="Claude";
        QNetworkRequest req(QUrl(openai?"https://api.openai.com/v1/models":claude?"https://api.anthropic.com/v1/models":
            "https://api.deepseek.com/models"));
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        req.setTransferTimeout(15000);
        if(claude){
            req.setRawHeader("x-api-key",key.text().trimmed().toUtf8());
            req.setRawHeader("anthropic-version",claudeApiVersion);
        }else req.setRawHeader("Authorization","Bearer "+key.text().trimmed().toUtf8());
        service.setEnabled(false);verify.setEnabled(false);useProvider.setEnabled(false);
        key.setEnabled(false);
        status.setText("Testing connection...");
        log("API credential check | "+service.currentText());
        auto reply=connection.get(req);
        connect(reply,&QNetworkReply::finished,&dialog,[&,reply]{
            int code=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            bool ok=reply->error()==QNetworkReply::NoError && code==200 &&
                QJsonDocument::fromJson(reply->readAll()).object().value("data").isArray();
            status.setText(ok?"Connection verified.":code?QString("Connection check failed (HTTP %1).").arg(code):"Network or TLS error.");
            log(status.text()+" | "+service.currentText());
            service.setEnabled(true);verify.setEnabled(true);key.setEnabled(true);useProvider.setEnabled(true);
            reply->deleteLater();
        });
    });
    load();
    dialog.exec();
}
