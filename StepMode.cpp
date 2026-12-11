// Step mode: the Master sends a plan of steps first; the Manager then opens one step at a time,
// gives the Master a context focused on that step and checks its outputs before opening the next.
#include "ProjectPanel.h"
#include "AgentContents.h"
#include "ExperimentChecks.h"

namespace {
constexpr int maxPlanSteps=20;
constexpr int maxStepChecks=3;      // failed complete_step checks of one step before the task is blocked
constexpr int maxPlanRevisions=5;
constexpr qint64 maxCheckedBytes=16*1024*1024;

// Before the plan the Master may only consult; everything that writes, runs, delegates or finishes waits for it.
const QSet<QString> &planningOperations(){
    static const QSet<QString> operations{"recall","read_file","read_progress","record_progress","read_wiki","search_wiki",
        "list_files","search_text","list_tools","tool_guide","verify_file","verify_html","read_page","submit_plan"};
    return operations;
}

bool binaryOutput(const QString &name){
    static const QSet<QString> binary{"docx","odt","pdf","xlsx","ods","pptx","png","jpg","jpeg","gif","zip","exe"};
    return binary.contains(QFileInfo(name).suffix().toLower());
}

QString shortened(const QString &text,qsizetype length){
    return text.size()>length?text.left(length-1)+QChar(0x2026):text;
}

QString operationName(const QHash<QString,QString> &commands,const QString &operation){
    const QString alias=commands.key(operation);
    return alias.isEmpty()?operation:alias+" ("+operation+")";
}

QStringList names(const QJsonValue &value){
    QStringList result;
    for(const auto &entry:value.toArray())result.append(entry.toString());
    return result;
}

QString lengthRule(const QJsonObject &step){
    const qint64 minimum=step.value("min_chars").toInteger(),maximum=step.value("max_chars").toInteger();
    QString rule;
    if(minimum && maximum)rule=QString("%1-%2 characters").arg(minimum).arg(maximum);
    else if(minimum)rule=QString("at least %1 characters").arg(minimum);
    else if(maximum)rule=QString("at most %1 characters").arg(maximum);
    if(!rule.isEmpty() && step.value("exclude_title").toBool())rule+=" without the title line";
    return rule;
}

// Validates the steps of submit_plan or revise_plan and returns them in the stored form.
bool parseSteps(const QJsonValue &value,qsizetype room,QJsonArray &steps,QString &error){
    const auto input=value.toArray();
    if(!value.isArray() || input.isEmpty()){error="steps must be a nonempty list of step objects.";return false;}
    if(input.size()>room){error=QString("Use at most %1 steps.").arg(room);return false;}
    static const QSet<QString> fields{"goal","inputs","outputs","min_chars","max_chars","exclude_title","tool","check"};
    const QString accepted="Accepted fields: goal, inputs, outputs, min_chars, max_chars, exclude_title, tool, check.";
    for(qsizetype i=0;i<input.size();++i){
        const QString where=QString("Step %1 of the list: ").arg(i+1);
        if(!input.at(i).isObject()){error=where+"use an object. "+accepted;return false;}
        const auto step=input.at(i).toObject();
        QStringList unknown;
        for(auto it=step.begin();it!=step.end();++it)if(!fields.contains(it.key()))unknown.append(it.key());
        if(!unknown.isEmpty()){error=where+"unknown fields "+unknown.join(", ")+". "+accepted;return false;}
        const QString goal=step.value("goal").toString().trimmed();
        if(goal.isEmpty() || goal.size()>600){error=where+"goal must have 1-600 characters.";return false;}
        QJsonObject stored{{"goal",goal},{"state","pending"},{"attempts",0}};
        for(const QString list:{QString("inputs"),QString("outputs")}){
            if(!step.contains(list))continue;
            const auto entries=step.value(list).toArray();
            if(!step.value(list).isArray() || entries.size()>8){error=where+list+" must be a list of at most 8 filenames.";return false;}
            QJsonArray files;
            for(const auto &entry:entries){
                const QString name=entry.toString().trimmed();
                if(list=="outputs"){
                    if(!ExperimentChecks::validArtifactName(name)){
                        error=where+"output \""+name+"\" is not a plain filename such as capitolo_01.md.";return false;
                    }
                    if(AgentContents::isSourceFile(name)){
                        error=where+"output "+name+" is source code. Name the approved tool in tool instead.";return false;
                    }
                }else if(name.isEmpty() || name.size()>200){error=where+"inputs must be filenames.";return false;}
                files.append(name);
            }
            if(!files.isEmpty())stored[list]=files;
        }
        const bool hasMinimum=step.contains("min_chars"),hasMaximum=step.contains("max_chars");
        const qint64 minimum=step.value("min_chars").toInteger(-1),maximum=step.value("max_chars").toInteger(-1);
        if((hasMinimum && (minimum<1 || minimum>10000000)) || (hasMaximum && (maximum<1 || maximum>10000000))){
            error=where+"min_chars and max_chars must be whole numbers from 1 to 10000000.";return false;
        }
        if(hasMinimum && hasMaximum && minimum>maximum){error=where+"min_chars is larger than max_chars.";return false;}
        if(hasMinimum || hasMaximum){
            if(!stored.contains("outputs")){error=where+"min_chars and max_chars apply to outputs: list the output files.";return false;}
            for(const QString &output:names(stored.value("outputs")))
                if(binaryOutput(output)){error=where+"min_chars and max_chars apply to text outputs, not "+output+".";return false;}
            if(hasMinimum)stored["min_chars"]=minimum;
            if(hasMaximum)stored["max_chars"]=maximum;
        }
        if(step.contains("exclude_title")){
            if(!step.value("exclude_title").isBool()){error=where+"exclude_title must be true or false.";return false;}
            if(step.value("exclude_title").toBool()){
                if(!hasMinimum && !hasMaximum){error=where+"exclude_title applies to min_chars and max_chars.";return false;}
                stored["exclude_title"]=true;
            }
        }
        if(step.contains("tool")){
            const QString tool=step.value("tool").toString().trimmed();
            if(!ExperimentChecks::validArtifactName(tool)){error=where+"tool must be a tool filename such as conta.py.";return false;}
            stored["tool"]=tool;
        }
        const QString check=step.value("check").toString().trimmed();
        if(check.size()>300){error=where+"check must have at most 300 characters.";return false;}
        if(!check.isEmpty())stored["check"]=check;
        steps.append(stored);
    }
    return true;
}
}

