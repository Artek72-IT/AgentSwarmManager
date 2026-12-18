// Publishing tools and guides, their revisions, tested and private tools, HTML review.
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

// Archive the previous artifact pair before replacing it. Restore the pair if saving the guide or indexing fails.
bool ProjectPanel::publishTool(const QString &name,const QString &revision,const QString &job,
                               const QByteArray &tool,const QByteArray &guide,QString &error){
    const QString task=taskDirectory(),guides=QFileInfo(db.databaseName()).absolutePath()+"/GuideTool";
    error="Invalid name, source or guide";
    if(!validArtifactName(name) || QUuid(revision).isNull() || QUuid(job).isNull() ||
       tool.isEmpty() || guide.trimmed().isEmpty() || guide.size()>limit || !validText(guide) ||
       (!name.endsWith(".exe",Qt::CaseInsensitive) && (tool.size()>limit || !validText(tool))))return false;
    error="Tool or guide directory unavailable";
    if(!safeDirectory(QFileInfo(db.databaseName()).absolutePath()) || !artifactDirectory(task) || !artifactDirectory(guides))return false;
    const QString toolPath=task+"/"+name,guidePath=guides+"/"+name+".md";
    std::optional<QByteArray> previousTool,previousGuide;
    error="Could not read the previous version";
    if(QFileInfo::exists(toolPath) && !artifactBytes(toolPath,previousTool.emplace()))return false;
    if(QFileInfo::exists(guidePath) && !artifactBytes(guidePath,previousGuide.emplace()))return false;
    // A publication interrupted by a stop left its journal row: the previous pair was archived then, and the files on
    // disk may mix the new tool with the old guide. The same revision published again is not a new revision either.
    // In both cases nothing is archived (roadmap P1).
    QSqlQuery pending(db);
    error="Could not read the publication journal";
    if(!sql("SELECT 1 FROM publication_journal WHERE name=? UNION ALL "
            "SELECT 1 FROM published_tools WHERE name=? AND revision=?",{name,name,revision},&pending))return false;
    const bool republished=pending.next();
    pending.finish();
    error="Could not archive the previous revision";
    if(!republished && (previousTool!=tool || previousGuide!=guide) &&
       !archiveArtifacts(task,guides,name,previousTool,previousGuide))return false;
    error="Could not save the current version";
    if(!sql("INSERT OR REPLACE INTO publication_journal(name,revision) VALUES(?,?)",{name,revision}))return false;
    const QByteArray digest=QCryptographicHash::hash(tool,QCryptographicHash::Sha256).toHex();
    if(!saveArtifact(toolPath,tool))return false;
    testCrashPoint("publish.tool_saved");
    if(saveArtifact(guidePath,guide) && db.transaction()){
        if(sql("INSERT OR REPLACE INTO published_tools(name,revision,job,digest) VALUES(?,?,?,?)",
               {name,revision,job,QString::fromLatin1(digest)}) &&
           sql("DELETE FROM publication_journal WHERE name=?",{name}) && db.commit())return true;
        db.rollback();
    }
    const bool restoredTool=previousTool?saveArtifact(toolPath,*previousTool):QFile::remove(toolPath);
    const bool restoredGuide=previousGuide?saveArtifact(guidePath,*previousGuide):
        (!QFileInfo::exists(guidePath) || QFile::remove(guidePath));
    if(!restoredTool || !restoredGuide)error+=". Rollback incomplete. See Revisions.";
    else sql("DELETE FROM publication_journal WHERE name=?",{name});
    return false;
}

bool ProjectPanel::publishGuide(const QString &name,const QByteArray &guide,QString &error){
    const QString task=taskDirectory(),guides=QFileInfo(db.databaseName()).absolutePath()+"/GuideTool";
    error="Invalid name, guide or directory";
    if(!validArtifactName(name) || guide.trimmed().isEmpty() || guide.size()>limit || !validText(guide) ||
       !safeDirectory(QFileInfo(db.databaseName()).absolutePath()) || !artifactDirectory(guides))return false;
    const QString path=guides+"/"+name+".md";
    QByteArray previous;
    if(QFileInfo::exists(path)){
        error="Could not read the previous guide";
        if(!artifactBytes(path,previous))return false;
        if(previous==guide)return true;
        error="Could not archive the guide";
        if(!archiveArtifacts(task,guides,name,std::nullopt,previous))return false;
    }
    error="Could not save the guide";
    if(!saveArtifact(path,guide))return false;
    return true;
}

