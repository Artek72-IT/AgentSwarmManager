#include "ProjectPanel.h"
#include <windows.h>

namespace {
bool importableDocument(const QString &path){
    const QString suffix=QFileInfo(path).suffix().toLower();
    return suffix=="pdf" || suffix=="docx" || suffix=="doc";
}
}

QString ProjectPanel::pythonExecutable(){
    const QString configured=qEnvironmentVariable("ASM_PYTHON");
    if(!configured.isEmpty())return configured;
    const QDir installations(QDir::homePath()+"/AppData/Local/Python");
    for(const auto &directory:installations.entryList({"pythoncore-3.*-64"},QDir::Dirs,QDir::Name|QDir::Reversed)){
        const QString candidate=installations.filePath(directory+"/python.exe");
        if(QFileInfo(candidate).isFile())return candidate;
    }
    return QStandardPaths::findExecutable("python.exe");
}

QString ProjectPanel::archivedProjectDocument(const QString &path) const{
    const QString prefix=QString(projectDocumentsFolder)+"/";
    if(!path.startsWith(prefix,Qt::CaseInsensitive) || !path.endsWith(".txt",Qt::CaseInsensitive))return {};
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    if(path.endsWith(".ocr.txt",Qt::CaseInsensitive)){
        QSqlQuery row(db);
        if(!row.prepare("SELECT source_path FROM ocr_sources WHERE output_path=?"))return {};
        row.addBindValue(path);
        if(!row.exec() || !row.next())return {};
        const QString source=row.value(0).toString();
        const QFileInfo original(root.filePath(source));
        const QString ocrRoot=QDir(root.filePath("OCRFiles")).canonicalPath();
        if(source.startsWith("OCRFiles/",Qt::CaseInsensitive) && !root.canonicalPath().isEmpty() &&
           ocrRoot.startsWith(root.canonicalPath()+"/",Qt::CaseInsensitive) &&
           !original.isSymLink() && original.isFile() &&
           original.canonicalFilePath().startsWith(ocrRoot+"/",Qt::CaseInsensitive))return source;
        return {};
    }
    const QString original=path.mid(prefix.size()).chopped(4);
    if(!importableDocument(original))return {};
    const QString archive=prefix+QString(originalDocumentsFolder)+"/";
    const QString archiveRoot=QDir(root.filePath(archive)).canonicalPath();
    const QString projectRoot=root.canonicalPath();
    const QString result=archive+original;
    const QFileInfo file(root.filePath(result));
    if(projectRoot.isEmpty() || !archiveRoot.startsWith(projectRoot+"/",Qt::CaseInsensitive) || !file.isFile() ||
       file.isSymLink() || !file.canonicalFilePath().startsWith(archiveRoot+"/",Qt::CaseInsensitive))return {};
    return result;
}

