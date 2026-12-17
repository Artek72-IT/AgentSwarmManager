#include "ProjectPanel.h"
#include "ui_WikiSettings.h"
#include "WebResearch.h"
#include <windows.h>

namespace {
const QString wikiRole="AgentWiki";
const QString wikiIndex="Wiki/Index.md";
const QString wikiIndexIntro="Schede aggiornate dal Manager su richiesta. Ogni scheda riporta la revisione della fonte.";

class WikiPreview : public QTextBrowser {
public:
    using QTextBrowser::QTextBrowser;
protected:
    QVariant loadResource(int,const QUrl &) override{return {};}
};

QString sourceNote(const QString &path){
    const QString name=QFileInfo(path).completeBaseName().left(48);
    QString slug=name;
    slug.replace(QRegularExpression("[^A-Za-z0-9_-]"),"-");
    const QString key=QString::fromLatin1(QCryptographicHash::hash(path.toCaseFolded().toUtf8(),
        QCryptographicHash::Sha256).toHex().left(20));
    return "Wiki/Fonti/"+slug+"-"+key+".md";
}

bool regularFolder(const QString &path){
    const DWORD attributes=GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    return attributes!=INVALID_FILE_ATTRIBUTES && (attributes&FILE_ATTRIBUTE_DIRECTORY) &&
        !(attributes&FILE_ATTRIBUTE_REPARSE_POINT);
}

bool wikiFilePresent(const QDir &root,const QString &path){
    const QFileInfo file(root.filePath(path));
    const QString projectPath=root.canonicalPath();
    return file.isFile() && !file.isSymLink() && !projectPath.isEmpty() &&
        file.canonicalFilePath().startsWith(projectPath+"/",Qt::CaseInsensitive);
}

bool ensureWiki(const QDir &root){
    const QString folder=root.filePath("Wiki"), notes=root.filePath("Wiki/Fonti");
    return regularFolder(root.absolutePath()) && root.mkpath("Wiki") && regularFolder(folder) &&
        root.mkpath("Wiki/Fonti") && regularFolder(notes);
}

bool saveWikiMarkdown(const QDir &root,const QString &name,const QByteArray &bytes){
    const QString path=root.filePath(name);
    const DWORD attributes=GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    if(attributes!=INVALID_FILE_ATTRIBUTES && (attributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)))return false;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit();
}

QString wikiHash(const QByteArray &bytes){
    return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}

QString escapedLabel(QString label){
    label.replace('\\',"\\\\");
    for(QChar marker:QString("[]*_`<>"))label.replace(marker,"\\"+QString(marker));
    return label;
}

QString revisionComment(const QString &digest){
    return "<!-- SHA-256: "+digest+" -->";
}

QString wikiSourceHeader(const QString &path){
    return "[Indice della Wiki](../Index.md)\n\nFonte: `"+path+"`\n\n";
}

QString openSourceLink(const QDir &root,const QString &path){
    if(!wikiFilePresent(root,path))return {};
    const QFileInfo original(root.filePath(path));
    const auto url=QUrl::fromLocalFile(original.absoluteFilePath()).toEncoded(QUrl::FullyEncoded);
    return "[Apri fonte](<"+QString::fromLatin1(url)+">)\n\n";
}

QString sourceLink(const QString &path,const QString &destination={}){
    const QFileInfo source(path);
    const QString title=escapedLabel(source.fileName());
    const QString label=destination.isEmpty()?title:"["+title+"]("+destination+")";
    return label+" — "+escapedLabel(source.path());
}

QString excerptPage(const QString &text,qsizetype offset,int pageChars,qint64 &nextOffset){
    nextOffset=-1;
    if(offset>=text.size())return "End of source. Use publish_wiki when the note is ready.";
    if(text.at(offset).isLowSurrogate())--offset;
    qsizetype end=qMin(offset+pageChars,text.size());
    if(end<text.size() && text.at(end).isLowSurrogate())--end;
    if(end<text.size())nextOffset=end;
    const QString next=nextOffset>=0?"More source pages are available. Call read_wiki_source to continue.":
        "End of source. Use publish_wiki when the note is ready.";
    QString excerpt=text.mid(offset,end-offset);
    excerpt.replace('\n',"\n> ");
    return next+"\n\nSource data:\n> "+excerpt;
}
}