bool ProjectPanel::stepModeActive() const{
    // Flow mode replaces step mode: with both options on, the flow wins.
    return snapshot.value("stepMode").toBool() && !flowModeActive();
}

bool ProjectPanel::stepOperation(const QString &action){
    return action=="submit_plan" || action=="complete_step" || action=="revise_plan";
}

QString ProjectPanel::stepModeRefusal(const QString &action) const{
    if(!stepModeActive())return {};
    const auto plan=snapshot.value("stepPlan").toObject();
    const auto steps=plan.value("steps").toArray();
    if(steps.isEmpty()){
        if(planningOperations().contains(action))return {};
        return "Step mode: send the plan with submit_plan first. Until then only reading operations are accepted.";
    }
    const qsizetype current=plan.value("current").toInteger(-1);
    if(action=="submit_plan")return "A plan is already active. Use revise_plan to change the steps that are not completed.";
    if(action=="finish_task" && current>=0)
        return QString("Step %1 of %2 is not completed. Complete it with complete_step: finish_task is accepted after the last step.")
            .arg(current+1).arg(steps.size());
    if(action=="complete_step" && current<0)return "All steps are completed. Call finish_task with the final result.";
    return {};
}

qint64 ProjectPanel::stepHistoryFloor() const{
    if(!stepModeActive())return 0;
    return snapshot.value("stepPlan").toObject().value("activeSince").toInteger();
}

