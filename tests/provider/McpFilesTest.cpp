// Checks the MCP file rules (McpFiles.cpp): which project paths an MCP client may read, write or list.
// Usage: McpFilesTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../McpFiles.h"
#include <cstdio>

namespace{
int passed=0, failed=0;
void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}
bool ok(const QString &path,McpFiles::Access access){QString n;return McpFiles::check(path,access,n).isEmpty();}
}

int main(){
    using McpFiles::Access;
    expect(ok("TaskFiles/report.csv",Access::Read),"read task file");
    expect(ok("TaskFiles/sub dir/tool.py",Access::Read),"read source in subfolder");
    expect(ok("Flusso/flusso.json",Access::Read),"read flow");
    expect(ok("Wiki/Argomenti/MRK - Merck & Co., Inc.md",Access::Read),"read a Wiki note with & and ,");
    expect(ok(QString::fromUtf8("Wiki/Argomenti/Società.md"),Access::Read),"accented letters");
    expect(!ok("Wiki/Argomenti/a.md",Access::Write),"the Wiki is not writable");
    expect(!ok("Wiki/Argomenti/a:b.md",Access::Read),"no colon");
    expect(!ok("PrivateAgents/AgentMaster.md",Access::Read),"private agents not readable");
    expect(!ok("AgentSwarmManager.sqlite",Access::Read),"database not readable");
    expect(!ok("TaskFiles/tool.exe",Access::Read),"binary not readable");
    expect(!ok("TaskFiles/../PrivateAgents/x.md",Access::Read),"no ..");
    expect(!ok("C:/Windows/win.ini",Access::Read),"no drive");
    expect(!ok("/TaskFiles/a.md",Access::Read),"no absolute path");
    expect(!ok("TaskFiles/.hidden.md",Access::Read),"no leading dot");
    expect(!ok("TaskFiles/NUL.txt",Access::Read),"no reserved name");
    expect(!ok("TaskFiles/a.md.",Access::Read),"no trailing dot");
    expect(ok("ProjectDocuments/notes.md",Access::Write),"write document");
    expect(!ok("ProjectDocuments/run.py",Access::Write),"no code in documents");
    expect(!ok("TaskFiles/report.csv",Access::Write),"task files not writable");
    expect(ok("WebAddons/classifica/index.html",Access::Write),"write add-on page");
    expect(ok("WebAddons/classifica/js/app.js",Access::Write),"write add-on script in subfolder");
    expect(!ok("WebAddons/index.html",Access::Write),"add-on file needs an add-on folder");
    expect(!ok("WebAddons/bad name/index.html",Access::Write),"add-on name without spaces");
    expect(!ok("WebAddons/classifica/tool.exe",Access::Write),"no binary in add-on");
    expect(!ok("ProjectDocuments",Access::Write),"a folder is not a file");
    QString n;
    expect(McpFiles::check("TaskFiles\\a.md",Access::Read,n).isEmpty() && n=="TaskFiles/a.md","backslashes normalized");
    expect(McpFiles::checkFolder("TaskFiles",n).isEmpty(),"list task files");
    expect(McpFiles::checkFolder("WebAddons/classifica",n).isEmpty(),"list add-on folder");
    expect(!McpFiles::checkFolder("PrivateJobs",n).isEmpty(),"private jobs not listable");
    expect(McpFiles::checkFolder("Wiki/Argomenti",n).isEmpty(),"list Wiki topic notes");
    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
