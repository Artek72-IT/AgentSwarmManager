# AgentSwarmManager · Guida MCP e HTTP

## Quale interfaccia usare

Per il collaudo da Codex usa il ponte MCP locale. Per amministrare Manager, aprire o chiudere progetti, cambiare profili o avviare l’OCR usa direttamente l’API HTTP su TCP. Il ponte gira sullo stesso PC di Manager e contatta `127.0.0.1:9090`.

| Interfaccia | Destinazione | Autorizzazione |
|---|---|---|
| MCP via STDIO | `C:\AgentSwarmManager1.0\build\ManagerMcpBridge.exe` | Token dedicato in `ASM_MANAGER_MCP_TOKEN` |
| HTTP su TCP | `http://127.0.0.1:9090/api/v1` | Token amministrativo, oppure token MCP per le sole chiamate ammesse |
| Impostazione della chiave DeepSeek | Manager locale, via API amministrativa | Token amministrativo su loopback |

## I comandi MCP per i test

Il ponte crea progetti sotto `build\Progetti\McpExperiments` e può usare il progetto storico `build\Progetti\12-TestDeepSeekFlash`. Una sola istanza di Manager può tenere aperto lo stesso progetto.

| Comando | Argomenti | Risposta |
|---|---|---|
| `create_project` | `{"name":"D1-Prova01"}` | Crea e apre un esperimento con DeepSeek Flash. Lo stesso nome riapre il progetto. Restituisce `name`, `created` e `deepseek_configured`. |
| `submit_task` | `{"markdown":"Rispondi con TEST_OK.","request_id":"collaudo-001","checks":[{"type":"summary_equals","expected":"TEST_OK"}]}` | Accoda un test e restituisce `id` e `accepted`. `checks` e `request_id` sono facoltativi. |
| `get_status` | `{"task_id":"<id>"}` | Restituisce `state`, `terminal`, `tokens_used` e `progress`. A fine esecuzione include `elapsed_ms`. |
| `get_result` | `{"task_id":"<id>"}` | A fine esecuzione aggiunge esito, verdetto, criteri, artefatti e percorsi dei metadati. Durante l’esecuzione restituisce lo stato corrente. |
| `cancel_task` | `{"task_id":"<id>"}` | Richiede l’annullamento. Verifica lo stato effettivo con `get_status`. |

`get_status`, `get_result` e `cancel_task` valgono anche per le run di AgentWiki avviate con `start_wiki_research`, `start_wiki_update` o un task ciclico di AgentWiki.

### Comandi MCP di configurazione

Con questi comandi un client MCP, per esempio un agente come Claude, prepara da solo l'esperimento aperto prima di inviare i test. Valgono solo per l'esperimento MCP aperto (sotto `McpExperiments` o `12-TestDeepSeekFlash`); `project`, facoltativo in ognuno, deve essere il suo nome. Non leggono né scrivono chiavi, il database, `PrivateAgents` o `PrivateJobs`, e non raggiungono altri progetti.