QString ProjectPanel::stepPlanContext(const QHash<QString,QString> &commands) const{
    if(!stepModeActive())return {};
    const auto plan=snapshot.value("stepPlan").toObject();
    const auto steps=plan.value("steps").toArray();
    if(steps.isEmpty())
        return "## Step mode\n"
            "This task runs one step at a time. Read what you need, then send the whole plan with "+
            operationName(commands,"submit_plan")+": 1-20 steps in order. Each step has a goal and, where they apply, "
            "inputs (files the step reads), outputs (plain TaskFiles names the step writes), min_chars and max_chars "
            "(the length of each output in characters; with exclude_title=true the first line is not counted when it is a "
            "Markdown heading), tool (an approved tool the step delivers) and check (what you verify yourself). "
            "The Manager measures lengths: no counting tool is needed. "
            "Give each step a result the Manager can check: an output file or an approved tool. "
            "Operations that write, run, delegate or finish are accepted after the plan.";
    const qsizetype current=plan.value("current").toInteger(-1);
    QString text="## Step plan\n";
    if(current<0)text+=QString("All %1 steps are completed. Check the final result and call %2.\n\n")
        .arg(steps.size()).arg(operationName(commands,"finish_task"));
    else text+=QString("Work only on step %1. When its outputs are ready, call %2 with a summary of at most 400 characters: "
        "the Manager checks the criteria and opens the next step. Use %3 to change steps that are not completed. "
        "Completed steps are summarised here and their files stay in TaskFiles.\n\n")
        .arg(current+1).arg(operationName(commands,"complete_step"),operationName(commands,"revise_plan"));
    for(qsizetype i=0;i<steps.size();++i){
        const auto step=steps.at(i).toObject();
        const bool done=step.value("state")=="done";
        text+=QString("%1. [%2] ").arg(i+1).arg(done?"done":i==current?"current":"pending");
        if(done){
            text+=shortened(step.value("goal").toString(),160);
            const auto written=names(step.value("written"));
            if(!written.isEmpty())text+=" | Files: "+written.join(", ");
            text+="\n   Summary: "+step.value("summary").toString()+"\n";
        }else text+=shortened(step.value("goal").toString(),i==current?600:200)+"\n";
    }
    if(current>=0){
        const auto step=steps.at(current).toObject();
        text+=QString("\n### Current step %1 of %2\nGoal: %3\n").arg(current+1).arg(steps.size()).arg(step.value("goal").toString());
        const auto inputs=names(step.value("inputs"));
        if(!inputs.isEmpty())text+="Inputs: "+inputs.join(", ")+"\n";
        QStringList criteria;
        const auto outputs=names(step.value("outputs"));
        if(!outputs.isEmpty()){
            const QString rule=lengthRule(step);
            criteria.append("written in this task: "+outputs.join(", ")+(rule.isEmpty()?QString():", "+rule+" each"));
        }
        if(step.contains("tool"))criteria.append("approved tool available: "+step.value("tool").toString());
        if(!criteria.isEmpty())text+="Checked by the Manager at complete_step: "+criteria.join("; ")+".\n";
        if(!lengthRule(step).isEmpty())
            text+="The Manager counts the characters itself and a failed check reports the count; "+
                operationName(commands,"verify_file")+" also reports them. Do not write a tool to count them.\n";
        if(step.contains("check"))text+="Your own check: "+step.value("check").toString()+"\n";
        const int attempts=step.value("attempts").toInt();
        if(attempts)text+=QString("Failed checks for this step: %1 of %2.\n").arg(attempts).arg(maxStepChecks);
    }
    return text.trimmed();
}