bool ProjectPanel::archiveRejectedTool(const QString &name){
    const QString file=snapshot["reviewLanguage"]=="cpp"?QFileInfo(name).completeBaseName()+".cpp":name;
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    const QString guides=root+"/GuideTool";
    return validArtifactName(file) && safeDirectory(root) && artifactDirectory(taskDirectory()) &&
        artifactDirectory(guides) && archiveArtifacts(taskDirectory(),guides,file,reviewSource.toUtf8(),reviewGuide.toUtf8());
}

QJsonArray ProjectPanel::testedTools(){
    QSqlQuery rows(db);
    QJsonArray result;
    if(!sql("SELECT name,revision,job,digest FROM published_tools ORDER BY name",{},&rows))return result;
    const QString guides=QFileInfo(db.databaseName()).absolutePath()+"/GuideTool";
    while(rows.next()){
        const QString name=rows.value(0).toString();
        if(!QFileInfo(QDir(taskDirectory()).filePath(name)).isFile() || !QFileInfo(guides+"/"+name+".md").isFile())continue;
        result.append(QJsonObject{{"file",name},{"revision",rows.value(1).toString()},
                                 {"job",rows.value(2).toString()},{"digest",rows.value(3).toString()}});
    }
    return result;
}

// Private tools are installed by the user in PrivateTools/<folder>/: the program (.py or .exe), GUIDA.md and tool.json
// {"program": "name.py", "secrets": ["VARIABLE", ...], "long_runs": {"commands": [...], "processes", "memory_mb",
// "hours"}} (the last optional: commands a web add-on may start as a long run, see AddonRuns.cpp). Agents see the name and the guide and run them with run_tool;
// their files stay outside the agents' file operations, and no review applies. The Manager passes each one only the
// secrets it declares, from its own environment, plus ASM_PRIVATE_DIR (the tool's data folder) and ASM_CALL_ID.
QJsonArray ProjectPanel::privateTools(){
    QJsonArray result;
    const QString root=QFileInfo(db.databaseName()).absolutePath()+"/PrivateTools";
    if(!QFileInfo(root).isDir() || !safeDirectory(root))return result;
    static const QRegularExpression variable(R"(\A[A-Z][A-Z0-9_]{1,63}\z)");
    const QStringList reserved={"PATH","SYSTEMROOT","WINDIR","TEMP","TMP","OPENAI_API_KEY","OPENAI_ADMIN_KEY",
        "DEEPSEEK_API_KEY","ANTHROPIC_API_KEY"};
    QSet<QString> names;
    for(const auto &published:testedTools())names.insert(published.toObject()["file"].toString().toCaseFolded());
    for(const auto &folder:QDir(root).entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDir::Name)){
        const QString dir=folder.absoluteFilePath();
        QFile manifest(dir+"/tool.json"),guideFile(dir+"/GUIDA.md");
        if(!safeDirectory(dir) || QFileInfo(manifest).isSymLink() || QFileInfo(guideFile).isSymLink() ||
           !manifest.open(QIODevice::ReadOnly) || manifest.size()>limit || !guideFile.open(QIODevice::ReadOnly) ||
           guideFile.size()>limit){
            log("Private tool ignored: tool.json or GUIDA.md missing | "+folder.fileName());continue;
        }
        const auto spec=QJsonDocument::fromJson(manifest.readAll()).object();
        const QByteArray guide=guideFile.readAll();
        const QString program=spec["program"].toString();
        const QString suffix=QFileInfo(program).suffix().toLower();
        QFile programFile(dir+"/"+program);
        if(!validArtifactName(program) || (suffix!="py" && suffix!="exe") || QFileInfo(programFile).isSymLink() ||
           !QFileInfo(programFile).isFile() || !validText(guide) || guide.trimmed().isEmpty() ||
           names.contains(program.toCaseFolded()) || !programFile.open(QIODevice::ReadOnly)){
            log("Private tool ignored: invalid program, guide or duplicate name | "+folder.fileName());continue;
        }
        QCryptographicHash digest(QCryptographicHash::Sha256);
        if(!digest.addData(&programFile)){log("Private tool ignored: unreadable program | "+folder.fileName());continue;}
        QJsonArray secrets;
        for(const auto &entry:spec["secrets"].toArray()){
            const QString secret=entry.toString();
            if(variable.match(secret).hasMatch() && !reserved.contains(secret) && !secret.startsWith("ASM_"))secrets.append(secret);
            else log("Private tool secret ignored | "+folder.fileName()+" | "+secret);
        }
        // "long_runs": the commands an add-on of the project may start with a long run (AddonRuns.cpp), and their limits.
        QJsonObject longRuns;
        {
            const auto declared=spec["long_runs"].toObject();
            QJsonArray commands;
            for(const auto &c:declared["commands"].toArray())
                if(c.isString() && !c.toString().isEmpty() && c.toString().size()<=40)commands.append(c);
            if(!commands.isEmpty())
                longRuns=QJsonObject{{"commands",commands},
                    {"processes",qBound(1,declared["processes"].toInt(8),32)},
                    {"memory_mb",qBound(256,declared["memory_mb"].toInt(4096),16384)},
                    {"hours",qBound(1,declared["hours"].toInt(12),72)}};
        }
        const QString hash=QString::fromLatin1(digest.result().toHex());
        names.insert(program.toCaseFolded());
        result.append(QJsonObject{{"file",program},{"dir",dir},{"secrets",secrets},{"digest",hash},{"long_runs",longRuns},
            {"guide",toolGuideMarkdown(QString::fromUtf8(guide)).trimmed()},
            {"revision",QUuid::createUuidV5(QUuid("6f1c2d3e-4b5a-4c6d-8e7f-90a1b2c3d4e5"),hash).toString(QUuid::WithoutBraces)}});
    }
    return result;
}