| Comando | Argomenti | Effetto |
|---|---|---|
| `get_project` | nessuno | Opzioni dei task, agenti e profili (provider, modello, ragionamento, token), catalogo dei modelli e livelli, quali provider hanno una chiave (solo `true`/`false`), task ciclici, task in corso. |
| `set_options` | `{"options":{"inspector":true,"master_limit":4}}` | Cambia le opzioni come la scheda Impostazioni della dashboard; un valore fuori intervallo non cambia nulla. |
| `set_agents` | `{"agents":[{"id":"AgentMaster","provider":"Claude","model":"claude-opus-5-5","reasoning":"high"}]}` | Profili degli agenti dal catalogo, come `PUT /api/v1/agents`; `max_output_tokens` e `context_tokens` facoltativi. |
| `read_instructions` / `write_instructions` | `{"agent":"AgentCoder1"}` / più `"markdown"` | Legge o sostituisce le istruzioni Markdown di un agente (al massimo 60.000 caratteri). Rifiutato se l'agente ha modifiche non salvate nella finestra. |
| `list_tasks` | nessuno | Task recenti dell'esperimento con lo stato. |
| `get_flow` / `set_flow` / `approve_flow` | — / `{"flow":{...}}` / `{"revision":N}` | Legge, sostituisce (non mentre un task è in corso; un flusso non valido torna con i codici in `issues`) e approva il flusso. |
| `list_schedules` / `save_schedule` / `run_schedule` / `delete_schedule` | `save_schedule`: `name`, `markdown`, `every_minutes` (minimo 5), facoltativi `id`, `start`, `enabled`, `token_budget`, `agent` (`AgentMaster`, predefinito, o `AgentWiki` per una ricerca web della Wiki con `markdown` come incarico) | Task ciclici, come nella dashboard. `{{file TaskFiles/nome.md}}` nel testo viene sostituito dal file all'avvio. `run_schedule` restituisce `task_id`. |
| `get_wiki` | nessuno | Impostazioni della Wiki (ricerca web, servizio, ricerche e pagine per run, dimensioni delle note, budget, incarico di ricerca), se il servizio di ricerca ha una chiave (solo `true`/`false`), note pubblicate con la data, ultime run di AgentWiki con lo stato. |
| `set_wiki` | `{"settings":{"webResearch":true,"searchesPerRun":20,"researchBrief":"..."}}` | Cambia solo le chiavi inviate, con i nomi e i tipi di `get_wiki`; i numeri restano nei loro intervalli e la risposta mostra i valori salvati. La chiave del servizio di ricerca la inserisce l'utente nel Manager. |
| `start_wiki_research` | facoltativi `brief`, `token_budget` | Avvia subito una ricerca web di AgentWiki; senza `brief` usa l'incarico salvato nelle impostazioni, con i segnaposto `{{file …}}`. Prosegue le run precedenti dello stesso incarico rimaste incomplete. Restituisce `task_id`. |
| `start_wiki_update` | nessuno | Avvia l'aggiornamento delle note dalle fonti del progetto (`TaskFiles`, `ProjectDocuments`) non ancora pubblicate. Restituisce `task_id`, o un errore se la Wiki è aggiornata. |
| `list_files` / `read_file` | `{"folder":"TaskFiles"}` / `{"path":"TaskFiles/report.csv"}` | File di testo sotto `TaskFiles`, `ProjectDocuments`, `WebAddons`, `Flusso` e `Wiki` (solo lettura); letture fino a 256 KiB (oltre, `truncated`). |
| `write_file` | `{"path":"WebAddons/classifica/index.html","text":"..."}` | Documenti `.md .txt .csv .tsv .json` in `ProjectDocuments` (l'indice dei documenti si aggiorna) e file di un addon web in `WebAddons/<nome>/` (`.html .js .css .json .svg .md .txt .csv`). Collegamenti e giunzioni non vengono seguiti; massimo 60.000 caratteri. |

Le regole sui percorsi sono in [McpFiles.cpp](McpFiles.cpp) con `McpFilesTest`; [tests/mcp/mcp_config_check.py](tests/mcp/mcp_config_check.py) prova tutti i comandi attraverso il ponte su un esperimento temporaneo, senza inviare task.

`submit_task` sostituisce la sezione `## Project assignment` di AgentMaster per la singola esecuzione. Manager archivia il testo in `TestRuns/<id>/Task.md` e l’esito in `TestRuns/<id>/Result.md`. Attendi `terminal: true`, poi verifica `state` e il risultato atteso. Uno stato terminale può indicare completamento, blocco, errore, interruzione o annullamento.

### Criteri e dati di riproducibilità

| Criterio | Campi | Controllo |
|---|---|---|
| `summary_equals` | `type`, `expected` | Uguaglianza esatta con il riepilogo finale del Master. |
| `artifact_exists` | `type`, `file` | Presenza di un output archiviato da questa esecuzione. |
| `csv_number` | `type`, `file`, `column`, `row`, `expected`, `tolerance` | Scarto assoluto entro la tolleranza indicata. CSV UTF-8 separato da virgole. La riga `1` è la prima riga dati dopo l’intestazione. |

`completed` indica lo stato del task. Il campo `verdict` indica `passed`, `failed` o `unverified`. Un task completato senza criteri resta `unverified`. Puoi inviare fino a 20 criteri.

`Manifest.json` registra la configurazione all’accodamento, incluse le impronte del compito, delle istruzioni degli agenti e dei documenti indicizzati. `Execution.json` registra le chiamate ai modelli, le letture documentate, le revisioni dei tool eseguiti e le impronte degli input disponibili. `Artifacts/` conserva gli output catturati da Manager durante il task. Le copie e i metadati si trovano sotto `TestRuns/<id>/`.

### Monitorare e ritentare un invio

`progress` indica la fase corrente in `phase` e l’agente in `active_agent`. `last_event` riporta l’ultimo evento utile, con tipo, sequenza e orario UTC. `waiting_reason` distingue una coda dello scheduler, un’importazione in corso e una pausa in attesa di autorizzazione. Una pausa richiede un intervento nella GUI o nell’API amministrativa.

Genera un `request_id` per ogni nuovo test, per esempio un UUID scelto dal client. Se l’invio va in timeout, ripeti lo stesso contenuto con lo stesso identificativo. Manager restituisce il task originale con `replayed: true`, anche dopo un riavvio. Lo stesso identificativo con dati diversi riceve HTTP `409`. Un invio senza `request_id` accoda un nuovo test a ogni richiesta accettata.

## I comandi HTTP su TCP

Usa `Authorization: Bearer <token>` in ogni richiesta. Per le righe con un corpo usa `Content-Type: application/json`. Per `<id>` usa l’ID restituito da Manager. Gli endpoint amministrativi operano sul progetto attivo, salvo apertura e creazione.

| Metodo e percorso, dopo `/api/v1` | Corpo JSON | Funzione |
|---|---|---|
| `GET /status` | — | Stato di Manager, progetto attivo e operazioni in corso. |
| `POST /projects` | `{"name":"13-Test"}` | Crea e apre un nuovo progetto sotto `build\Progetti`. |
| `POST /projects/open` | `{"name":"12-TestDeepSeekFlash"}` | Apre un progetto esistente. |
| `POST /projects/close` | `{"name":"12-TestDeepSeekFlash"}` | Rilascia il progetto attivo quando la coda è libera e il Markdown è salvato. |
| `GET /agents` | — | Elenca i profili degli agenti. |
| `PUT /agents` | `{"project":"12-TestDeepSeekFlash","agents":[{"id":"AgentCoder1","provider":"DeepSeek","model":"deepseek-flash","reasoning":"none"}]}` | Aggiorna i profili indicati. Usa `"reasoning":""` per il valore predefinito del modello. |
| `PUT /credentials/deepseek` | `{"project":"12-TestDeepSeekFlash","key":"<chiave DeepSeek>"}` | Salva la chiave cifrata per il progetto. Accetta solo connessioni locali con token amministrativo. |
| `POST /tasks` | `{"project":"12-TestDeepSeekFlash","markdown":"Rispondi con TEST_OK.","request_id":"collaudo-001"}` | Accoda il test. `checks` e `request_id` sono facoltativi. Il token amministrativo può inviare anche `local_model`, `model_port` e `token_budget`. |
| `GET /tasks` | — | Elenca fino a 50 test recenti del progetto attivo. |
| `GET /tasks/<id>` | — | Restituisce stato, metriche ed eventuale esito. |
| `POST /tasks/<id>/cancel` | — | Richiede l’annullamento. |
| `POST /tasks/<id>/continue` | — | Autorizza un comando di Manager in pausa. |
| `POST /ocr/run` | — | Avvia l’OCR usando le impostazioni del progetto. Restituisce `status_url`. |
| `GET /ocr/runs/<id>` | — | Legge lo stato dell’ultima esecuzione OCR avviata via API. |

Con il **token MCP**, Manager consente `POST /mcp/projects` per creare o riaprire un esperimento. `POST /tasks`, `GET /tasks/<id>` e `POST /tasks/<id>/cancel` operano sul progetto di collaudo attivo. Per inviare il task accetta `project`, `markdown`, `checks` e `request_id`. Il ponte usa il nome dell'ultimo progetto aperto nella sessione MCP salvo indicazione esplicita.

### Esempio amministrativo in PowerShell

```powershell
$managerBase = 'http://127.0.0.1:9090/api/v1'
$managerSecureToken = Read-Host 'Token amministrativo Manager' -AsSecureString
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

Se leggi lo stato subito dopo l’invio, `queued` o `running` sono risposte normali. Ripeti la lettura con lo stesso ID fino all’esito. Controlla la coda prima di reinviare una richiesta di accodamento dal risultato incerto, per evitare duplicati.

## Configurare l’app desktop ChatGPT per il collaudo

### Apri Manager e copia il token di collaudo

Apri `build\AgentSwarmManager.exe` e seleziona `12-TestDeepSeekFlash`. Da **Manager API**, abilita il server, imposta IP `127.0.0.1` e porta `9090`, poi salva. Riapri la finestra e premi **Copy MCP test token**. Usa questo token per il ponte e tieni il token amministrativo separato. Se rigeneri il token amministrativo, ricopia il token MCP e aggiorna la configurazione.

### Registra il ponte nella sessione Codex locale

Nell’app desktop scegli una sessione **Codex locale**. Apri **Impostazioni → MCP servers → Add server**, seleziona **STDIO** e indica l’eseguibile `C:\AgentSwarmManager1.0\build\ManagerMcpBridge.exe`. Se la schermata consente di impostare le variabili d’ambiente del server, aggiungi `ASM_MANAGER_MCP_TOKEN`. Puoi anche configurare lo stesso server nel file `%USERPROFILE%\.codex\config.toml`, nella configurazione dedicata al collaudo. Unisci i valori alle sezioni esistenti senza duplicarne le intestazioni. [Documentazione MCP di Codex](https://learn.chatgpt.com/docs/extend/mcp)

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
env = { ASM_MANAGER_MCP_TOKEN = "<incolla qui il token MCP>" }
required = true
enabled_tools = ["create_project", "submit_task", "get_status", "get_result", "cancel_task",
  "get_project", "set_options", "set_agents", "read_instructions", "write_instructions", "list_tasks",
  "get_flow", "set_flow", "approve_flow", "list_schedules", "save_schedule", "run_schedule", "delete_schedule",
  "list_files", "read_file", "write_file", "get_wiki", "set_wiki", "start_wiki_research", "start_wiki_update"]
```

Il blocco `env` salva il valore in chiaro nella configurazione locale. In alternativa, fai arrivare al ponte tramite l’ambiente del processo desktop: imposta `ASM_MANAGER_MCP_TOKEN` prima di avviare l’app e sostituisci la riga `env` con `env_vars = ["ASM_MANAGER_MCP_TOKEN"]`. In entrambi i casi usa solo il token MCP e tienilo fuori da chat e repository. [Riferimento alla configurazione Codex](https://learn.chatgpt.com/docs/config-file/config-reference)

### Applica il limite e verifica

Apri una sessione locale separata, partendo da una cartella vuota. Disabilita gli altri server MCP e i plugin disponibili nella configurazione usata per il collaudo. Disattiva anche **Computer use** e l’accesso al browser nell’app, se abilitati. Controlla la lista degli strumenti attivi dopo aver riaperto la sessione. [Computer Use](https://learn.chatgpt.com/docs/computer-use) · [Impostazioni dell’app desktop](https://learn.chatgpt.com/docs/app/settings)

Per un isolamento effettivo, esegui il client con un account Windows dedicato privo di accesso ai tuoi file personali o in un ambiente separato con permessi equivalenti. Mantieni il ponte nello stesso ambiente di rete di Manager, così `127.0.0.1` raggiunge il server previsto. La modalità `read-only` limita le scritture. L’accesso in lettura dipende anche dai permessi del runtime. La configurazione qui sopra restringe il client. Manager applica separatamente il limite sul progetto e sulle chiamate accettate dal token MCP. [Sandbox e permessi](https://learn.chatgpt.com/docs/permissions)

Come verifica operativa, chiedi a Codex di usare `submit_task` con «Rispondi con TEST_OK», poi controllare stato ed esito. Verifica separatamente il rifiuto di una richiesta di usare la shell o leggere un file personale, poi ripeti un invio con un altro progetto aperto in Manager per controllare il blocco del ponte.

### ChatGPT nel browser

Questo percorso usa l’app desktop con Codex locale. La configurazione web richiede un endpoint MCP HTTPS raggiungibile o un Secure MCP Tunnel, in funzione dell’account e dei permessi disponibili. L’indirizzo HTTP di Manager su loopback va usato dal ponte locale. [Server MCP personalizzati in ChatGPT](https://help.openai.com/it-it/articles/12584461-connecting-custom-mcp-servers-in-chatgpt)
