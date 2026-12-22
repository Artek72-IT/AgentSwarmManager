# AgentSwarmManager

[![CI](https://github.com/Artek72-IT/AgentSwarmManager/actions/workflows/ci.yml/badge.svg)](https://github.com/Artek72-IT/AgentSwarmManager/actions/workflows/ci.yml)

**A deterministic manager for teams of AI agents, built to work on large projects for long periods without putting your PC at risk.**

AgentSwarmManager is a Windows desktop application (Qt 6 / C++17) that coordinates a team of AI agents on a local project folder. The agents plan, write code, review it, read documents and build a knowledge base. They never touch your system directly: every file read, file write, compilation and program launch goes through the **Manager**. The Manager is plain, deterministic code that checks permissions, validates arguments and records everything it does.

The models propose; the Manager decides.

![The web dashboard, Flow tab: a four-chapter short story planned by FlowChartAgent, written node by node and checked by the Inspector](docs/img/dashboard_flow.png)

## Why it exists

Most agent frameworks give the model a shell and hope for the best. That is fine for a five-minute demo. It is not fine when an agent works on the same project for weeks, across hundreds of tasks, on the machine you use every day. AgentSwarmManager is designed for that long-running case:

- **No unwanted damage.** Agents cannot delete, overwrite or run anything on their own. They can only call operations that their role allows, and the Manager executes them inside the project.
- **Nothing is lost.** Outputs are numbered instead of overwritten. Tool sources and guides keep their revision history. Every task leaves a full event log, a manifest and its artifacts.
- **Work survives interruptions.** Tasks are checkpointed and can be resumed after a crash, a restart or a cancellation.
- **Knowledge accumulates.** Project documents, an integrated wiki and an automatic progress journal give agents a memory that outlives a single conversation.
- **Costs stay under control.** Every task has its own token budget, the project has a ceiling, and models can run entirely on your machine.

## Features

### A team of specialized agents

| Agent | Role |
|---|---|
| **AgentMaster** | Interprets the assignment, plans, delegates, evaluates the evidence and closes the task. |
| **AgentCoder** | Writes tools in Python or C++17, with a usage guide for each tool. With several Coders (AgentCoder1, AgentCoder2…), tasks running in parallel get different Coders. |
| **AgentInspector** | Reviews every source before it is compiled or run, and returns a score and a verdict. |
| **AgentWorker** | Carries out bounded sub-tasks, such as analysis, comparison or extraction. Several Workers (AgentWorker2, AgentWorker3…) can be added. |
| **AgentWiki** | Reads project sources, or researches the web on an assignment, and writes verified wiki notes. |
| **CondenserAgent** | Summarizes older history so long tasks fit in the model's context. |
| **FlowChartAgent** | In flow mode, turns a long assignment (a book, a video, a large project) into the project flow: work nodes in order, each with an end clause the Manager checks. |

Each agent receives only its own role prompt, the data that is relevant to it and the operations allowed for that turn. The set of operations for each agent is configured per project in `TOOL_AGENTI.json`.

### Integrated, optimized LLM wiki

- **Verified notes.** AgentWiki turns project sources into Markdown notes. Each note cites an exact excerpt, which the Manager checks word for word against the source, and is tied to a specific revision of that source.
- **Long sources.** These are read page by page. The Manager keeps track of the position, and the agent carries its observations from one page to the next.
- **Web research.** On an assignment (for example a list of topics and the sections each note must have), AgentWiki searches the web with Tavily or Brave Search, saves the pages it reads in `Wiki/Web/` and publishes topic notes that cite them. A run has its own limits (searches, pages, token budget) and can be repeated as a recurring task; a run that stopped picks up where it left off.
- **Search and reading.** Agents use `search_wiki` and `read_wiki`. With the decision model enabled, the Manager can pick the right note in advance and hand it to AgentMaster, which saves model turns.
- **Readable by people too.** The wiki is a plain folder of Markdown files, so you can browse it from the app or open it in Obsidian.

### Integrated OCR and document import

- PDF and DOCX files placed in `ProjectDocuments/` are converted to text and indexed automatically. PDF conversion uses PyMuPDF.
- Scans and images are handled by OCR, either locally with **Tesseract** or with a cloud provider.
- A *Local inference only* switch prevents any document from leaving the machine.
- Agents read documents with `read_file` and `search_text`. When a document is delegated, the exact revision is pinned so that citations stay valid.

### Integrated decision model

A small local model (**d1-3B**, GGUF) can take the routine decisions of a task, for example "search the documents first", "read this wiki note" or "this search found nothing, try another source". It chooses only among alternatives that the Manager has already validated, so it cannot step outside the rules. Every decision is logged with its latency and fallback. Modes range from *observe only* to *route startup and recovery*, so its contribution can be measured before it is trusted.

- **Decision profiles.** In `DECISIONI.json` each project defines what agents may ask the decision model with the `decide` operation: the input (fields the agent passes, project files and, for each Wiki topic note, its sections), the question with 2 to 6 answers, and the output (shown to the agent ranked by score, recorded in a CSV, or both). Profiles are edited and tested with a sample input from **Decision Models → Project profiles…** or the dashboard's **Decisioni** tab; for example, one question per company note tells which stocks a news item touches.
- **Estimates.** With `estimate` the Master records the model's probability for each outcome of a scenario, without seeing it, so the estimates can be compared with what happened.

### Local and cloud models

- **Local models** run with llama.cpp on GGUF files: the Manager starts the server when a project with local agents opens and shows its state in the window, with an optional draft model for faster generation.
- **Cloud providers** are DeepSeek, OpenAI, Claude, and the ChatGPT sign-in path available in the app.
  - **Claude** works only with an Anthropic API key from the Claude Console. A Claude Pro or Max subscription cannot be used: Anthropic's terms do not allow third-party apps to use claude.ai sign-in or subscription credentials.
- **Provider and model per agent.** One task can mix them: for example the Master on Claude, the Coders on OpenAI, AgentWorker on DeepSeek and CondenserAgent on a local model (the replay case `mixed_providers` checks this combination).
- **Recurring tasks.** An assignment can be submitted by the Manager itself at a fixed interval (every N minutes, hours or days) while the project is open, from the window or the web dashboard.
- **Budgets.** Each task has a token budget, the project has an overall ceiling, and each profile has a maximum response size.

### API, MCP and automation

- **HTTP API** (`/api/v1`, bearer token): manage projects, agents, tasks, OCR runs and paused commands. A headless `--api-only` mode starts the Manager without a window.
- **MCP bridge** (`ManagerMcpBridge.exe`, STDIO): lets an MCP client such as Claude or another assistant create experiments and submit, monitor or cancel tasks, and read, configure and start the Wiki and its web research.
- **File command queue:** another program can drive the Manager by dropping JSON files into a folder.
- **Local web dashboard** on `127.0.0.1`, in English or Italian (a button switches the language), with six tabs:
  - **Overview:** task counters, cloud tokens against the project limit, provider balance and usage, service status, and token usage by agent and by provider.
  - **Tasks:** submit assignments and watch each task live. An animated agent-flow diagram shows the active agent pulsing and requests travelling through the Manager. The tab also has a phase stepper, a per-agent activity timeline, a cumulative token chart, the task budget and a filterable event log.
  - **Flow:** the project flow as a diagram of nodes, with each node's state, executor, goal and end clauses, the tokens of the flow's tasks, JSON editing and revision requests, and the answers to nodes that wait for the user.
  - **Decisioni (Decisions):** the project's decision profiles: input, question and output of each, which agents have `decide`, and a test with the local model.
  - **Progress:** the project's progress journal.
  - **Settings:** task options, agent profiles, API keys, the project token limit and the document index.
  - **Project add-ons:** a project can add its own tabs, such as charts or reports of its results, from `WebAddons/<name>/`. Each runs sandboxed and sees only the project files it declares. An add-on can also offer a long computation of a private tool (hours, no model, no tokens): you confirm it in the dashboard, and the page follows its progress and can stop it.
- **Reproducible test runs:** tasks submitted through the API record a manifest, an execution log, their artifacts and automatic acceptance checks (`summary_equals`, `artifact_exists`, `csv_number`).

### Long-running projects

- **Progress journal.** `ProjectDocuments/AVANZAMENTO.md` holds the project state and its history. The Manager adds the outcome of every task. If a task fails or is cancelled, the Manager restores the previous state and marks that task's notes as unconfirmed.
- **Checkpoints and resume.** A task can resume from its last checkpoint: a model request, a web page, an approved compilation.
- **Several tasks in parallel,** with a limit on execution slots. Each task delegates on its own, so several Coders and AgentWorker work at the same time (the replay case `parallel_workers_coders` checks four tasks at once).
- **Parallel delegations within a task.** With several Coders or Workers and at least two slots, the Master can hand out up to eight independent assignments in one call (`delegate_parallel`). Each runs as a child task with its own Coder or Worker and a share of the budget; the Master receives all the results together. Cancelling or resuming the task does the same to its children. An optional pause stops the task before each Manager action and waits for your approval.
- **Memory management.** Older steps are condensed, and agents can `recall` any earlier step by its number.

### Example: the Path of Exile 2 Combo Atlas

[AtlantePoE2](https://github.com/Artek72-IT/AtlantePoE2) is a real project built with the Manager. It ranks the ascendancies for every damaging skill of Path of Exile 2. A local engine computes each combination: Path of Building, run headless, with the same reference gear for everyone. It runs as a **private tool**, inside its AppContainer. Its **web add-on** shows the results in the dashboard and starts the long computation as a confirmed long run. The **agents** review the anomalies and write the skill notes with the tool, instead of doing the optimisation themselves. The repository holds the engine, the tool, the page, the method and the data, and can be installed into a Manager project with one script.

## Safety by design

Protection comes in several layers, each enforced by the Manager rather than by the model:

1. **Role permissions.** Every agent gets a fixed set of operations, configured per project. Models only see opaque, hash-derived aliases (`cmd_…`), which the Manager resolves and validates before acting.
2. **Mediated file access.** Agents never handle paths on your disk directly. The Manager validates every name, stays inside the project folder, ignores symbolic links and refuses unexpected fields or formats.
3. **Review before execution.** New code must be approved by AgentInspector, if it is enabled, before it is compiled or run. Only approved tools can be launched, and each one is tracked by its SHA-256 fingerprint from source to executable.
4. **Restricted execution.**
   - Tools run in a dedicated working directory, with a minimal environment and without any API keys.
   - Their output is limited in size, and they can be cancelled at any time.
   - Python tools run in a wrapper that only lets them read the input files supplied by the Manager.
   - Results go to stdout, and the Manager decides whether and where to save them.
5. **Windows Job Objects.** Every process started for an agent runs in its own Windows job: tool runs, the C++ compiler, Python environment setup and package installs. The process enters the job at creation, so none of its children can start outside it.
   - The job caps memory, CPU time and the number of processes.
   - Leaving the job is not allowed.
   - Desktop, clipboard and system settings are not accessible.
   - When the tool ends, is cancelled or times out, every process it left behind is terminated. The same happens if the Manager itself exits.
6. **Separate environments.** Python environments are created per task from an approved catalog of packages. Web access is off by default and, when enabled, limited to one allowed domain.
7. **Traceability.** Every step is recorded in the project database: messages, decisions, commands, results, tokens and time. Checkpoints and protocol data are encrypted with Windows DPAPI.

8. **AppContainer.** Tools written by the agents, and the C++ compiler that builds them, also run in a Windows AppContainer with no network. A tool writes only its working folder and reads only what it needs to start; the compiler reads only its own installation and the Qt headers and libraries (a compiler installed by an administrator cannot be shared with the container and then runs in the job only). The project database, other projects, your profile folder and the stored API keys are out of reach, whatever the code does. Private tools, installed by you, run in the same container with network access.

What is not there yet: explicit rules for the network traffic of private tools. The layers above are designed for code written by the project's own agents, not for running programs of unknown origin.

## Download

Prebuilt Windows x64 packages, with the Qt runtime included, are on the [Releases](https://github.com/Artek72-IT/AgentSwarmManager/releases) page:

- `AgentSwarmManager-<version>-win64.zip` (about 30 MB): the agents write their tools in Python.
- `AgentSwarmManager-<version>-win64-full.zip` (about 170 MB): also includes the MinGW 13.1 compiler, so the agents can write C++ tools too.

Unzip one anywhere and start `AgentSwarmManager.exe`; projects are created in the `Progetti` folder beside it. Python 3 on `PATH` (or `ASM_PYTHON` set to `python.exe`) is needed for Python tools. With the smaller package, set `ASM_MINGW_BIN` to the `bin` folder of a MinGW 13.1 installation to enable C++ tools; without a compiler the Manager tells the agents to use Python. `THIRD_PARTY.txt` in the package lists the bundled components and their licenses.

## Building

Requirements: Windows, Qt 6.12.0 MinGW 64-bit, CMake ≥ 3.21 and Ninja (the paths in the presets assume `C:\Qt`).

- **Qt Creator:** open `CMakeLists.txt` and use the `qtcreator-mingw-debug` preset.
- **Command line:** see [AggiornaTemplateT.txt](AggiornaTemplateT.txt).

The targets are `AgentSwarmManager` and `ManagerMcpBridge`.

### Regression tests

```powershell
py -I tests\run_all.py
```

This runs every automatic check: the unit tests (the `*Test` targets, built on request), the replay suite, the MCP configuration check and the automatic start of the local model (with a stand-in for llama.cpp). The replay suite plays scripted model responses through a local fake server, so nothing costs tokens or needs a key. See [tests/replay/README.md](tests/replay/README.md); `py -I tests\replay\run_replay.py <filter>` runs single cases.

GitHub Actions runs the same script for every release tag and pull request, and on request from the Actions page ([.github/workflows/ci.yml](.github/workflows/ci.yml)), on a clean Windows machine with Qt MinGW under `C:\Qt`. The CI uses Qt 6.10.2, the newest release its installer supports, so the code must also build with it; the published packages come from the CI.

### Releases

`py -I packaging\package_release.py --version <version> --qt C:/Qt/6.12.0/mingw_64 --mingw C:/Qt/Tools/mingw1310_64` builds both packages in `dist\` from a finished build. Pushing a tag `v<version>` makes the CI build, check, package and publish them as the GitHub release of that tag.

## Repository layout

| Path | Contents |
|---|---|
| `*.cpp`, `*.h` | Application sources. An agent turn is in `AgentDispatch.cpp` (the request) and `AgentReply.cpp` (the answer), the operations the Manager runs for the agents in `LocalTool.cpp`, the API in `ManagerApi.cpp`. |
| `forms/` | Qt Designer UI files. |
| `templates/` | Default agent prompts, the per-role operation list (`TOOL_AGENTI.json`) and the document import script. |
| `web/` | Local web dashboard. |
| `tests/replay/` | Zero-cost regression tests. |
| `archivio/` | Superseded files, kept for reference. |

Working projects are created in `build/Progetti/` next to the executable. Back that folder up before cleaning the build.

## Documentation

The detailed documentation is in English in [docs/en](docs/en) and in Italian in the repository root. The Italian files are the reference: when the two differ, the Italian one is up to date.

- Manual: [English](docs/en/Manual.md) · [Italian](AgentSwarmManager_Manuale_e_Roadmap.md). User manual, agent flow, documents and wiki, decision model, roadmap, source map and troubleshooting.
- MCP and HTTP guide: [English](docs/en/MCP_HTTP_Guide.md) · [Italian](Guida_Manager_MCP_HTTP.md). HTTP contract, MCP commands and PowerShell examples.
- [AgentMaster.proposta.md](AgentMaster.proposta.md): draft of a new AgentMaster prompt, not yet adopted.

## License

GPL-3.0. See [LICENSE](LICENSE).
