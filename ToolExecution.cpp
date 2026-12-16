// Running an approved Python or C++ tool, or installing a package, in a confined process.
#include "TaskToolsShared.h"
#include "ProjectPanel.h"
#include "ReadTools.h"
#include "TestHooks.h"
#include "AgentContents.h"
#include "ExperimentChecks.h"
#include "ToolIndex.h"
#include "ProcessJob.h"
#include "Toolchain.h"
#include <QPdfWriter>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextDocumentWriter>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>
#include <windows.h>
#include <optional>

using namespace TaskToolsShared;

void ProjectPanel::toolExecute(ToolCall &call){
    QString &action=call.action;
    QString &actor=call.actor;
    QString &id=call.id;
    QJsonObject &args=call.args;
    QString &payload=call.payload;
    QString &name=call.name;
    QString &error=call.error;
    const auto finish=[f=call.finish](bool ok,QString result,const QString &readIdentity=QString()){f(ok,result,readIdentity);};
    // An execution request must refer to the current approved revision. Native execution also requires a matching build.
    const bool native=action=="run_cpp";
    const bool run=native || action=="run_python",install=action=="install_package";
    // A private tool (privateTools()) runs as the user installed it: no wrapper, its declared secrets, its data folder.
    const QJsonObject privateTool=snapshot.value("privateTool").toObject();
    const bool privateRun=run && !privateTool.isEmpty() && privateTool["revision"].toString()==approvedRevision;
    const QString privateProgram=privateRun?QDir(privateTool["dir"].toString()).filePath(privateTool["file"].toString()):QString();
    const QString package=args["package"].toString();
    const QString version=args["version"].toString();
    const QRegularExpression distribution(R"(\A[A-Za-z0-9][A-Za-z0-9._-]{0,100}\z)");
    const QRegularExpression release(R"(\A[0-9][A-Za-z0-9.+!_-]{0,60}\z)");
    if(run && (actor!="AgentMaster" || approvedRevision.isEmpty() || approvedRevision!=reviewRun ||
       args["revision"]!=approvedRevision || snapshot["reviewLanguage"]!=(native?"cpp":"python") || (native && snapshot["compiledRevision"]!=reviewRun))){
        finish(false,"Revision not authorized");return;
    }
    const QString outputName=args["output"].toString();
    if(run && !outputName.isEmpty()){
        // stdout can be saved in any enabled text format; generated documents and source files are excluded.
        const QString extension=QFileInfo(outputName).suffix().toLower();
        if(!validArtifactName(outputName) || AgentContents::isSourceFile(outputName) || generatedDocument(extension)){
            finish(false,"Invalid output name. Use a filename with an enabled text format, for example report.csv, "
                         "or omit output to receive stdout.");return;
        }
        if(extension!="txt" && !taskDocumentExtensions().contains("."+extension)){
            finish(false,"."+extension+" format disabled in "+documentConfigName+".");return;
        }
    }
    if(run && args["input"].toString().toUtf8().size()>limit){finish(false,"Input exceeds 64 KiB");return;}
    const bool manifest=run && args.contains("files");
    if(manifest && (!args["files"].isObject() || !args["input"].toString().isEmpty())){
        finish(false,"Pass the manifest as a files object and leave input empty.");return;
    }
    if(!run && (!distribution.match(package).hasMatch() || (install && !release.match(version).hasMatch()))){
        finish(false,"Invalid package name or version");return;
    }
    QByteArray input;
    const bool experiment=snapshot.contains("apiAssignment");
    QJsonObject resolved,inputHashes,stagedFiles;
    if(manifest && !toolFileManifest(args["files"].toObject(),input,resolved,error,experiment?&inputHashes:nullptr,&stagedFiles)){
        finish(false,error);return;
    }
    // Use a task-local venv outside the agent file namespace.
    const QString envDir=QFileInfo(db.databaseName()).absolutePath()+"/PythonEnvs/"+taskId;
    QString interpreter=envDir+"/Scripts/python.exe";
    if(!native && (!QFileInfo::exists(envDir+"/.asm-ready") || !QFileInfo::exists(interpreter))){
        const QString base=pythonExecutable();
        if(base.isEmpty()){finish(false,"Python not found. Set ASM_PYTHON to the path of python.exe.");return;}
        auto setup=new QProcess(this);
        QString jobError;
        if(!confineToJob(setup,ProcessJobPresets::pythonSetup,jobError)){
            setup->deleteLater();finish(false,"Could not confine the Python setup process | "+jobError);return;
        }
        auto setupEnv=QProcessEnvironment::systemEnvironment();
        setupEnv.remove("OPENAI_ADMIN_KEY");
        setup->setProcessEnvironment(setupEnv);
        pendingProcess=setup;
        connect(setup,&QProcess::errorOccurred,this,[=](QProcess::ProcessError e){
            if(e==QProcess::FailedToStart){setup->deleteLater();finish(false,"Could not start Python");}
        });
        connect(setup,&QProcess::finished,this,[=](int code,QProcess::ExitStatus status){
            setup->deleteLater();
            QSaveFile ready(envDir+"/.asm-ready");
            if(cancelled || code!=0 || status!=QProcess::NormalExit || !QFileInfo::exists(interpreter) ||
               !ready.open(QIODevice::WriteOnly) || !ready.commit()){
                finish(false,"Could not create the Python environment | "+QString::fromUtf8(setup->readAllStandardError().left(1200)));return;
            }
            localTool(action,actor,id,args,payload);
        });
        QTimer::singleShot(120000,setup,[setup]{if(setup->state()!=QProcess::NotRunning)setup->kill();});
        setup->start(base,{"-I","-m","venv",envDir});return;
    }
    if(!QDir().mkpath(taskDirectory())){finish(false,"Task folder unavailable");return;}
    if(manifest)timeline("tool.inputs",actor,id,{{"file",name},{"files",resolved},{"bytes",input.size()}});
    std::shared_ptr<QTemporaryDir> staging;
    // A tool runs in a folder of the task's build area: a resume after a stop removes what an interrupted run left there.
    const QString stagingRoot=QFileInfo(db.databaseName()).absolutePath()+"/asm-build/"+taskId;
    if(run && !QDir().mkpath(stagingRoot)){finish(false,"Temporary folder unavailable");return;}
    QStringList command{"-I","-X","utf8"};
    // Copy the binary into its working directory and check the staged bytes against the approved build digest.
    if(native){
        staging=std::make_shared<QTemporaryDir>(stagingRoot+"/run-XXXXXX");
        interpreter=staging->filePath("tool.exe");
        QFile candidate(privateRun?privateProgram:QDir(taskDirectory()).filePath(name));
        if(!staging->isValid() || !candidate.copy(interpreter)){finish(false,"Could not prepare the executable");return;}
        QFile staged(interpreter);
        QCryptographicHash digest(QCryptographicHash::Sha256);
        if(!staged.open(QIODevice::ReadOnly) || !digest.addData(&staged) ||
           QString::fromLatin1(digest.result().toHex())!=snapshot["compiledDigest"].toString()){
            finish(false,"Executable differs from the authorized build");return;
        }
        command.clear();
        if(!manifest)input=args["input"].toString().toUtf8();
    } else if(install){
        QString wheels=snapshot["wheels"].toString();
        if(!safeDirectory(wheels)){finish(false,"Approved wheel folder unavailable");return;}
        command<< "-m"<<"pip"<<"--isolated"<<"install"<<"--disable-pip-version-check"<<"--no-cache-dir"
               <<"--no-index"<<"--only-binary=:all:"<<"--find-links"<<wheels<<(package+"=="+version);
    } else if(!run){
        command<<"-c"<<"import sys,importlib.metadata as m\ntry: print(m.version(sys.argv[1]))\nexcept m.PackageNotFoundError: print('not installed')"<<package;
    } else {
        staging=std::make_shared<QTemporaryDir>(stagingRoot+"/run-XXXXXX");
        if(!staging->isValid() || !safeDirectory(staging->path())){finish(false,"Temporary folder unavailable");return;}
        if(privateRun){
            QFile program(privateProgram);
            QCryptographicHash digest(QCryptographicHash::Sha256);
            if(!program.open(QIODevice::ReadOnly) || !digest.addData(&program) ||
               QString::fromLatin1(digest.result().toHex())!=privateTool["digest"].toString()){
                finish(false,"The private tool changed while it was starting: run it again");return;
            }
            if(!manifest)input=args["input"].toString().toUtf8();
            command<<privateProgram;
        } else {
        const QString stdinText=manifest?QString::fromUtf8(input):args["input"].toString();
        QJsonObject texts;
        if(!manifest){
            const QStringList patterns={"*.txt","*.json","*.csv"};
            const QStringList taskFiles=QDir(taskDirectory()).entryList(patterns,QDir::Files|QDir::Hidden|QDir::System);
            for(const auto &file:taskFiles){
                QString value;
                if(!taskFile(file,value,false,error)){finish(false,"Input rejected | "+file+" | "+error);return;}
                texts.insert(file,value);
                if(experiment)inputHashes.insert("TaskFiles/"+file,sha256(value.toUtf8()));
            }
            const auto aliases=projectFileAliases();
            for(auto file=aliases.constBegin();file!=aliases.constEnd();++file){
                if(!QDir::match(patterns,file.value()))continue;
                QString value;
                if(!taskFile(file.value(),value,false,error,true)){finish(false,"Input rejected | "+file.key()+" | "+error);return;}
                texts.insert(file.key(),value);
                if(!texts.contains(file.value()))texts.insert(file.value(),value);
                if(experiment)inputHashes.insert(file.value(),sha256(value.toUtf8()));
            }
        }
        input=QJsonDocument(QJsonObject{{"source",reviewSource},{"inputs",texts},{"stdin",stdinText}}).toJson(QJsonDocument::Compact);
        // Reads come from the Manager's inputs or from plain names in the working folder; writes go only to plain names there.
        command<<"-S"<<"-B"<<"-c"<<R"PY(import io, json, os, pathlib, sys
sys.path.append(str(pathlib.Path(sys.executable).parents[1]/'Lib'/'site-packages'))
request = json.load(sys.stdin.buffer)
inputs = request['inputs']
input_text = request.get('stdin', '')
sys.stdin = io.TextIOWrapper(io.BytesIO(input_text.encode('utf-8')), encoding='utf-8')
if input_text in inputs:
    sys.argv.append(input_text)
real_open = open
# realpath gives one spelling of a folder: a short 8.3 name (C:\Users\RUNNER~1) and its long name compare equal.
working = os.path.normcase(os.path.realpath(os.getcwd()))
def plain_name(file):
    name = os.fspath(file) if not isinstance(file, int) else ''
    name = name.decode('utf-8') if isinstance(name, bytes) else str(name)
    if not name or name in ('.', '..'):
        return ''
    if not any(c in name for c in '/\\:'):
        return name
    # A path to a file of the working folder itself, absolute or built from the script's folder, names that file.
    full = os.path.abspath(name)
    base = os.path.basename(full)
    return base if os.path.normcase(os.path.realpath(os.path.dirname(full))) == working and base not in ('', '.', '..') else ''
def input_name(file):
    name = str(os.fspath(file)).replace('\\', '/') if not isinstance(file, int) else ''
    if name in inputs:
        return name
    local = plain_name(file)
    return local if local in inputs else ''
def manager_open(file, mode='r', buffering=-1, encoding=None, errors=None, newline=None):
    local = plain_name(file)
    if any(c in mode for c in 'wax+'):
        if not local:
            raise PermissionError('Write files by plain name in the working folder. The Manager saves them in TaskFiles.')
        return real_open(local, mode, buffering, encoding, errors, newline)
    known = input_name(file)
    if known:
        stream = io.BytesIO(inputs[known].encode('utf-8'))
        return stream if 'b' in mode else io.TextIOWrapper(stream, encoding=encoding or 'utf-8', errors=errors, newline=newline)
    if local and real_isfile(local):
        return real_open(local, mode, buffering, encoding, errors, newline)
    raise FileNotFoundError(str(file).replace('\\', '/'))
# The Manager's inputs exist for the tool's own checks too.
real_exists, real_isfile = os.path.exists, os.path.isfile
real_path_exists, real_path_is_file = pathlib.Path.exists, pathlib.Path.is_file
os.path.exists = lambda path: bool(input_name(path)) or real_exists(path)
os.path.isfile = lambda path: bool(input_name(path)) or real_isfile(path)
pathlib.Path.exists = lambda self, **options: bool(input_name(self)) or real_path_exists(self, **options)
pathlib.Path.is_file = lambda self, **options: bool(input_name(self)) or real_path_is_file(self, **options)
namespace = {'__name__':'__main__', '__file__':'tool.py', 'open':manager_open, 'task_inputs':inputs}
pathlib.Path.open = manager_open
exec(compile(request['source'], 'tool.py', 'exec'), namespace)
)PY";
        }
    }
    // Copy the declared input files into the working folder, read-only, so the tool can open them by plain name.
    QSet<QString> stagedNames{QStringLiteral("tool.exe")};
    if(run && staging){
        for(auto file=stagedFiles.constBegin();file!=stagedFiles.constEnd();++file){
            const QByteArray bytes=file.value().toString().toUtf8();
            QFile copy(staging->filePath(file.key()));
            if(!copy.open(QIODevice::WriteOnly|QIODevice::NewOnly) || copy.write(bytes)!=bytes.size()){
                finish(false,"Could not prepare the input file "+file.key()+" for the tool");return;
            }
            copy.close();
            copy.setPermissions(QFileDevice::ReadOwner|QFileDevice::ReadUser|QFileDevice::ReadGroup|QFileDevice::ReadOther);
            stagedNames.insert(file.key().toCaseFolded());
        }
    }
    // A private tool runs in an AppContainer: network, but only its own folder, its data, the working folder and what
    // it needs to start (the task's Python environment and the Python it was made from, or the runtime DLLs).
    const QString privateData=privateRun?privateTool["dir"].toString()+"/data":QString();
    AppContainerAccess container;
    if(privateRun){
        if(!QDir().mkpath(privateData) || !safeDirectory(privateData)){finish(false,"Private tool data folder unavailable");return;}
        container.network=true;
        container.writable={staging->path(),privateData};
        container.readable={privateTool["dir"].toString()};
        if(native){
            const QString compiler=Toolchain::compilerBin(QCoreApplication::applicationDirPath());
            if(!compiler.isEmpty())container.readable<<compiler;
            // Only the libraries beside the Manager, not its folder: that may hold the projects.
            const QDir application(QCoreApplication::applicationDirPath());
            for(const auto &library:application.entryList({"*.dll"},QDir::Files))container.readable<<application.filePath(library);
        } else {
            container.readable<<envDir;
            QFile config(envDir+"/pyvenv.cfg");
            if(config.open(QIODevice::ReadOnly|QIODevice::Text)){
                for(const auto &line:QString::fromUtf8(config.readAll()).split('\n')){
                    if(line.section('=',0,0).trimmed().compare("home",Qt::CaseInsensitive)==0)
                        container.readable<<line.section('=',1).trimmed();
                }
            }
        }
    }
    auto proc=new QProcess(this);
    {
        // Every process started for an agent runs in a Windows job: limits, no leftover children, no breakaway.
        QString jobError;
        if(!confineToJob(proc,run?ProcessJobPresets::tool:ProcessJobPresets::pythonSetup,jobError,privateRun?&container:nullptr)){
            proc->deleteLater();finish(false,"Could not confine the tool process | "+jobError);return;
        }
    }
    pendingProcess=proc;
    auto environment=QProcessEnvironment::systemEnvironment();
    if(run){
        QProcessEnvironment minimal;
        for(const auto &key:{"SystemRoot","WINDIR","TEMP","TMP"})if(environment.contains(key))minimal.insert(key,environment.value(key));
        if(native){  // a C++ tool finds Qt6Core.dll and the MinGW runtime beside the Manager, or in the compiler's folder
            const QString compiler=Toolchain::compilerBin(QCoreApplication::applicationDirPath());
            minimal.insert("PATH",(compiler.isEmpty()?QString():QDir::toNativeSeparators(compiler)+";")+
                QDir::toNativeSeparators(QCoreApplication::applicationDirPath())+";"+QDir(minimal.value("SystemRoot")).filePath("System32"));
        }
        environment=minimal;
    }
    environment.remove("OPENAI_API_KEY");environment.remove("DEEPSEEK_API_KEY");
    environment.remove("ANTHROPIC_API_KEY");environment.remove("OPENAI_ADMIN_KEY");
    if(privateRun){
        for(const auto &entry:privateTool["secrets"].toArray()){
            const QString value=qEnvironmentVariable(entry.toString().toLocal8Bit().constData());
            if(!value.isEmpty())environment.insert(entry.toString(),value);
        }
        environment.insert("ASM_PRIVATE_DIR",QDir::toNativeSeparators(privateData));
        // The container cannot write the user's TEMP: temporary files go to the working folder.
        environment.insert("TEMP",QDir::toNativeSeparators(staging->path()));
        environment.insert("TMP",QDir::toNativeSeparators(staging->path()));
        environment.insert("ASM_CALL_ID",id);
        // Windows needs these to create an AppContainer process; it gives the container its own folders in their place.
        for(const auto &key:{"USERPROFILE","LOCALAPPDATA"})
            if(QProcessEnvironment::systemEnvironment().contains(key))environment.insert(key,QProcessEnvironment::systemEnvironment().value(key));
    }
    proc->setProcessEnvironment(environment);
    proc->setWorkingDirectory(run?staging->path():taskDirectory());
    if(staging)connect(proc,&QObject::destroyed,[staging]{});
    proc->setProgram(interpreter);proc->setArguments(command);
    auto out=std::make_shared<QByteArray>(),err=std::make_shared<QByteArray>();
    auto drain=[proc,out,err]{
        auto append=[proc](QByteArray &target,QByteArray addition){
            target+=addition.left(qMax<qsizetype>(0,limit+1-target.size()));
            if(target.size()>limit && proc->state()!=QProcess::NotRunning)proc->kill();
        };
        append(*out,proc->readAllStandardOutput());append(*err,proc->readAllStandardError());
    };
    connect(proc,&QProcess::readyReadStandardOutput,proc,drain);
    connect(proc,&QProcess::readyReadStandardError,proc,drain);
    if(run && experiment){
        const QString revision=approvedRevision;
        const QString digest=native?snapshot.value("compiledDigest").toString():sha256(reviewSource.toUtf8());
        connect(proc,&QProcess::started,this,[=]{
            timeline("tool.revision_used",actor,id,{{"file",name},{"revision",revision},{"sha256",digest}});
            timeline("tool.execution_input",actor,id,{{"file",name},{"files",resolved},
                {"file_content_sha256",inputHashes},{"stdin_sha256",sha256(input)},{"bytes",input.size()}});
        });
    }
    connect(proc,&QProcess::started,proc,[proc,input]{proc->write(input);proc->closeWriteChannel();});
    if(run)connect(proc,&QProcess::started,proc,[]{testCrashPoint("tool.started");});
    QTimer::singleShot(120000,proc,[proc]{if(proc->state()!=QProcess::NotRunning)proc->kill();});
    connect(proc,&QProcess::errorOccurred,this,[=](QProcess::ProcessError e){
        if(e==QProcess::FailedToStart){proc->deleteLater();finish(false,"Could not start | "+proc->errorString());}
    });
    connect(proc,&QProcess::finished,this,[=](int code,QProcess::ExitStatus status){
        drain();proc->deleteLater();
        if(run && !cancelled){
            // The latest run of each tool in this task, for the flow clauses tool_exit and output_contains.
            auto runs=snapshot.value("toolRuns").toObject();
            runs[name.toCaseFolded()]=QJsonObject{{"code",status==QProcess::NormalExit?code:-1},
                                                  {"stdout",QString::fromUtf8(out->left(65536)).replace("\r\n","\n")}};
            snapshot["toolRuns"]=runs;
        }

        if(cancelled || status!=QProcess::NormalExit || code!=0 || out->size()>limit || err->size()>limit){
            // A tool that runs to completion and returns a non-zero code produced data (e.g. an expected error case),
            // not a Manager failure: the caller must not count it as a failed Master attempt.
            if(run && !cancelled && status==QProcess::NormalExit && out->size()<=limit && err->size()<=limit)
                snapshot["toolNonZeroExit"]=true;
            const QString jobNote=processJobExitNote(code);
            finish(false,QString("Local tool | code %1%4\nStdout:\n%2\nStderr:\n%3").arg(code)
                .arg(QString::fromUtf8(out->left(limit)),QString::fromUtf8(err->left(limit)),jobNote.isEmpty()?QString():" | "+jobNote));return;
        }
        if(run){
            QString text=QString::fromUtf8(*out),failure;
            QString actual;
            if(!validText(*out)){finish(false,"Stdout is not valid UTF-8");return;}
            // Windows text-mode streams turn \n into \r\n: keep the line breaks the tool meant to write.
            text.replace("\r\n","\n");
            approvedRevision.clear();
            // Collect the tool's own files first: a file it wrote wins over a copy of stdout with the same name.
            QStringList created,skipped,collected;
            if(staging)collectToolFiles(staging->path(),stagedNames,actor,id,name,created,skipped,&collected);
            const bool toolWroteOutput=!outputName.isEmpty() && collected.contains(outputName,Qt::CaseInsensitive);
            bool outputReplaced=false;
            if(!outputName.isEmpty() && !toolWroteOutput){
                if(!taskFile(outputName,text,true,failure,false,&actual,true)){finish(false,"Output could not be saved | "+failure);return;}
                outputReplaced=lastTaskFileReplaced;
                captureApiOutput(actual,outputName);
                timeline(outputReplaced?"file.replaced":"file.created",actor,id,{{"requested",outputName},{"actual",actual}});
            }
            testCrashPoint("tool.outputs_saved");
            const QString evidence=!actual.isEmpty()?actual:created.isEmpty()?QString():QString(created.first()).section(' ',0,0);
            if(!evidence.isEmpty() &&
               !recordProjectProgress("Manager","execution","Esecuzione di "+name+" completata (codice 0)."+
                                      (created.isEmpty()?QString():" File creati: "+created.join(", ")+"."),
                                      "TaskFiles/"+evidence,{},{},failure))
                log("Could not record tool execution in project progress | "+failure);
            QString storage=actual.isEmpty()?QString():"\nFile saved in TaskFiles: "+actual+
                (outputReplaced?" (replaces the version written earlier in this task"+
                    (actual.compare(outputName,Qt::CaseInsensitive)==0?QString(")"):"; "+outputName+" belongs to an earlier task)"):
                 actual.compare(outputName,Qt::CaseInsensitive)==0?QString():" (requested "+outputName+", already in use by an earlier task)");
            if(toolWroteOutput)storage+="\nstdout was not saved as "+outputName+": the tool wrote that file itself.";
            if(!created.isEmpty())storage+="\nFiles created by the tool and saved in TaskFiles: "+created.join(", ");
            if(!skipped.isEmpty())storage+="\nFiles created by the tool and not saved: "+skipped.join("; ");
            if(storage.isEmpty())
                storage="\nNo file saved. If the task requires a file, call write_file with stdout and the requested filename.";
            finish(true,"Eseguito "+name+" | exit code 0"+storage+"\n\nStdout (tool data):\n"+text);
        } else finish(true,install?"Installato "+package+"=="+version:QString::fromUtf8(*out).trimmed());
    });
    proc->start();
}