bool ProjectPanel::importLegacyArtifacts(){
    QSqlQuery done(db);
    if(!sql("SELECT done FROM artifact_migration",{},&done))return false;
    if(done.next())return true;
    done.finish();
    QSqlQuery rows(db);
    const QString query=R"SQL(
        SELECT r.task_id,r.operation_id,json_extract(r.details_json,'$.file'),
               json_extract(r.details_json,'$.toolName'),e.type,json_extract(e.details_json,'$.digest')
        FROM task_events r JOIN task_events e ON e.task_id=r.task_id AND
          ((e.type IN ('review.approved','review.revision_requested') AND json_extract(e.details_json,'$.source_run')=r.operation_id
            AND lower(json_extract(r.details_json,'$.file')) LIKE '%.py')
           OR (e.type='build.finished' AND e.operation_id=r.operation_id AND json_extract(e.details_json,'$.ok')=1))
        WHERE r.type='review.requested' AND NOT EXISTS
          (SELECT 1 FROM task_events u WHERE u.task_id=r.task_id AND u.operation_id=r.operation_id AND u.type='tool.reused')
        ORDER BY e.type='review.revision_requested',e.seq DESC
    )SQL";
    if(!sql(query,{},&rows))return false;
    const QString root=QFileInfo(db.databaseName()).absolutePath();
    const QString task=taskDirectory(),guides=root+"/GuideTool";
    if(!safeDirectory(root) || !artifactDirectory(task) || !artifactDirectory(guides))return false;
    QSet<QString> published,migratedSources;
    for(const auto &entry:testedTools())published.insert(entry.toObject()["file"].toString().toCaseFolded());
    while(rows.next()){
        QString job=rows.value(0).toString(),rev=rows.value(1).toString(),source=rows.value(2).toString();
        if(QUuid(job).isNull() || QUuid(rev).isNull())continue;
        bool native=rows.value(4).toString()=="build.finished";
        QString name=rows.value(3).toString();
        if(name.isEmpty())name=native?(source.isEmpty()?"tool":QFileInfo(source).completeBaseName())+".exe":source;
        if(!validArtifactName(name))continue;
        QByteArray tool,guide;
        const QString oldGuide=guides+"/"+rev;
        if(!safeDirectory(oldGuide) || !artifactBytes(oldGuide+"/USO.md",guide))continue;
        if(native){
            const QString build=root+"/asm-build/"+rev;
            if(!safeDirectory(root+"/asm-build") || !safeDirectory(build) || !artifactBytes(build+"/tool.exe",tool))continue;
            const auto digest=rows.value(5).toByteArray();
            if(!digest.isEmpty() && digest!=QCryptographicHash::hash(tool,QCryptographicHash::Sha256).toHex())continue;
        }else if(!validArtifactName(source) || !safeDirectory(task+"/"+job) ||
                 !artifactBytes(task+"/"+job+"/"+source,tool))continue;
        if(!native)migratedSources.insert((job+"/"+source).toCaseFolded());
        const QString key=name.toCaseFolded();
        if(rows.value(4).toString()=="review.revision_requested"){
            if(!archiveArtifacts(task,guides,name,tool,guide))return false;
        }else if(!published.contains(key)){
            QString error;
            if(!publishTool(name,rev,job,tool,guide,error)){log(name+" | "+error);return false;}
            published.insert(key);
        }else{
            QByteArray currentTool,currentGuide;
            if(artifactBytes(task+"/"+name,currentTool) && artifactBytes(guides+"/"+name+".md",currentGuide) &&
               currentTool==tool && currentGuide==guide)continue;
            if(!archiveArtifacts(task,guides,name,tool,guide))return false;
        }
    }
    rows.finish();
    for(const auto &folder:QDir(task).entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDir::Time)){
        if(QUuid(folder.fileName()).isNull() || !safeDirectory(folder.absoluteFilePath()))continue;
        for(const auto &file:QDir(folder.absoluteFilePath()).entryInfoList(QDir::Files|QDir::NoSymLinks)){
            const QString name=file.fileName();
            if(!validArtifactName(name) || migratedSources.contains((folder.fileName()+"/"+name).toCaseFolded()))continue;
            QByteArray bytes,current;
            if(!artifactBytes(file.absoluteFilePath(),bytes))continue;
            const QString target=task+"/"+name;
            if(AgentContents::isSourceFile(name) || QFileInfo::exists(target)){
                if(artifactBytes(target,current) && current==bytes)continue;
                if(!archiveArtifacts(task,guides,name,bytes,std::nullopt))return false;
            }else if(!saveArtifact(target,bytes))return false;
        }
    }
    const QRegularExpression imported(R"(\A(.+)-[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\z)",
                                      QRegularExpression::CaseInsensitiveOption);
    for(const auto &folder:QDir(guides).entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDir::Time)){
        const QString name=imported.match(folder.fileName()).captured(1);
        if(!validArtifactName(name) || !safeDirectory(folder.absoluteFilePath()))continue;
        QByteArray guide;
        if(!artifactBytes(folder.absoluteFilePath()+"/USO.md",guide))continue;
        const QString target=guides+"/"+name+".md";
        if(QFileInfo::exists(target)){
            QByteArray current;
            if(artifactBytes(target,current) && current==guide)continue;
            if(!archiveArtifacts(task,guides,name,std::nullopt,guide))return false;
        }else if(!saveArtifact(target,guide))return false;
    }
    return sql("INSERT INTO artifact_migration(done) VALUES(1)");
}

bool ProjectPanel::requestHtmlReview(const QString &actor,const QString &id,const QString &name,const QString &context){
    const auto extension=QFileInfo(name).suffix().toLower();
    if(!snapshot.value("inspectorEnabled").toBool(true) || !snapshot["reviewHtml"].toBool() ||
       (extension!="html" && extension!="htm"))return false;
    QString source,error;
    if(!taskFile(name,source,false,error)){
        assignmentFailed(actor,id,"Could not read HTML for review | "+error);
        return true;
    }
    approvedRevision.clear();
    reviewRun=id;
    reviewAuthor=actor;
    reviewSource=source;
    reviewGuide.clear();
    snapshot["reviewLanguage"]="html";
    snapshot["htmlReviewFile"]=name;
    snapshot["htmlReviewContext"]=context;
    timeline("review.requested",actor,id,{{"file",name},{"recipient","AgentInspector"}});
    dispatch("AgentInspector","Static HTML review | "+name+
        "\nUse review_source to report concrete violations in the source under your Markdown instructions.\n\n"+source);
    return true;
}
