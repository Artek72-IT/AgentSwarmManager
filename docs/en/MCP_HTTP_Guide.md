# AgentSwarmManager · MCP and HTTP guide

> This is the English translation of [Guida_Manager_MCP_HTTP.md](../../Guida_Manager_MCP_HTTP.md), which is the reference when they differ.

## Which interface to use

For testing from Codex, use the local MCP bridge. To administer Manager, open or close projects, change profiles or start OCR, use the HTTP API over TCP directly. The bridge runs on the same PC as Manager and contacts `127.0.0.1:9090`.

| Interface | Target | Authorization |
|---|---|---|
| MCP via STDIO | `C:\AgentSwarmManager1.0\build\ManagerMcpBridge.exe` | Dedicated token in `ASM_MANAGER_MCP_TOKEN` |
| HTTP over TCP | `http://127.0.0.1:9090/api/v1` | Administrative token, or MCP token for the allowed calls only |
| Setting the DeepSeek key | Local Manager, via the administrative API | Administrative token on loopback |

## MCP commands for tests

The bridge creates projects under `build\Progetti\McpExperiments` and can use the legacy project `build\Progetti\12-TestDeepSeekFlash`. Only one Manager instance can keep the same project open.

| Command | Arguments | Response |
|---|---|---|
| `create_project` | `{"name":"D1-Prova01"}` | Creates and opens an experiment with DeepSeek Flash. The same name reopens the project. Returns `name`, `created` and `deepseek_configured`. |
| `submit_task` | `{"markdown":"Rispondi con TEST_OK.","request_id":"collaudo-001","checks":[{"type":"summary_equals","expected":"TEST_OK"}]}` | Queues a test and returns `id` and `accepted`. `checks` and `request_id` are optional. |
| `get_status` | `{"task_id":"<id>"}` | Returns `state`, `terminal`, `tokens_used` and `progress`. At the end of the run it includes `elapsed_ms`. |
| `get_result` | `{"task_id":"<id>"}` | At the end of the run it adds outcome, verdict, criteria, artifacts and metadata paths. During the run it returns the current state. |
| `cancel_task` | `{"task_id":"<id>"}` | Requests cancellation. Check the actual state with `get_status`. |

`get_status`, `get_result` and `cancel_task` also apply to the AgentWiki runs started with `start_wiki_research`, `start_wiki_update` or an AgentWiki cyclic task.

### MCP configuration commands

With these commands an MCP client, for example an agent such as Claude, prepares the open experiment on its own before sending tests. They apply only to the open MCP experiment (under `McpExperiments` or `12-TestDeepSeekFlash`); `project`, optional in each of them, must be its name. They do not read or write keys, the database, `PrivateAgents` or `PrivateJobs`, and they do not reach other projects.

