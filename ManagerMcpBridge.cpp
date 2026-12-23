#include "ManagerMcpScope.h"

#include <QtCore>
#include <QtNetwork>
#include <iostream>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace {
QJsonObject schema(const QString &field,const QString &description){
    return {{"type","object"},{"properties",QJsonObject{{field,QJsonObject{
        {"type","string"},{"description",description}}}}},
        {"required",QJsonArray{field}},{"additionalProperties",false}};
}

QJsonObject tool(const QString &name,const QString &description,const QJsonObject &input){
    return {{"name",name},{"description",description},{"inputSchema",input}};
}

// Configuration tools: each one is POST /api/v1/mcp/<route> on the open MCP experiment, with the arguments as body.
struct ConfigTool{const char *name,*route,*description;QJsonObject properties;QStringList required;};

QJsonObject stringField(const QString &description){return {{"type","string"},{"description",description}};}

const QList<ConfigTool> &configTools(){
    static const QList<ConfigTool> tools{
        {"get_project","project","Read the open experiment's configuration: task options, agent ids and profiles (provider, model, "
            "reasoning, output and context tokens), the model catalog and reasoning levels, which providers have a key "
            "(true/false only), recurring tasks and running tasks.",{},{}},
        {"set_options","options","Change task options of the experiment. Keys: coder, inspector, pause_requests, local_only, condenser, "
            "markdown_memory, flow, flow_approval (true/false); task_budget, review_threshold, review_limit, master_limit, slots (numbers "
            "within the ranges get_project shows).",{{"options",QJsonObject{{"type","object"}}}},{"options"}},
        {"set_agents","agents","Set agent profiles. Each entry: id, provider and model from the catalog, reasoning (a level of the model "
            "or \"\" for the model default); optional max_output_tokens and context_tokens (8192-262144).",
            {{"agents",QJsonObject{{"type","array"},{"items",QJsonObject{{"type","object"}}}}}},{"agents"}},
        {"read_instructions","instructions/read","Read an agent's Markdown instructions.",{{"agent",stringField("Agent id, e.g. AgentMaster.")}},{"agent"}},
        {"write_instructions","instructions/write","Replace an agent's Markdown instructions (at most 60000 characters). "
            "AgentMaster's '## Project assignment' section is replaced by submit_task anyway.",
            {{"agent",stringField("Agent id, e.g. AgentCoder1.")},{"markdown",stringField("The complete instructions.")}},{"agent","markdown"}},
        {"list_tasks","tasks","List the experiment's recent tasks with their state.",{},{}},
        {"get_flow","flow","Read the experiment's flow (Flusso/flusso.json), its revision, approval and node states.",{},{}},
        {"set_flow","flow/set","Replace the flow with a complete definition; invalid flows are refused with the issue codes. "
            "Not while a task runs.",{{"flow",QJsonObject{{"type","object"}}}},{"flow"}},
        {"approve_flow","flow/approve","Approve a flow revision so tasks can run it.",
            {{"revision",QJsonObject{{"type","integer"},{"description","The revision get_flow shows."}}}},{"revision"}},
        {"list_schedules","schedules","List the recurring tasks: name, assignment, interval, next and last run, last outcome.",{},{}},
        {"save_schedule","schedules/save","Create or update a recurring task that runs every N minutes while the experiment is "
            "open: an AgentMaster assignment, or with agent AgentWiki a Wiki web research whose brief is the markdown. "
            "{{file TaskFiles/name.md}} in the markdown is replaced by that file when the run starts. Without id it creates one. "
            "start: ISO 8601 first run (time without offset is local), default now; on update, leave it out to keep the next run.",
            {{"id",stringField("Existing recurring task id, to update it.")},{"name",stringField("1-80 characters.")},
             {"markdown",stringField("The assignment for AgentMaster.")},
             {"every_minutes",QJsonObject{{"type","integer"},{"minimum",5},{"maximum",527040}}},
             {"start",stringField("First run, ISO 8601.")},{"enabled",QJsonObject{{"type","boolean"}}},
             {"token_budget",QJsonObject{{"type","integer"},{"minimum",0},{"description","Per run; 0 = project budget."}}},
             {"agent",QJsonObject{{"type","string"},{"enum",QJsonArray{"AgentMaster","AgentWiki"}},
                 {"description","Who runs it: AgentMaster (default) or AgentWiki for a Wiki web research."}}}},
            {"name","markdown","every_minutes"}},
        {"run_schedule","schedules/run","Start one run of a recurring task now, without moving its schedule. Returns the task id.",
            {{"id",stringField("Recurring task id.")}},{"id"}},
        {"delete_schedule","schedules/delete","Delete a recurring task; tasks it started are kept.",{{"id",stringField("Recurring task id.")}},{"id"}},
        {"get_wiki","wiki","Read the project Wiki: its settings (web research on/off, search service, searches and pages per run, "
            "note sizes, token budgets, research brief), whether the search service has a key (true/false only), the published "
            "notes with their dates, and the latest AgentWiki runs with their state. Read a note with read_file.",{},{}},
        {"set_wiki","wiki/set","Change Wiki settings: send only the keys to change, with the names and types get_wiki shows "
            "(for example webResearch, searchService, searchesPerRun, pagesPerRun, topicChars, researchTokenBudget, "
            "researchBrief). Numbers are kept within their ranges; the reply shows the saved values. The search key is set "
            "by the user in Manager, never here.",{{"settings",QJsonObject{{"type","object"}}}},{"settings"}},
        {"start_wiki_research","wiki/research","Start one Wiki web research run by AgentWiki now. brief: the research "
            "assignment (default: the brief saved in the Wiki settings); {{file TaskFiles/name.md}} is replaced by that file. "
            "A run continues the previous runs of the same brief that stopped before completing. Returns the task id: follow "
            "it with get_status and get_result.",
            {{"brief",stringField("Research assignment in Markdown.")},
             {"token_budget",QJsonObject{{"type","integer"},{"minimum",0},
                 {"description","For this run; 0 = the Wiki research budget, then the Wiki one, then the project's."}}}},{}},
        {"start_wiki_update","wiki/update","Start a Wiki update now: AgentWiki writes a note for each project source "
            "(TaskFiles, ProjectDocuments) not yet published. Returns the task id, or an error when the Wiki is up to date.",{},{}},
        {"list_files","files/list","List files under TaskFiles, ProjectDocuments, WebAddons, Flusso, Wiki or Schede, or a folder inside them.",
            {{"folder",stringField("For example TaskFiles or WebAddons/classifica.")}},{"folder"}},
        {"read_file","files/read","Read a text file under TaskFiles, ProjectDocuments, WebAddons, Flusso, Wiki or Schede (at most 256 KiB, "
            "longer files are cut and marked truncated).",{{"path",stringField("Relative path, e.g. TaskFiles/report.csv.")}},{"path"}},
        {"write_file","files/write","Write a text file: a document under ProjectDocuments (.md .txt .csv .tsv .json; the document "
            "index is refreshed) or a web add-on file under WebAddons/<name>/ (.html .js .css .json .svg .md .txt .csv; an add-on "
            "needs addon.json with title, entry and data). At most 60000 characters.",
            {{"path",stringField("Relative path, e.g. WebAddons/classifica/index.html.")},{"text",stringField("File content.")}},{"path","text"}},
    };
    return tools;
}

