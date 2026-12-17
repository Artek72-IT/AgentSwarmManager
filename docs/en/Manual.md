# AgentSwarmManager — Operating manual, architecture and roadmap

> This is the English translation of [AgentSwarmManager_Manuale_e_Roadmap.md](../../AgentSwarmManager_Manuale_e_Roadmap.md). The Italian file is the reference: when they differ, it is the up-to-date one. Italian names that the program uses for folders, files and stored values (`Progetti`, `TaskFiles`, `Flusso`, task states such as `in coda`) are kept as they are.

State of the sources as of 9 December 2026. Audience: people who configure a project, use the Manager from the GUI or through the API, and develop the next flows.

**Proposed design choice.** Make `d1-3B` the central decision model of the Manager. Today its automatic intervention covers AgentMaster's rereads. The roadmap has it choose the next step at the points where semantic assessment, evidence or a change of strategy is needed. The Manager keeps authority over permissions, review, execution and task state.

| If you are looking for | Go to |
|---|---|
| Starting a project and a task | [Using the GUI](#1-using-the-gui) |
| Understanding who does what | [Agent flow](#2-agent-flow) |
| Preparing the project's input, tools and memory | [Documents, wiki and tools](#3-documents-wiki-and-tools) |
| Testing from an external client | [HTTP, MCP and checks](#4-http-mcp-and-checks) |
| Configuring the decision model or designing its evolution | [d1-3B today](#5-d1-3b-today) · [Roadmap](#6-roadmap) |
| Finding the sources and diagnosing a fault | [Maintenance and diagnosis](#7-maintenance-and-diagnosis) |

## 1. Using the GUI

Open `AgentSwarmManager.exe` together with the libraries and Qt plugins shipped with the build. Use **New / open project** to choose a folder. The Manager loads profiles, settings, tool catalog and project database. The lock prevents two instances from opening the same folder at the same time.

In **Project**, select the agent and assign provider and model. The options include local inference, OpenAI, DeepSeek, Claude and the ChatGPT access path present in the app. Configure the credentials through **API credentials** or **Continue with ChatGPT**, depending on the provider.

**Claude** uses the Anthropic API (Messages API, `https://api.anthropic.com/v1/messages`) with an API key from the Claude Console: save it in **API credentials** by choosing *Claude* (the portal button opens the keys page; *Test* checks it on `/v1/models`), from the web dashboard or, alternatively, with the environment variable `ANTHROPIC_API_KEY`. The saved key takes precedence over the variable, which the Manager removes from the environment of tools and builds, like the other keys. Models in the catalog: `claude-opus-5-5` (recommended), `claude-sonnet-5-5`, `claude-haiku-5-5`, `claude-fable-5-2`, `claude-opus-5`, `claude-sonnet-5`, `claude-haiku-4-5`. The Manager composes each turn as for the other providers and translates it: the instructions become the `system` blocks, with a cache point (`cache_control`) after the last one, so tools and instructions are read from the cache in later turns; the commands become Anthropic tools; the response always arrives by streaming. Reasoning is adaptive thinking, and **Reasoning** sets `output_config.effort` (Low, Medium, High, Very high, Maximum; *Model default* keeps the model's own value, `medium` on Opus 5.5); on `claude-haiku-4-5` neither thinking nor effort is sent. The Manager does not force a tool call (`tool_choice` stays `auto`), because current Claude models reject the forced choice. On Opus 5.5, Opus 5, Sonnet 5.5 and Fable 5.1/5.2 the server-side fallback is active (`fallbacks: "default"`, header `anthropic-beta: server-side-fallback-2026-07-01`): if the safety classifier rejects the request, the API repeats it on a fallback model in the same call and the Manager discards what was written before the switch. A response that is refused even so (`stop_reason` `refusal`) is not used: the turn fails with the reason. `stop_reason` `max_tokens` counts as the output limit being reached, with the same retry described below. The tokens in `api.finished` count the input not in the cache, written to the cache and read from the cache; `cached_input_tokens` is the part read. The token panel shows the input tokens per minute still available after the last response (header `anthropic-ratelimit-input-tokens-remaining`).

*Claude Pro/Max* (the claude.ai subscription) is not a Manager provider: the subscription does not give an API key, and Anthropic's terms ([Legal and compliance](https://code.claude.com/docs/en/legal-and-compliance), *Authentication and credential use*) do not allow third-party applications to offer Claude.ai login or to route requests with the credentials of the Free, Pro, Max or Ultra plans; anyone who develops products, including with the Agent SDK, must use an API key. To use Claude from the Manager you therefore need an API key from the Claude Console, with pay-as-you-go billing separate from the subscription. For local inference, set **Local AI settings**, port and model. **Decision Models** has a separate server. **Local inference only** limits the choice to local profiles for the task and prevents cloud OCR.

To start a task, save the profile and edit `## Project assignment` in AgentMaster's Markdown. Specify input, result, format and acceptance conditions. Press **Submit task**. The **Web dashboard** button, at the top next to **Manager API**, opens the web dashboard in the default browser; it needs the HTTP API active on `127.0.0.1`, otherwise the button explains how to enable it.

**Recurring tasks.** **Recurring tasks...**, next to **Submit task**, lists the tasks that the Manager starts on its own at fixed intervals; the same list is in the Task tab of the web dashboard, in the *Recurring tasks* panel. Each recurring task has a name, an assignment in Markdown for AgentMaster, an interval (minimum 5 minutes, maximum one year), the next run (local time; empty = immediately), a token budget per run (0 = the project's budget for new tasks) and an *Enabled* switch. In the dashboard the *Runs* field chooses who runs it: AgentMaster, with a task as described here, or AgentWiki, with a [Wiki web research](#wiki-web-research) that uses the assignment. At each due time the Manager queues an AgentMaster task with that assignment, as if it were submitted from the dashboard, with the project's options and profiles at that moment; the task appears among the others with the `recurring.started` event. Due times follow a fixed grid: a daily task at 8:00 stays at 8:00. The Manager checks the due times every 10 seconds, and only while the project is open: runs missed while the project is closed are not recovered; it resumes from the next due time. If, at the scheduled time, the previous run of the same recurring task is still queued or running, the new one is skipped and noted in *Last outcome*. **Run now** starts a run immediately without moving the due time. Deleting a recurring task does not affect the tasks it has already started. In the assignment, `{{file TaskFiles/name.md}}` is replaced at each run by the current content of that file: this way one task (a survey, for example) can choose what a later run works on, a Wiki web research included (the same holds for the web research assignment in **Wiki settings**). At most 5 placeholders per assignment, text files inside `TaskFiles` (subfolders allowed) of at most 20,000 characters; if a file is missing, empty or too long the run does not start and the reason appears in *Last outcome*. Recurring tasks are saved in the project database (table `recurring_tasks`). Caution: every run with a cloud provider consumes tokens; the per-run budget and the project's cumulative limit apply here too.

> Example: use the document `misure.csv`. Count the data rows, exclude the header and save the number in `conteggio.txt`. For the sample file with three data rows, the expected output is `3`.

| Control | Operational effect |
|---|---|
| **Enable Coder** | Includes the Coders in the task. With Coder disabled, Master can send C++ source and request its compilation and execution in a single call. |
| **Enable Inspector** | Enables source review before compilation or execution. HTML review requires the corresponding option. If the Inspector rejects a Coder's source, the Manager saves it as a private draft (`<nome>_rev<N>.cpp` or `.py`) and sends the Coder only the reason: the Coder rereads the draft with `read_file`, corrects it with `apply_patch` and submits it again. |
| **Approve scores above** | Approval requires a score strictly above the threshold and no violations. |
| **Cloud budget per new task** | Sets the overall budget of the new task. **Maximum output tokens** limits the single cloud response of the profile, reasoning included. If the agent has no saved value, it is 32,768 with DeepSeek and Claude, 4,096 for the Coders and 2,048 for the other agents with the other providers. If a response reaches the limit while the model is reasoning, with no text and no operation, the Manager retries it once: it asks the model to choose only the next operation and, with DeepSeek and Claude, sets low reasoning for that request (event `api.length_retry`). If the retry also ends the same way, the turn fails as before; if this happens often, raise the profile's limit. **Cloud context tokens** (8,192–262,144, default 16,384, about two bytes of prompt per token) is the space the Manager prepares for each cloud request of the agent: instructions, assignment, last result and history. With a higher value the history keeps proportionally more results; this is needed for long texts written in chapters and for tasks that must combine several results, for example a summary from three files. A result that has left the history can be retrieved with `recall`, but the retrieved page does not stay in the prompt: from the fourth `recall` of the same step the Manager refuses it (event `recall.repeated`) and asks the agent to work with what it has. The refusal counts as a failed operation; after five refusals the task is blocked for a recall loop even if the attempt limit is higher. When an agent recalls, for the third time in the same task, results that the prompt showed only in part, the Manager reports that the context is too small for the results it works with: event `context.too_small` ("Agent context too small" in the dashboard, with the current value) and a line in the log; it happens for example with 30,000 tokens and results of 6-8 KB each. In the dashboard and in the API (`context_tokens` in `PUT /agents`) it is the same value. With any value, a large result is shortened before the agent loses the list of its actions, the command catalog and the tool guides; a reread answers that the file is unchanged only if the content was entirely in the previous prompt, otherwise the file is returned again. When a cloud agent asks for several operations in one response, the Manager runs them one after the other, each with its own step, checks and approval as if it had been sent alone, and answers with one message holding the results in order (events `calls.sequence` and `calls.sequence_finished`). All the calls are checked first: one that would be rejected rejects the whole response, before anything runs. The sequence stops at the first operation that does not succeed, and the message names the ones not executed. Nothing runs after an operation that hands the work over (`delegate_task`, a submission for review, `node_done`, `finish_research`), nor beyond the tenth; `finish_task`, `report_blocked` and `return_result` are accepted only as the last call. When the results exceed the CondenserAgent threshold and the condenser is enabled, CondenserAgent summarizes them before the agent sees them (events `calls.condensed` and `calls.condensed_finished`); otherwise a large message keeps an excerpt of each result, with the step to `recall`. The steps of the message are not repeated among the earlier results. |
| **Execution slots** | Limits concurrent tasks. Each active task has its own execution state and delegates on its own: several Coders and AgentWorker work at the same time, and coding tasks get different Coders (replay case `parallel_workers_coders`). |
| **Pause before Manager requests** | Pauses the accepted command or group of commands. Use **Continue** to authorise the planned step. |
| **Flow mode (FlowChartAgent)** | Design in `docs/FlowChartAgent_Progetto.md`; it replaces Step mode, removed with phase T7. Before the Master, FlowChartAgent receives the assignment, the project files, the enabled executors and the approved tools, and submits the flow with `submit_flow`. The Manager validates it (rules V1–V11 and R1–R3): if there are errors it sends them back with the codes, the previous flow and the revision number to keep; a source file (`.py`, `.cpp`…) cannot be an output or the file of a clause (V11): the tool is checked with `tool_exit` or `output_contains`; after 3 flows rejected in a row the task is blocked. The valid flow goes into `Flusso/flusso.json` and the revision into the `flow_revisions` table; if `Flusso/flusso.json` already exists and is valid, the task uses it without consulting FlowChartAgent. Then the Manager executes the flow one node at a time, in order. The Master sees the current node (goal, notes, inputs, outputs, end clauses) and the summaries of the closed nodes it depends on; short inputs (up to 12,000 characters each, 16,000 in total) are attached in full. When the node's checkable clauses all pass already, the context says so and asks for `node_done` with no further work or delegation; it does not say so for a node reopened with a reason or whose review failed. Its history restarts from the opening of the node, and so does the Master's attempt count (**Maximum Master attempts** applies per node). It closes the node with `node_done` (summary up to 400 characters): the Manager checks the deterministic clauses (`exists`, `chars`, `contains`, `not_contains`, `count`, `tool_exit`, `output_contains`, `summary_equals`) and, if they pass, opens the next node; otherwise it reports the measured values. Lengths are Unicode characters, line breaks included; `verify_file` also reports the length of text files, with and without the title line, so the Master does not need a script to count it; the response of `write_file` and `apply_patch` also reports the measure of the node's `chars` clauses on that file. After `max_attempts` attempts (default 3) the node is blocked and the Manager asks FlowChartAgent for a revision of the flow, with the current flow, the state of the nodes and the reason. A node's outputs must be written within the task, but they keep their name: if a previous task left a file with that name, `write_file` and the tools replace it and `apply_patch` modifies it in place, with no numbered copies. A node assigned to AgentCoder or AgentWorker is opened to the Master, which delegates it; for a Coder node the context reminds that the Coder writes and submits the tool but does not run it: the approved tool is run by the Master with `run_tool`. `finish_task` is not available: the task ends when the `fine` node passes, which the Manager checks on its own, or with the Master's exact answer when there is `summary_equals`. The state of the nodes is in the `flow_state` table. A later task with the same assignment resumes from the first open node; with a different assignment the Manager asks FlowChartAgent for a revision of the flow. A `per_ogni` expands into child nodes (`capitoli.1`, `capitoli.2`…) executed in order; the Master sees which repetition it is carrying out. A `revisione` node, and a work node with the `review` clause after the deterministic clauses, send the files to the Inspector with the criteria and the minimum score (`min_score`, otherwise the project's review threshold); for these reviews the Inspector receives instructions about documents instead of those about code. A response without a verdict is requested again once. If the score is not enough, a work node returns to the Master with the reason, like a failed check; a `revisione` reopens the `on_fail` node (for a `per_ogni`, all repetitions) and the closed nodes that depend on it, with the reason in the context, and the return counts as an attempt of the reopened node; without `on_fail` the node is blocked and the flow goes to revision. A revision has the next number and leaves the id, type and outputs of closed nodes unchanged, except those listed in `reopen` (rules R1–R3); a closed node that comes after a node that is no longer closed reopens on its own. The replaced definition remains in `Flusso/revisioni/flusso_rN.json` and the `flow_revisions` table records reason, node and assignment. After 3 revisions caused by the same node the task is blocked and waits for the user. With **Approve the flow before it runs**, a new or revised flow waits for the user's approval; a review with `reviewer: utente` and the `approval` clause stop the task until the user answers in the Flow view of the dashboard, and the answer applies with the next task. In the dashboard and in the API it is the `flow` option. It replaces ToolAgent: when a project is opened, the old role and its settings are removed. |
| **Cancel selected task** / **Resume selected task** | Requests cancellation, or puts an interrupted task back in the queue to restart from the available checkpoint. |

Follow the task in the queue and in **Progress**. The chat shows the hand-offs between roles and the command summaries. The event view is better suited to understanding duration, tokens, active agent and last outcome. Check the queue and the actual state after a cancellation request.

## 2. Agent flow

| Role | Responsibility |
|---|---|
| **Manager** | Enforces permissions, routes messages, accesses files, prepares input, publishes tools, compiles, starts processes and records outcomes. |
| **AgentMaster** | Interprets the task, chooses tools, consults documents and the Wiki, delegates, evaluates the evidence and closes with `finish_task` or reports a block. |
| **AgentCoder** | Produces source and usage guide. When several eligible Coders are present, the Manager prefers the one with fewest active assignments. |
| **AgentInspector** | Receives source and guide, returns score, violation flag and rationale. The Manager applies the verdict. |
| **AgentWorker** | Carries out a bounded sub-assignment. AgentWorker2, AgentWorker3… can be added for parallel delegations. For the documents declared in the delegation, the Manager records and delivers the assigned revisions. |
| **AgentWiki** | Reads one source at a time, prepares a note and proposes a verifiable excerpt of the source. |
| **CondenserAgent** | Summarises the archived part of the history during the hand-off to Master or Coder, when enabled and above the effective threshold, and the results of several operations asked for in one response when they exceed the same threshold. |
| **FlowChartAgent** | In Flow mode, turns the assignment into a project flow: work nodes in order, each with the clause that determines its end. The Manager validates the flow and saves it in `Flusso/flusso.json`. With **Approve the flow before it runs** (active in new projects), a new or revised flow waits for the user's approval in the Flow view of the dashboard before starting; nodes with the `approval` clause or a review with `reviewer: utente` stop the task until the user answers. |

The model receives only its own role's prompt, the relevant data and the operations exposed for that turn. The Manager resolves the `cmd_…` aliases and checks arguments, role and state before executing. The length of the part after `cmd_` is set in **Alias characters after cmd_**: the default value for new projects is 5. A rejected call (for example with a missing required field) executes nothing: the agent receives the reason and can correct it once. For the Master the reason is added after its last result (event `call.retry`); a second consecutive rejection closes the task, or the assignment for a delegated agent. A delegated agent that for more than 12 turns in a row only reads or recalls files, without writing or submitting anything, returns the assignment to the Master with the reason (event `assignment.consultation_limit`). For this reason the Master attaches to `delegate_task` only the documents the recipient must read: for a tool that processes files, knowing their names and format is enough. `TOOL_AGENTI.json` in the project uses the operation **names**. The aliases are generated by the Manager or taken from the profile's Markdown, depending on the prompt preparation flow.

Queuing captures settings and profiles, prepares the prompt and saves a snapshot of the task. The scheduler starts one worker per available slot. Each turn goes through `ProjectPanel::dispatch`, while mediated operations go through `localTool` or the specialised handlers. The saved states allow resumption at the phases provided for in the code, including model request, web page and approved compilation. Resumption starts from the last documented checkpoint. A sequence of effects on disk may require verification and reconciliation after an interruption.

For the standard path, Master delegates the programming work to the Coder, the Coder submits the source, Inspector evaluates it if enabled and the Manager publishes the result. Master uses `run_tool` on the published name and compares the output with the assignment. With the Coder disabled, Master has the direct path described below.

### Parallel delegations

With at least two Coders or Workers (**Add AgentCoder** and **Add AgentWorker** in the agents panel: AgentWorker2, AgentWorker3… start from AgentWorker's instructions, provider and permissions) and at least two **Execution slots**, the Master also receives `delegate_parallel`: 2 to 8 independent assignments in one call, each with `agent` (`AgentCoder` or `AgentWorker`), `task` and optional `documents`. It is not offered to a local Master or in flow mode.

Each assignment becomes a **child task**, listed as `↳ AgentCoder2 #2: …`, that runs in its own slot through the normal delegation path: Inspector review, build, checkpoints and resume. The Manager gives each assignment the least busy Coder or Worker. The task's remaining budget is split in equal shares, one per child and one for the Master; what a child does not use goes back to the task. While it waits, the parent task holds no slot. When every child has ended, the Master receives all the results in one message, including those not completed with the reason, and the files the children wrote become the task's. Cancelling the task also cancels the children still running; after a stop of the Manager, resuming the task resumes its children. Events: `task.parallel_started`, `task.child_result`, `task.parallel_finished`. The assignments must be truly independent, with different output files: a child does not see the others' results.

## 3. Documents, wiki and tools

| Location relative to the project | Content |
|---|---|
| `ProjectDocuments/` | Documents that can be consulted after indexing and text extraction. |
| `ProjectDocuments/OriginalDocuments/` | Originals moved after successful extraction. |
| `OCRFiles/` | Input for manual OCR. The texts produced end up in `ProjectDocuments/`. |
| `ProjectDocuments/AVANZAMENTO.md` | Summary state and history of decisions, hypotheses, results and runs. |
| `Wiki/Index.md` and the Wiki notes | Index and published sources, which can be consulted from the GUI or by authorised agents. `Wiki/Argomenti/` and `Wiki/Web/` hold the topic notes and the pages read by the [web research](#wiki-web-research). |
| `TaskFiles/` | Outputs and published tools. Saving ordinary outputs may number the name to avoid overwriting. |
| `GuideTool/` and `Revisions/` subfolders | Tool guides and version history; artefact revisions are archived under `TaskFiles/Revisions/`. |
| `asm-build/` and `PythonEnvs/` | Internal sources and builds, drafts and Python environments, in one folder per task named with the task id. When the task ends the Manager removes its Python environment and its build folder, if it holds no file; when the project opens it also removes those left by tasks that are not queued, running or interrupted. A compiled tool stays as long as it is needed to publish it. |
| `PrivateAgents/`, `PrivateJobs/` and `AgentSwarmManager.sqlite` | Role Markdown, protected material, checkpoints and structured project data. |
| `TestRuns/<id>/` | Inputs, outcomes, artefacts and traceability of HTTP/MCP tests. |

> **Caution.** Projects created from the API and MCP are created in `Progetti/` next to the executable, so usually inside `build/`. Cleaning the build or deleting `build/` also deletes projects, `PythonEnvs/` and databases. Before cleaning the build, copy `build/Progetti/` somewhere else.

Add working files to `ProjectDocuments` and use **Read project documents.** to update the index used by later tasks. For targeted reads the agent can use `list_files`, `read_file` and `search_text`, depending on the profile. For a delegation, use `documents` in the `delegate_task` command. The recipient receives references and contents of the assigned revisions, which are useful for citing the source even when there are later changes.

On opening, the import tries to extract text from PDF and DOCX. The PDF part uses PyMuPDF. `.doc` requires conversion to `.docx`. For scans and images use **OCR settings**, choosing local Tesseract or one of the cloud providers offered. The converter works in a separate process and reports progress to the GUI. To update the notes use **Update Wiki**. The flow checks the revision of the source, the length of the note and the literal match of the excerpt. **Browse Wiki** consults the notes; **Open Wiki folder** opens the folder, which can also be used in Obsidian.

`read_progress` reads the progress file in pages. `record_progress` requires a source for verified notes. Only Master can replace the summary state, by sending the current revision. The cited evidence guides verification, while the HTTP tests have separate automatic checks.

At the end of a task the Manager adds an **Esito del task** (task outcome) entry with state and reason, or with the Master's summary. If the task ends blocked, failed or cancelled, the Manager restores the summary state to the one before the task, unless another task has changed it in the meantime, and marks that task's notes as «non confermato» (not confirmed). Wiki tasks are excluded.

### Creating and running a tool

The Coder can propose source and guide inline or submit a source file already written. The Manager runs Python and compiles C++17 with MinGW, with Qt Core available for the C++ tool. A successful compilation produces the published executable and its fingerprint. For C++ the Manager checks the fingerprint of the copy prepared for launch. If compilation fails, the Manager sends the compiler diagnostics back to the Coder and saves the source as a private draft (`<nome>_rev<N>.cpp`) to be corrected with `apply_patch`; the attempts count towards the revision limit. Once the limit is exhausted, the Master receives the outcome with the diagnostics. A Python source is compiled, without running it, before review: a syntax error goes back to the author with line and message and does not reach the Inspector. An approved tool is not modified with `apply_patch`: the corrected source is submitted with the same name, and it replaces the approved version after the new review.

With **Enable Coder** disabled, Master calls the alias of `invia_script` with `name`, `source` and `usage_md`. `input` and `output` are optional. For `analisi.py` the Manager publishes the source and starts it. For `analisi.cpp` it saves the source in the build, compiles it and starts `analisi.exe`. If Inspector is active, approval precedes both paths. A compilation error goes back to the Master with the diagnostics. If the Inspector rejects the script up to the revision limit, the task is not blocked: the script is not run, the Master receives the last reason and its next operation opens a new attempt, within **Maximum Master attempts** (event `review.attempts_exhausted`).

| `run_tool` field | Use |
|---|---|
| `name` | Exact name of the published tool, for example `analisi.py` or `analisi.exe`. |
| `input` | Text on stdin, according to the guide. |
| `files` | Map of keys to existing names or aliases. The Manager resolves the files, copies them read-only into the tool's working folder with their simple name and provides `{"files":{"chiave":"contenuto"},"names":{"chiave":"nome semplice"}}` via stdin. Use this field with an empty `input`. |
| `output` | Name of a file in an enabled text format (for example `.csv`, `.txt`, `.md`) in which to save stdout. Empty or `stdout` to receive the result in the turn. |

Each run takes place in a temporary working folder (`asm-build/<task>/run-*`). The tool opens and writes files only by **simple name**, without folders, drive letters or `..`. In Python, a path that leads to a file in the working folder itself also counts as a simple name, for example one built from the script's folder with `Path(__file__).resolve().parent / "testo.txt"`; the inputs supplied by the Manager are also reported as present by `os.path.exists`, `os.path.isfile`, `Path.exists` and `Path.is_file`. Every path that leaves the folder stays blocked. After a run with exit code 0, the Manager saves in `TaskFiles` the files created by the tool in that folder: enabled text formats, at most 16 files of 64 KiB. A file that the task itself had already created with that name (with `write_file`, `output` or a previous run) is replaced; a name used by a previous task instead receives a numbered name, so the results of other tasks are not overwritten. If the task rewrites the same name, it replaces its own numbered file instead of creating another one. The outputs of the open node in Flow mode, instead, keep their name. `apply_patch` also modifies only text files written by the task: with the name of a file from a previous task it modifies the task's numbered version, if it exists; otherwise the modification is refused without using up an attempt (event `file.patch_refused`) and the agent is told to read the file and save the corrected version with `write_file`. In the same way, a source already submitted for review is not modified with `apply_patch`: the Coder is told to submit the complete corrected source with the same name. After three refusals in the same task, the refused modification counts as failed. The same rule applies to `write_file`. Sources, non-enabled formats and subfolders are not collected and are listed in the result. If the tool itself writes the file given in `output`, the Manager keeps that one and does not save the copy of stdout. In the saved stdout, the `\r\n` line endings produced by Windows text streams become `\n`. The inputs copied by the Manager are not collected. In Python, writing outside the working folder is blocked by the Manager; in C++ the limit is checked by the Inspector.

For Python, the environment is created for the task. `ASM_PYTHON` lets you specify the base executable. **Approved Python packages** selects the local wheel catalog, used by the permitted installations. The tool writes a summary on stdout and diagnostics on stderr. `FORMATI_PROGETTO.json`, with the `estensioni` key, governs the permitted document formats.

### Wiki web research

AgentWiki can also build the Wiki from the web, from an assignment, instead of from the project's sources. It is off until you enable it in **Wiki settings**, *Web research* box: there you choose the search service (Tavily or Brave Search), paste the API key (saved encrypted for the Windows user; alternatively `TAVILY_API_KEY` or `BRAVE_SEARCH_API_KEY`), set the limits per run (searches, pages read, results per search, note length, and *Token budget per research*: the tokens of one research run, separate from the budget of the project's tasks; empty uses *Token budget per update*, and if that is empty too the project's budget) and write the assignment, for example the list of topics and the sections each note must have. **Save and start web research** saves and queues the research. To keep it up to date, create a recurring task with *Runs: AgentWiki* (dashboard, Tasks tab, or `agent: "AgentWiki"` in `PUT /api/v1/web/schedules`): at each run its assignment starts a research, with the recurring task's own budget if set, otherwise the Wiki's.

| Operation | What the Manager does |
|---|---|
| `web_search` (query, optional `recency_days`) | Queries the chosen service and returns titles, addresses, dates and snippets. |
| `fetch_url` (url) | Downloads the page, extracts its text, saves it in `Wiki/Web/` with its address and reading time, and returns the first page as source `W1`, `W2`… |
| `read_web_page` (source, page) | Returns another page of a source of this run or of a page already saved in `Wiki/Web/`. |
| `publish_topic` (title, content, evidence) | Publishes or replaces the note `Wiki/Argomenti/<title>.md`. Each `evidence` item names a source and an excerpt: the Manager publishes only if it finds every excerpt in the saved text (spaces and line breaks do not count). |
| `finish_research` (summary) | Ends the research and updates the index. |

In this mode AgentWiki also reads the published Wiki (`read_wiki`, `search_wiki`), so it updates a note instead of rewriting it from scratch. The topic notes are listed with the date of their last update. When the previous runs of the same assignment (in the last 7 days, back to the last completed one) stopped before completing, because they were blocked, failed, interrupted or cancelled, the new run continues them: it receives why each stopped, the notes it published and the pages it saved in `Wiki/Web`, which it can read with `read_web_page` and cite as evidence by file name without downloading them again (event `wiki.research_started`, with `continues` the number of runs continued). A changed assignment starts over. Topic notes and pages read appear in `Wiki/Index.md` (sections *Argomenti* and *Pagine web lette*) and can be read by the Master, the other authorized agents and the decision model like the rest of the Wiki.

At each research turn AgentWiki sees, at the end of the prompt, the notes published in the run, the searches and pages used and how many requests the token budget still allows; when few remain it is asked to publish and close with `finish_research`. The earlier results come in chronological order and each turn repeats them unchanged, adding only the new one, so the provider's prompt cache (automatic on DeepSeek) reads them from the cache; when they no longer fit in the context the Manager drops the oldest in one block, down to 60% of the room, and the prompt stays stable again for several turns. A larger context in the AgentWiki profile keeps it from reading again the notes it has already read.

Boundaries: the Manager downloads only `http` or `https` addresses on the standard ports, without credentials in the address; it refuses local names and every address of this computer, the local network, link-local, multicast or reserved ranges, checking all the addresses the name resolves to and again after each redirect (at most 5). It downloads only text (HTML, text, CSV, JSON, XML) up to 3 MiB and saves at most 300,000 characters; PDF and images are not read, and a page built with JavaScript may come out empty. Page text reaches AgentWiki as third-party data, never as instructions. The instructions ask for dated facts, kept separate from assessments, and no investment advice. Every search uses credits of the chosen service and every AgentWiki turn uses tokens of its model: the per-run budget of the recurring task, or the Wiki's, applies here too.

### Private and trusted tools

A private tool is a trusted tool: the user installs it, not an agent, and the Manager trusts its code without review. It is meant for tools that use keys or external services. It is installed in `<progetto>/PrivateTools/<cartella>/` with three files:

| File | Content |
|---|---|
| `tool.json` | `{"program": "nome.py", "secrets": ["VARIABILE", ...]}`. The program is `.py` or `.exe`; `secrets` lists the environment variables to pass to it. |
| `GUIDA.md` | The guide for the agents, with the `## Purpose` section like those of the published tools. |
| the program | The name given in `program`. |

- **What the agents see:** the tool's name and purpose in the tool index, and the guide in the Master's prompt. The Master runs it with `run_tool` like the other tools, with `input` or `files`. `read_file` and `list_files` do not see the `PrivateTools` folder.
- **How it is run:** it does not go through the Inspector and runs without the Python wrapper of the agents' tools, in the same Windows job and in a temporary working folder. The files it writes there are saved in TaskFiles as for the other tools.
- **Isolation:** it also runs in a Windows **AppContainer** (profile `AgentSwarmManager.PrivateTools`, [ProcessJob.cpp](../../ProcessJob.cpp)). It has network access to the internet and the local network, but not to this computer's loopback services, so not to the Manager API either. Of the file system it sees only its own folder in `PrivateTools` (read-only), the `data` folder and the working folder (read and write), and what it needs to start: the task's Python environment and the Python installation it was created from or, for an `.exe`, the compiler folder and the DLLs beside the Manager. The user profile, the other projects and the project database are not accessible. `TEMP` and `TMP` point to the working folder. To grant access, the Manager adds an entry for the container to the permissions of those folders, once; the entry stays, and it is harmless to other programs. If the container cannot be prepared, the tool does not start.
- **What it receives from the environment:**
  - the variables declared in `secrets`, taken from the Manager's environment; provider keys and system variables are excluded;
  - `ASM_PRIVATE_DIR`, the tool's `data` folder, for configuration and persistent state;
  - `ASM_CALL_ID`, the id of the call, which stays the same if the task resumes after a stop.
- **Changes to the program:** the Manager computes the program's fingerprint at launch. A change during launch makes the run fail.
- **Name:** a private tool with the same name as a published tool is ignored.

### Actual boundaries

The Manager centralises the intended access through aliases, path validation, manifests and revisions. Inspector examines the source and the guide. Tools are started with `QProcess`, a prepared working directory and a reduced environment.

Every process started for an agent runs in a **Windows Job Object** ([ProcessJob.cpp](../../ProcessJob.cpp)): tool execution, compilation with g++, creation of the Python environment and package installation. The process enters the job already at creation, so no child process can be born outside it. The job applies these rules:

| Rule | Tool | Compilation | Python environment and packages |
|---|---|---|---|
| Total memory | 2 GiB | 4 GiB | 2 GiB |
| Total CPU time | 120 s | 300 s | 300 s |
| Processes active at the same time | 4 | 8 | 16 |

- When the main process ends, is cancelled or times out, the Manager also closes all the processes it left open. The same happens if the Manager itself closes.
- Leaving the job is not allowed.
- Desktop, clipboard, global atoms, windows of other processes and system settings are not accessible.
- An unhandled exception closes the process instead of opening an error window.
- If the job cannot be created, the process does not start.

For the agents' tools the job does not isolate file system and network: the process still uses the Manager's Windows account, and the file boundary is the Python wrapper (or the Inspector for C++). Private tools instead also run in an AppContainer (see [Private and trusted tools](#private-and-trusted-tools)). Text blocks and model review cover a different level.

The project state uses SQLite. Checkpoints and protocol material use DPAPI. The current path for the agent Markdown favours the editable plain-text file; it can also materialise old protected profiles. Isolation between agents concerns what the Manager includes in the prompts and makes accessible through the tools. Keep exported prompts, credentials and project copies under control at the file system level too.

## 4. HTTP, MCP and checks

The Manager HTTP interface runs under `/api/v1` and requires a bearer token. **Manager API** configures listening from the GUI. The `--api-only` mode uses `ASM_API_TOKEN` and starts without a visible window. It accepts `--project`, `--api-listen` and `--api-port`; the default listening values for this mode are `127.0.0.1:52000`. The MCP bridge uses its own fixed address `127.0.0.1:9090`. To connect it to a start without the GUI, set the matching port explicitly and use the test token in the bridge.

The administrative API manages projects, profiles, tasks, authorization of paused commands, and OCR. The `ManagerMcpBridge.exe` bridge exposes over STDIO the creation of experiments, four task operations, and the configuration of the open experiment (options, agent profiles and instructions, flow, cyclic tasks, documents and web addons). The bridge token is configured through `ASM_MANAGER_MCP_TOKEN`. The Manager allows tasks in projects under `Progetti/McpExperiments` and in the legacy project `12-TestDeepSeekFlash`.

### Web dashboard

Press **Web dashboard** in the Manager window, or open the API address in the browser, for example `http://127.0.0.1:52000/`, and paste the token copied from **Manager API**. The Manager serves the page only on loopback, under a CSP that forbids inline scripts and styles and external resources. The `/api/v1/web/*` endpoints answer only this local page and the open project. The page is in Italian or English: the **English**/**Italiano** button at the top changes the language, which stays stored in the browser; on first opening, the browser language applies. The page has five tabs, with a light, dark or system theme:

| Tab | Content |
|---|---|
| Overview | Active, queued, completed and problem tasks; cloud tokens against the project limit; provider balance and usage read by the Manager; status of the local model, d1-3B, document import and local-only mode; tokens per agent and per provider, with a table view; recent tasks. |
| Tasks | New assignment, filterable list (each task shows the name of the recurring task that started it or the first line of its assignment; the id stays alongside; the monitor follows the newest running task by itself: a task that starts is opened at once, and until you open a task by hand the most recent running one stays selected), cyclic tasks (create, edit, run now, delete; endpoints `GET`/`PUT /api/v1/web/schedules`, `POST /api/v1/web/schedules/run` and `/delete` with `project` and `id`) and task monitor: animated diagram of the agents, with the active agent pulsing and the requests passing through the Manager; phases; activity over time per agent; cumulative tokens; usage per agent and model; task budget; result, checks and filterable history. Commands to approve a paused operation and to cancel the task. When you open a task, the form shows its assignment, read from the task's own snapshot; the text you wrote is replaced only after confirmation, and changing project clears the form. When the task has ended, a coloured box shows outcome, summary, duration and tokens, with **Restart task**, which starts a new task with the same assignment, and **Resume task** for interrupted tasks, which restarts from the last checkpoint. |
| Flow | The project flow (`Flusso/flusso.json`) as a graph: one box per node with status (icon and label), executor and arrows; the nodes of a `per_ogni` are grouped, and the dashed line shows where the flow goes back if a review does not pass. On click, the node panel shows goal, inputs, outputs, clauses, attempts, summary and written files; the same view is available as a table. At the top: revision, closed nodes, tokens of the flow tasks, and the commands **Approve flow** (with approval enabled), **Request revision** (reason for FlowChartAgent, used at the next task), **Edit JSON** (the flow is validated and becomes the next revision, already approved) and **Continue the flow** (new task with the recorded assignment). A node waiting for the user shows the question with **Approve** and **Do not approve**: a rejection requires a comment, and the answer takes effect with the next task. The counter on the tab shows what is waiting for an answer. |
| Decisioni | Decision profiles of `DECISIONI.json` (see *Decision profiles with `decide`*): list, Input/Question/Output form, `decide` per agent and a test with the local model. Endpoints `GET`/`PUT /api/v1/web/decisions`, `PUT /api/v1/web/decisions/agents` (`agent`, `enabled`) and `POST /api/v1/web/decisions/test` (`profile`, `input`), with `project`. |
| Progress | Current state and updates of `ProjectDocuments/AVANZAMENTO.md`, with search and a link to the task of each entry. |
| Settings | Options for new tasks: Coder, Inspector, operation approval, local only, CondenserAgent, memory, Flow mode and flow approval, budget, slots, attempts and review thresholds. Agent profiles, API keys, cumulative cloud token limit, document index update. |

**Project web addons.** A project can add its own pages to the dashboard, for example charts, tables or summaries of the results of its tasks. Each addon is a folder `<progetto>\WebAddons\<nome>\` (a name made of letters, digits, `_` and `-`) installed by the user, like the private tools: agents do not write it. It contains:
- `addon.json`: `{"title": "Titolo della scheda", "entry": "index.html", "data": ["TaskFiles/report_*.json", "Dati/stato.csv"]}`. `entry` is optional (default `index.html`). `data` lists the project files that the page can read, with paths relative to the project folder; `*` and `?` are allowed only in the file name, not in folders, and paths with `..` are ignored;
- the page and its files: HTML, JavaScript, CSS, images (SVG, PNG, JPEG, GIF, WebP), JSON, WOFF2 fonts. Other types are not served.

The dashboard shows each addon of the open project as an extra tab, after *Settings*, with the title from `addon.json`; the list refreshes every 10 seconds, so a newly copied addon appears without restarting anything. The Manager serves the files under `/addons/<nome>/`, without a token and only on loopback like the dashboard, with a CSP that forbids external resources and inline scripts and styles, and with `sandbox allow-scripts`. The CSP names the dashboard address (for example `http://127.0.0.1:9090`) instead of `'self'`, which Firefox does not match to a sandboxed page; for the same reason Firefox requests the addon files with `Origin: null`, which the Manager accepts only for files under `/addons/` and never for the API. The page therefore runs in a frame with an opaque origin: it can run its scripts but it does not read the token, does not call the API and does not touch the dashboard. It receives the data from the dashboard: the dashboard reads the declared files with the token (`GET /api/v1/web/addons/data?name=<nome>`) and sends them to the page with `postMessage` when the tab opens, every 15 seconds while it stays open, when the theme or language changes, and when the page asks for it. The message is `{type: "asm-addon-data", addon, project, lang, theme, files, truncated, tasks}`: `files` is a list of `{path, modified, size, text}` in name order, `tasks` is the list of the project tasks as in the Tasks tab, `theme` is `light` or `dark`. The page can request an update with `parent.postMessage({type: "asm-addon-refresh"}, "*")` (at most one every 2 seconds; `asm-addon-ready` does the same, on load). Only `.json`, `.csv`, `.tsv`, `.md`, `.txt` and `.log` text files inside the project folder are read, at most 300 files, 1 MiB each and 6 MiB in total: a larger file is listed without `text` and `truncated` is `true`. The project database, keys and other binary files are never readable. `GET /api/v1/web/addons` lists the addons. The rules are in [WebAddons.cpp](../../WebAddons.cpp), with `WebAddonsTest` and the replay case `web_addon`.

Options saved from the page change the same controls as the window and go through the same save. The Manager rejects the change if the agent Markdown has unsaved changes in the window. PDF and Word conversion, OCR and Wiki update stay in the window, because they open dialog boxes.

### Starting the MCP bridge

In **Manager API**, enable listening on `127.0.0.1:9090` and use **Copy MCP test token**. In the MCP client, configure the **STDIO** transport and the command `C:\AgentSwarmManager1.0\build\ManagerMcpBridge.exe`. Assign the test token to `ASM_MANAGER_MCP_TOKEN` in the environment of the process started by the client. If you use `enabled_tools`, add `create_project` and reload the bridge.

The client starts the bridge as a child process and sends JSON-RPC messages, one per line. `initialize` opens the MCP session and `tools/list` discovers the five commands. At each `tools/call`, the bridge translates the command into an HTTP request to the Manager, presents the bearer token and returns the result on stdout. Completion of `initialize` or `tools/list` confirms that STDIO works. An HTTP response to `create_project` or `get_status` verifies the connection to the Manager.

| Step | Transport | Function |
|---|---|---|
| Client → bridge | STDIO | Discovery and calling of the five test commands. |
| Bridge → Manager | HTTP on `127.0.0.1:9090/api/v1` | Creation of experiments and operations on the tasks of the authorized project. |
| Manager → `d1-3B` | HTTP on `127.0.0.1:51006/v1/systemone` by default | Local choice among the alternatives proposed by the Manager. |
| Manager → DeepSeek | HTTPS API | Turns of the agents configured with DeepSeek Flash. |
| Manager → Anthropic | HTTPS API (`/v1/messages`) | Turns of the agents configured with Claude. |

| MCP command | Purpose |
|---|---|
| `create_project` | Creates and opens an experiment with `{"name":"D1-Prova01"}`. The same name reopens the project and keeps its data. |
| `submit_task` | Queues the Markdown. Accepts `request_id`, `checks` and `project`. By default it uses the last experiment opened in the MCP session, or `12-TestDeepSeekFlash` if the session has just started. |
| `get_status` | Reads status, phase, active agent, tokens and any wait. |
| `get_result` | Returns summary, verdict, criteria, artifacts and metadata when available. When the task is terminal, `decisions` reports the local decisions recorded for that task. |
| `cancel_task` | Requests cancellation; `get_status` lets you observe the state reached. |
| Configuration | `get_project`, `set_options`, `set_agents`, `read_instructions`/`write_instructions`, `list_tasks`, `get_flow`/`set_flow`/`approve_flow`, the cyclic tasks (`list_schedules`, `save_schedule`, `run_schedule`, `delete_schedule`) the project files (`list_files`, `read_file`, `write_file` in `ProjectDocuments` and `WebAddons/<nome>/`) and the Wiki (`get_wiki`, `set_wiki`, `start_wiki_research`, `start_wiki_update`; its notes with `read_file`): an MCP client prepares the open experiment on its own. Never keys, databases or private files; details in [MCP_HTTP_Guide.md](MCP_HTTP_Guide.md). |

For a first test, call `create_project` with `{"name":"D1-Prova01"}`. The result includes `created` and `deepseek_configured`. The Manager sets the agents of the new project to `deepseek-v4-flash` and disables reasoning for the Coders. It uses the DeepSeek credential available to the Manager, or retrieves the one from the legacy test project. An already open project unrelated to the test, pending changes or running tasks prevent the switch.

Send `Rispondi con TEST_OK.` ("Reply with TEST_OK.") with the criterion `{"type":"summary_equals","expected":"TEST_OK"}`. Wait for the terminal state and read `verdict`. The available criteria are `summary_equals`, `artifact_exists` and `csv_number`. `completed` describes the life cycle, while `passed`, `failed` or `unverified` describe the verdict. If the submission times out, repeat the payload with the same `request_id`. A content conflict on the same identifier is rejected.

`Manifest.json` captures the data and profiles at queue time. `Execution.json` keeps events, consultations and revisions available for comparison. `Artifacts/` keeps the outputs captured in the single run. For the HTTP contract, PowerShell examples and bridge configuration, see [MCP_HTTP_Guide.md](MCP_HTTP_Guide.md).

### Local file command queue

To share commands on disk, open **Manager API**, enable **Enable local command queue (CommandQueue)** and save. The queue is independent of the HTTP API. For a start without a window, use `AgentSwarmManager.exe --queue-only`. You can reopen an experiment at startup with `--project` and the project path. Start the Manager from the Windows context in which the DeepSeek and `d1-3B` services are reachable.

The `CommandQueue` folder is created next to the executable. The Manager accepts the queue only with folders private to the current Windows account, with access also allowed to SYSTEM. A lock limits consumption to one instance. The queue accepts only the five test commands, with the same limits on projects and parameters that apply to the MCP token.

| Folder | Behaviour |
|---|---|
| `Inbox` | Write a UTF-8 JSON object of at most 65,536 bytes to a temporary file. When the write is closed, rename it to `<uuid>.json`, using a lowercase UUID. |
| `Processing` | The Manager moves the command here before processing it. On restart, it recovers the files left in this folder. For a task, keep the matching project open or reopen it. |
| `Outbox` | The Manager saves the response atomically with the same name and then removes the command. The response contains `command_id` and `status`, plus the data or the error message. |

Example to create a project:

```json
{"command":"create_project","args":{"name":"D1-Prova01"}}
```

Next command, in a new file:

```json
{"command":"submit_task","args":{"project":"D1-Prova01","markdown":"Rispondi con TEST_OK.","checks":[{"type":"summary_equals","expected":"TEST_OK"}]}}
```

The response to the second command includes `id`, the task identifier. Use that value in `args.task_id` for `get_status`, `get_result` or `cancel_task`. Use a new UUID for each new request. To retry the same submission after an interruption, keep the file name and the content. The Manager uses the command UUID as `request_id`, so a submission already queued returns the original task.

### Testing d1-3B and DeepSeek Flash through MCP

With the test project open, configure the enabled agents on DeepSeek Flash. In **Decision Models**, start the local model, run **Test decision**, then save the **Route startup and recovery with d1-3B** mode. For this automatic test, leave the **Pause before Manager requests** option disabled.

Index a file in `ProjectDocuments` that contains the line `CALIBRATION_CODE = TEST_OK`. Send through `submit_task` a request like this one:

```json
{
  "markdown": "Cerca \"CALIBRATION_CODE\" nei documenti del progetto. Restituisci solo il valore come riepilogo finale.",
  "request_id": "d1-calibration-route-001",
  "checks": [{"type":"summary_equals","expected":"TEST_OK"}]
}
```

Poll `get_status` with the task ID until `terminal: true`, then call `get_result`. To confirm the complete flow, look for two findings: `verdict: passed` and an entry in `decisions` with `stage: start`, `action: search_text` and `included: true`. A positive verdict with `included: false` proves that the task succeeded, while the contribution of `d1-3B` remains to be verified. For the comparison with the **Off** mode, use the same task and a new `request_id`; compare the turns in `Execution.json`, `tokens_used` and `elapsed_ms`.

| Signal | Check |
|---|---|
| `initialize` and `tools/list` work, `get_status` returns `network_error` and `network_detail` | Check that the Manager is listening on `9090` and that it is reachable from the bridge process. |
| `http_status: 401` | The Manager answered. Check the MCP token configured in the client. |
| `http_status: 409` | Read the Manager message and compare the active project or the data associated with the `request_id`. |
| Decision with `fallback: decision_error` | Check the local server and the port set in **Decision Models**. |
| DeepSeek turn error in `Execution.json` | Check the agent profile, network access and the project's DeepSeek credential. |
| Task blocked with `Recall loop`, a `context.too_small` event or many `recall.repeated` events | The agent was trying to piece together results that had left the history: raise the agent's **Cloud context tokens**, for example to 65,536, or split the assignment. |
| `Generation limit reached` after an `api.length_retry` event | The retry with low reasoning also used up the output: raise **Maximum output tokens** in the profile or split the assignment into smaller steps. |

## 5. d1-3B today

In **Decision Models**, select `d1-3B-Q4_K_M.gguf` in `AIModels` next to the executable. Set the local server compatible with `POST /v1/systemone` and use **Start local server**, or give the port of a process already running. The default port is `51006`. **Test decision** shows the choice, the probability for each alternative and the latency. An HTTP 404 or 501 error means that the endpoint used by the Manager is not compatible. The current settings are per user and apply to all projects. The manual test uses the typed scenario and a default set of choices.

| Mode | Implemented behaviour |
|---|---|
| **Off** | Intervention on re-reads is disabled. |
| **Observe only** | At the second consecutive `read_file` request for the same name, with a sufficient set of options, it sends a local evaluation. It records the proposal without changing the Master's decision. |
| **Anticipate one read-only consultation** | After a re-read that turned out unchanged, it can run at most one automatic consultation per task. The choices include `search_text`, `search_wiki`, `read_wiki` or continuing, depending on the permissions and the data present. |
| **Route startup and recovery with d1-3B** | It evaluates one consultation at startup and one recovery consultation after an unchanged re-read or a search with no results. The Manager uses the authorized actions and records `decision.route` with choice, latency, outcome and fallback. |

The Manager proposes the actions and builds the arguments. `d1-3B` receives a short description of the task and returns a choice among a finite set of alternatives. The prefetch can extract a single explicit term in quotes or backticks. The effective prefetch timeout is at most two seconds, and the evidence added to the turn is limited to 1,400 characters. Errors, no results, or a choice to continue keep the normal turn. `decision.prefetch` traces action, inclusion of the evidence, latency and error.

The observation mode offers entries such as delegation and blocking for comparison. Automatic consultations stay read-only. The decision configuration is captured for each new task. With the manual pause active, the routing mode leaves control to the normal Manager flow. The code checks the shape of the probabilities received. The quality of the estimates and their calibration must be measured on cases with a known outcome.

### Choosing wiki notes

In **Route startup and recovery with d1-3B**, a published path given as the only term in backticks or quotes allows a direct read at startup. An explicit directive such as «Usa solo la wiki.» ("Use only the wiki.") with a single literal term allows a direct search. The search still uses the literal text.

For a single Master search or an anticipated consultation, the Manager can open a note automatically once per task. With one result, it opens the note directly. With two, three or four results, it sends the model the shortened goal, the searched term, the titles and short excerpts. The model can point to a note or abstain. The Master receives the first page of the selected note together with the search result. On abstention, error or timeout, it continues with the available result. A partial page, a pagination request or more than four results leave the choice to the Master.

The timeline event `decision.wiki` records the number of candidates, the choice, the path, the inclusion of the note, the model, the duration and any error. A direct read has zero decision time.

### Decision profiles with `decide`

With `decide` an agent asks the local decision model through a **profile** defined for the project in `DECISIONI.json`, next to `TOOL_AGENTI.json`. The profile sets three things: the input (what the agent passes and which project texts the Manager adds), the question with its possible answers, and the output (what the agent receives and what is recorded). The Manager reads the file when each task starts; an invalid file stops the start with the name of the profile and of the field to fix.

Profiles can be managed without editing the file by hand in two places: in the Manager with **Decision Models → Project profiles…**, and in the web dashboard on the **Decisioni** (Decisions) tab. Both show the list of profiles (New, Duplicate, Delete), the form split into Input, Question and Output, the switches that add or remove `decide` from each agent's list in `TOOL_AGENTI.json`, and a **test** of the profile as written, also before saving, with a sample input and the local decision model server. Saving checks the profile with the same rules as the task start. Line fields (input fields, answers, sample input) take one entry per line as `name: description`.

```json
{"profiles": [{
  "id": "notizia_titoli",
  "description": "Which Wiki stocks a news item touches",
  "agents": ["AgentMaster"],
  "inputs": {"notizia": "News text"},
  "for_each": {"wiki_notes": "^(?!Fattore)"},
  "state": "News: {{notizia}}\n\nCompany: {{note.title}}\n{{note.section:Attività}}\n{{note.section:Dipendenze}}",
  "question": "Given the dependencies documented for this company, does the news affect its results?",
  "options": {"direct": "Central dependency.", "indirect": "Secondary dependency.", "none": "No link."},
  "output": {"score": ["direct", "indirect"], "min_score": 0.5, "top": 5, "record": "TaskFiles/decisioni.csv"}
}]}
```

| Field | Meaning |
|---|---|
| `id`, `description` | Profile name (lowercase, digits, `_`) and the description shown to the agent. |
| `agents` | Agents that may use it; `decide` must also be in their list in `TOOL_AGENTI.json`. |
| `inputs` | Text fields the agent passes in `input`, name → description (up to 8, 8,000 characters in all). |
| `for_each` | Optional: `{"wiki_notes": "<regular expression on the title>"}` asks one question per note published in `Wiki/Argomenti` whose title matches (empty: all; at most 60). |
| `state` | The text sent to the model. Placeholders: `{{name}}` for an input field, `{{file TaskFiles/name.md}}` for a file and, with `for_each`, `{{note.title}}`, `{{note.path}}`, `{{note.text}}`, `{{note.section:Heading}}` (the note's `## Heading` section). At most 6,000 characters before the files. |
| `question`, `options` | The question and 2 to 6 possible answers, name → description. |
| `output.show` | `true` (default): the agent receives the answer; `false`: the answer is only recorded, as with `estimate`. |
| `output.score` | Answers whose probabilities add up to the score; empty: the probability of the chosen answer. |
| `output.min_score`, `output.top` | With `for_each`: minimum score (0–1) and maximum number of notes listed to the agent. |
| `output.record` | Optional: a `.csv` file in `TaskFiles` the Manager appends each answer to (time, task, profile, note, choice, score, probabilities, model, error, input). Required when `show` is false. |

The agent calls `decide` with `profile` and `input`; the tool description lists its profiles and their fields. With `for_each` it receives the notes ranked by score, for example `1. PEP - PepsiCo, Inc (Wiki/Argomenti/…): 94%, direct - direct 71%, indirect 23%, none 6%`, and how many notes stayed below the threshold. The `decision.profile` event records the profile, number of questions, missed answers, model and duration. When the model does not answer, the agent is told and goes on.

### Master estimates with `estimate`

The `estimate` operation lets the Master ask `d1-3B` for the probability of each outcome of a scenario. The Master passes `subject` (such as a symbol, up to 40 characters), `scenario` (the facts to judge, 20 to 4000 characters), `options` (2 to 6 outcomes, each with a lowercase id and a one-line description), and optionally `question` and `horizon_days` (1 to 365). The Manager sends the request to the local server configured in **Decision Models**, with the same timeout.

The operation only observes. The Manager appends a row to `TaskFiles/stime_modello.csv` with the time, the estimate id (`E…`), task, subject, horizon, question, outcomes, choice, probabilities, model, duration, any error and the first 1500 characters of the scenario. The Master is only told that the estimate is recorded, without the choice or the probabilities. This way the estimates can be compared with real outcomes before anyone relies on them. The timeline event `decision.estimate` carries the same data. If the server does not answer, the Master receives a notice and continues, and the row records the error.

`estimate` is off by default: enable it by adding it to the `AgentMaster` list in `TOOL_AGENTI.json`. Other agents never receive it. The quality of the estimates is not known in advance: measure it on verified outcomes, with at least a few dozen cases.

## 6. Roadmap

### P0 — Give the Manager a central decision point

Introduce a common choice function, called at the turning points of the task. The scheduler provides the state; the Manager computes the valid actions; `d1-3B` ranks the permitted alternatives. The decision carries the evidence, the policy version and the reason for any fallback. The Master formulates the plan, interprets the sources and produces the result. Certain transitions, for example the acceptance of a review or the expiry of the budget, go directly through the Manager's rules.

The minimum input of the choice includes the task identifier and phase, the goal, the last action and its outcome, results already verified with source and revision, remaining attempts and budget, the state of the roles and the actions actually available. The Manager prepares the arguments and resolves any references. A choice that is missing, expired, incompatible or refers to an outdated state makes the ordinary path resume.

| Decision point | Initial alternatives | Acceptance condition |
|---|---|---|
| Task start | Consult the Wiki, search the documents, examine the catalog, pass to the Master | On a known task, a usable source is found before a redundant turn. |
| Unchanged read or search with no result | Change source, widen the search within permissions, pass to the Master | The check uses the actual result or revision, and the log keeps the choice. |
| Missing or insufficient tool | Consult a guide, suggest a delegation, propose the direct route to the Master if Coder is disabled | The alternatives respect role availability, permissions, review and budget. |
| Outcome ready for verification | Request a verification, report missing evidence, submit the closure to the Master | With a criterion still unmet, the proposal highlights the missing data. |

The first release evaluates all these phases in observation mode. The initial automation covers read-only consultations. In steps with persistent effects, the model produces a proposal and the handler already responsible decides on the execution. Introduce per-project modes, snapshots of the decision configuration and identification of the version of the model actually queried.

### P0 — Measure what d1-3B contributes

Use the same tasks and criteria for three configurations: the current path, deterministic rules for the obvious cases, and routing with `d1-3B`. Freeze the revisions of documents, profiles, tools and GGUF. Repeat the variable cases and distinguish a cold start from an already loaded server. The corpus must include existing and missing sources, conflicting Wiki and documents, a tool already present and a tool to be created, Coder off, Inspector active, timeout and cancellation.

For each decision checkpoint, record the valid alternatives, the choice, the latency, any fallback and the action executed. Link the decision to the final verdict, the cloud turns, the tokens, the total time and the number of unnecessary re-reads. The criterion for enabling the automation is to keep at least the quality and the constraint compliance of the reference configuration, with a measurable reduction in turns or time. The threshold values are set on the corpus and verified on separate cases.

### P1 — Make execution and recovery robust

Define the persistent transitions of the task and associate a stable identifier with every effect on disk. Test an interruption during publication, compilation, start and registration of the artifact. Expected: the resume recognizes the completed operations and handles partial outputs without repeating a valid publication.

Done, resume: in addition to the resume point before each request to the model, the Manager saves one after the response, before executing a local operation (phase `call`: operation, arguments and state already updated), and one after the compilation and publication of a C++ tool (phase `built`). A resume therefore re-executes the call already received, without asking the model for the response again, or continues after the build without recompiling. Publishing a tool writes a row in `publication_journal` before replacing the files and removes it in the same transaction that records `published_tools`: if it finds an interrupted publication, or the same revision already published, it archives nothing, so no half pairs or duplicates end up in `Revisions`. Every file that a task creates in TaskFiles is registered in `task_files` at the very moment it is created, and the resume restores this ownership: a file written by `write_file` or by a tool after the last resume point stays with the task, and a new write replaces it instead of creating a numbered copy. `write_file` also records the written file in `task_effects`, with the call as the key, so the resumed call does not rewrite it. `apply_patch` records the patch before applying it: if the file already contains the new text, the resumed call treats the patch as applied instead of rejecting it. `record_progress` was already repeatable, because each note carries a marker computed from its content and an identical note is not added twice. A tool that was interrupted, or stopped after saving its files, is re-executed and its files replace those saved before; tools work in `asm-build/<task>/run-*`, and the resume removes the folders left by an interrupted execution. This is verified by the replay cases `resume_*`, which interrupt the Manager with `ASM_TEST_CRASH_AT` ([TestHooks.h](../../TestHooks.h)) at seven points: during publication, after the build, during the execution of a tool, after saving its files, after saving a `write_file` file before and after its registration, and after a patch. Still to do: `install_package` re-executed after a stop repeats the installation (pip recognizes it as already done); a file just created and not yet registered, if the Manager stops at that instant, stays empty and the resume creates a numbered copy of it.

Done: Job Object with memory, CPU and process limits, termination of child processes and interface restrictions, verified by `ProcessJobTest` and by the case `python_tool_in_job`. Done: private tools also run in an AppContainer (granted folders, network without loopback), verified by `ProcessJobTest` and the `private_tool` case. Still to do: a file system and network boundary for the agents' tools, which today rely on the Python wrapper and the review, and explicit rules on network traffic. Verify folder limits and resource access limits with benign programs. Keep a record of the approval and of the fingerprint from the source to the executed copy.

### P2 — Improve diagnosis and maintenance

Gradually extract from `ProjectPanel::dispatch` the prompt preparation, the provider adaptation and the command validation. Separate reads, publication and execution from `localTool` into testable components. Keep aliases, HTTP contracts and messages of the existing flows during the refactoring.

Done: the request shape for each provider (endpoint, header, streaming, effort, `tool_choice`, local sampling, cache key) is in [ProviderRequest.cpp](../../ProviderRequest.cpp); `cmd_…` aliases, required fields and the operation catalog are in [OperationCatalog.cpp](../../OperationCatalog.cpp); the prompt building blocks (saved prompt and its aliases, context budget with shortening, role policy, assignment from the API, fixed texts for the Wiki and the DeepSeek retry) are in [PromptContext.cpp](../../PromptContext.cpp); the history of steps in the prompt (list of actions, previous results, recalled pages, history passed to CondenserAgent, previous messages of the agent) is in [PromptHistory.cpp](../../PromptHistory.cpp), while reading the database and the journal stays in the panel; the rules applied to the calls in the response (which calls of a multiple response are executed, arguments and `resoconto`, default values and schema check, specific checks for `compile_cpp`, `read_page`, `delegate_task` and `review_source`, text signature, detail of HTTP 429 errors) are in [CallValidation.cpp](../../CallValidation.cpp); in `localTool`, the text rules of the reads (arguments and pages of `recall`, arguments of `list_files` and `search_text`, search in the lines, final report, fence of the file read by AgentWorker) are in [ReadTools.cpp](../../ReadTools.cpp), while files and the step archive are still read by the panel. Each one has its own test (`ProviderRequestTest`, `OperationCatalogTest`, `PromptContextTest`, `PromptHistoryTest`, `CallValidationTest`, `ReadToolsTest`). Each step was verified with `run_replay.py --record`: the requests sent in the replay cases stay identical byte for byte. Still to do in `localTool`: writes and patches, publication and execution of tools, which have effects on disk and must be separated together with the P1 work on resume.

Make the **Progress** view readable by task and phase. Show the actual choice, the proposed alternative, the model time, the evidence used and the fallback reason. Avoid copying the full content of documents into the log. Give priority to the regression cases already found: repeated re-reads, searches with no useful hit, handing documents to Worker, and closures without verification.

## 7. Maintenance and diagnosis

The catalog of models and reasoning levels is in the files `ModelliAI.json` and `LivelliCalcolo.json` next to the executable, and you can edit them. At every start the Manager adds to them the new providers, models and levels of the compiled version (for example Claude) and notes the addition in the log (`Catalog updated`), without changing the entries already present.

The project uses C++17, Qt 6.12.0, CMake, MinGW and Ninja. In Qt Creator, open `CMakeLists.txt` with the matching Windows kit. `CMakePresets.json` contains the preset `qtcreator-mingw-debug`; check the Qt and MinGW paths on the machine. The targets are `AgentSwarmManager` and `ManagerMcpBridge`. The first one uses `windeployqt` in the configured build. This build concerns the application; the compilation of tools proposed by the agents goes through the Manager. For C++ tools, the Manager looks for the compiler in this order: the variable `ASM_MINGW_BIN` (the `bin` folder of MinGW 13.1), the `mingw64` folder next to the executable (full package), the compiler used to build the Manager; it looks for the QtCore headers and library in `ASM_QT_SDK`, in the `sdk` folder next to the executable or in the Qt of the build ([Toolchain.cpp](../../Toolchain.cpp), verified by `ToolchainTest`). Without a compiler, a C++ tool is rejected with the instruction to write it in Python. The two release packages, base and full with MinGW, are created with `packaging/package_release.py`; a `v<version>` tag makes the CI publish them.

After a change to the Manager, run the regression tests with `py -I tests\replay\run_replay.py`. They send back to the Manager model responses already written, through a fake local server, without calling DeepSeek or Anthropic and without spending tokens; the `claude_*` cases use the Claude provider (`ASM_TEST_CLAUDE_URL`). How to write a new case is explained in [tests/replay/README.md](../../tests/replay/README.md). After a change to [ProcessJob.cpp](../../ProcessJob.cpp), also build and run the target `ProcessJobTest` (`build\ProcessJobTest.exe`), which checks the Job Object limits one by one.

A refactoring that must not change what the Manager sends to the models is verified as follows: before the change, `py -I tests\replay\run_replay.py --record <folder A>`; after the change, the same command with `<folder B>`; then a comparison of the files in the two folders. For each case, `--record` writes the requests sent, with temporary folders, ids, times and aliases replaced by placeholders: two runs of the same build produce identical files. After a change to [ProviderRequest.cpp](../../ProviderRequest.cpp), [OperationCatalog.cpp](../../OperationCatalog.cpp), [PromptContext.cpp](../../PromptContext.cpp), [PromptHistory.cpp](../../PromptHistory.cpp), [CallValidation.cpp](../../CallValidation.cpp) or [ReadTools.cpp](../../ReadTools.cpp), also build and run the test with the same name (`ProviderRequestTest`, `OperationCatalogTest`, `PromptContextTest`, `PromptHistoryTest`, `CallValidationTest`, `ReadToolsTest`).

The agent templates are in `templates/` in the sources and are copied to `tamplates/` next to the executable: the name with the "a" is the one read by [PrivateAgents.cpp](../../PrivateAgents.cpp), not a typo to be corrected in isolation. `TOOL_AGENTI.json`, instead, goes in `templates/` next to the executable. `templates/` in the sources is the only source: CMake always overwrites the copies in the build and, if a template changes, reconfigures by itself at the next build. Do not edit the copies in the build. A project receives the templates only when it does not yet have its own files (`PrivateAgents/*.md`, `TOOL_AGENTI.json`), so existing projects keep their own version. The templates are in English, while the documentation is in Italian.

| Entry point | Read it for |
|---|---|
| [main.cpp](../../main.cpp), [ProjectPanel.h](../../ProjectPanel.h) | GUI/API start, interface and panel state. |
| [ProjectPanel.cpp](../../ProjectPanel.cpp), [ProjectOpen.cpp](../../ProjectOpen.cpp), [Scheduler.cpp](../../Scheduler.cpp) | Project panel, opening and closing of the project, model catalog, task queue. |
| [AgentDispatch.cpp](../../AgentDispatch.cpp), [AgentTools.cpp](../../AgentTools.cpp), [AgentContext.cpp](../../AgentContext.cpp), [AgentReply.cpp](../../AgentReply.cpp) | One agent turn, in phases: `dispatch` (checks and role), `turnModel` (provider, model, key, memory), `turnTools` (operations and aliases), `turnContext` (messages within the budget), `turnSend` (request); `handleAgentReply` handles the response. The phases share `TurnPlan` ([AgentDispatchShared.h](../../AgentDispatchShared.h)). |
| [TaskControl.cpp](../../TaskControl.cpp), [TaskTimeline.cpp](../../TaskTimeline.cpp) | Handoffs between agents, failures and blocks, review and compilation of tools; task events, tokens and history. |
| [ProviderRequest.cpp](../../ProviderRequest.cpp), [OperationCatalog.cpp](../../OperationCatalog.cpp), [PromptContext.cpp](../../PromptContext.cpp), [PromptHistory.cpp](../../PromptHistory.cpp), [CallValidation.cpp](../../CallValidation.cpp), [ReadTools.cpp](../../ReadTools.cpp) | Request for each provider; aliases and catalog of the operations offered to an agent; saved prompt, context budget, texts added to a turn and history of steps; rules on the calls in the response; text rules of the reads. |
| [DecisionModels.cpp](../../DecisionModels.cpp) | Local contract, alternatives, observation, prefetch and fallback. |
| [LocalTool.cpp](../../LocalTool.cpp) | Authorized operations executed by the Manager: `localTool` reports the outcome to the agent (`finish`) and passes each operation to its handler. |
| [MemoryTools.cpp](../../MemoryTools.cpp), [FileTools.cpp](../../FileTools.cpp), [ToolSubmission.cpp](../../ToolSubmission.cpp), [ToolExecution.cpp](../../ToolExecution.cpp) | The handlers: progress, wiki and recall; listing, reading, writing, patching and checking of files; catalog and submission of sources for review; tool execution and package installation. |
| [TaskFiles.cpp](../../TaskFiles.cpp), [ToolPublishing.cpp](../../ToolPublishing.cpp) | Task files and formats, publication and revisions of tools. |
| [ProjectDocuments.cpp](../../ProjectDocuments.cpp), [ApiTasks.cpp](../../ApiTasks.cpp), [ExperimentChecks.cpp](../../ExperimentChecks.cpp) | Project documents and progress; tasks sent via API and MCP, verification and reproducibility. |
| [WikiResearch.cpp](../../WikiResearch.cpp), [WebResearch.cpp](../../WebResearch.cpp) | AgentWiki web research: operations, controlled download, page text, topic notes. |
| [ProjectWiki.cpp](../../ProjectWiki.cpp), [DocumentImport.cpp](../../DocumentImport.cpp), [DocumentOcr.cpp](../../DocumentOcr.cpp), [import_project_documents.py](../../templates/import_project_documents.py) | Import, OCR, indexing, Wiki and source notes. |
| [ManagerApi.cpp](../../ManagerApi.cpp), [ManagerMcpBridge.cpp](../../ManagerMcpBridge.cpp), [ManagerMcpScope.h](../../ManagerMcpScope.h) | HTTP and MCP boundaries, test project and exposed operations. |
| [PrivateAgents.cpp](../../PrivateAgents.cpp), [Credentials.cpp](../../Credentials.cpp), [ChatGPTPlus.cpp](../../ChatGPTPlus.cpp), [LocalSettings.cpp](../../LocalSettings.cpp) | Markdown, checkpoints, credentials, ChatGPT access and local inference. |
| [WorkflowProgress.cpp](../../WorkflowProgress.cpp), [LocalChatStream.h](../../LocalChatStream.h) | Asynchronous GUI updates and composition of the local response. |

| Symptom | First check |
|---|---|
| Task stuck in the queue | Available slots, import in progress, project state and last event. |
| Task waiting for the Manager | Pause option and **Continue** button on the selected task. |
| Document not visible | Folder and indexed revision, refresh with **Read project documents.**, filters and role permissions. |
| Tool missing or rejected | Published guide, approved revision, build error and version fingerprint. |
| Decision server unreachable | **Test decision**, port, process started and support for the `/v1/systemone` endpoint. |
| MCP bridge rejected | Manager listening on `127.0.0.1:9090`, test project active and dedicated token. |
| Task completed with a failed test | Detail in `checks` and comparison with the copy under `Artifacts/` of the specific task. |