| Command | Arguments | Effect |
|---|---|---|
| `get_project` | none | Task options, agents and profiles (provider, model, reasoning, tokens), catalog of models and levels, which providers have a key (only `true`/`false`), cyclic tasks, tasks in progress. |
| `set_options` | `{"options":{"inspector":true,"master_limit":4}}` | Changes the options like the dashboard Settings tab; an out-of-range value changes nothing. |
| `set_agents` | `{"agents":[{"id":"AgentMaster","provider":"Claude","model":"claude-opus-5-5","reasoning":"high"}]}` | Agent profiles from the catalog, like `PUT /api/v1/agents`; `max_output_tokens` and `context_tokens` optional. |
| `read_instructions` / `write_instructions` | `{"agent":"AgentCoder1"}` / plus `"markdown"` | Reads or replaces the Markdown instructions of an agent (at most 60,000 characters). Rejected if the agent has unsaved changes in the window. |
| `list_tasks` | none | Recent tasks of the experiment with their state. |
| `get_flow` / `set_flow` / `approve_flow` | — / `{"flow":{...}}` / `{"revision":N}` | Reads, replaces (not while a task is in progress; an invalid flow comes back with the codes in `issues`) and approves the flow. |
| `list_schedules` / `save_schedule` / `run_schedule` / `delete_schedule` | `save_schedule`: `name`, `markdown`, `every_minutes` (minimum 5), optional `id`, `start`, `enabled`, `token_budget`, `agent` (`AgentMaster`, the default, or `AgentWiki` for a Wiki web research with `markdown` as its assignment) | Cyclic tasks, as in the dashboard. `{{file TaskFiles/name.md}}` in the text is replaced by the file when the run starts. `run_schedule` returns `task_id`. |
| `get_wiki` | none | The Wiki settings (web research, service, searches and pages per run, note sizes, budgets, research assignment), whether the search service has a key (`true`/`false` only), the published notes with their date, the latest AgentWiki runs with their state. |
| `set_wiki` | `{"settings":{"webResearch":true,"searchesPerRun":20,"researchBrief":"..."}}` | Changes only the keys sent, with the names and types of `get_wiki`; numbers stay within their ranges and the reply shows the saved values. The search service key is entered by the user in the Manager. |
| `start_wiki_research` | optional `brief`, `token_budget` | Starts an AgentWiki web research now; without `brief` it uses the assignment saved in the settings, with the `{{file …}}` placeholders. It continues the earlier runs of the same assignment that stopped before completing. Returns `task_id`. |
| `start_wiki_update` | none | Starts the update of the notes from the project sources (`TaskFiles`, `ProjectDocuments`) not yet published. Returns `task_id`, or an error when the Wiki is up to date. |
| `list_files` / `read_file` | `{"folder":"TaskFiles"}` / `{"path":"TaskFiles/report.csv"}` | Text files under `TaskFiles`, `ProjectDocuments`, `WebAddons`, `Flusso` and `Wiki` (read only); reads up to 256 KiB (beyond that, `truncated`). |
| `write_file` | `{"path":"WebAddons/classifica/index.html","text":"..."}` | Documents `.md .txt .csv .tsv .json` in `ProjectDocuments` (the document index is updated) and files of a web addon in `WebAddons/<name>/` (`.html .js .css .json .svg .md .txt .csv`). Links and junctions are not followed; at most 60,000 characters. |

The path rules are in [McpFiles.cpp](../../McpFiles.cpp) with `McpFilesTest`; [tests/mcp/mcp_config_check.py](../../tests/mcp/mcp_config_check.py) tries all commands through the bridge on a temporary experiment, without sending tasks.

`submit_task` replaces the `## Project assignment` section of AgentMaster for the single run. Manager stores the text in `TestRuns/<id>/Task.md` and the outcome in `TestRuns/<id>/Result.md`. Wait for `terminal: true`, then check `state` and the expected result. A terminal state can indicate completion, block, error, interruption or cancellation.

### Criteria and reproducibility data

| Criterion | Fields | Check |
|---|---|---|
| `summary_equals` | `type`, `expected` | Exact equality with the final summary of the Master. |
| `artifact_exists` | `type`, `file` | Presence of an output stored by this run. |
| `csv_number` | `type`, `file`, `column`, `row`, `expected`, `tolerance` | Absolute deviation within the given tolerance. UTF-8 CSV, comma-separated. Row `1` is the first data row after the header. |

`completed` indicates the task state. The `verdict` field indicates `passed`, `failed` or `unverified`. A task completed without criteria stays `unverified`. You can send up to 20 criteria.

`Manifest.json` records the configuration at queue time, including the fingerprints of the assignment, of the agent instructions and of the indexed documents. `Execution.json` records the model calls, the documented reads, the revisions of the executed tools and the fingerprints of the available inputs. `Artifacts/` keeps the outputs captured by Manager during the task. The copies and the metadata are under `TestRuns/<id>/`.

### Monitoring and retrying a submission

