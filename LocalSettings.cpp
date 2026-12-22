#include "ProjectPanel.h"
#include "ui_LocalSettings.h"

// Configure the local chat runtime. The decision model uses its own dialog, server process and port.
void ProjectPanel::localSettings(){
    QSettings settings("AgentSwarmManager","Locale");
    QDialog dialog(this);
    Ui::LocalSettingsForm ui;
    ui.setupUi(&dialog);
    const QDir directory(QCoreApplication::applicationDirPath()+"/AIModels");
    ui.directory->setText(QDir::toNativeSeparators(directory.absolutePath()));
    auto &models=*ui.models;
    auto &draftModel=*ui.draftModel;
    auto &draftMode=*ui.draftMode;
    auto &draftTokens=*ui.draftTokens;
    auto &apiPort=*ui.apiPort;
    auto &context=*ui.context;
    auto &slotsCount=*ui.slotsCount;
    auto &seed=*ui.seed;
    auto &maxOutput=*ui.maxOutput;
    auto &temp=*ui.temp;
    auto &repeatPenalty=*ui.repeatPenalty;
    auto &topK=*ui.topK;
    auto &reasoning=*ui.reasoning;
    auto &reasoningBudget=*ui.reasoningBudget;
    auto &noPreserve=*ui.noPreserve;
    auto &topP=*ui.topP;
    auto &minP=*ui.minP;
    auto &start=*ui.start;
    auto &stop=*ui.stop;
    auto &buttons=*ui.buttons;
    auto &progress=*ui.progress;
    const QRegularExpression shard("-([0-9]{5})-of-[0-9]{5}\\.gguf$",QRegularExpression::CaseInsensitiveOption);
    for(const auto &file:directory.entryInfoList({"*.gguf"},QDir::Files|QDir::NoSymLinks,QDir::Name|QDir::IgnoreCase)){
        const auto name=file.fileName();
        auto match=shard.match(name);
        if((!match.hasMatch() || match.captured(1)=="00001") && !name.startsWith("mmproj",Qt::CaseInsensitive))
            models.addItem(name,file.absoluteFilePath());
    }
    int saved=models.findData(settings.value("modelPath").toString());
    if(saved>=0)models.setCurrentIndex(saved);
    draftMode.addItem("Standard","draft-simple");
    draftMode.addItem("EAGLE-3","draft-eagle3");
    draftMode.addItem("DFlash","draft-dflash");
    draftMode.addItem("DSpark","draft-dspark");
    apiPort.setValue(port->value());
    reasoning.addItems({"default","minimal","low","medium","high","xhigh","max"});
    progress.hide();
    auto profileKey=[](const QString &path){return "profiles/"+QFileInfo(path).fileName();};
    QVariantMap defaults{{"port",port->value()},{"temp",0.8},{"topK",40},{"reasoningEffort","default"},
        {"repeatPenalty",1.0},{"context",16384},{"slots",1},{"noPreserve",true},{"topP",0.95},
        {"minP",0.05},{"seed",-1},{"maxOutput",2048},{"reasoningBudget",0},{"draftFile",QString()},
        {"draftMode","draft-simple"},{"draftTokens",0}};
    const QString previousPath=settings.value("modelPath").toString();
    QVariantMap legacy=defaults;
    for(auto it=legacy.begin();it!=legacy.end();++it)
        it.value()=settings.value(it.key(),it.value());
    auto updateDraftWidgets=[&]{
        const QString draft=draftModel.currentData().toString();
        const bool enabled=!draft.isEmpty() && draft!=ngramDrafter;
        draftMode.setEnabled(enabled);draftTokens.setEnabled(enabled);
    };
    connect(&draftModel,&QComboBox::currentIndexChanged,&dialog,updateDraftWidgets);
    auto load=[&]{
        QString path=models.currentData().toString();
        auto values=settings.value(profileKey(path),path==previousPath?legacy:defaults).toMap();
        {
            const QSignalBlocker updating(&draftModel);
            draftModel.clear();
            draftModel.addItem("Disabled",QString());
            draftModel.addItem("N-gram: repeats text already seen, no extra model",QString(ngramDrafter));
            for(int i=0;i<models.count();++i)
                if(i!=models.currentIndex())draftModel.addItem(models.itemText(i),models.itemText(i));
            const QString selected=values.value("draftFile").toString();
            int selectedIndex=draftModel.findData(selected);
            if(selectedIndex<0 && !selected.isEmpty()){
                draftModel.addItem(selected+" (unavailable)",selected);
                selectedIndex=draftModel.count()-1;
            }
            draftModel.setCurrentIndex(qMax(0,selectedIndex));
        }
        draftMode.setCurrentIndex(qMax(0,draftMode.findData(values.value("draftMode").toString())));
        draftTokens.setValue(values.value("draftTokens").toInt());
        updateDraftWidgets();
        apiPort.setValue(values.value("port",port->value()).toInt());
        context.setValue(values["context"].toInt());slotsCount.setValue(values["slots"].toInt());
        temp.setValue(values["temp"].toDouble());topK.setValue(values["topK"].toInt());
        repeatPenalty.setValue(values["repeatPenalty"].toDouble());reasoning.setCurrentText(values["reasoningEffort"].toString());
        noPreserve.setChecked(values["noPreserve"].toBool());
        reasoningBudget.setValue(values["reasoningBudget"].toInt());
        topP.setValue(values["topP"].toDouble());minP.setValue(values["minP"].toDouble());
        seed.setValue(values["seed"].toInt());maxOutput.setValue(values["maxOutput"].toInt());
    };
    connect(&models,&QComboBox::currentIndexChanged,&dialog,load);
    load();
    buttons.button(QDialogButtonBox::Save)->setEnabled(models.count()>0);
    auto apply=[&]{
        QString path=models.currentData().toString();
        const QString draftFile=draftModel.currentData().toString();
        if(!draftFile.isEmpty() && draftFile!=ngramDrafter){
            const QFileInfo draft(directory.filePath(draftFile));
            if(QFileInfo(draftFile).fileName()!=draftFile || !draft.isFile() || draft.isSymLink() ||
               draft.absoluteFilePath().compare(path,Qt::CaseInsensitive)==0){
                QMessageBox::warning(&dialog,"Local drafter","Select an available GGUF in AIModels other than the main model, or disable the drafter.");
                return false;
            }
        }
        if(!previousPath.isEmpty() && !settings.contains(profileKey(previousPath)))
            settings.setValue(profileKey(previousPath),legacy);
        QVariantMap values{{"port",apiPort.value()},{"temp",temp.value()},{"topK",topK.value()},
            {"reasoningEffort",reasoning.currentText()},{"reasoningBudget",reasoningBudget.value()},{"repeatPenalty",repeatPenalty.value()},
            {"context",context.value()},{"slots",slotsCount.value()},{"noPreserve",noPreserve.isChecked()},
            {"topP",topP.value()},{"minP",minP.value()},{"seed",seed.value()},{"maxOutput",maxOutput.value()},
            {"draftFile",draftFile},{"draftMode",draftMode.currentData().toString()},{"draftTokens",draftTokens.value()}};
        settings.setValue(profileKey(path),values);
        for(auto it=values.constBegin();it!=values.constEnd();++it)settings.setValue(it.key(),it.value());
        settings.setValue("modelPath",path);
        settings.setValue("autoStart",ui.autoStart->isChecked());
        settings.sync();
        if(settings.status()!=QSettings::NoError){QMessageBox::warning(&dialog,"Local profile","Could not save the profile.");return false;}
        port->setValue(apiPort.value());
        if(!path.isEmpty()){
            QString alias=QFileInfo(path).completeBaseName();
            selectProvider("Locale");fillModels(alias);
        }
        return save();
    };
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&]{if(apply())dialog.accept();});
    connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    ui.autoStart->setChecked(settings.value("autoStart",true).toBool());
    connect(&stop,&QPushButton::clicked,&dialog,[&]{stopLocalServer();});
    bool starting=false;
    QTimer startup;
    startup.setInterval(150);
    auto endStartup=[&]{
        startup.stop();
        starting=false;
        progress.hide();
        start.setEnabled(true);
        buttons.button(QDialogButtonBox::Save)->setEnabled(models.count()>0);
    };
    connect(&startup,&QTimer::timeout,&dialog,[&]{
        if(localModelState==LocalModel::Ready){
            endStartup();
            dialog.accept();
        }else if(localModelState!=LocalModel::Loading){
            endStartup();
            QMessageBox::warning(&dialog,"Local server","The server failed to start: "+localModelText()+". See the Manager log.");
        }
    });
    connect(&start,&QPushButton::clicked,&dialog,[&]{
        if(localServerRunning()){QMessageBox::information(&dialog,"Local server","Stop the Manager server before changing models.");return;}
        const QString path=models.currentData().toString();
        QString program=QStandardPaths::findExecutable("llama.exe");
        if(!QFileInfo(path).isFile() || program.isEmpty()){QMessageBox::information(&dialog,"Local server","Select a GGUF file and ensure llama.exe is on PATH.");return;}
        if(!apply())return;
        if(!startLocalServer()){QMessageBox::warning(&dialog,"Local server",localModelText());return;}
        starting=true;
        progress.show();
        start.setEnabled(false);
        buttons.button(QDialogButtonBox::Save)->setEnabled(false);
        startup.start();
    });
    dialog.exec();
    if(starting)stopLocalServer();
}
