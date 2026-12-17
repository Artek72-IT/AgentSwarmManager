// Checks the rules of CallValidation.cpp applied to the calls in a model response, without the Manager or a model.
// Usage: CallValidationTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../CallValidation.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <cstdio>

using namespace Calls;

namespace{

int passed=0, failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

QJsonObject call(const QString &alias,const QJsonObject &args={}){
    return QJsonObject{{"id","c1"},{"type","function"},{"function",QJsonObject{{"name",alias},
        {"arguments",QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact))}}}};
}

QJsonObject tool(const QString &alias,const QStringList &fields){
    QJsonObject properties{{"da",QJsonObject{{"type","string"}}},{"resoconto",QJsonObject{{"type","string"}}}};
    for(const auto &field:fields)properties[field]=QJsonObject{{"type","string"}};
    return QJsonObject{{"type","function"},{"function",QJsonObject{{"name",alias},{"parameters",QJsonObject{{"properties",properties}}}}}};
}

const QHash<QString,QString> commands{
    {"cmd_r","read_file"},{"cmd_l","list_files"},{"cmd_w","write_file"},{"cmd_p","apply_patch"},{"cmd_t","run_tool"},
    {"cmd_f","finish_task"},{"cmd_c","compile_cpp"},{"cmd_s","submit_cpp_file"},{"cmd_d","delegate_task"},
    {"cmd_g","read_page"},{"cmd_v","review_source"},{"cmd_q","search_text"},{"cmd_k","recall"},{"cmd_x","submit_flow"}};