`progress` indicates the current phase in `phase` and the agent in `active_agent`. `last_event` reports the last useful event, with type, sequence and UTC time. `waiting_reason` distinguishes a scheduler queue, an import in progress and a pause waiting for authorization. A pause requires an action in the GUI or in the administrative API.

Generate a `request_id` for each new test, for example a UUID chosen by the client. If the submission times out, repeat the same content with the same identifier. Manager returns the original task with `replayed: true`, even after a restart. The same identifier with different data receives HTTP `409`. A submission without `request_id` queues a new test for each accepted request.

## HTTP commands over TCP

Use `Authorization: Bearer <token>` in every request. For the rows with a body, use `Content-Type: application/json`. For `<id>`, use the ID returned by Manager. The administrative endpoints operate on the active project, except opening and creation.

| Method and path, after `/api/v1` | JSON body | Function |
|---|---|---|
| `GET /status` | — | State of Manager, active project and operations in progress. |
| `POST /projects` | `{"name":"13-Test"}` | Creates and opens a new project under `build\Progetti`. |
| `POST /projects/open` | `{"name":"12-TestDeepSeekFlash"}` | Opens an existing project. |
| `POST /projects/close` | `{"name":"12-TestDeepSeekFlash"}` | Releases the active project when the queue is free and the Markdown is saved. |
| `GET /agents` | — | Lists the agent profiles. |
| `PUT /agents` | `{"project":"12-TestDeepSeekFlash","agents":[{"id":"AgentCoder1","provider":"DeepSeek","model":"deepseek-flash","reasoning":"none"}]}` | Updates the given profiles. Use `"reasoning":""` for the model's default value. |
| `PUT /credentials/deepseek` | `{"project":"12-TestDeepSeekFlash","key":"<DeepSeek key>"}` | Saves the encrypted key for the project. Accepts only local connections with the administrative token. |
| `POST /tasks` | `{"project":"12-TestDeepSeekFlash","markdown":"Rispondi con TEST_OK.","request_id":"collaudo-001"}` | Queues the test. `checks` and `request_id` are optional. The administrative token can also send `local_model`, `model_port` and `token_budget`. |
| `GET /tasks` | — | Lists up to 50 recent tests of the active project. |
| `GET /tasks/<id>` | — | Returns state, metrics and the outcome, if any. |
| `POST /tasks/<id>/cancel` | — | Requests cancellation. |
| `POST /tasks/<id>/continue` | — | Authorizes a paused Manager command. |
| `POST /ocr/run` | — | Starts OCR using the project settings. Returns `status_url`. |
| `GET /ocr/runs/<id>` | — | Reads the state of the last OCR run started via the API. |

With the **MCP token**, Manager allows `POST /mcp/projects` to create or reopen an experiment. `POST /tasks`, `GET /tasks/<id>` and `POST /tasks/<id>/cancel` operate on the active test project. To submit the task it accepts `project`, `markdown`, `checks` and `request_id`. The bridge uses the name of the last project opened in the MCP session unless explicitly specified.

### Administrative example in PowerShell

```powershell
$managerBase = 'http://127.0.0.1:9090/api/v1'
$managerSecureToken = Read-Host 'Manager administrative token' -AsSecureString
$managerToken = [pscredential]::new('Manager', $managerSecureToken).GetNetworkCredential().Password
$managerHeaders = @{ Authorization = "Bearer $managerToken" }

try {
    $task = Invoke-RestMethod "$managerBase/tasks" -Method Post -Headers $managerHeaders -ContentType 'application/json' -Body (@{
        project = '12-TestDeepSeekFlash'
        markdown = 'Rispondi con TEST_OK.'
        request_id = [guid]::NewGuid().ToString()
    } | ConvertTo-Json -Compress)
    Invoke-RestMethod "$managerBase/tasks/$($task.id)" -Headers $managerHeaders
} finally {
    Remove-Variable managerToken, managerHeaders, managerSecureToken -ErrorAction SilentlyContinue
}
```