// Run the Python converter as an asynchronous worker and use its progress messages to update the UI and project index.
void ProjectPanel::startDocumentImport(bool manualOcr,QJsonObject options,QByteArray testImage,
                                       std::function<void(bool,QString)> done){
    if(documentImport){
        if(manualOcr)showWorkflowProgress();
        return;
    }
    const auto showImportResult=[this,&done](const QString &result){
        beginWorkflowProgress("documents","Documents and OCR",result);
        finishWorkflowProgress("documents",result);
        if(done)done(false,result);
    };
    const QString prefix=QString(projectDocumentsFolder)+"/";
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    bool native=false;
    if(!manualOcr){
        options=loadOcrSettings();
        const auto files=projectFiles();
        native=std::any_of(files.constBegin(),files.constEnd(),[&](const QString &path){
            return path.startsWith(prefix,Qt::CaseInsensitive) && importableDocument(path) &&
                !QFileInfo(path).fileName().startsWith("~$");
        });
    }
    QString provider=(manualOcr || options["automatic"].toBool())?options["provider"].toString("local"):QString();
    if(provider!="local" && provider!="openai" && provider!="deepseek"){
        if(manualOcr){showImportResult("Invalid OCR provider.");return;}
        provider.clear();
    }
    if(!provider.isEmpty() && provider!="local" && localOnly->isChecked()){
        const QString reason="Cloud OCR is unavailable with Local inference only enabled.";
        if(manualOcr){showImportResult(reason);return;}
        log("Document import | "+reason);
        projectDocumentsStatus->setText(reason);
        provider.clear();
    }
    if(!provider.isEmpty() && testImage.isEmpty()){
        QDirIterator sources(root.filePath("OCRFiles"),{"*.pdf","*.png","*.jpg","*.jpeg","*.webp","*.bmp","*.docx"},
                             QDir::Files|QDir::NoSymLinks,QDirIterator::Subdirectories);
        if(!sources.hasNext()){
            if(manualOcr)showImportResult("No supported documents in OCRFiles.");
            provider.clear();
        }
    }
    if(!native && provider.isEmpty())return;
    if(provider=="local" && options["tesseract"].toString().isEmpty()){
        QString tesseract=QStandardPaths::findExecutable("tesseract.exe");
        if(tesseract.isEmpty()){
            const auto installed=QDir(qEnvironmentVariable("ProgramFiles")).filePath("Tesseract-OCR/tesseract.exe");
            if(QFileInfo(installed).isFile())tesseract=installed;
        }
        options["tesseract"]=tesseract;
    }
    if(provider=="local" && !QFileInfo(options["tesseract"].toString()).isAbsolute()){
        options["tesseract"]="";
    }
    options["provider"]=provider;
    options["native"]=native;
    options["dpi"]=qBound(120,options["dpi"].toInt(250),400);
    options["languages"]=options["languages"].toString("ita+eng");
    if(!testImage.isEmpty())options["image"]=QString::fromLatin1(testImage.toBase64());
    QFile script(":/templates/import_project_documents.py");
    const QString python=pythonExecutable();
    if(python.isEmpty() || !script.open(QIODevice::ReadOnly)){
        const QString reason=python.isEmpty()?"Python not found. Set ASM_PYTHON to the path of python.exe.":
            "The project document importer is unavailable.";
        projectDocumentsStatus->setText(reason);
        log("Document import | "+reason);
        showImportResult(reason);
        return;
    }
    auto process=new QProcess(this);
    documentImport=process;
    open->setEnabled(false);
    projectDocumentsStatus->setText(provider.isEmpty()?"Converting Word and PDF documents...":"Processing project documents and OCR...");
    beginWorkflowProgress("documents","Documents and OCR",projectDocumentsStatus->text());
    auto environment=QProcessEnvironment::systemEnvironment();
    environment.remove("OPENAI_API_KEY");
    environment.remove("OPENAI_ADMIN_KEY");
    environment.remove("DEEPSEEK_API_KEY");
    environment.remove("ANTHROPIC_API_KEY");
    process->setProcessEnvironment(environment);
    process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args){
        args->flags|=CREATE_NO_WINDOW;
    });
    struct ImportReport{
        int converted=0;
        int failed=0;
        int reused=0;
        int completed=0;
        int total=0;
        QString firstError;
        QString testResult;
    };
    auto report=std::make_shared<ImportReport>();
    const auto readReport=[this,process,report,options]{
        process->setReadChannel(QProcess::StandardOutput);
        while(process->canReadLine()){
            const auto item=QJsonDocument::fromJson(process->readLine()).object();
            if(item.contains("progress")){
                const auto progress=item["progress"].toObject();
                report->completed=progress["completed"].toInt();
                report->total=progress["total"].toInt();
                QString status=(progress["stage"]=="ocr"?QString("OCR | "):QString("Conversion | "))+
                    progress["source"].toString();
                if(progress.contains("page")){
                    status+=QString(" | Page %1 / %2").arg(progress["page"].toInt()).arg(progress["pages"].toInt());
                    if(progress["recognizing"].toBool())status+=" | Recognizing text";
                }
                updateWorkflowProgress("documents",status,report->completed,report->total);
            }else if(item.contains("ocr_image")){
                recognizeOcrPage(process,options,QByteArray::fromBase64(item["ocr_image"].toString().toLatin1()));
            }else if(item.contains("ocr_test")){
                report->testResult=item["ocr_test"].toString();
            }else if(item.contains("ocr_text")){
                const QString text="ProjectDocuments/"+item["ocr_text"].toString();
                const QString source="OCRFiles/"+item["ocr_source"].toString();
                QString result;
                if(!sql("INSERT OR REPLACE INTO ocr_sources(output_path,source_path) VALUES(?,?)",{text,source})){
                    ++report->failed;
                    result="Could not register the source of "+text;
                    if(report->firstError.isEmpty())report->firstError=result;
                }else if(item["unchanged"].toBool()){
                    ++report->reused;
                    result="Reused | "+text;
                }else{
                    ++report->converted;
                    result="OCR complete | "+text;
                    log("OCR | "+text+" | Original: "+source);
                }
                updateWorkflowProgress("documents",{},++report->completed,report->total,result);
            }else if(item.contains("error")){
                ++report->failed;
                const QString error=item["source"].toString()+": "+item["error"].toString();
                if(report->firstError.isEmpty())report->firstError=error;
                log("Document import | "+error);
                updateWorkflowProgress("documents",{},++report->completed,report->total,"Failed | "+error);
            }else if(item.contains("text")){
                ++report->converted;
                log("Document import | "+item["text"].toString()+" | Original: "+item["original"].toString());
                updateWorkflowProgress("documents",{},++report->completed,report->total,
                                       "Converted | ProjectDocuments/"+item["text"].toString());
                for(const auto &notice:item["notices"].toArray())log("Document import | "+notice.toString());
            }
        }
    };
    const auto finish=[this,process,report,readReport,done,testing=!testImage.isEmpty()](const QString &failure){
        if(documentImport!=process)return;
        readReport();
        documentImport.clear();
        if(ocrReply)ocrReply->abort();
        if(!failure.isEmpty())log("Document import | "+failure);
        if(report->converted>0)readProjectDocuments();
        QString message=QString("Documents converted: %1 | Reused: %2 | Conversion failures: %3")
            .arg(report->converted).arg(report->reused).arg(report->failed);
        if(!report->firstError.isEmpty())message+=" | "+report->firstError;
        if(!failure.isEmpty())message+=" | "+failure;
        projectDocumentsStatus->setText(message);
        finishWorkflowProgress("documents",testing && !report->testResult.isEmpty()?
            "OCR test complete | "+report->testResult:message);
        process->deleteLater();
        updateJobs();
        QTimer::singleShot(0,this,[this]{pump();});
        if(done)done(failure.isEmpty() && report->failed==0,message);
        if(testing){
            if(report->testResult.isEmpty())QMessageBox::warning(this,"OCR test",message);
            else QMessageBox::information(this,"OCR test","Recognized text:\n"+report->testResult);
        }
    };
    connect(process,&QProcess::readyReadStandardOutput,this,readReport);
    connect(process,&QProcess::errorOccurred,this,[finish,process](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)finish(process->errorString());
    });
    connect(process,&QProcess::finished,this,[finish,process](int code,QProcess::ExitStatus exit){
        QString failure;
        if(code!=0 || exit!=QProcess::NormalExit){
            failure=QString::fromUtf8(process->readAllStandardError()).trimmed().left(500);
            if(failure.isEmpty())failure="The document importer stopped before completing.";
        }
        finish(failure);
    });
    connect(process,&QProcess::started,this,[process,options]{
        process->write(QJsonDocument(options).toJson(QJsonDocument::Compact)+"\n");
    });
    process->start(python,{"-I","-X","utf8","-c",QString::fromUtf8(script.readAll()),root.filePath(projectDocumentsFolder),"with-settings"});
}
