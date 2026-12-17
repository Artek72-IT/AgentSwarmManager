// Checks the decision profiles of DecisionProfiles.cpp: reading DECISIONI.json, the input check, the state sent to the
// model and the report the agent receives.
// Usage: DecisionProfilesTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../DecisionProfiles.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <cstdio>

using namespace DecisionProfiles;

namespace{

int passed=0, failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

QJsonObject news(){
    return QJsonObject{
        {"id","notizia_titoli"},{"description","Which stocks a news item touches"},{"agents",QJsonArray{"AgentMaster"}},
        {"inputs",QJsonObject{{"notizia","News text"}}},{"for_each",QJsonObject{{"wiki_notes","^(?!Fattore)"}}},
        {"state","News: {{notizia}}\n\nCompany: {{note.title}}\n{{note.section:Attività}}\n{{note.section:Dipendenze}}\n{{file TaskFiles/p.md}}"},
        {"question","Does the news affect this company?"},
        {"options",QJsonObject{{"direct","Central dependency."},{"indirect","Secondary dependency."},{"none","No link."}}},
        {"output",QJsonObject{{"score",QJsonArray{"direct","indirect"}},{"min_score",0.5},{"top",2},{"record","TaskFiles/decisioni.csv"}}}};
}

QByteArray file(const QJsonArray &profiles){return QJsonDocument(QJsonObject{{"profiles",profiles}}).toJson();}

QString refusal(QJsonObject profile){
    QList<Profile> out;
    QString error;
    expect(!parse(file({profile}),out,error),"refused: "+QString::fromUtf8(QJsonDocument(profile).toJson(QJsonDocument::Compact)).left(90));
    return error;
}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    {   // Reading DECISIONI.json.
        QList<Profile> profiles;
        QString error;
        expect(parse(file({news()}),profiles,error) && profiles.size()==1,"a valid profile: "+error);
        const auto &p=profiles.value(0);
        expect(p.forEachNote && p.noteFilter=="^(?!Fattore)" && p.output.score==QStringList{"direct","indirect"} &&
               p.output.top==2 && p.output.show && p.output.record=="TaskFiles/decisioni.csv","its fields");
        expect(parse(QByteArray("{}"),profiles,error) && profiles.isEmpty(),"no profiles is valid");
        expect(!parse(QByteArray("[1]"),profiles,error) && error.contains("JSON object"),"not an object");
        expect(!parse(file({news(),news()}),profiles,error) && error.contains("used twice"),"duplicate id");

        auto bad=news();bad["id"]="Notizia";
        expect(refusal(bad).contains("lowercase"),"id pattern");
        bad=news();bad["agents"]=QJsonArray{"AgentX"};
        expect(refusal(bad).contains("unknown agent"),"unknown agent");
        bad=news();bad["options"]=QJsonObject{{"yes","Only one."}};
        expect(refusal(bad).contains("2 to 6"),"too few options");
        bad=news();bad["state"]="News: {{titolo}}";
        expect(refusal(bad).contains("{{titolo}}"),"unknown placeholder");
        bad=news();bad.remove("for_each");
        expect(refusal(bad).contains("needs for_each"),"note fields need for_each");
        bad=news();bad["for_each"]=QJsonObject{{"wiki_notes","("}};
        expect(refusal(bad).contains("regular expression"),"invalid note filter");
        bad=news();bad["output"]=QJsonObject{{"score",QJsonArray{"maybe"}}};
        expect(refusal(bad).contains("not an option"),"score names an option");
        bad=news();bad["output"]=QJsonObject{{"record","../x.csv"}};
        expect(refusal(bad).contains("directly in TaskFiles"),"record stays in TaskFiles");
        bad=news();bad["output"]=QJsonObject{{"show",false}};
        expect(refusal(bad).contains("set output.record"),"a hidden answer must be recorded");
        bad=news();bad["outputs"]=QJsonObject{};
        expect(refusal(bad).contains("unknown field outputs"),"unknown field");
    }
    QList<Profile> profiles;
    QString error;
    parse(file({news()}),profiles,error);
    const Profile profile=profiles.value(0);
    {   // Agents and input.
        expect(forAgent(profiles,"AgentMaster").size()==1 && forAgent(profiles,"AgentWiki").isEmpty(),"profiles per agent");
        expect(checkInput(profile,{{"notizia","Aluminum prices jump."}}).isEmpty(),"the input fields");
        expect(checkInput(profile,{}).contains("input.notizia is required"),"a missing field");
        expect(checkInput(profile,{{"notizia","x"},{"extra","y"}}).contains("input.extra"),"an extra field");
        expect(checkInput(profile,{{"notizia",QJsonValue(3)}}).contains("required"),"a field that is not text");
        expect(checkInput(profile,{{"notizia",QString(8001,'x')}}).contains("8000"),"too long");
    }
    {   // The state sent to the model.
        const QString note="# PEP - PepsiCo, Inc\n\n## Attività\n- Beverages 42% of revenue.\n\n## Dipendenze\n- Aluminum cans.\n\n## Fatti recenti\n- Q3.";
        expect(section(note,"Dipendenze")=="- Aluminum cans." && section(note,"Attivit")=="- Beverages 42% of revenue." &&
               section(note,"Limiti").isEmpty(),"note sections");
        const Note pep{"PEP - PepsiCo, Inc","Wiki/Argomenti/PEP - PepsiCo, Inc.md",note};
        const QString state=render(profile,{{"notizia","Aluminum prices jump."}},&pep);
        expect(state=="News: Aluminum prices jump.\n\nCompany: PEP - PepsiCo, Inc\n- Beverages 42% of revenue.\n- Aluminum cans.\n{{file TaskFiles/p.md}}",
               "rendered state: "+QString(state).replace('\n',"\\n"));
        const Note big{"X","x.md","## Dipendenze\n"+QString(7000,'d')};
        expect(render(profile,{{"notizia","n"}},&big).size()==6000,"state capped at 6000 characters");
    }
    {   // The report.
        const QJsonObject p1{{"direct",0.71},{"indirect",0.23},{"none",0.06}},p2{{"direct",0.4},{"indirect",0.3},{"none",0.3}},
                          p3{{"direct",0.05},{"indirect",0.1},{"none",0.85}};
        expect(qAbs(score(profile.output,"direct",p1)-0.94)<1e-9 && qAbs(score(Output{},"none",p3)-0.85)<1e-9,"scores");
        QList<Answer> answers{{"PG","Wiki/Argomenti/PG.md","indirect",{},p2,0.7},{"PEP","Wiki/Argomenti/PEP.md","direct",{},p1,0.94},
                              {"V","Wiki/Argomenti/V.md","none",{},p3,0.15},{"BA","Wiki/Argomenti/BA.md",{},"timeout",{},0}};
        answers.append({"COST","Wiki/Argomenti/COST.md","indirect",{},p2,0.6});
        const QString text=report(profile,answers);
        expect(text.startsWith("Decision notizia_titoli on 5 Wiki notes, ranked by direct + indirect, at least 50%:\n"
                               "1. PEP (Wiki/Argomenti/PEP.md): 94%, direct - direct 71%, indirect 23%, none 6%\n"
                               "2. PG (Wiki/Argomenti/PG.md): 70%, indirect"),"ranked report: "+QString(text).replace('\n',"\\n"));
        expect(!text.contains("COST") && text.contains("Not listed: 2 notes") && text.contains("did not answer for 1 notes"),
               "top, threshold and failures");
        Profile single=profile;single.forEachNote=false;
        expect(report(single,{{{},{},"direct",{},p1,0.94}})=="Decision notizia_titoli: direct (71%).\nProbabilities: direct 71%, indirect 23%, none 6%.",
               "single answer");
        expect(report(single,{{{},{},{},"timeout",{},0}}).contains("did not answer: timeout"),"single failure");
    }
    {   // The tool description.
        const QString text=toolDescription(profiles);
        expect(text.contains("notizia_titoli (Which stocks a news item touches), input notizia: News text; one answer per Wiki note.")
               ,"tool description: "+text);
    }
    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