QJsonObject configSchema(const ConfigTool &tool){
    auto properties=tool.properties;
    properties["project"]=stringField("Optional experiment name. Defaults to the last project created or opened in this MCP session.");
    return {{"type","object"},{"properties",properties},{"required",QJsonArray::fromStringList(tool.required)},
            {"additionalProperties",false}};
}

// The bridge exposes experiment creation and test operations within the Manager's MCP scope.
QJsonArray availableTools(){
    const auto taskId=schema("task_id","Task ID returned by submit_task, start_wiki_research, start_wiki_update or run_schedule.");
    auto experiment=schema("name","Name under Progetti/McpExperiments. Reuse the name to reopen the project.");
    auto experimentProperties=experiment.value("properties").toObject();
    auto name=experimentProperties.value("name").toObject();
    name["pattern"]=QString("^(?:%1)$").arg(managerMcpProjectNamePattern);
    experimentProperties["name"]=name;
    experiment["properties"]=experimentProperties;
    auto submission=schema("markdown","Complete assignment text for AgentMaster.");
    auto properties=submission.value("properties").toObject();
    properties["checks"]=QJsonObject{{"type","array"},{"maxItems",20},{"items",QJsonObject{{"type","object"}}},
        {"description","Optional deterministic checks evaluated by Manager. Types and required fields: "
                       "summary_equals (type, expected text); artifact_exists (type, file); "
                       "csv_number (type, file, column, row starting at 1 after the header, expected number, nonnegative tolerance). "
                       "Use only outputs created in this test."}};
    properties["request_id"]=QJsonObject{{"type","string"},{"pattern","^[A-Za-z0-9._-]{1,128}$"},
        {"description","Optional client-generated ID. Keep the same ID and payload when retrying an uncertain submission."}};
    properties["project"]=QJsonObject{{"type","string"},
        {"description","Optional experiment name. Defaults to the last project created or opened in this MCP session."}};
    submission["properties"]=properties;
    return {
        tool("create_project","Create and open a DeepSeek Flash experiment, or reopen it by name.",experiment),
        tool("submit_task","Replace AgentMaster's assignment with the supplied Markdown for a new test.",submission),
        tool("get_status","Check the current state and token usage of a test or of an AgentWiki run.",taskId),
        tool("get_result","Read the outcome of a finished test or AgentWiki run, or its current state while pending.",taskId),
        tool("cancel_task","Request cancellation of a test or of an AgentWiki run.",taskId)
    };
}

