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

QJsonObject fact(const QString &quote,const QString &text={},const QString &source="TaskFiles/manual.md"){
    QJsonObject out{{"section","Maintenance"},{"source",source},{"quote",quote}};
    if(!text.isEmpty())out["text"]=text;
    return out;
}

QJsonObject link(const QString &card,const QString &type="manufacturer",const QString &inverse="machine made",int weight=80){
    return {{"card",card},{"type",type},{"inverse",inverse},{"weight",weight},{"source","TaskFiles/manual.md"},{"quote","Made by Rossi."}};
}

QJsonObject card(const QString &title,QJsonObject changes={}){
    QJsonObject out{{"title",title},{"facts",QJsonArray{fact("uses hydraulic oil ISO 46, changed every 2000 hours")}}};
    for(auto it=changes.begin();it!=changes.end();++it)out[it.key()]=it.value();
    return out;
}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    using namespace Cards;
    const QString today="2026-12-23";
    QJsonObject store;
    {   // A link may come before the card it names, and is then tied to it by title or alias.
        QStringList notes;
        const auto problems=save(store,card("Press P4",{{"aliases",QJsonArray{"P4"}},{"links",QJsonArray{link("Rossi SpA")}},
            {"facts",QJsonArray{fact("uses hydraulic oil ISO 46, changed every 2000 hours"),fact("ISO 46, changed every 2000 hours","Oil change every 2000 hours.")}},
            {"data",QJsonArray{QJsonObject{{"title","Hours"},{"file","TaskFiles/hours.md"},{"heading","P4"}}}}}),today,read,&notes);
        expect(problems.isEmpty(),"card with link and data: "+problems.join("; "));
        expect(notes.join(";").contains("\"Rossi SpA\" waits"),"waiting link noted: "+notes.join(";"));
        expect(linked(store,"Press P4").isEmpty(),"no linked card yet");
        notes.clear();
        expect(save(store,card("Rossi",{{"aliases",QJsonArray{"Rossi SpA"}},{"links",QJsonArray{link("P4","machine made","manufacturer")}}}),today,read,&notes).isEmpty(),"second card");
        expect(notes.isEmpty() && store["links"].toArray().size()==1,"the same link written from the other side is not repeated");
        expect(linked(store,"Rossi")==QStringList("Press P4") && linked(store,"Press P4")==QStringList("Rossi"),"linked both ways");
        expect(find(store,"rossi spa")=="Rossi" && find(store,"Bianchi").isEmpty(),"found by alias, letter case ignored");
        const QString press=render(store,"Press P4",read),maker=render(store,"Rossi",read),full=render(store,"Press P4",read,true);
        expect(press.contains("- **Rossi**: manufacturer, 80%. Made by Rossi. [1]"),"link on the card that wrote it: "+press);
        expect(maker.contains("- **Press P4**: machine made, 80%. Made by Rossi. [1]"),"link on the other card: "+maker);
        expect(press.contains("1830 hours") && press.contains("### Detail") && !press.contains("12 hours"),"only the heading asked for");
        expect(press.contains("- uses hydraulic oil ISO 46, changed every 2000 hours [1]\n- Oil change every 2000 hours. [1]\n"),"facts");
        expect(press.count("## Maintenance")==1 && press.contains("Sources: [1] TaskFiles/manual.md\n") && !press.contains("  > "),"one heading, one source, no quotes");
        expect(full.contains("- Oil change every 2000 hours. [1]\n  > ISO 46, changed every 2000 hours\n"),"quotes for the user");
        const auto gone=[](const QString &,QString &){return false;};
        expect(render(store,"Press P4",gone).contains("(file not available)"),"missing data file reported");
    }
    {   // Refused requests leave the store as it was.
        const auto before=store;
        const auto refused=[&](const QJsonObject &request,const QString &text){
            const auto problems=save(store,request,today,read).join("; ");
            expect(problems.contains(text),"refused with \""+text+"\": "+problems);
        };
        const auto facts=[](const QJsonObject &item){return QJsonObject{{"facts",QJsonArray{item}}};};
        refused(card("New",facts(fact("uses hydraulic oil ISO 68, changed"))),"not in TaskFiles/manual.md");
        refused(card("New",facts(fact("uses hydraulic oil ISO 46",{},"TaskFiles/none.md"))),"not a readable project file");
        refused(card("New",facts(fact("oil"))),"8 to 320");
        refused(card("New",{{"facts",QJsonArray{}}}),"facts: 1 to");
        refused(card("New",facts({{"source","TaskFiles/manual.md"},{"quote","Made by Rossi."}})),"section must be");
        refused(card("New",{{"aliases",QJsonArray{"P4"}}}),"belongs to the card \"Press P4\"");
        refused(card("P4"),"is an alias of the card \"Press P4\"");
        refused(card("New",{{"links",QJsonArray{link("New")}}}),"title of another card");
        refused(card("New",{{"links",QJsonArray{link("Rossi","a","b",0)}}}),"weight from 1");
        refused(card("New",{{"links",QJsonArray{link("Rossi","")}}}),"type and inverse");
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