ProjectPanel::WikiSettings ProjectPanel::WikiSettings::fromJson(const QJsonObject &values){
    WikiSettings settings;
    const auto number=[&values](const char *key,int fallback,int minimum,int maximum){
        return qBound(minimum,values.value(key).toInt(fallback),maximum);
    };
    settings.summaryTarget=number("summaryTarget",settings.summaryTarget,100,12000);
    settings.summaryLimit=number("summaryLimit",settings.summaryLimit,settings.summaryTarget,12000);
    settings.quoteLimit=number("quoteLimit",settings.quoteLimit,32,4000);
    settings.pageChars=number("pageChars",settings.pageChars,512,16000);
    settings.observationLimit=number("observationLimit",settings.observationLimit,100,3000);
    settings.publicationAttempts=number("publicationAttempts",settings.publicationAttempts,1,10);
    settings.relatedLinks=number("relatedLinks",settings.relatedLinks,0,50);
    settings.sourcesPerUpdate=number("sourcesPerUpdate",settings.sourcesPerUpdate,0,10000);
    settings.tokenBudget=number("tokenBudget",settings.tokenBudget,0,1000000000);
    settings.includeTaskFiles=values.value("includeTaskFiles").toBool(settings.includeTaskFiles);
    settings.webResearch=values.value("webResearch").toBool(settings.webResearch);
    const QString service=values.value("searchService").toString(settings.searchService);
    settings.searchService=WebResearch::services().contains(service)?service:WebResearch::tavily;
    settings.searchesPerRun=number("searchesPerRun",settings.searchesPerRun,1,500);
    settings.pagesPerRun=number("pagesPerRun",settings.pagesPerRun,1,500);
    settings.resultsPerSearch=number("resultsPerSearch",settings.resultsPerSearch,1,20);
    settings.topicChars=number("topicChars",settings.topicChars,500,40000);
    settings.researchTokenBudget=number("researchTokenBudget",settings.researchTokenBudget,0,1000000000);
    settings.researchBrief=values.value("researchBrief").toString().left(20000);
    return settings;
}

QJsonObject ProjectPanel::WikiSettings::toJson() const{
    return {{"summaryTarget",summaryTarget},{"summaryLimit",summaryLimit},{"quoteLimit",quoteLimit},
        {"pageChars",pageChars},{"observationLimit",observationLimit},{"publicationAttempts",publicationAttempts},
        {"relatedLinks",relatedLinks},{"sourcesPerUpdate",sourcesPerUpdate},{"tokenBudget",tokenBudget},
        {"includeTaskFiles",includeTaskFiles},{"webResearch",webResearch},{"searchService",searchService},
        {"searchesPerRun",searchesPerRun},{"pagesPerRun",pagesPerRun},{"resultsPerSearch",resultsPerSearch},
        {"topicChars",topicChars},{"researchTokenBudget",researchTokenBudget},{"researchBrief",researchBrief}};
}

bool ProjectPanel::loadWikiSettings(WikiSettings &settings){
    QSqlQuery row(db);
    if(!sql("SELECT options FROM wiki_settings WHERE id=1",{},&row))return false;
    if(!row.next())return true;
    const auto parsed=QJsonDocument::fromJson(row.value(0).toByteArray());
    if(!parsed.isObject())return false;
    settings=WikiSettings::fromJson(parsed.object());
    return true;
}

bool ProjectPanel::saveWikiSettings(const WikiSettings &settings){
    const QString json=QString::fromUtf8(QJsonDocument(settings.toJson()).toJson(QJsonDocument::Compact));
    if(!sql("INSERT OR REPLACE INTO wiki_settings(id,options) VALUES(1,?)",{json}))return false;
    initialPromptCache.remove(wikiRole);
    return true;
}