If you read the state right after the submission, `queued` or `running` are normal responses. Repeat the read with the same ID until the outcome. Check the queue before resending a queue request whose result is uncertain, to avoid duplicates.

## Configuring the ChatGPT desktop app for testing

### Open Manager and copy the test token

Open `build\AgentSwarmManager.exe` and select `12-TestDeepSeekFlash`. From **Manager API**, enable the server, set IP `127.0.0.1` and port `9090`, then save. Reopen the window and press **Copy MCP test token**. Use this token for the bridge and keep the administrative token separate. If you regenerate the administrative token, copy the MCP token again and update the configuration.

### Register the bridge in the local Codex session

In the desktop app, choose a **local Codex** session. Open **Settings → MCP servers → Add server**, select **STDIO** and enter the executable `C:\AgentSwarmManager1.0\build\ManagerMcpBridge.exe`. If the screen lets you set the server's environment variables, add `ASM_MANAGER_MCP_TOKEN`. You can also configure the same server in the file `%USERPROFILE%\.codex\config.toml`, in the configuration dedicated to testing. Merge the values into the existing sections without duplicating their headers. [Codex MCP documentation](https://learn.chatgpt.com/docs/extend/mcp)

```toml
sandbox_mode = "read-only"
approval_policy = "never"
web_search = "disabled"

[features]
shell_tool = false
view_image = false
apps = false
multi_agent = false

[mcp_servers.manager_test]
command = 'C:\AgentSwarmManager1.0\build\ManagerMcpBridge.exe'
env = { ASM_MANAGER_MCP_TOKEN = "<paste the MCP token here>" }
required = true
enabled_tools = ["create_project", "submit_task", "get_status", "get_result", "cancel_task",
  "get_project", "set_options", "set_agents", "read_instructions", "write_instructions", "list_tasks",
  "get_flow", "set_flow", "approve_flow", "list_schedules", "save_schedule", "run_schedule", "delete_schedule",
  "list_files", "read_file", "write_file", "get_wiki", "set_wiki", "start_wiki_research", "start_wiki_update"]
```

The `env` block stores the value in plain text in the local configuration. Alternatively, pass it to the bridge through the environment of the desktop process: set `ASM_MANAGER_MCP_TOKEN` before starting the app and replace the `env` line with `env_vars = ["ASM_MANAGER_MCP_TOKEN"]`. In both cases use only the MCP token and keep it out of chats and repositories. [Codex configuration reference](https://learn.chatgpt.com/docs/config-file/config-reference)

### Apply the limit and verify

Open a separate local session, starting from an empty folder. Disable the other MCP servers and the available plugins in the configuration used for testing. Also turn off **Computer use** and browser access in the app, if enabled. Check the list of active tools after reopening the session. [Computer Use](https://learn.chatgpt.com/docs/computer-use) · [Desktop app settings](https://learn.chatgpt.com/docs/app/settings)

For effective isolation, run the client with a dedicated Windows account without access to your personal files, or in a separate environment with equivalent permissions. Keep the bridge in the same network environment as Manager, so that `127.0.0.1` reaches the intended server. The `read-only` mode limits writes. Read access also depends on the runtime permissions. The configuration above restricts the client. Manager separately enforces the limit on the project and on the calls accepted with the MCP token. [Sandbox and permissions](https://learn.chatgpt.com/docs/permissions)

As an operational check, ask Codex to use `submit_task` with «Rispondi con TEST_OK», then check state and outcome. Separately verify the refusal of a request to use the shell or read a personal file, then repeat a submission with another project open in Manager to check that the bridge blocks it.

### ChatGPT in the browser

This path uses the desktop app with local Codex. The web configuration requires a reachable HTTPS MCP endpoint or a Secure MCP Tunnel, depending on the account and the available permissions. The Manager HTTP address on loopback is meant to be used by the local bridge. [Custom MCP servers in ChatGPT](https://help.openai.com/en-us/articles/12584461-connecting-custom-mcp-servers-in-chatgpt)
