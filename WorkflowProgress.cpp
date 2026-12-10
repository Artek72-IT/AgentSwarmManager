#include "ProjectPanel.h"
#include "ui_WorkflowProgress.h"
#include "ui_WorkflowProgressPage.h"

void ProjectPanel::showWorkflowProgress(){
    if(!progressDialog){
        progressDialog=new QDialog(this);
        Ui::WorkflowProgressForm ui;
        ui.setupUi(progressDialog);
        progressTabs=ui.tabs;
        connect(ui.buttons,&QDialogButtonBox::rejected,progressDialog,&QDialog::hide);
    }
    progressDialog->show();
    progressDialog->raise();
}

// Register a keyed workflow so import, OCR and Wiki can update their own progress views.
void ProjectPanel::beginWorkflowProgress(const QString &key,const QString &title,const QString &status){
    showWorkflowProgress();
    const auto previous=workflowProgress.take(key);
    if(previous.page)delete previous.page;
    WorkflowProgress view;
    view.page=new QWidget;
    Ui::WorkflowProgressPageForm ui;
    ui.setupUi(view.page);
    view.status=ui.status;
    view.bar=ui.bar;
    view.history=ui.history;
    workflowProgress.insert(key,view);
    progressTabs->setCurrentIndex(progressTabs->addTab(view.page,title));
    updateWorkflowProgress(key,status,0,0);
}

void ProjectPanel::updateWorkflowProgress(const QString &key,const QString &status,int completed,int total,const QString &event){
    const auto view=workflowProgress.value(key);
    if(!view.page)return;
    if(!status.isEmpty())view.status->setText(status);
    if(total>=0){
        view.bar->setRange(0,total);
        if(total>0){
            view.bar->setValue(qBound(0,completed,total));
            view.bar->setFormat("%v / %m");
        }
    }
    if(!event.isEmpty())view.history->appendPlainText(event);
}

void ProjectPanel::finishWorkflowProgress(const QString &key,const QString &status){
    const auto view=workflowProgress.value(key);
    if(!view.page)return;
    if(view.bar->maximum()==0){
        view.bar->setRange(0,1);
        view.bar->setValue(1);
        view.bar->setTextVisible(false);
    }
    updateWorkflowProgress(key,status,0,-1,status);
}
