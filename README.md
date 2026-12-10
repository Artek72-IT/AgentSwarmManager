# AgentSwarmManager

Applicazione desktop Qt/C++ per Windows che coordina un gruppo di agenti AI (Master, Coder, Inspector, Worker, Wiki…) su un progetto locale. Manager applica i permessi, media l'accesso ai file, compila ed esegue i tool proposti dagli agenti e registra gli esiti. Espone anche un'API HTTP e un ponte MCP per i collaudi.

## Da dove partire

| Documento | Contenuto |
|---|---|
| [AgentSwarmManager_Manuale_e_Roadmap.md](AgentSwarmManager_Manuale_e_Roadmap.md) | Manuale completo: uso dalla GUI, flusso degli agenti, documenti e Wiki, d1-3B, roadmap, mappa dei sorgenti e diagnosi. |
| [Guida_Manager_MCP_HTTP.md](Guida_Manager_MCP_HTTP.md) | Contratto HTTP, comandi MCP ed esempi PowerShell per il collaudo. |
| [AgentMaster.proposta.md](AgentMaster.proposta.md) | Bozza di un nuovo prompt per AgentMaster, non ancora adottata. Il prompt in uso è [templates/AgentMaster.default.md](templates/AgentMaster.default.md). |
| `archivio/` | File superati, conservati solo come riferimento. |

## Compilare

Requisiti: Qt 6.12.0 MinGW 64-bit, CMake ≥ 3.21 e Ninja, installati sotto `C:\Qt`.

- **Qt Creator:** apri `CMakeLists.txt` e usa il preset `qtcreator-mingw-debug`, che compila in `build-qtcreator/`.
- **Riga di comando:** [AggiornaTemplateT.txt](AggiornaTemplateT.txt) contiene i comandi per ricompilare la cartella `build/` già configurata.

I target sono `AgentSwarmManager` e `ManagerMcpBridge`.

## Struttura

- `*.cpp`, `*.h`: sorgenti dell'applicazione. Il ciclo dei task sta in `ProjectPanel.cpp`, gli strumenti degli agenti in `TaskTools.cpp`.
- `forms/`: interfacce Qt Designer (`.ui`).
- `templates/`: prompt predefiniti degli agenti (in inglese), `TOOL_AGENTI.json` e lo script di importazione documenti.
- `build/`, `build-qtcreator/`: output di compilazione. **Attenzione:** `build/Progetti/` contiene anche i progetti di lavoro e i relativi ambienti Python. Non cancellarla senza averne fatto una copia.