void ProjectPanel::showWikiSettings(){
    WikiSettings settings;
    if(!loadWikiSettings(settings)){
        QMessageBox::warning(this,"Wiki settings","Could not read the project Wiki settings.");return;
    }
    QDialog dialog(this);
    Ui::WikiSettingsForm ui;
    ui.setupUi(&dialog);
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    ui.location->setText(QDir::toNativeSeparators(root.filePath(wikiFolder)));
    auto includeTasks=ui.includeTasks;
    auto target=ui.target;
    auto limit=ui.limit;
    auto quote=ui.quote;
    auto links=ui.links;
    auto page=ui.page;
    auto observation=ui.observation;
    auto attempts=ui.attempts;
    auto sources=ui.sources;
    auto tokens=ui.tokens;
    auto buttons=ui.buttons;
    // Web research: AgentWiki searches the web and publishes topic notes (WikiResearch.cpp).
    auto researchBox=new QGroupBox("Web research",&dialog);
    auto researchForm=new QFormLayout(researchBox);
    auto webResearch=new QCheckBox("Allow AgentWiki to search and read the web",researchBox);
    auto service=new QComboBox(researchBox);
    service->addItems(WebResearch::services());
    auto serviceKey=new QLineEdit(researchBox);
    serviceKey->setEchoMode(QLineEdit::Password);
    auto keyPortal=new QPushButton("Get a key...",researchBox);
    auto keyRow=new QHBoxLayout;
    keyRow->addWidget(serviceKey,1);
    keyRow->addWidget(keyPortal);
    auto searches=new QSpinBox(researchBox);
    searches->setRange(1,500);
    auto pagesRead=new QSpinBox(researchBox);
    pagesRead->setRange(1,500);
    auto results=new QSpinBox(researchBox);
    results->setRange(1,20);
    auto topicSize=new QSpinBox(researchBox);
    topicSize->setRange(500,40000);
    topicSize->setSingleStep(500);
    auto researchTokens=new QSpinBox(researchBox);
    researchTokens->setRange(0,1000000000);
    researchTokens->setSingleStep(100000);
    researchTokens->setGroupSeparatorShown(true);
    researchTokens->setSpecialValueText("Same as Wiki updates");
    researchTokens->setToolTip("Tokens one web research run may use, separate from the budget of the project's tasks. "
                               "A recurring task's own budget, if set, takes precedence.");
    auto brief=new QPlainTextEdit(researchBox);
    brief->setPlaceholderText("What to research and how to organize the notes, for example a list of topics and the sections each note must have.");
    brief->setMinimumHeight(110);
    auto startResearch=new QPushButton("Save and start web research",researchBox);
    researchForm->addRow(webResearch);
    researchForm->addRow("Search service",service);
    researchForm->addRow("Search API key",keyRow);
    researchForm->addRow("Searches per run",searches);
    researchForm->addRow("Pages read per run",pagesRead);
    researchForm->addRow("Results per search",results);
    researchForm->addRow("Topic note characters",topicSize);
    researchForm->addRow("Token budget per research",researchTokens);
    researchForm->addRow("Research assignment",brief);
    researchForm->addRow(startResearch);
    ui.mainLayout->insertWidget(ui.mainLayout->indexOf(buttons),researchBox);
    const auto showKeyState=[=,this]{
        const bool saved=!searchKey(service->currentText()).isEmpty();
        serviceKey->setPlaceholderText(saved?"Saved (type to replace)":"Not set: paste the key here or set "+
                                       WebResearch::keyVariable(service->currentText()));
    };
    connect(service,&QComboBox::currentTextChanged,&dialog,[=]{serviceKey->clear();showKeyState();});
    connect(keyPortal,&QPushButton::clicked,&dialog,[=]{QDesktopServices::openUrl(QUrl(WebResearch::portal(service->currentText())));});
    const auto fill=[&](const WikiSettings &values){
        webResearch->setChecked(values.webResearch);
        service->setCurrentText(values.searchService);
        searches->setValue(values.searchesPerRun);
        pagesRead->setValue(values.pagesPerRun);
        results->setValue(values.resultsPerSearch);
        topicSize->setValue(values.topicChars);
        researchTokens->setValue(values.researchTokenBudget);
        brief->setPlainText(values.researchBrief);
        showKeyState();
        target->setValue(values.summaryTarget);
        limit->setValue(values.summaryLimit);
        quote->setValue(values.quoteLimit);
        links->setValue(values.relatedLinks);
        page->setValue(values.pageChars);
        observation->setValue(values.observationLimit);
        attempts->setValue(values.publicationAttempts);
        sources->setValue(values.sourcesPerUpdate);
        tokens->setValue(values.tokenBudget);
        includeTasks->setChecked(values.includeTaskFiles);
    };
    fill(settings);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults),&QPushButton::clicked,&dialog,[&]{fill(WikiSettings{});});
    const auto store=[&]()->bool{
        if(limit->value()<target->value()){
            QMessageBox::warning(&dialog,"Wiki settings","The hard limit must be at least the maximum shown to AgentWiki.");
            return false;
        }
        if(!serviceKey->text().trimmed().isEmpty()){
            QJsonObject record{{"key",serviceKey->text().trimmed()}};
            if(!credentials(service->currentText(),record,true)){
                QMessageBox::warning(&dialog,"Wiki settings","Could not save the search API key.");return false;
            }
            serviceKey->clear();
        }
        settings.webResearch=webResearch->isChecked();
        settings.searchService=service->currentText();
        settings.searchesPerRun=searches->value();
        settings.pagesPerRun=pagesRead->value();
        settings.resultsPerSearch=results->value();
        settings.topicChars=topicSize->value();
        settings.researchTokenBudget=researchTokens->value();
        settings.researchBrief=brief->toPlainText().trimmed();
        settings.summaryTarget=target->value();
        settings.summaryLimit=limit->value();
        settings.quoteLimit=quote->value();
        settings.relatedLinks=links->value();
        settings.pageChars=page->value();
        settings.observationLimit=observation->value();
        settings.publicationAttempts=attempts->value();
        settings.sourcesPerUpdate=sources->value();
        settings.tokenBudget=tokens->value();
        settings.includeTaskFiles=includeTasks->isChecked();
        if(!saveWikiSettings(settings)){
            QMessageBox::warning(&dialog,"Wiki settings","Could not save the project Wiki settings.");return false;
        }
        return true;
    };
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&]{if(store())dialog.accept();});
    connect(startResearch,&QPushButton::clicked,&dialog,[&]{
        if(!store())return;
        if(!save())return;
        QString error,brief;
        error=expandFilePlaceholders(settings.researchBrief,brief);
        if(!error.isEmpty() || !queueWikiResearch(brief,0,error)){QMessageBox::warning(&dialog,"Web research",error);return;}
        dialog.accept();
    });
    dialog.exec();
}

QStringList ProjectPanel::wikiPublishedPaths() const{
    if(!db.isOpen())return {};
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    if(!regularFolder(root.filePath(wikiFolder)))return {};
    QStringList paths;
    if(wikiFilePresent(root,wikiIndex))paths.append(wikiIndex);
    paths.append(researchNotePaths());
    if(!regularFolder(root.filePath("Wiki/Fonti")))return paths;
    QSqlQuery rows(db);
    if(rows.exec("SELECT path FROM wiki_sources WHERE status='available' AND sha256=published_sha ORDER BY path")){
        while(rows.next()){
            const QString source=rows.value(0).toString(),note=sourceNote(source);
            if(wikiFilePresent(root,source) && wikiFilePresent(root,note))paths.append(note);
        }
    }
    return paths;
}

