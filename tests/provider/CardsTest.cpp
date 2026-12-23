// Checks the project card rules (Cards.cpp): references found in their file, links stored once, cards named in a text.
// Usage: CardsTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../Cards.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <cstdio>

namespace{

int passed=0,failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

bool read(const QString &path,QString &text){
    if(path=="TaskFiles/manual.md")text="# Press P4\n\nThe press P4 uses **hydraulic oil**\nISO 46, changed every 2000 hours.\n\nMade by Rossi.\n";
    else if(path=="TaskFiles/hours.md")text="# Hours\n\n## P4\n1830 hours\n\n### Detail\nok\n\n## P5\n12 hours\n";
    else return false;
    return true;
}

QJsonObject card(const QString &title,QJsonObject changes={}){
    QJsonObject out{{"title",title},{"aliases",QJsonArray{}},
        {"refs",QJsonArray{QJsonObject{{"source","TaskFiles/manual.md"},{"quote","uses hydraulic oil ISO 46, changed every 2000 hours"}}}},
        {"sections",QJsonArray{QJsonObject{{"title","Maintenance"},{"rows",QJsonArray{QJsonObject{{"text","Oil ISO 46."},{"refs",QJsonArray{1}}}}}}}}};
    for(auto it=changes.begin();it!=changes.end();++it)out[it.key()]=it.value();
    return out;
}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    using namespace Cards;
    const QString today="2026-12-23";
    QJsonObject store;
    {   // A valid card; the quote is found across line breaks and Markdown emphasis.
        const auto problems=save(store,card("Rossi",{{"aliases",QJsonArray{"Rossi SpA"}}}),today,read);
        expect(problems.isEmpty(),"valid card: "+problems.join("; "));
        expect(find(store,"rossi spa")=="Rossi","found by alias, letter case ignored");
        expect(find(store,"Bianchi").isEmpty(),"unknown card");
    }
    {   // A link is written once and shown on both cards; data is read again at every rendering.
        const QJsonObject link{{"card","Rossi SpA"},{"type","manufacturer"},{"inverse","machine made"},{"weight",80},{"text","Built the press."},{"ref",1}};
        const auto problems=save(store,card("Press P4",{{"aliases",QJsonArray{"P4"}},{"links",QJsonArray{link}},
            {"data",QJsonArray{QJsonObject{{"title","Hours"},{"file","TaskFiles/hours.md"},{"heading","P4"}}}}}),today,read);
        expect(problems.isEmpty(),"card with link and data: "+problems.join("; "));
        const QString press=render(store,"Press P4",read),maker=render(store,"Rossi",read);
        expect(press.contains("- **Rossi**: manufacturer, 80%. Built the press. [1]"),"link on the card that wrote it: "+press);
        expect(maker.contains("- **Press P4**: machine made, 80%. Built the press. [1]"),"link on the other card: "+maker);
        expect(press.contains("1830 hours") && press.contains("### Detail") && !press.contains("12 hours"),"only the heading asked for");
        expect(press.contains("- Oil ISO 46. [1]") && press.contains("1. TaskFiles/manual.md: \"uses hydraulic oil"),"rows and references");
        const auto gone=[](const QString &,QString &){return false;};
        expect(render(store,"Press P4",gone).contains("file not available: TaskFiles/hours.md"),"missing data file reported");
    }
    {   // Refused requests leave the store as it was.
        const auto before=store;
        const auto refused=[&](const QJsonObject &request,const QString &text){
            const auto problems=save(store,request,today,read).join("; ");
            expect(problems.contains(text),"refused with \""+text+"\": "+problems);
        };
        const auto ref=[](const QString &source,const QString &quote){return QJsonArray{QJsonObject{{"source",source},{"quote",quote}}};};
        refused(card("New",{{"refs",ref("TaskFiles/manual.md","uses hydraulic oil ISO 68, changed")}}),"not in TaskFiles/manual.md");
        refused(card("New",{{"refs",ref("TaskFiles/none.md","uses hydraulic oil ISO 46")}}),"not a readable project file");
        refused(card("New",{{"refs",ref("TaskFiles/manual.md","oil")}}),"15 to 240");
        refused(card("New",{{"refs",QJsonArray{}}}),"refs: 1 to");
        refused(card("New",{{"sections",QJsonArray{QJsonObject{{"title","A section"},{"rows",QJsonArray{QJsonObject{{"text","No source"}}}}}}}}),"refs must list");
        refused(card("New",{{"sections",QJsonArray{QJsonObject{{"title","A section"},{"rows",QJsonArray{QJsonObject{{"text","x"},{"refs",QJsonArray{2}}}}}}}}}),"refs must list");
        refused(card("New",{{"sections",QJsonArray{}}}),"sections: 1 to");
        refused(card("New",{{"aliases",QJsonArray{"P4"}}}),"belongs to the card \"Press P4\"");
        refused(card("P4"),"is an alias of the card \"Press P4\"");
        refused(card("New",{{"links",QJsonArray{QJsonObject{{"card","Bianchi"},{"type","a"},{"inverse","b"},{"weight",10},{"text","x"},{"ref",1}}}}}),"write that card first");
        refused(card("New",{{"links",QJsonArray{QJsonObject{{"card","Rossi"},{"type","a"},{"inverse","b"},{"weight",0},{"text","x"},{"ref",1}}}}}),"weight from 1");
        refused(card("Rossi",{{"links",QJsonArray{QJsonObject{{"card","P4"},{"type","machine made"},{"inverse","manufacturer"},{"weight",80},{"text","x"},{"ref",1}}}}}),"already written on the card \"Press P4\"");
        refused(card("New",{{"data",QJsonArray{QJsonObject{{"title","Hours"},{"file","TaskFiles/hours.md"},{"heading","P9"}}}}}),"no heading");
        refused(card("# New"),"title must be");
        expect(store==before,"store unchanged after refusals");
    }
    {   // Writing a card again replaces it with its own links; links written from the other card stay.
        expect(save(store,card("press p4"),today,read).isEmpty(),"replaced, letter case ignored");
        expect(store["cards"].toObject().size()==2 && store["links"].toArray().isEmpty(),"no second card, its links removed");
        save(store,card("Press P4",{{"aliases",QJsonArray{"P4"}}}),today,read);
    }
    {   // Cards named in a text: whole words, order of appearance, short names with their letter case.
        expect(mentioned(store,"Ask rossi about the P4.")==QStringList({"Rossi","Press P4"}),"title and alias");
        expect(mentioned(store,"The p4 of Rossini, xP4 and P40").isEmpty(),"parts of words and small letters");
        expect(mentioned(store,"Rossi SpA, Rossi")==QStringList("Rossi"),"one entry for each card");
    }
    {
        expect(fileName("Press P4").startsWith("Press-P4-") && fileName("a/b")!=fileName("a:b"),"file names: "+fileName("a/b"));
        expect(!fileName("../../x").contains('/') && !fileName("../../x").contains(".."),"no folders in file names");
        expect(listing({}).contains("no cards") && listing(store).contains("- Press P4 (P4) | 0 links"),"listing: "+listing(store));
    }
    std::printf("%d checks passed, %d failed\n",passed,failed);
    return failed?1:0;
}
