// Checks how OperationCatalog.cpp names the operations offered to an agent, without the Manager or a model.
// Usage: OperationCatalogTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../OperationCatalog.h"
#include <QCoreApplication>
#include <QJsonObject>
#include <QSet>
#include <cstdio>

namespace{

int passed=0, failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

QJsonObject tool(const QString &name,const QString &description,const QStringList &fields){
    QJsonObject properties;
    QJsonArray required;
    for(const auto &field:fields){properties[field]=QJsonObject{{"type","string"}};required.append(field);}
    return QJsonObject{{"type","function"},{"function",QJsonObject{{"name",name},{"description",description},
        {"parameters",QJsonObject{{"type","object"},{"properties",properties},{"required",required},{"additionalProperties",false}}}}}};
}

QJsonObject function(const OperationCatalog::Result &result,const QString &operation){
    const QString alias=result.commands.key(operation);
    for(const auto &entry:result.tools){
        const auto fn=entry.toObject().value("function").toObject();
        if(fn.value("name").toString()==alias)return fn;
    }
    return {};
}

QStringList strings(const QJsonValue &value){
    QStringList out;
    for(const auto &entry:value.toArray())out.append(entry.toString());
    return out;
}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    const QJsonArray tools{
        tool("read_file","Read a file. More text.",{"name"}),
        tool("run_tool","Run an approved tool. More text.",{"name","input","output","files"}),
        tool("tool_guide","Read the guide for a tool by name",{"name"}),
        tool("delegate_task","Delegate an assignment through the Manager",{"agent","task","documents"}),
        tool("list_files","List current project files. More.",{"scope","filter"})};
    OperationCatalog::Context context;
    context.actor="AgentMaster"; context.protocolSeed="seed"; context.suffixLength=5;

    {   // Aliases: cmd_ plus suffixLength hex characters of SHA-256(seed + operation), stable and distinct.
        const auto a=OperationCatalog::alias("seedread_file",5);
        expect(a.size()==9 && a.startsWith("cmd_"),"alias shape: "+a);
        expect(OperationCatalog::alias("seedread_file",12).size()==16,"suffix length is honored");
        const auto result=OperationCatalog::build(tools,context);
        expect(result.commands.size()==tools.size(),"one alias per operation");
        expect(result.commands.key("read_file")==a,"read_file alias derives from seed and name");
        expect(OperationCatalog::build(tools,context).commands==result.commands,"aliases are stable across turns");
        auto other=context; other.protocolSeed="other";
        expect(OperationCatalog::build(tools,other).commands.key("read_file")!=a,"aliases depend on the project seed");
        for(const auto &entry:result.tools)
            expect(result.commands.contains(entry.toObject()["function"].toObject()["name"].toString()),"tools are named by alias");
    }
    {   // Every call names its sender in da, restricted to the agent; optional fields are not required.
        const auto result=OperationCatalog::build(tools,context);
        const auto read=function(result,"read_file");
        expect(strings(read["parameters"].toObject()["properties"].toObject()["da"].toObject()["enum"])==QStringList{"AgentMaster"},"da enum is the actor");
        expect(strings(read["parameters"].toObject()["required"])==QStringList{"name"},"read_file requires name");
        expect(strings(function(result,"run_tool")["parameters"].toObject()["required"])==QStringList{"name"},"run_tool requires only name");
        expect(strings(function(result,"list_files")["parameters"].toObject()["required"]).isEmpty(),"list_files requires nothing");
        expect(strings(function(result,"delegate_task")["parameters"].toObject()["required"])==QStringList({"agent","task"}),"delegate_task requires agent and task");
    }
    {   // The catalog lists name = alias | first sentence, and how to read a guide.
        const auto result=OperationCatalog::build(tools,context);
        expect(result.catalog.startsWith("## Available operations (name = alias to call | purpose)\n"),"catalog heading");
        expect(result.catalog.contains("read_file = "+result.commands.key("read_file")+" | Read a file\n"),"catalog line keeps the first sentence");
        expect(result.catalog.contains("call `"+result.commands.key("tool_guide")+"`"),"catalog names the tool_guide alias");
        expect(OperationCatalog::build({},context).catalog.isEmpty(),"no operations, no catalog");
    }
    {   // Aliases already quoted in the saved prompt are kept; new ones avoid them.
        auto saved=context;
        const QString clash=OperationCatalog::alias("seedtool_guide",5);
        saved.promptAliases={{"read_file","cmd_keep1"},{"old_operation",clash}};
        const auto result=OperationCatalog::build(tools,saved);
        expect(result.commands.key("read_file")=="cmd_keep1","saved alias is reused");
        expect(result.commands.key("tool_guide")!=clash && result.commands.key("tool_guide").startsWith("cmd_"),"a new alias avoids a saved one");
    }
    {   // run_tool: Master uses the shared run_tool alias; it never collides with a reserved alias.
        const QHash<QString,QString> master{{"run_tool","cmd_runit"}};
        expect(OperationCatalog::runToolAlias(master,master,"seed",5)=="cmd_runit","Master's saved run_tool alias is kept");
        const QString natural=OperationCatalog::alias("seedrun_tool",5);
        expect(OperationCatalog::runToolAlias({},{},"seed",5)==natural,"run_tool alias from the seed");
        const QHash<QString,QString> taken{{"read_file",natural}};
        const auto moved=OperationCatalog::runToolAlias({},taken,"seed",5);
        expect(moved!=natural && moved.startsWith("cmd_"),"run_tool alias avoids a reserved one");
        auto withRun=context; withRun.runToolAlias="cmd_shared";
        expect(OperationCatalog::build(tools,withRun).commands.key("run_tool")=="cmd_shared","Master's run_tool gets the shared alias");
        auto coder=withRun; coder.actor="AgentCoder1";
        expect(OperationCatalog::build(tools,coder).commands.key("run_tool")!="cmd_shared","only Master gets the shared alias");
    }
    {   // Per-call notes: resoconto on every operation, promemoria on delegate_task for a local Master.
        auto notes=context; notes.actionNote="One line."; notes.handoffNote=true;
        const auto result=OperationCatalog::build(tools,notes);
        for(const auto &operation:QStringList{"read_file","list_files","delegate_task"})
            expect(strings(function(result,operation)["parameters"].toObject()["required"]).contains("resoconto"),operation+" requires resoconto");
        expect(function(result,"read_file")["parameters"].toObject()["properties"].toObject()["resoconto"].toObject()["maxLength"].toInt()==160,"resoconto is one line");
        expect(strings(function(result,"delegate_task")["parameters"].toObject()["required"]).contains("promemoria"),"delegate_task requires promemoria");
        expect(!function(result,"read_file")["parameters"].toObject()["properties"].toObject().contains("promemoria"),"promemoria only on delegate_task");
    }
    {   // A collision inside the turn is resolved with a retry suffix (tiny suffix length forces collisions).
        auto tiny=context; tiny.suffixLength=1;
        QJsonArray many;
        for(int i=0;i<12;++i)many.append(tool(QString("op%1").arg(i),"Operation",{}));
        const auto result=OperationCatalog::build(many,tiny);
        expect(result.commands.size()==12,"12 distinct aliases with a 1-character suffix");
    }

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
