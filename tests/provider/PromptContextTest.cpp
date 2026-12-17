// Checks the prompt building blocks of PromptContext.cpp (saved prompt, context budget, fixed texts) on their own.
// Usage: PromptContextTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../PromptContext.h"
#include <QCoreApplication>
#include <cstdio>

using namespace Prompt;

namespace{

int passed=0, failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

QJsonObject user(const QString &text){return QJsonObject{{"role","user"},{"content",text}};}
QString content(const QJsonArray &messages,qsizetype i){return messages.at(i).toObject().value("content").toString();}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);

    {   // Saved prompt: system first, then user sections; anything else is not a saved prompt.
        const auto messages=agentPromptMessages("## Message system\n\nRules.\n\n## Message user\n\nTask.");
        expect(messages.size()==2 && content(messages,0)=="Rules." && content(messages,1)=="Task.","saved prompt sections");
        expect(agentPromptMessages("## Message user\n\nTask.").isEmpty(),"a saved prompt starts with system");
        expect(agentPromptMessages("plain text").isEmpty(),"plain text is not a saved prompt");
        expect(renderSentMarkdown(messages)=="## Message system\n\nRules.\n\n## Message user\n\nTask.","rendering round-trips");
    }
    {   // Aliases listed in a saved catalog; duplicates and invalid names are errors.
        QHash<QString,QString> aliases;
        const QJsonArray ok{QJsonObject{{"role","system"},{"content","## Available operations\nread_file = cmd_a1 | Read\nrun_tool = cmd_b2 | Run\n## Other\nx = y | z"}}};
        expect(readPromptAliases(ok,aliases).isEmpty() && aliases.value("read_file")=="cmd_a1" && aliases.size()==2,"aliases read from the catalog only");
        QHash<QString,QString> twice;
        const QJsonArray dup{QJsonObject{{"content","## Available operations\nread_file = cmd_a1 | R\nlist_files = cmd_a1 | L"}}};
        expect(readPromptAliases(dup,twice).startsWith("Alias assigned to more than one operation"),"one alias, two operations");
        QHash<QString,QString> bad;
        const QJsonArray invalid{QJsonObject{{"content","## Available operations\nread_file = cmd a! | R"}}};
        expect(readPromptAliases(invalid,bad).startsWith("Invalid alias for read_file"),"invalid alias");
    }
    {   // Guidance for disabled roles leaves the prompt, the project assignment stays.
        const QString text="## Project Wiki\nUse the wiki.\n## Rules\nread_wiki = cmd_1 | R\nKeep.\n## Project assignment\nread_wiki = cmd_1 | R stays";
        const QString kept=availableGuidance(text,false,true);
        expect(!kept.contains("Use the wiki.") && kept.contains("Keep.") && kept.contains("R stays") && !kept.contains("read_wiki = cmd_1 | R\nKeep"),"Wiki guidance removed, assignment kept");
        expect(availableGuidance(text,true,true)==text,"nothing removed when both are on");
    }
    {   // Budget: a message is added only if the whole prompt still fits.
        QJsonArray messages{user("a")};
        const qsizetype size=promptSize(messages,{});
        expect(size==QByteArray(R"([{"content":"a","role":"user"}])").size()+QByteArray("[]").size(),"size is compact JSON of messages and tools");
        expect(!addWithinBudget(messages,{},size+5,user("too long text"),1) && messages.size()==1,"over budget: not added");
        expect(addWithinBudget(messages,{},1000,user("fits"),1) && messages.size()==2,"within budget: added");
    }
    {   // addContext shortens the text to fit and appends the notice; returns false when shortened.
        QJsonArray base{user("start")};
        const QString text=QString("0123456789").repeated(20);
        auto full=base;
        expect(addContext(full,{},10000,text,"[cut]",1) && content(full,1)==text,"fits whole");
        const qsizetype budget=promptSize(base,{})+QByteArray(R"(,{"content":"","role":"user"})").size()+60;
        auto cut=base;
        expect(!addContext(cut,{},budget,text,"[cut]",1),"shortened text reports false");
        const QString shortened=content(cut,1);
        expect(shortened.endsWith("[cut]") && text.startsWith(shortened.chopped(5)) && promptSize(cut,{})<=budget,"prefix plus notice within budget");
        expect(promptSize(cut,{})>budget-2,"the longest prefix that fits");
        auto none=base;
        expect(!addContext(none,{},promptSize(base,{}),text,"[cut]",1) && none.size()==1,"no room even for the notice: nothing added");
        const QString emoji=QString("a")+QString::fromUtf8("\xF0\x9F\x98\x80").repeated(30);
        auto pairs=base;
        addContext(pairs,{},promptSize(base,{})+QByteArray(R"(,{"content":"","role":"user"})").size()+40,emoji,"",1);
        const QString kept=content(pairs,1);
        expect(kept.isEmpty() || !kept.back().isHighSurrogate(),"surrogate pairs are never split");
    }
    {   // limitSummary counts JSON-escaped bytes.
        expect(limitSummary("short",100)=="short","short text unchanged");
        expect(limitSummary("abc\"def",4)=="abc" && limitSummary("abc\"def",5)=="abc\"","quote counts as two bytes");
    }
    {   // Role policy and where it goes.
        const QHash<QString,QString> commands{{"cmd_w","read_wiki"},{"cmd_s","invia_script"},{"cmd_n","node_done"}};
        const QString saved=rolePolicy("AgentMaster",true,true,false,commands,{});
        expect(saved.contains("read_wiki = cmd_w | Consult") && saved.contains("invia_script = cmd_s |") && saved.contains("node_done = cmd_n |"),"saved prompt: new operations named");
        expect(!rolePolicy("AgentMaster",true,true,false,commands,{{"read_wiki","cmd_w"},{"invia_script","cmd_s"},{"node_done","cmd_n"}}).contains(" = "),"operations already listed are not repeated");
        expect(rolePolicy("AgentMaster",false,true,true,commands,{}).contains("call invia_script using cmd_s"),"Master without Coder writes code itself");
        expect(rolePolicy("AgentMaster",false,true,false,commands,{}).isEmpty(),"fresh prompt with Coder: no policy");
        QJsonArray withSystem{QJsonObject{{"role","system"},{"content","Rules."}},user("Task.")};
        addSystemPolicy(withSystem,"Policy.");
        expect(content(withSystem,0)=="Rules.\n\nPolicy." && withSystem.size()==2,"policy appended to system");
        QJsonArray noSystem{user("Task.")};
        addSystemPolicy(noSystem,"Policy.");
        expect(noSystem.size()==2 && noSystem.at(0).toObject()["role"]=="system","policy becomes the system message");
    }
    {   // Project assignment from the API replaces the saved section up to the next heading.
        QJsonArray messages{QJsonObject{{"role","system"},{"content","## Project assignment\nnot this"}},
                            user("Intro\n## Project assignment\nold text\n\n## Notes\nkeep")};
        setProjectAssignment(messages,"new text");
        expect(content(messages,1)=="Intro\n## Project assignment\n\nnew text\n\n## Notes\nkeep","section replaced in the user message");
        expect(content(messages,0)=="## Project assignment\nnot this","system message untouched");
        QJsonArray plain{user("Hello")};
        setProjectAssignment(plain,"task");
        expect(plain.size()==2 && content(plain,1)=="## Project assignment\n\ntask","assignment appended when absent");
    }
    {   // Steps visible in full.
        QSet<qint64> visible;
        markVisibleSteps(visible,7,"### Step #3\nx\n### Step #4\nStep 9, characters 0-100 of 100.\nStep 10, characters 0-50 of 200.");
        expect(visible==QSet<qint64>({7,3,4,9}),"headings, current step and complete pages");
    }
    {   // DeepSeek grouped calls: what to send instead.
        const QHash<QString,QString> commands{{"cmd_w","write_file"}};
        const QString note=groupedCallsRetryNote({"read_file","write_file","apply_patch"},commands);
        expect(note.contains("(read_file, write_file, apply_patch)") && note.contains("Send now only cmd_w (write_file) with all its fields, then the remaining"),"first operation that changes something, by alias");
        expect(groupedCallsRetryNote({"read_file","list_files"},{}).endsWith("Retry the required operation in a separate request."),"reads only");
    }
    {   // Wiki texts.
        expect(wikiGuidance({}).isEmpty(),"no Wiki operations, no guidance");
        const QString guidance=wikiGuidance({{"cmd_r","read_wiki"}});
        expect(guidance.startsWith("## Project Wiki\n\nOpen Wiki/Index.md with cmd_r") && !guidance.contains("search_wiki"),"only offered operations");
        const QString source=wikiSourceInstructions({{"cmd_a","read_wiki_source"},{"cmd_b","publish_wiki"}},700);
        expect(source.contains("read_wiki_source = cmd_a") && source.contains("publish_wiki = cmd_b") && source.contains("to 700 characters"),"Wiki source instructions");
    }
    {   // The token budget of a web research run, as AgentWiki is told it.
        expect(requestsLeft(89298,90105,35000)==0,"no request when the next reservation does not fit (project 22)");
        expect(requestsLeft(160000,90000,35000)==3,"the next one, then one per request cost");
        expect(requestsLeft(100,0,0)==101,"a zero cost counts as one token");
        expect(researchBudgetNote(0,10,1,1,"cmd_p","cmd_f").isEmpty(),"no budget, no note");
        const QString plenty=researchBudgetNote(2000000,500000,90000,35000,"cmd_p","cmd_f");
        expect(plenty.contains("Tokens: 500000 of 2000000 used, about 41 requests left.") && !plenty.contains("cmd_f"),"plenty left: numbers only");
        const QString low=researchBudgetNote(2000000,1700000,90000,35000,"cmd_p","cmd_f");
        expect(low.contains("about 7 requests left") && low.contains("running low") && low.contains("cmd_p") && low.contains("cmd_f"),"running low");
        const QString last=researchBudgetNote(2000000,1850000,90000,35000,"cmd_p","cmd_f");
        expect(last.contains("about 2 requests left") && last.contains("almost used") && last.contains("Start no new search"),"almost used");
    }

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
