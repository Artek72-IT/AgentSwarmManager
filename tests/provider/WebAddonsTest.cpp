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

    {   // Listing: only valid names with a readable addon.json and an existing HTML entry.
        const auto list=WebAddons::list(root);
        expect(list.size()==1,"one valid add-on listed, got "+QString::number(list.size()));
        const auto addon=list.first().toObject();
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

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