bool ProjectPanel::readWikiNote(const QString &path,QString &text,QString &error){
    if(!wikiPublishedPaths().contains(path)){
        error="Wiki page unavailable. Start with Wiki/Index.md or use search_wiki to find a published note.";
        return false;
    }
    if(!taskFile(path,text,false,error,true,nullptr,false,nullptr,nullptr,false,2*1024*1024))return false;
    if(path==wikiIndex && text.section('\n',0,3).contains(wikiIndexIntro))return wikiIndexMarkdown(text,error);
    return true;
}

bool ProjectPanel::readWikiPage(const QString &path,const QString &offset,QString &result,QString &error){
    bool valid=false;
    const qint64 start=offset.toLongLong(&valid);
    if(!valid || start<0){error="Use a nonnegative Wiki character offset.";return false;}
    QString note;
    if(!readWikiNote(path,note,error))return false;
    if(start>=note.size()){
        result="End of Wiki page: "+path;
        return true;
    }
    const qsizetype first=start>0 && note.at(start).isLowSurrogate()?start-1:start;
    auto end=qMin(first+3000,note.size());
    if(end<note.size() && note.at(end).isLowSurrogate())--end;
    QString excerpt=note.mid(first,end-first);
    excerpt.replace('\n',"\n> ");
    result="Wiki page: "+path+"\n"+
        (end<note.size()?"Next offset: "+QString::number(end)+"\n":"End of page.\n")+
        "\nPublished note data:\n> "+excerpt;
    return true;
}

// Search published Wiki notes with pagination. This is the same interface used by the Master and by automatic consultation.
bool ProjectPanel::searchWiki(const QString &query,qint64 offset,QJsonArray &matches,qint64 &next,QString &error){
    matches={};
    next=-1;
    const QString needle=query.trimmed();
    if(needle.size()>160 || offset<0){error="Use a Wiki query of up to 160 characters and a nonnegative offset.";return false;}
    const auto paths=wikiPublishedPaths();
    if(paths.isEmpty()){error="No published Wiki is available for this project.";return false;}
    qint64 found=0;
    for(const auto &path:paths){
        if(path==wikiIndex)continue;
        QString body,readError;
        if(!taskFile(path,body,false,readError,true))continue;
        const auto location=body.indexOf(needle,0,Qt::CaseInsensitive);
        if(!needle.isEmpty() && location<0 && !path.contains(needle,Qt::CaseInsensitive))continue;
        if(found++<offset)continue;
        if(matches.size()==12){next=found-1;break;}
        const QString title=body.section('\n',0,0).trimmed();
        const QString excerpt=needle.isEmpty()?QString():body.mid(qMax<qsizetype>(0,location-55),180).simplified();
        matches.append(QJsonObject{{"path",path},{"title",title.startsWith("# ")?title.mid(2):QFileInfo(path).completeBaseName()},
            {"excerpt",excerpt}});
    }
    return true;
}

void ProjectPanel::showWikiBrowser(){
    if(!apiProjectReady)return;
    const QString project=db.databaseName();
    QDialog dialog(this);
    dialog.setWindowTitle("Project Wiki");
    dialog.resize(970,630);
    auto layout=new QVBoxLayout(&dialog);
    auto bar=new QHBoxLayout;
    auto query=new QLineEdit(&dialog);
    query->setPlaceholderText("Search published notes");
    query->setMaxLength(160);
    auto find=new QPushButton("Search",&dialog);
    auto index=new QPushButton("Index",&dialog);
    auto more=new QPushButton("More results",&dialog);
    bar->addWidget(query,1);
    bar->addWidget(find);
    bar->addWidget(index);
    bar->addWidget(more);
    layout->addLayout(bar);
    auto split=new QSplitter(&dialog);
    auto notes=new QListWidget(split);
    auto body=new WikiPreview(split);
    body->setOpenLinks(false);
    split->setStretchFactor(1,1);
    layout->addWidget(split,1);
    auto status=new QLabel(&dialog);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto buttons=new QDialogButtonBox(QDialogButtonBox::Close,&dialog);
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    QString currentPath=wikiIndex,activeQuery;
    qint64 next=-1;
    const auto load=[&](const QString &path){
        QString text,error;
        if(db.databaseName()!=project || !apiProjectReady){dialog.reject();return;}
        if(!readWikiNote(path,text,error)){
            body->setPlainText(error);
            return;
        }
        currentPath=path;
        auto features=QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub);
        features.setFlag(QTextDocument::MarkdownNoHTML);
        body->document()->setMarkdown(text,features);
    };
    const auto showMatches=[&](qint64 offset){
        if(db.databaseName()!=project || !apiProjectReady){dialog.reject();return;}
        QJsonArray page;
        QString error;
        if(offset==0)notes->clear();
        if(searchWiki(activeQuery,offset,page,next,error)){
            for(const auto &value:page){
                const auto hit=value.toObject();
                auto item=new QListWidgetItem(hit.value("title").toString(),notes);
                item->setData(Qt::UserRole,hit.value("path").toString());
                const QString excerpt=hit.value("excerpt").toString();
                if(!excerpt.isEmpty())item->setToolTip("<p>"+excerpt.toHtmlEscaped()+"</p>");
            }
            status->setText(notes->count()?QString("%1 published notes shown.").arg(notes->count()):"No matching notes.");
        }else status->setText(error);
        more->setEnabled(next>=0);
    };
    const auto startSearch=[&]{activeQuery=query->text();showMatches(0);};
    connect(query,&QLineEdit::returnPressed,&dialog,startSearch);
    connect(find,&QPushButton::clicked,&dialog,startSearch);
    connect(index,&QPushButton::clicked,&dialog,[&]{load(wikiIndex);});
    connect(more,&QPushButton::clicked,&dialog,[&]{if(next>=0)showMatches(next);});
    connect(notes,&QListWidget::currentItemChanged,&dialog,[&](QListWidgetItem *item){
        if(item)load(item->data(Qt::UserRole).toString());
    });
    connect(body,&QTextBrowser::anchorClicked,&dialog,[&](const QUrl &url){
        if(url.isRelative() && !url.path().isEmpty())
            load(QDir::cleanPath(QFileInfo(currentPath).path()+"/"+url.path()));
    });
    showMatches(0);
    load(wikiIndex);
    dialog.exec();
}

