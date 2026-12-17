#include "ProjectPanel.h"

// The Decision profiles window, opened from Decision Models: the profiles of DECISIONI.json in a form (input, question,
// output), which agents have decide in TOOL_AGENTI.json, and a test with a sample input against the local model.
// The dashboard has the same page (web/dashboard.js, /api/v1/web/decisions).

namespace{

// "name: description" lines to an object; a line without "name:" continues the previous value.
QJsonObject linesToObject(const QString &text){
    QJsonObject out;
    QString last;
    static const QRegularExpression field(R"(\A\s*([A-Za-z][A-Za-z0-9_]*)\s*:\s?(.*)\z)");
    for(const QString &line:text.split('\n')){
        const auto match=field.match(line);
        if(match.hasMatch()){last=match.captured(1);out[last]=match.captured(2).trimmed();}
        else if(!last.isEmpty() && !line.trimmed().isEmpty())out[last]=out.value(last).toString()+"\n"+line.trimmed();
    }
    return out;
}

QString objectToLines(const QJsonObject &object){
    QStringList lines;
    for(auto it=object.begin();it!=object.end();++it)lines.append(it.key()+": "+it.value().toString());
    return lines.join('\n');
}

}

void ProjectPanel::showDecisionProfiles(QWidget *parent){
    if(!apiProjectReady){QMessageBox::information(parent,"Decision profiles","Open a project first.");return;}
    QDialog dialog(parent);
    dialog.setWindowTitle("Decision profiles - "+QFileInfo(QFileInfo(db.databaseName()).absolutePath()).fileName());
    dialog.resize(1060,760);
    auto *layout=new QHBoxLayout(&dialog);

    auto *left=new QVBoxLayout;
    auto *list=new QListWidget(&dialog);
    auto *add=new QPushButton("New",&dialog),*copy=new QPushButton("Duplicate",&dialog),*remove=new QPushButton("Delete",&dialog);
    auto *listButtons=new QHBoxLayout;
    listButtons->addWidget(add);listButtons->addWidget(copy);listButtons->addWidget(remove);
    auto *decideBox=new QGroupBox("decide enabled for (TOOL_AGENTI.json)",&dialog);
    auto *decideLayout=new QVBoxLayout(decideBox);
    QHash<QString,QCheckBox *> decideChecks;
    const auto overview=decisionProfilesOverview();
    for(const auto &agent:overview.value("agents").toArray()){
        auto *check=new QCheckBox(agent.toString(),decideBox);
        check->setChecked(overview.value("decide_agents").toArray().contains(agent));
        decideChecks.insert(agent.toString(),check);
        decideLayout->addWidget(check);
    }
    left->addWidget(new QLabel("Profiles of DECISIONI.json",&dialog));
    left->addWidget(list,1);
    left->addLayout(listButtons);
    left->addWidget(decideBox);
    layout->addLayout(left,1);

    auto *right=new QVBoxLayout;
    auto *tabs=new QTabWidget(&dialog);
    // Input
    auto *inputPage=new QWidget(tabs);
    auto *inputForm=new QFormLayout(inputPage);
    auto *id=new QLineEdit(inputPage),*description=new QLineEdit(inputPage);
    id->setPlaceholderText("notizia_titoli");
    auto *agentsRow=new QHBoxLayout;
    QHash<QString,QCheckBox *> agentChecks;
    for(const auto &agent:overview.value("agents").toArray()){
        auto *check=new QCheckBox(agent.toString(),inputPage);
        agentChecks.insert(agent.toString(),check);
        agentsRow->addWidget(check);
    }
    auto *inputs=new QPlainTextEdit(inputPage);
    inputs->setPlaceholderText("One field per line, name: description\nnotizia: Title and text of the news, with its date");
    inputs->setMaximumHeight(90);
    auto *forEach=new QCheckBox("One question per published Wiki topic note whose title matches",inputPage);
    auto *filter=new QLineEdit(inputPage);
    filter->setPlaceholderText("Regular expression on the title, empty for all, e.g. ^(?!Fattore)");
    auto *state=new QPlainTextEdit(inputPage);
    state->setPlaceholderText("Text sent to the model, e.g.\nNews: {{notizia}}\n\nCompany: {{note.title}}\n{{note.section:Dipendenze}}");
    auto *insert=new QToolButton(inputPage);
    insert->setText("Insert placeholder");
    insert->setPopupMode(QToolButton::InstantPopup);
    auto *menu=new QMenu(insert);
    insert->setMenu(menu);
    inputForm->addRow("Id",id);
    inputForm->addRow("Description",description);
    inputForm->addRow("Agents",agentsRow);
    inputForm->addRow("Input fields",inputs);
    inputForm->addRow(forEach);
    inputForm->addRow("Note filter",filter);
    inputForm->addRow("State",state);
    inputForm->addRow("",insert);
    tabs->addTab(inputPage,"Input");
    // Question
    auto *questionPage=new QWidget(tabs);
    auto *questionForm=new QFormLayout(questionPage);
    auto *question=new QLineEdit(questionPage);
    auto *options=new QPlainTextEdit(questionPage);
    options->setPlaceholderText("2 to 6 answers, one per line, name: description\ndirect: The news hits a central dependency.\nnone: No link.");
    questionForm->addRow("Question",question);
    questionForm->addRow("Answers",options);
    tabs->addTab(questionPage,"Question");
    // Output
    auto *outputPage=new QWidget(tabs);
    auto *outputForm=new QFormLayout(outputPage);
    auto *show=new QCheckBox("Show the answer to the agent (otherwise it is only recorded)",outputPage);
    auto *score=new QLineEdit(outputPage);
    score->setPlaceholderText("Answers summed into the score, e.g. direct, indirect (empty: the chosen answer)");
    auto *minScore=new QDoubleSpinBox(outputPage);
    minScore->setRange(0,1);minScore->setSingleStep(0.05);minScore->setDecimals(2);
    auto *top=new QSpinBox(outputPage);
    top->setRange(0,50);top->setSpecialValueText("all");
    auto *record=new QLineEdit(outputPage);
    record->setPlaceholderText("TaskFiles/decisioni.csv (optional; required when not shown)");
    outputForm->addRow(show);
    outputForm->addRow("Score",score);
    outputForm->addRow("Minimum score",minScore);
    outputForm->addRow("Notes listed at most",top);
    outputForm->addRow("Record in",record);
    tabs->addTab(outputPage,"Output");
    // Test
    auto *testPage=new QWidget(tabs);
    auto *testLayout=new QVBoxLayout(testPage);
    auto *sample=new QPlainTextEdit(testPage);
    sample->setPlaceholderText("Sample input, one field per line, name: value\nnotizia: Aluminum can prices jump 18% after new US tariffs.");
    sample->setMaximumHeight(110);
    auto *runTest=new QPushButton("Test with the local model",testPage);
    auto *testResult=new QPlainTextEdit(testPage);
    testResult->setReadOnly(true);
    testResult->setPlaceholderText("Answers ranked by score. The local server of Decision Models must be running.");
    testLayout->addWidget(new QLabel("Sample input (the profile as written in the form is tested, also before saving)",testPage));
    testLayout->addWidget(sample);
    testLayout->addWidget(runTest);
    testLayout->addWidget(testResult,1);
    tabs->addTab(testPage,"Test");
    right->addWidget(tabs,1);
    auto *status=new QLabel(&dialog);
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    right->addWidget(status);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Close,&dialog);
    right->addWidget(buttons);
    layout->addLayout(right,3);

    // The profiles, kept as JSON; the form edits the selected one.
    auto profiles=std::make_shared<QJsonArray>(overview.value("profiles").toArray());
    auto current=std::make_shared<int>(-1);
    if(!overview.value("error").toString().isEmpty())status->setText("DECISIONI.json is not valid: "+overview.value("error").toString());
    const auto refreshMenu=[=]{
        menu->clear();
        for(const QString &name:linesToObject(inputs->toPlainText()).keys())
            menu->addAction("{{"+name+"}}",[=]{state->insertPlainText("{{"+name+"}}");});
        menu->addSeparator();
        for(const QString &text:{QString("{{note.title}}"),QString("{{note.path}}"),QString("{{note.text}}"),
                                 QString("{{note.section:Attività}}"),QString("{{note.section:Dipendenze}}")})
            menu->addAction(text,[=]{state->insertPlainText(text);});
        menu->addAction("{{file TaskFiles/name.md}}",[=]{state->insertPlainText("{{file TaskFiles/name.md}}");});
    };
    connect(inputs,&QPlainTextEdit::textChanged,&dialog,refreshMenu);
    const auto formProfile=[=]{
        QJsonObject p{{"id",id->text().trimmed()},{"state",state->toPlainText()},{"question",question->text().trimmed()},
                      {"options",linesToObject(options->toPlainText())}};
        if(!description->text().trimmed().isEmpty())p["description"]=description->text().trimmed();
        QJsonArray agents;
        for(auto it=agentChecks.begin();it!=agentChecks.end();++it)if(it.value()->isChecked())agents.append(it.key());
        p["agents"]=agents;
        const auto fields=linesToObject(inputs->toPlainText());
        if(!fields.isEmpty())p["inputs"]=fields;
        if(forEach->isChecked())p["for_each"]=QJsonObject{{"wiki_notes",filter->text()}};
        QJsonObject out{{"show",show->isChecked()}};
        QJsonArray scored;
        for(const QString &name:score->text().split(',',Qt::SkipEmptyParts))scored.append(name.trimmed());
        if(!scored.isEmpty())out["score"]=scored;
        if(minScore->value()>0)out["min_score"]=minScore->value();
        if(top->value()>0)out["top"]=top->value();
        if(!record->text().trimmed().isEmpty())out["record"]=record->text().trimmed();
        p["output"]=out;
        return p;
    };
    const auto loadForm=[=](const QJsonObject &p){
        id->setText(p.value("id").toString());
        description->setText(p.value("description").toString());
        for(auto it=agentChecks.begin();it!=agentChecks.end();++it)it.value()->setChecked(p.value("agents").toArray().contains(it.key()));
        inputs->setPlainText(objectToLines(p.value("inputs").toObject()));
        forEach->setChecked(p.contains("for_each"));
        filter->setText(p.value("for_each").toObject().value("wiki_notes").toString());
        state->setPlainText(p.value("state").toString());
        question->setText(p.value("question").toString());
        options->setPlainText(objectToLines(p.value("options").toObject()));
        const auto out=p.value("output").toObject();
        show->setChecked(out.value("show").toBool(true));
        QStringList scored;
        for(const auto &name:out.value("score").toArray())scored.append(name.toString());
        score->setText(scored.join(", "));
        minScore->setValue(out.value("min_score").toDouble(0));
        top->setValue(out.value("top").toInt(0));
        record->setText(out.value("record").toString());
        QStringList sampleLines;
        for(const QString &name:p.value("inputs").toObject().keys())sampleLines.append(name+": ");
        if(sample->toPlainText().trimmed().isEmpty() || !sample->property("edited").toBool())sample->setPlainText(sampleLines.join('\n'));
        refreshMenu();
    };
    const auto storeForm=[=]{
        if(*current>=0 && *current<profiles->size()){
            (*profiles)[*current]=formProfile();
            list->item(*current)->setText(id->text().trimmed().isEmpty()?QString("(no id)"):id->text().trimmed());
        }
    };
    const auto fillList=[=](int select){
        QSignalBlocker block(list);
        list->clear();
        for(const auto &p:*profiles)list->addItem(p.toObject().value("id").toString().isEmpty()?QString("(no id)"):p.toObject().value("id").toString());
        *current=-1;
        if(select>=0 && select<profiles->size()){list->setCurrentRow(select);*current=select;loadForm(profiles->at(select).toObject());}
        tabs->setEnabled(*current>=0);
    };
    connect(sample,&QPlainTextEdit::textChanged,&dialog,[=]{sample->setProperty("edited",true);});
    connect(list,&QListWidget::currentRowChanged,&dialog,[=](int row){
        storeForm();
        *current=row;
        tabs->setEnabled(row>=0);
        if(row>=0){sample->setProperty("edited",false);loadForm(profiles->at(row).toObject());}
    });
    connect(add,&QPushButton::clicked,&dialog,[=]{
        storeForm();
        profiles->append(QJsonObject{{"id",QString("profilo_%1").arg(profiles->size()+1)},{"agents",QJsonArray{"AgentMaster"}},
            {"state",""},{"question",""},{"options",QJsonObject{{"yes","Yes."},{"no","No."}}},{"output",QJsonObject{{"show",true}}}});
        fillList(profiles->size()-1);
        id->setFocus();id->selectAll();
    });
    connect(copy,&QPushButton::clicked,&dialog,[=]{
        if(*current<0)return;
        storeForm();
        auto p=profiles->at(*current).toObject();
        p["id"]=p.value("id").toString()+"_copia";
        profiles->append(p);
        fillList(profiles->size()-1);
    });
    connect(remove,&QPushButton::clicked,&dialog,[=,&dialog]{
        if(*current<0)return;
        if(QMessageBox::question(&dialog,"Decision profiles","Delete the profile "+profiles->at(*current).toObject().value("id").toString()+
                                 "? It is removed from DECISIONI.json when you save.")!=QMessageBox::Yes)return;
        profiles->removeAt(*current);
        *current=-1;
        fillList(qMin(list->currentRow(),int(profiles->size())-1));
    });
    connect(runTest,&QPushButton::clicked,&dialog,[=,&dialog]{
        QJsonObject input;
        const auto fields=linesToObject(sample->toPlainText());
        for(auto it=fields.begin();it!=fields.end();++it)input[it.key()]=it.value();
        runTest->setEnabled(false);
        testResult->setPlainText("Asking the local model…");
        testDecisionProfile(formProfile(),input,&dialog,[=](const QString &text,const QString &error){
            runTest->setEnabled(true);
            testResult->setPlainText(error.isEmpty()?text:"Not tested: "+error);
        });
    });
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Save),&QPushButton::clicked,&dialog,[=]{
        storeForm();
        QString error;
        if(!saveDecisionProfiles(*profiles,error)){status->setText("Not saved: "+error);return;}
        QStringList failures;
        const auto enabled=decisionProfilesOverview().value("decide_agents").toArray();
        for(auto it=decideChecks.begin();it!=decideChecks.end();++it){
            if(enabled.contains(it.key())==it.value()->isChecked())continue;
            if(!setDecideEnabled(it.key(),it.value()->isChecked(),error))failures.append(error);
        }
        status->setText(failures.isEmpty()?QString("Saved: %1 profiles. They apply to the tasks started from now.").arg(profiles->size())
                                           :"Profiles saved. "+failures.join(' '));
    });
    fillList(profiles->isEmpty()?-1:0);
    dialog.exec();
}