QJsonArray allTools(){
    auto tools=availableTools();
    for(const auto &config:configTools())tools.append(tool(config.name,config.description,configSchema(config)));
    return tools;
}

void send(const QJsonValue &id,const QString &key,const QJsonObject &value){
    const QByteArray bytes=QJsonDocument(QJsonObject{{"jsonrpc","2.0"},{"id",id},{key,value}})
        .toJson(QJsonDocument::Compact);
    std::cout.write(bytes.constData(),bytes.size()) << '\n' << std::flush;
}

void rpcError(const QJsonValue &id,int code,const QString &message){
    send(id,"error",{{"code",code},{"message",message}});
}

QJsonObject toolResult(const QJsonObject &data,bool error=false){
    const auto text=QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
    return {{"content",QJsonArray{QJsonObject{{"type","text"},{"text",text}}}},{"isError",error}};
}

// Translate a call without granting access to the Manager's administrative operations: keys, other projects and
// private files stay out of reach.
QJsonObject callTool(QNetworkAccessManager &network,const QByteArray &token,const QString &name,const QJsonObject &args,
                     QString &selectedProject){
    const auto failure=[](const QString &message){return toolResult({{"error",message}},true);};
    const bool create=name=="create_project",submit=name=="submit_task",status=name=="get_status",
        result=name=="get_result",cancel=name=="cancel_task";
    const ConfigTool *config=nullptr;
    for(const auto &candidate:configTools())if(name==candidate.name)config=&candidate;
    if(!create && !submit && !status && !result && !cancel && !config)return failure("Unknown MCP tool.");
    QString path="/api/v1/tasks";
    QByteArray payload;
    if(config){
        for(const auto &key:config->required)if(!args.contains(key))return failure("Missing argument: "+key+".");
        for(auto it=args.begin();it!=args.end();++it)
            if(it.key()!="project" && !config->properties.contains(it.key()))return failure("Unknown argument: "+it.key()+".");
        auto body=args;
        if(!body.contains("project"))body["project"]=selectedProject;
        path=QString("/api/v1/mcp/")+config->route;
        payload=QJsonDocument(body).toJson(QJsonDocument::Compact);
        if(payload.size()>65536)return failure("The arguments exceed Manager's 65536-byte JSON body limit.");
    }else if(create){
        const auto project=args.value("name").toString();
        static const QRegularExpression projectName(QString("\\A(?:%1)\\z").arg(managerMcpProjectNamePattern));
        if(args.size()!=1 || !projectName.match(project).hasMatch())return failure("Supply a valid experiment name.");
        path=managerMcpCreatePath;
        payload=QJsonDocument(QJsonObject{{"name",project}}).toJson(QJsonDocument::Compact);
    }else if(submit){
        const QString markdown=args.value("markdown").toString();
        const QString project=args.value("project").toString(selectedProject);
        if(args.size()!=1+int(args.contains("checks"))+int(args.contains("request_id"))+int(args.contains("project")) ||
           markdown.trimmed().isEmpty() || markdown.contains(QChar::Null) ||
           (args.contains("project") && (!args.value("project").isString() || project.isEmpty())))
            return failure("Supply nonempty Markdown for AgentMaster.");
        QJsonObject submission{{"project",project},{"markdown",markdown}};
        if(args.contains("checks"))submission["checks"]=args.value("checks");
        if(args.contains("request_id"))submission["request_id"]=args.value("request_id");
        payload=QJsonDocument(submission).toJson(QJsonDocument::Compact);
        if(payload.size()>65536)return failure("The submission exceeds Manager's 65536-byte JSON body limit.");
    }else{
        const QString id=args.value("task_id").toString();
        const QUuid uuid(id);
        if(args.size()!=1 || uuid.isNull() || uuid.toString(QUuid::WithoutBraces)!=id)
            return failure("Supply a task ID returned by submit_task.");
        path+="/"+id;
        if(cancel)path+="/cancel";
    }

    QUrl url;
    url.setScheme("http");
    url.setHost("127.0.0.1");
    url.setPort(managerMcpListenPort());
    url.setPath(path);
    QNetworkRequest request(url);
    request.setRawHeader("Authorization","Bearer "+token);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(8000);
    if(create || submit || config)request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    auto reply=create || submit || cancel || config?network.post(request,payload):network.get(request);
    QEventLoop wait;
    QObject::connect(reply,&QNetworkReply::finished,&wait,&QEventLoop::quit);
    if(!reply->isFinished())wait.exec();
    const int httpStatus=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto networkError=reply->error();
    const QString networkDetail=reply->errorString();
    const auto data=QJsonDocument::fromJson(reply->readAll()).object();
    reply->deleteLater();
    if(httpStatus==0)return toolResult({{"error","Manager API is unavailable at 127.0.0.1:9090."},
        {"network_error",int(networkError)},{"network_detail",networkDetail}},true);
    if(httpStatus==401)return toolResult({{"error","Manager rejected the MCP test token. Copy the current test token from Manager."},
        {"http_status",httpStatus}},true);
    if(httpStatus<200 || httpStatus>=300){
        QJsonObject failed{{"error",data.value("error").toString(QString("Manager returned HTTP %1.").arg(httpStatus))},
            {"http_status",httpStatus}};
        if(data.contains("issues"))failed["issues"]=data.value("issues");
        return toolResult(failed,true);
    }
    if(config)return toolResult(data);
    if(create){
        if(data.value("name").toString()!=args.value("name").toString())
            return failure("Manager returned an unexpected experiment name.");
        selectedProject=data.value("name").toString();
        return toolResult(data);
    }
    if(status || result){
        QJsonObject response{{"id",data.value("id")},{"state",data.value("state")},
            {"terminal",data.value("terminal")},{"tokens_used",data.value("tokens_used")}};
        if(data.contains("progress"))response["progress"]=data.value("progress");
        if(data.value("terminal").toBool()){
            response["elapsed_ms"]=data.value("elapsed_ms");
            if(result){
                response["summary"]=data.value("summary");
                response["reason"]=data.value("reason");
                response["result_saved"]=data.value("result_saved");
                for(const auto key:{"verdict","checks","verification_reason","artifacts","manifest_file","execution_file","decisions"})
                    if(data.contains(key))response[key]=data.value(key);
            }
        }
        return toolResult(response);
    }
    QJsonObject response{{"id",data.value("id")},{"accepted",true}};
    if(data.contains("request_id")){
        response["request_id"]=data.value("request_id");
        response["replayed"]=data.value("replayed");
    }
    return toolResult(response);
}
}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
#ifdef Q_OS_WIN
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    const QByteArray token=qgetenv(managerMcpTokenVariable).trimmed();
    qunsetenv(managerMcpTokenVariable);
    if(!QRegularExpression(R"(\A[0-9a-f]{64}\z)").match(QString::fromLatin1(token)).hasMatch()){
        std::cerr << "Set ASM_MANAGER_MCP_TOKEN to the token from Manager's Copy MCP test token button.\n";
        return 2;
    }
    QNetworkAccessManager network;
    network.setProxy(QNetworkProxy::NoProxy);
    const QStringList versions{"2025-11-25","2025-06-18","2025-03-26","2024-11-05"};
    bool initialized=false;
    QString selectedProject=managerMcpProject;
    std::string line;
    while(std::getline(std::cin,line)){
        QJsonParseError error;
        const auto doc=QJsonDocument::fromJson(QByteArray(line.data(),line.size()),&error);
        if(error.error!=QJsonParseError::NoError){
            rpcError(QJsonValue::Null,-32700,"Invalid JSON.");
            continue;
        }
        const auto message=doc.object();
        const auto id=message.value("id");
        const auto method=message.value("method").toString();
        if(message.value("jsonrpc")!="2.0" || method.isEmpty() || (!id.isUndefined() && !id.isString() && !id.isDouble())){
            rpcError(QJsonValue::Null,-32600,"Invalid JSON-RPC request.");
            continue;
        }
        if(id.isUndefined())continue;
        const auto params=message.value("params").toObject();
        if(method=="initialize"){
            const auto requested=params.value("protocolVersion").toString();
            if(requested.isEmpty()){
                rpcError(id,-32602,"Missing protocol version.");
                continue;
            }
            initialized=true;
            send(id,"result",{{"protocolVersion",versions.contains(requested)?requested:versions.first()},
                {"capabilities",QJsonObject{{"tools",QJsonObject{}}}},
                {"serverInfo",QJsonObject{{"name","manager-test"},{"version","1.0"}}},
                {"instructions","Use create_project to open a scoped experiment. Configure it with get_project, set_options, "
                                "set_agents, read_instructions/write_instructions, the flow, schedule and file tools, then submit "
                                "and monitor tests. The original 12-TestDeepSeekFlash project remains available when opened in Manager."}});
        }else if(method=="ping"){
            send(id,"result",{});
        }else if(!initialized){
            rpcError(id,-32000,"Initialize the MCP session first.");
        }else if(method=="tools/list"){
            send(id,"result",{{"tools",allTools()}});
        }else if(method=="tools/call"){
            send(id,"result",callTool(network,token,params.value("name").toString(),
                params.value("arguments").toObject(),selectedProject));
        }else{
            rpcError(id,-32601,"Unknown MCP method.");
        }
    }
    return 0;
}