bool ProjectPanel::refreshWikiNoteHeaders(){
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    if(!regularFolder(root.filePath(wikiFolder)) || !regularFolder(root.filePath("Wiki/Fonti")))return true;
    QSqlQuery rows(db);
    if(!sql("SELECT path,published_sha FROM wiki_sources WHERE published_sha<>''",{},&rows))return false;
    bool success=true;
    while(rows.next()){
        const QString path=rows.value(0).toString(), digest=rows.value(1).toString();
        const QString note=sourceNote(path);
        if(!QFileInfo::exists(root.filePath(note)))continue;
        QString text,error;
        QByteArray bytes;
        if(!taskFile(note,text,false,error,true,nullptr,false,nullptr,&bytes)){
            log("Could not read Wiki note metadata | "+note+" | "+error);
            success=false;
            continue;
        }
        const QByteArray visible=("SHA-256: `"+digest+"`").toUtf8();
        const QByteArray anchor=wikiSourceHeader(path).toUtf8();
        const QByteArray hidden=revisionComment(digest).toUtf8();
        const QString original=archivedProjectDocument(path);
        const QByteArray link=openSourceLink(root,original.isEmpty()?path:original).toUtf8();
        for(const QByteArray &lineEnding:QList<QByteArray>{"\n","\r\n"}){
            QByteArray header=anchor;
            if(lineEnding=="\r\n")header.replace("\n",lineEnding);
            const auto headerStart=bytes.indexOf(header);
            if(headerStart<0)continue;
            const auto start=headerStart+header.size();
            auto metadataStart=start;
            if(QByteArrayView(bytes).sliced(start).startsWith("[Apri fonte](<file:")){
                const auto endOfLine=bytes.indexOf(lineEnding,start);
                if(endOfLine<0 || !bytes.mid(start,endOfLine-start).endsWith(">)") ||
                   !QByteArrayView(bytes).sliced(endOfLine).startsWith(lineEnding+lineEnding))continue;
                metadataStart=endOfLine+2*lineEnding.size();
            }
            const QByteArray suffix=lineEnding+lineEnding+"## Sintesi"+lineEnding;
            const auto revision=QByteArrayView(bytes).sliced(metadataStart);
            const qsizetype metadataSize=revision.startsWith(hidden+suffix)?hidden.size():
                revision.startsWith(visible+suffix)?visible.size():0;
            if(!metadataSize)continue;
            QByteArray replacement=link;
            if(lineEnding=="\r\n")replacement.replace("\n",lineEnding);
            replacement+=hidden;
            const auto previousSize=metadataStart+metadataSize-start;
            if(bytes.mid(start,previousSize)==replacement)break;
            bytes.replace(start,previousSize,replacement);
            if(!saveWikiMarkdown(root,note,bytes)){
                log("Could not refresh Wiki source link | "+note);
                success=false;
            }
            break;
        }
    }
    return success;
}

bool ProjectPanel::wikiIndexMarkdown(QString &text,QString &error){
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    error="Could not read the Wiki source catalog.";
    QSqlQuery rows(db);
    if(!sql("SELECT path,sha256,published_sha,status FROM wiki_sources ORDER BY path",{},&rows))return false;
    QStringList current,pending,unavailable;
    while(rows.next()){
        const QString path=rows.value(0).toString();
        const QString note=sourceNote(path);
        const bool exists=wikiFilePresent(root,note);
        const QString entry="- "+sourceLink(path,exists?note.mid(5):QString());
        const QString status=rows.value(3).toString();
        if(status=="excluded")unavailable.append(entry+" (esclusa dalle impostazioni)");
        else if(status=="missing" || !wikiFilePresent(root,path))
            unavailable.append("- "+sourceLink(path)+" (fonte rimossa o non disponibile)");
        else if(status=="changed")
            pending.append(entry+" (fonte cambiata dopo la scansione)");
        else if(status!="available")unavailable.append(entry+" (fonte illeggibile o non supportata)");
        else if(rows.value(1)==rows.value(2) && exists)current.append(entry);
        else pending.append(entry+(exists?" (scheda di una revisione precedente)":""));
    }
    text="# Wiki del progetto\n\n"+wikiIndexIntro+"\n";
    QStringList topics,pages;
    for(const auto &path:researchNotePaths())
        (path.startsWith("Wiki/Argomenti/")?topics:pages).append("- ["+QFileInfo(path).completeBaseName()+"](<"+path.mid(5)+">)");
    if(!topics.isEmpty())text+="\n## Argomenti\n\n"+topics.join('\n')+"\n";
    if(!pages.isEmpty())text+="\n## Pagine web lette\n\n"+pages.join('\n')+"\n";
    for(const auto &section:QList<QPair<QString,QStringList>>{
            {"Schede aggiornate",current},{"Da aggiornare",pending},{"Fonti non disponibili",unavailable}}){
        text+="\n## "+section.first+"\n\n"+(section.second.isEmpty()?QString("Nessuna."):section.second.join('\n'))+"\n";
    }
    error.clear();
    return true;
}

