// Checks the web add-on rules (WebAddons.cpp): which add-ons are listed, which files are served, which data are read.
// Usage: WebAddonsTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../WebAddons.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <cstdio>

namespace{

int passed=0, failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

void write(const QString &path,const QByteArray &bytes){
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if(file.open(QIODevice::WriteOnly))file.write(bytes);
}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    QTemporaryDir temporary;
    const QString root=temporary.path()+"/Progetto";
    write(root+"/WebAddons/grafici/addon.json",
          R"({"title":"Grafici del progetto","data":["TaskFiles/report*.json","Dati/stato.json","../fuori.json",
              "Dati/*.sqlite","Dati/../segreto.txt","TaskFiles/note.md"]})");
    write(root+"/WebAddons/grafici/index.html","<!doctype html><title>x</title>");
    write(root+"/WebAddons/grafici/app.js","1");
    write(root+"/WebAddons/grafici/lib/stile.css","body{}");
    write(root+"/WebAddons/grafici/server.exe","MZ");
    write(root+"/WebAddons/senzaentry/addon.json",R"({"entry":"main.html"})");
    write(root+"/WebAddons/rotto/addon.json","not json");
    write(root+"/WebAddons/rotto/index.html","x");
    write(root+"/WebAddons/nome con spazi/addon.json","{}");
    write(root+"/WebAddons/nome con spazi/index.html","x");
    write(root+"/WebAddons/fuori/addon.json",R"({"entry":"../grafici/index.html"})");
    write(root+"/TaskFiles/report_1.json","{\"n\":1}");
    write(root+"/TaskFiles/report_2.json","{\"n\":2}");
    write(root+"/TaskFiles/report.exe","MZ");
    write(root+"/TaskFiles/note.md","# note");
    write(root+"/Dati/stato.json",QByteArray(int(WebAddons::maxDataFileBytes+1),'x'));
    write(root+"/Dati/progetto.sqlite","SQLite");
    write(root+"/segreto.txt","segreto");
    write(temporary.path()+"/fuori.json","{}");
    write(root+"/WebAddons/azioni/index.html","x");
    write(root+"/WebAddons/azioni/addon.json",R"({"links":["https://PoePlanner.com/poe2/","http://chiaro.it/",
        "https://utente:pw@esempio.com/","https://esempio.org","https://q.it/?a=1"],"actions":{
        "calcolo":{"title":"Calcolo","tool":"calcoli","input":{"command":"compute"},"options":{
            "classe":{"type":"choice","values":["","rosso","blu"],"default":""},
            "motori":{"type":"integer","min":1,"max":8,"default":6},
            "nota":{"type":"text","max":5,"pattern":"[a-z]*"},
            "rifai":{"type":"boolean","default":false}}},
        "senzacomando":{"tool":"calcoli","input":{}},
        "toolnonvalido":{"tool":"../x","input":{"command":"a"}},
        "opzionerotta":{"tool":"calcoli","input":{"command":"a"},"options":{"x":{"type":"choice","values":[]}}},
        "defaultfuori":{"tool":"calcoli","input":{"command":"a"},"options":{"n":{"type":"integer","min":1,"max":3,"default":9}}},
        "sovrascrive":{"tool":"calcoli","input":{"command":"a"},"options":{"command":{"type":"text"}}}}})");

    {   // Listing: only valid names with a readable addon.json and an existing HTML entry.
        const auto list=WebAddons::list(root);
        expect(list.size()==2,"two valid add-ons listed, got "+QString::number(list.size()));
        const auto addon=list.first().toObject().value("name").toString()=="grafici"?list.first().toObject():list.last().toObject();
        expect(addon.value("name").toString()=="grafici" && addon.value("title").toString()=="Grafici del progetto" &&
               addon.value("entry").toString()=="index.html","name, title and default entry");
        expect(addon.value("data").toArray().size()==4,"patterns with .. dropped, got "+
               QString::number(addon.value("data").toArray().size()));
        expect(WebAddons::list(temporary.path()+"/Assente").isEmpty(),"no WebAddons folder");
    }
    {   // Serving: files of the add-on only, by type, never outside its folder.
        QByteArray bytes,mime;
        expect(WebAddons::asset(root,"grafici","",bytes,mime) && bytes.startsWith("<!doctype") && mime.startsWith("text/html"),"entry");
        expect(WebAddons::asset(root,"grafici","app.js",bytes,mime) && mime.startsWith("text/javascript"),"script");
        expect(WebAddons::asset(root,"grafici","lib/stile.css",bytes,mime) && mime.startsWith("text/css"),"nested style");
        expect(!WebAddons::asset(root,"grafici","server.exe",bytes,mime),"executable not served");
        expect(WebAddons::asset(root,"grafici","addon.json",bytes,mime) && mime.startsWith("application/json"),"manifest served as JSON");
        expect(!WebAddons::asset(root,"grafici","../senzaentry/addon.json",bytes,mime),"parent folder refused");
        expect(!WebAddons::asset(root,"grafici","lib/../app.js",bytes,mime),".. inside the path refused");
        expect(!WebAddons::asset(root,"grafici","/etc/passwd",bytes,mime),"absolute path refused");
        expect(!WebAddons::asset(root,"grafici","manca.js",bytes,mime),"missing file");
        expect(!WebAddons::asset(root,"..","index.html",bytes,mime),"invalid add-on name");
        expect(!WebAddons::asset(root,"senzaentry","",bytes,mime),"add-on without its entry");
    }
    {   // Data: declared text files inside the project, newest content, large files listed without text.
        QJsonObject out;
        QString error;
        expect(WebAddons::data(root,"grafici",out,error),"data read");
        QStringList paths;
        for(const auto &file:out.value("files").toArray())paths.append(file.toObject().value("path").toString());
        expect(paths==QStringList({"TaskFiles/report_1.json","TaskFiles/report_2.json","Dati/stato.json","TaskFiles/note.md"}),
               "declared files only: "+paths.join(", "));
        const auto files=out.value("files").toArray();
        expect(files[1].toObject().value("text").toString()=="{\"n\":2}","text of a file");
        expect(!files[2].toObject().contains("text") && out.value("truncated").toBool(),"large file without text");
        expect(!files[0].toObject().value("modified").toString().isEmpty(),"modified time");
        expect(!WebAddons::data(root,"assente",out,error),"unknown add-on");
    }

    {   // Actions: only valid declarations; the options sent by the page are checked against them.
        QJsonObject addon;
        for(const auto &entry:WebAddons::list(root))
            if(entry.toObject().value("name").toString()=="azioni")addon=entry.toObject();
        const auto actions=addon.value("actions").toObject();
        expect(actions.keys()==QStringList({"calcolo"}),"invalid actions left out: "+actions.keys().join(", "));
        // Links: https only, without user name or query, normalised to origin and path
        expect(addon.value("links").toArray()==QJsonArray({"https://poeplanner.com/poe2/","https://esempio.org/"}),
               "declared links: "+QString::fromUtf8(QJsonDocument(addon.value("links").toArray()).toJson(QJsonDocument::Compact)));
        QJsonObject resolved;
        QString error;
        expect(WebAddons::resolveAction(root,"azioni","calcolo",{{"classe","blu"}},resolved,error) &&
               resolved.value("input").toObject()==QJsonObject({{"command","compute"},{"classe","blu"},{"motori",6},{"rifai",false}}) &&
               resolved.value("tool").toString()=="calcoli","defaults filled, fixed input kept: "+
               QString::fromUtf8(QJsonDocument(resolved).toJson(QJsonDocument::Compact)));
        expect(WebAddons::resolveAction(root,"azioni","calcolo",{{"motori",8},{"nota","abc"},{"rifai",true}},resolved,error) &&
               resolved.value("input").toObject().value("motori").toInteger()==8,"valid values accepted");
        const QList<QPair<QJsonObject,QString>> refused={
            {{{"classe","verde"}},"not one of"},{{{"motori",9}},"integer from 1 to 8"},{{{"motori",2.5}},"integer"},
            {{{"motori","3"}},"integer"},{{{"nota","abcdef"}},"invalid text"},{{{"nota","AB"}},"does not match"},
            {{{"rifai",1}},"true or false"},{{{"command","rm"}},"Unknown option"}};
        for(const auto &[options,reason]:refused){
            const bool ok=WebAddons::resolveAction(root,"azioni","calcolo",options,resolved,error);
            expect(!ok && error.contains(reason),"refused "+QString::fromUtf8(QJsonDocument(options).toJson(QJsonDocument::Compact))+
                   ": "+error);
        }
        expect(!WebAddons::resolveAction(root,"azioni","assente",{},resolved,error),"undeclared action");
        expect(!WebAddons::resolveAction(root,"grafici","calcolo",{},resolved,error),"add-on without actions");
    }

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