QStringList operations(const QJsonArray &calls){
    QStringList out;
    for(const auto &c:calls)out.append(commands.value(c.toObject()["function"].toObject()["name"].toString()));
    return out;
}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);

    {   // Read-only operations.
        expect(readOnly("read_file") && readOnly("verify_html") && !readOnly("write_file") && !readOnly("run_tool"),"read-only set");
    }
    {   // Arguments and resoconto.
        const auto fn=call("cmd_r",{{"name","a.txt"}})["function"].toObject();
        expect(arguments(fn,false)["name"]=="a.txt","arguments from JSON text");
        const QJsonObject local{{"name","x"},{"arguments",QJsonObject{{"message","hi"},{"name","a"}}}};
        const auto fields=arguments(local,true);
        expect(fields["messaggio"]=="hi" && !fields.contains("message"),"local: object arguments, message renamed");
        QJsonObject args{{"resoconto","  "+QString(200,'n')+"  "},{"name","a"}};
        const QString note=takeActionNote(args);
        expect(!args.contains("resoconto") && note.size()==160 && note.endsWith(QChar(0x2026)),"long one-line resoconto cut to 160");
        QJsonObject twoLines{{"resoconto",QString(200,'n')+"\nmore"}};
        expect(takeActionNote(twoLines).size()>160,"multi-line resoconto is not cut");
        expect(validActionNote("ok") && !validActionNote("") && !validActionNote("a\nb") && !validActionNote(QString(161,'a')),"valid resoconto");
    }
    {   // Several calls in one response.
        const auto batch=select({call("cmd_r"),call("cmd_l")},commands,"AgentMaster",false,false);
        expect(batch.readOnlyBatch && batch.calls.size()==2 && batch.deferredOperations.isEmpty(),"reads only: a batch");
        expect(!select({call("cmd_r"),call("cmd_l")},commands,"AgentMaster",true,false).readOnlyBatch,"local servers never batch");
        expect(!select({call("cmd_r"),call("cmd_l")},commands,"AgentInspector",false,true).readOnlyBatch,"isolated reviews never batch");
        const auto run=select({call("cmd_r"),call("cmd_t"),call("cmd_l")},commands,"AgentMaster",false,false);
        expect(operations(run.calls)==QStringList{"read_file"} && operations(run.sequence)==QStringList({"run_tool","list_files"}) &&
               run.deferredOperations.isEmpty() && !run.readOnlyBatch,"mixed calls: a sequence, in order");
        const auto handOver=select({call("cmd_w"),call("cmd_s"),call("cmd_r")},commands,"AgentCoder1",false,false);
        expect(operations(handOver.calls)==QStringList{"write_file"} && operations(handOver.sequence)==QStringList{"submit_cpp_file"} &&
               handOver.deferredOperations==QStringList{"read_file"},"nothing runs after a hand-over");
        QJsonArray many;
        for(int i=0;i<12;++i)many.append(call(i%2?"cmd_w":"cmd_r"));
        const auto limited=select(many,commands,"AgentMaster",false,false);
        expect(limited.sequence.size()==maxSequence-1 && limited.deferredOperations.size()==12-maxSequence,"at most maxSequence calls");
        const auto unknown=select({call("cmd_w"),call("cmd_unknown")},commands,"AgentMaster",false,false);
        expect(unknown.sequence.size()==1,"an unknown alias stays in the sequence, to be rejected by validation");
        const auto terminal=select({call("cmd_r"),call("cmd_f")},commands,"AgentMaster",false,false);
        expect(terminal.calls.size()==1 && operations(terminal.sequence)==QStringList{"finish_task"},"finish_task last: it ends the sequence");
        const auto early=select({call("cmd_f"),call("cmd_w")},commands,"AgentMaster",false,false);
        expect(early.calls.size()==2 && early.sequence.isEmpty(),"finish_task before others: kept for rejection");
        expect(endsSequence("delegate_task") && endsSequence("finish_research") && !endsSequence("write_file"),"hand-over operations");
        expect(select({call("cmd_w")},commands,"AgentMaster",false,false).calls.size()==1,"a single call is untouched");
    }
    Context context;
    context.actor="AgentMaster"; context.commands=commands; context.allowedSite="example.org";
    context.recipients=QJsonArray{"AgentCoder","AgentWorker"};
    context.tools=QJsonArray{tool("cmd_r",{"name"}),tool("cmd_l",{"scope","filter"}),tool("cmd_t",{"name","input","output","files"}),
                             tool("cmd_s",{"name","usage_md"}),tool("cmd_q",{"scope","filter","query","mode"}),tool("cmd_k",{"step","offset","length"}),
                             tool("cmd_x",{"flow"})};
    {   // Schema check with defaults.
        QJsonObject read{{"name","a.txt"}};
        expect(validate("cmd_r",read,context).action=="read_file","read_file valid");
        QJsonObject list;
        expect(validate("cmd_l",list,context).action=="list_files" && list["scope"]=="all" && list["filter"]=="","list_files defaults");
        QJsonObject run{{"name","t.py"}};
        expect(validate("cmd_t",run,context).action=="run_tool" && run["input"]=="" && run["output"]=="","run_tool defaults, files optional");
        QJsonObject runFiles{{"name","t.py"},{"files",QJsonObject{{"a","a.csv"}}}};
        expect(validate("cmd_t",runFiles,context).action=="run_tool","run_tool files as object");
        QJsonObject runBad{{"name","t.py"},{"files","a.csv"}};
        const auto badFiles=validate("cmd_t",runBad,context);
        expect(badFiles.action.isEmpty() && badFiles.rejection.contains("fields with wrong type: files"),"run_tool files must be an object");
        QJsonObject recall{{"step","3"}};
        expect(validate("cmd_k",recall,context).action=="recall" && recall["offset"]=="0" && recall["length"]=="2048","recall defaults");
        QJsonObject search{{"query","x"}};
        expect(validate("cmd_q",search,context).action=="search_text" && search["mode"]=="literal","search_text defaults");
        QJsonObject wrong{{"file","a.txt"}};
        const auto verdict=validate("cmd_r",wrong,context);
        expect(verdict.action.isEmpty() && verdict.rejection=="read_file: unexpected fields: file; missing fields: name. Accepted fields: name.","precise rejection");
        QJsonObject inlineSource{{"name","a.cpp"},{"usage_md","g"},{"source","int main(){}"}};
        expect(validate("cmd_s",inlineSource,context).rejection.endsWith("To pass the source inline, use cmd_c (compile_cpp) with name ending in .exe."),"submit_cpp_file with source points to compile_cpp");
        QJsonObject flowText{{"flow","{\"schema\":1}"}};
        expect(validate("cmd_x",flowText,context).action=="submit_flow" && flowText["flow"].isObject(),"submit_flow accepts JSON text");
    }
    {   // Operation-specific checks.
        QJsonObject finish{{"summary","42"}};
        expect(validate("cmd_f",finish,context).action=="finish_task","finish_task by Master");
        auto coder=context; coder.actor="AgentCoder1";
        QJsonObject finish2{{"summary","42"}};
        expect(validate("cmd_f",finish2,coder).action.isEmpty(),"finish_task only by Master");
        QJsonObject empty{{"summary","  "}};
        expect(validate("cmd_f",empty,context).action.isEmpty(),"finish_task needs a summary");
        QJsonObject cpp{{"name","calc.exe"},{"source","int main(){}"},{"usage_md","## Purpose"}};
        expect(validate("cmd_c",cpp,context).action=="compile_cpp","compile_cpp valid");
        QJsonObject cppBad{{"name","calc.cpp"},{"source",""},{"usage_md","g"}};
        expect(validate("cmd_c",cppBad,context).rejection=="compile_cpp: name must be an executable name ending in .exe; source is empty or invalid.","compile_cpp problems listed");
        QJsonObject page{{"url","https://example.org/a"}};
        expect(validate("cmd_g",page,context).action=="read_page","read_page on the allowed site");
        for(const QString &url:{QString("http://example.org/a"),QString("https://other.org/a"),QString("https://u@example.org/"),QString("https://example.org:8443/")}){
            QJsonObject bad{{"url",url}};
            expect(validate("cmd_g",bad,context).action.isEmpty(),"read_page refused: "+url);
        }
        QJsonObject review{{"score",80},{"violation",false},{"reason","fine"}};
        expect(validate("cmd_v",review,context).action=="review_source","review_source valid");
        QJsonObject reviewBad{{"score",120},{"violation",false},{"reason","fine"}};
        expect(validate("cmd_v",reviewBad,context).action.isEmpty(),"score over 100 refused");
        QJsonObject delegate{{"agent","AgentCoder"},{"task","Write a tool"}};
        expect(validate("cmd_d",delegate,context).action=="delegate_task","delegate to an offered recipient");
        QJsonObject delegateDocs{{"agent","AgentWorker"},{"task","Read"},{"documents",QJsonArray{"a.md"}}};
        expect(validate("cmd_d",delegateDocs,context).action=="delegate_task","delegate with documents");
        QJsonObject delegateBad{{"agent","AgentInspector"},{"task","x"}};
        expect(validate("cmd_d",delegateBad,context).action.isEmpty(),"delegate to an agent not offered");
        QJsonObject unknown{{"name","a"}};
        expect(validate("cmd_none",unknown,context).action.isEmpty(),"unknown alias refused");
    }
    {   // Text signature.
        QString answer="Done.\n{\"da\":\"AgentMaster\"}";
        auto footer=readFooter(answer,"AgentMaster");
        expect(footer.present && footer.senderValid && answer=="Done.","signed footer removed");
        expect(footerValid(footer,"",{}),"sender only: valid");
        QString wrong="Done.\n{\"da\":\"AgentCoder1\"}";
        auto other=readFooter(wrong,"AgentMaster");
        expect(other.present && !other.senderValid && wrong.endsWith("}") && !footerValid(other,"",{}),"wrong sender kept and invalid");
        QString proposal="Go.\n{\"da\":\"AgentMaster\",\"destinatario_proposto\":\"AgentCoder\"}";
        auto proposed=readFooter(proposal,"AgentMaster");
        expect(footerValid(proposed,"delegate_task",{{"agent","AgentCoder"}}),"proposed recipient matches the delegation");
        expect(!footerValid(proposed,"delegate_task",{{"agent","AgentWorker"}}) && !footerValid(proposed,"read_file",{}),"proposed recipient must match");
        QString extra="x\n{\"da\":\"AgentMaster\",\"note\":1}";
        expect(!footerValid(readFooter(extra,"AgentMaster"),"",{}),"extra footer fields invalid");
        QString plain="  Just text.  ";
        expect(!readFooter(plain,"AgentMaster").present && plain=="Just text.","no footer: text trimmed");
    }
    {   // HTTP 429.
        expect(rateLimitDetail({{"code","insufficient_quota"}},false,0)=="HTTP 429 | insufficient API quota","quota");
        expect(rateLimitDetail({{"type","rate_limit_exceeded"}},true,20)=="HTTP 429 | temporary request or token limit | retry after 20 s","rate limit with delay");
        expect(rateLimitDetail({},true,-1)=="HTTP 429 | no reason provided","no reason, invalid delay");
    }

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