bool ProjectPanel::refreshWikiIndex(QString &error){
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    QString text;
    if(!wikiIndexMarkdown(text,error))return false;
    if(ensureWiki(root) && saveWikiMarkdown(root,wikiIndex,text.toUtf8()))return true;
    error="Could not update "+wikiIndex;
    return false;
}

// Select sources whose revisions need processing and skip unchanged publications.
bool ProjectPanel::scanWiki(QJsonArray &pending,int &skipped,QString &error,bool includeTaskFiles){
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    error="Could not scan project sources for the Wiki.";
    if(!ensureWiki(root))return false;
    QStringList sources;
    for(const auto &path:projectFiles())
        if(path.startsWith("ProjectDocuments/",Qt::CaseInsensitive) && path.compare(progressDocument,Qt::CaseInsensitive)!=0)
            sources.append(path);
    if(includeTaskFiles && regularFolder(root.filePath("TaskFiles"))){
        const auto files=QDir(root.filePath("TaskFiles")).entryList({"*.md","*.txt","*.csv","*.tsv","*.json"},
            QDir::Files|QDir::NoSymLinks);
        for(const auto &file:files)sources.append("TaskFiles/"+file);
    }
    sources.sort(Qt::CaseInsensitive);
    if(!db.transaction())return false;
    auto rollback=[this]{db.rollback();return false;};
    if(!sql("UPDATE wiki_sources SET status='missing'"))return rollback();
    if(!includeTaskFiles && !sql("UPDATE wiki_sources SET status='excluded' WHERE path LIKE 'TaskFiles/%'"))
        return rollback();
    for(const auto &path:sources){
        QString source,readError;
        QByteArray bytes;
        const int maxTextBytes=archivedProjectDocument(path).isEmpty()?0:importedTextLimit;
        const bool readable=taskFile(path,source,false,readError,true,nullptr,false,nullptr,&bytes,false,maxTextBytes) &&
            !source.trimmed().isEmpty();
        if(!readable)++skipped;
        if(!sql("INSERT INTO wiki_sources(path,sha256,status) VALUES(?,?,?) ON CONFLICT(path) DO UPDATE SET "
                "path=excluded.path, sha256=excluded.sha256, status=excluded.status",
                {path,readable?wikiHash(bytes):QStringLiteral(""),readable?"available":"unreadable"}))
            return rollback();
    }
    if(!db.commit())return rollback();
    QSqlQuery rows(db);
    if(!sql("SELECT path,sha256,published_sha FROM wiki_sources WHERE status='available' ORDER BY path",{},&rows))return false;
    while(rows.next()){
        const QString path=rows.value(0).toString(), digest=rows.value(1).toString();
        if(digest!=rows.value(2).toString() || !QFileInfo(root.filePath(sourceNote(path))).isFile())
            pending.append(QJsonObject{{"path",path},{"sha256",digest}});
    }
    return refreshWikiIndex(error);
}

void ProjectPanel::openWikiFolder(){
    QString error;
    if(!refreshWikiNoteHeaders() || !refreshWikiIndex(error)){
        if(error.isEmpty())error="Could not refresh the Wiki source links.";
        QMessageBox::warning(this,"Project Wiki",error);
        return;
    }
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    if(!QDesktopServices::openUrl(QUrl::fromLocalFile(root.filePath(wikiFolder))))
        log("Could not open the project Wiki folder.");
}

void ProjectPanel::enqueueWiki(){
    if(!documentImport && !save())return;
    QString message;
    const int queued=queueWikiUpdate(message);
    if(queued==0)QMessageBox::information(this,"Project Wiki",message);
    else if(queued<0)QMessageBox::warning(this,"Project Wiki",message);
}

int ProjectPanel::queueWikiUpdate(QString &message,QString *queued){
    if(documentImport){message="Wait for the current document import to finish.";return 0;}
    QSqlQuery running(db);
    if(!sql("SELECT 1 FROM jobs WHERE actor=? AND state IN ('in coda','attivo','interrotto') LIMIT 1",{wikiRole},&running)){
        message="Could not read the task queue.";return -1;
    }
    if(running.next()){message="A Wiki update or web research is already queued, running or interrupted.";return 0;}
    running.finish();
    QJsonObject data;
    QString error;
    if(!taskConfiguration(data,error)){message=error.isEmpty()?QString("Agent configuration unavailable."):error;return -1;}
    const auto settings=WikiSettings::fromJson(data["wikiSettings"].toObject());
    QJsonArray pending;
    int skipped=0;
    if(!scanWiki(pending,skipped,error,settings.includeTaskFiles)){message=error;return -1;}
    const QString skippedText=QString("Sources skipped: %1.").arg(skipped);
    if(pending.isEmpty()){message="The Wiki is up to date. "+skippedText;return 0;}
    if(settings.sourcesPerUpdate>0 && pending.size()>settings.sourcesPerUpdate){
        data["wikiDeferred"]=pending.size()-settings.sourcesPerUpdate;
        while(pending.size()>settings.sourcesPerUpdate)pending.removeLast();
    }
    data["wikiPending"]=pending;
    data["wikiPosition"]=0;
    data["wikiSkipped"]=skipped;
    data["web"]=false;
    if(!queueProjectJob(wikiRole,data,settings.tokenBudget,queued)){message="Could not queue AgentWiki.";return -1;}
    message=QString("Wiki update queued: %1 sources. ").arg(pending.size())+skippedText;
    return 1;
}