void ProjectPanel::stepTool(const QString &action,const QString &actor,const QString &id,const QJsonObject &args,
                            const QString &payload){
    const QString context=payload.section("\n[Manager result]",0,0);
    const auto reply=[&](bool ok,const QString &text){
        timeline("tool.finished",actor,id,{{"action",action},{"ok",ok}});
        dispatch(actor,context+"\n[Manager result] "+action+(ok?QString("\n"):QString(" failed | "))+text);
    };
    const auto recordStep=[&](const QString &note,const QString &evidence){
        QString failure;
        if(!recordProjectProgress("Manager","execution",shortened(note,1200),shortened(evidence,400),{},{},failure))
            log("Could not record the step in project progress | "+failure);
    };
    auto plan=snapshot.value("stepPlan").toObject();
    auto steps=plan.value("steps").toArray();
    const qint64 step=actionStep(actor,id);
    QString error;
    if(action=="submit_plan" || action=="revise_plan"){
        const QString reason=args.value("reason").toString().trimmed();
        const int revisions=plan.value("revisions").toInt();
        QJsonArray kept;
        if(action=="revise_plan"){
            if(reason.isEmpty() || reason.size()>400){reply(false,"Give the reason for the revision in 1-400 characters.");return;}
            if(revisions>=maxPlanRevisions){
                reply(false,QString("The plan has already been revised %1 times. Complete the current step.").arg(revisions));return;
            }
            for(const auto &entry:steps)if(entry.toObject().value("state")=="done")kept.append(entry);
        }
        QJsonArray parsed;
        if(!parseSteps(args.value("steps"),maxPlanSteps-kept.size(),parsed,error)){
            reply(false,error+(action=="submit_plan"?" Correct the plan and send it again.":" The plan is unchanged."));return;
        }
        auto first=parsed.at(0).toObject();
        first["state"]="active";
        parsed.replace(0,first);
        const qsizetype opened=kept.size();
        for(const auto &entry:parsed)kept.append(entry);
        plan=QJsonObject{{"steps",kept},{"current",opened},{"activeSince",step},
                         {"revisions",action=="revise_plan"?revisions+1:0}};
        snapshot["stepPlan"]=plan;
        QStringList goals;
        for(qsizetype i=0;i<kept.size();++i)goals.append(QString("%1) ").arg(i+1)+shortened(kept.at(i).toObject().value("goal").toString(),120));
        if(action=="submit_plan"){
            timeline("step.plan_accepted",actor,id,{{"steps",kept.size()}});
            recordStep(QString("Piano del task in %1 passi (modalità Step): ").arg(kept.size())+goals.join("; "),{});
            reply(true,QString("Plan accepted: %1 steps. Step 1 is open: %2").arg(kept.size()).arg(first.value("goal").toString()));
        }else{
            timeline("step.plan_revised",actor,id,{{"steps",kept.size()},{"kept",opened},{"reason",reason}});
            recordStep("Piano rivisto: "+reason+" Passi: "+goals.join("; "),{});
            reply(true,QString("Plan revised: %1 completed steps kept, %2 steps to do. Step %3 is open: %4")
                .arg(opened).arg(parsed.size()).arg(opened+1).arg(first.value("goal").toString()));
        }
        return;
    }
    const qsizetype current=plan.value("current").toInteger(-1);
    if(current<0 || current>=steps.size()){reply(false,"No step is open.");return;}
    auto open=steps.at(current).toObject();
    const QString summary=args.value("summary").toString().trimmed();
    if(summary.isEmpty() || summary.size()>400){reply(false,"Give a summary of the step in 1-400 characters.");return;}
    QStringList failures,passed,written;
    const auto owned=snapshot.value("ownedTaskFiles").toObject();
    const auto requested=snapshot.value("taskFileNames").toObject();
    const qint64 minimum=open.value("min_chars").toInteger(),maximum=open.value("max_chars").toInteger();
    for(const QString &output:names(open.value("outputs"))){
        // An output whose name belongs to an earlier task was saved under a numbered name: check that file.
        const QString key=output.toCaseFolded();
        QString actual=requested.value(key).toString();
        if(actual.isEmpty() || !owned.contains(actual.toCaseFolded()))actual=owned.value(key).toString();
        if(actual.isEmpty()){failures.append(output+" was not written in this task");continue;}
        const QFileInfo info(QDir(taskDirectory()).filePath(actual));
        if(!info.isFile() || info.isSymLink()){failures.append(actual+" is missing from TaskFiles");continue;}
        written.append(actual);
        if(actual.compare(output,Qt::CaseInsensitive)!=0)
            passed.append(output+" saved as "+actual+" ("+output+" belongs to an earlier task)");
        if(!minimum && !maximum){passed.append(actual+" written");continue;}
        QFile file(info.absoluteFilePath());
        if(info.size()>maxCheckedBytes || !file.open(QIODevice::ReadOnly)){failures.append(actual+" could not be read");continue;}
        const QString content=QString::fromUtf8(file.readAll());
        const bool body=open.value("exclude_title").toBool();
        const qsizetype count=AgentContents::characters(body?AgentContents::withoutTitle(content):content);
        const QString measured=QString("%1 has %2 characters%3").arg(actual).arg(count).arg(body?" without the title line":"");
        if((minimum && count<minimum) || (maximum && count>maximum))failures.append(measured+", required "+lengthRule(open));
        else passed.append(measured);
    }
    if(open.contains("tool")){
        const QString tool=open.value("tool").toString();
        bool approved=false;
        for(const auto &entry:testedTools())
            if(entry.toObject().value("file").toString().compare(tool,Qt::CaseInsensitive)==0)approved=true;
        if(approved)passed.append("tool "+tool+" approved");
        else failures.append("tool "+tool+" is not an approved tool yet (it must pass review)");
    }
    if(!failures.isEmpty()){
        const int attempts=open.value("attempts").toInt()+1;
        open["attempts"]=attempts;
        steps.replace(current,open);
        plan["steps"]=steps;
        snapshot["stepPlan"]=plan;
        timeline("step.check_failed",actor,id,{{"step",current+1},{"attempt",attempts},{"failures",failures.join("; ")}});
        if(attempts>=maxStepChecks){
            blockTask(actor,id,QString("Step %1 failed the Manager's checks %2 times | ").arg(current+1).arg(attempts)+failures.join("; "));
            return;
        }
        reply(false,QString("Step %1 is not completed: ").arg(current+1)+failures.join("; ")+"."+
            (passed.isEmpty()?QString():" Passed: "+passed.join("; ")+".")+
            QString(" Failed checks for this step: %1 of %2. Correct the outputs and call complete_step again, "
                    "or change the step with revise_plan.").arg(attempts).arg(maxStepChecks));
        return;
    }
    open["state"]="done";
    open["summary"]=summary;
    if(!written.isEmpty())open["written"]=QJsonArray::fromStringList(written);
    steps.replace(current,open);
    const qsizetype next=current+1<steps.size()?current+1:-1;
    if(next>=0){
        auto following=steps.at(next).toObject();
        following["state"]="active";
        steps.replace(next,following);
    }
    plan["steps"]=steps;
    plan["current"]=next;
    plan["activeSince"]=step;
    snapshot["stepPlan"]=plan;
    timeline("step.completed",actor,id,{{"step",current+1},{"of",steps.size()},{"checks",passed.join("; ")}});
    QStringList evidence;
    for(const QString &file:written)evidence.append("TaskFiles/"+file);
    const QString cited=args.value("evidence").toString().trimmed();
    if(!cited.isEmpty())evidence.append(cited);
    recordStep(QString("Passo %1 di %2 completato: ").arg(current+1).arg(steps.size())+
               shortened(open.value("goal").toString(),300)+" Esito: "+summary,evidence.join("; "));
    QString text=QString("Step %1 of %2 completed.").arg(current+1).arg(steps.size());
    if(!passed.isEmpty())text+=" Manager checks passed: "+passed.join("; ")+".";
    text+=next>=0?QString("\nStep %1 is open: %2").arg(next+1).arg(steps.at(next).toObject().value("goal").toString())
                 :QString("\nAll steps are completed. Check the final result and call finish_task.");
    reply(true,text);
}