void ProjectPanel::continueWiki(){
    const auto pending=snapshot.value("wikiPending").toArray();
    auto owner=coordinator?coordinator:this;
    const auto settings=WikiSettings::fromJson(snapshot.value("wikiSettings").toObject());
    int position=snapshot.value("wikiPosition").toInt();
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    while(position<pending.size()){
        const QJsonObject item=pending.at(position).toObject();
        const QString path=item["path"].toString();
        owner->updateWorkflowProgress("wiki","Wiki | "+path,position,pending.size());
        QString text,error;
        QByteArray bytes;
        const int maxTextBytes=archivedProjectDocument(path).isEmpty()?0:importedTextLimit;
        if(taskFile(path,text,false,error,true,nullptr,false,nullptr,&bytes,false,maxTextBytes) && wikiHash(bytes)==item["sha256"].toString()){
            snapshot["wikiPosition"]=position;
            snapshot.remove("wikiInvalid");
            snapshot.remove("wikiOffset");
            snapshot.remove("wikiEndReminder");
            text.replace("\r\n","\n");
            qint64 nextOffset=-1;
            const QString page=excerptPage(text,0,settings.pageChars,nextOffset);
            snapshot["wikiNextOffset"]=nextOffset;
            const QString revision="Source: "+path+"\nRevision: "+item["sha256"].toString().left(12);
            const QString archiveRun=QUuid::createUuidV5(QUuid(taskId),QByteArray::number(position)).toString(QUuid::WithoutBraces);
            if(!sql("INSERT OR IGNORE INTO context_steps(task_id,actor,assignment_id,run_id,operation,command,result) "
                    "VALUES(?,?,'',?,'wiki_source',?,?)",{taskId,wikiRole,archiveRun,"Manager selected "+path,
                        "[Manager result] Source assigned\n"+revision+"\n\n"+page})){
                blockTask(wikiRole,{},"Could not archive the first source page.");return;
            }
            const qint64 sourceStep=actionStep(wikiRole,archiveRun);
            snapshot["wikiSourceStep"]=sourceStep;
            dispatch(wikiRole,QString("Document one source for the project Wiki (step #%1). ").arg(sourceStep)+
                revision+"\n\n"+page);
            return;
        }
        snapshot["wikiSkipped"]=snapshot["wikiSkipped"].toInt()+1;
        if(!sql("UPDATE wiki_sources SET status=? WHERE path=?",
                {QFileInfo::exists(root.filePath(path))?"changed":"missing",path})){
            blockTask(wikiRole,{},"Could not record a changed source.");return;
        }
        ++position;
        snapshot["wikiPosition"]=position;
        owner->updateWorkflowProgress("wiki",{},position,pending.size(),"Skipped | "+path+" | Source changed or unavailable");
    }
    QString error;
    if(!refreshWikiIndex(error)){blockTask(wikiRole,{},error);return;}
    QString result=QString("Wiki update finished. Notes published: %1. Sources skipped: %2.")
        .arg(snapshot["wikiPublished"].toInt()).arg(snapshot["wikiSkipped"].toInt());
    const int deferred=snapshot["wikiDeferred"].toInt();
    if(deferred>0)result+=QString(" Sources left for later updates: %1.").arg(deferred);
    result+=" Open Wiki/Index.md in Obsidian.";
    publishChat(wikiRole,snapshot["lastRespondingRun"].toString(),result);
    unlock(true);
}

// Page through the current source, then validate the proposed note before it becomes visible in the Wiki.
void ProjectPanel::wikiTool(const QString &action,const QString &run,const QJsonObject &args,const QString &payload){
    auto owner=coordinator?coordinator:this;
    const auto settings=WikiSettings::fromJson(snapshot.value("wikiSettings").toObject());
    const int position=snapshot["wikiPosition"].toInt();
    const auto pending=snapshot["wikiPending"].toArray();
    if(position<0 || position>=pending.size()){
        blockTask(wikiRole,run,"No source assigned to AgentWiki.");return;
    }
    const auto item=pending.at(position).toObject();
    const QString path=item["path"].toString(),digest=item["sha256"].toString();
    const QDir root(QFileInfo(db.databaseName()).absolutePath());
    QString text,error;
    QByteArray bytes;
    const QString original=archivedProjectDocument(path);
    if(!taskFile(path,text,false,error,true,nullptr,false,nullptr,&bytes,false,original.isEmpty()?0:importedTextLimit) ||
       wikiHash(bytes)!=digest){
        continueWiki();
        return;
    }
    text.replace("\r\n","\n");
    const QString context=payload.section("\n[Manager result]",0,0);
    const auto respond=[&](const QString &result){
        const QString response="[Manager result] "+action+"\nSource: "+path+"\nRevision: "+digest.left(12)+"\n\n"+result;
        saveActionResult(wikiRole,run,response);
        managerChatEvent(wikiRole,true,action=="read_wiki_source"?"ok":"revision");
        dispatch(wikiRole,context+"\n"+response);
    };
    if(action=="read_wiki_source"){
        owner->updateWorkflowProgress("wiki","Reading another page | "+path,position,pending.size());
        qint64 offset=snapshot["wikiNextOffset"].toInteger(-1);
        if(!snapshot.contains("wikiNextOffset"))
            excerptPage(text,snapshot["wikiOffset"].toInteger(),settings.pageChars,offset);
        if(offset<0 || offset>=text.size()){
            if(snapshot["wikiEndReminder"].toBool()){
                blockTask(wikiRole,run,"The entire source has been delivered. Publish the note or report a specific obstacle.");return;
            }
            snapshot["wikiEndReminder"]=true;
            respond("The entire source has been delivered. Use publish_wiki when the note is ready.");
            return;
        }
        qint64 nextOffset=-1;
        const QString page=excerptPage(text,offset,settings.pageChars,nextOffset);
        snapshot["wikiNextOffset"]=nextOffset;
        const QString observations=args["observations"].toString().trimmed().left(settings.observationLimit);
        respond((observations.isEmpty()?QString():"Notes from earlier pages:\n"+observations+"\n\n")+page);
        return;
    }
    const QString summary=args["summary"].toString().trimmed();
    QString quote=args["quote"].toString().trimmed();
    quote.replace("\r\n","\n");
    const qsizetype match=quote.isEmpty()?-1:text.indexOf(quote);
    if(summary.isEmpty() || summary.size()>settings.summaryLimit || quote.size()>settings.quoteLimit || match<0 ||
       summary.contains(QChar::Null) || summary.contains('\r')){
        const int failures=snapshot["wikiInvalid"].toInt()+1;
        snapshot["wikiInvalid"]=failures;
        const QString reason=QString("Reply with a summary of at most %1 characters and an exact source excerpt of at most %2 characters. "
            "Received %3 summary characters and %4 excerpt characters.")
            .arg(settings.summaryTarget).arg(settings.quoteLimit).arg(summary.size()).arg(quote.size())+
            (match<0?" The excerpt must occur verbatim in the assigned source.":"");
        if(failures>=settings.publicationAttempts)blockTask(wikiRole,run,reason);
        else respond(reason);
        return;
    }
    const qsizetype firstLine=1+QStringView(text).left(match).count('\n');
    const qsizetype lastLine=firstLine+quote.count('\n');
    quote.replace('\n',"\n> ");
    const QString note=sourceNote(path);
    owner->updateWorkflowProgress("wiki","Publishing | "+path,position,pending.size());
    QString markdown="# "+escapedLabel(QFileInfo(path).fileName())+"\n\n"
        +wikiSourceHeader(path)+openSourceLink(root,original.isEmpty()?path:original)+revisionComment(digest)+"\n\n"
        "## Sintesi\n\n"+summary+"\n\n## Evidenza dalla fonte\n\n"+
        QString("Righe %1–%2\n\n> ").arg(firstLine).arg(lastLine)+quote+"\n";
    QSqlQuery related(db);
    QStringList links;
    if(!sql("SELECT path FROM wiki_sources WHERE status='available' AND path<>? ORDER BY path",{path},&related)){
        blockTask(wikiRole,run,"Could not read the source catalogue.");return;
    }
    while(links.size()<settings.relatedLinks && related.next()){
        const QString candidate=related.value(0).toString();
        const QString filename=QFileInfo(candidate).fileName();
        const QRegularExpression mention("(?<![\\w.-])"+QRegularExpression::escape(filename)+
            "(?![\\w-]|\\.\\w)",QRegularExpression::CaseInsensitiveOption);
        if(mention.match(text).hasMatch())
            links.append("- "+sourceLink(candidate,QFileInfo(sourceNote(candidate)).fileName()));
    }
    related.finish();
    if(!links.isEmpty())markdown+="\n## Fonti citate nel documento\n\n"+links.join('\n')+"\n";
    if(!ensureWiki(root) || !saveWikiMarkdown(root,note,markdown.toUtf8()) ||
       !sql("UPDATE wiki_sources SET published_sha=? WHERE path=?",{digest,path}) || !refreshWikiIndex(error)){
        blockTask(wikiRole,run,"Could not publish the source note "+note);return;
    }
    timeline("wiki.published",wikiRole,run,{{"source",path},{"sha256",digest},{"note",note}});
    managerChatEvent(wikiRole,true,"ok");
    saveActionResult(wikiRole,run,"[Manager result] publish_wiki\nSource: "+path+"\nRevision: "+digest.left(12)+
        "\nSaved "+note+"\n\n## Sintesi pubblicata\n\n"+summary);
    snapshot["wikiPosition"]=position+1;
    snapshot["wikiPublished"]=snapshot["wikiPublished"].toInt()+1;
    owner->updateWorkflowProgress("wiki",{},position+1,pending.size(),"Published | "+note);
    continueWiki();
}
