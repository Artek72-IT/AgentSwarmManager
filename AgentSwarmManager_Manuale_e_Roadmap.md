# AgentSwarmManager — Manuale operativo, architettura e roadmap

Stato dei sorgenti al 9 dicembre 2026. Destinatari: chi configura un progetto, usa Manager da GUI o via API e sviluppa i prossimi flussi.

**Scelta progettuale proposta.** Rendere `d1-3B` il modello decisionale centrale del Manager. Oggi il suo intervento automatico riguarda le riletture di AgentMaster. La roadmap lo porta a scegliere il prossimo passo nei punti in cui servono valutazione semantica, evidenze o un cambio di strategia. Il Manager conserva l'autorità su permessi, revisione, esecuzione e stato del task.

| Se cerchi | Vai a |
|---|---|
| Avviare un progetto e un task | [Uso dalla GUI](#1-uso-dalla-gui) |
| Capire chi fa cosa | [Flusso degli agenti](#2-flusso-degli-agenti) |
| Preparare input, tool e memoria del progetto | [Documenti, Wiki e strumenti](#3-documenti-wiki-e-strumenti) |
| Collaudare da un client esterno | [HTTP, MCP e verifiche](#4-http-mcp-e-verifiche) |
| Configurare il modello decisionale o progettare la sua evoluzione | [d1-3B oggi](#5-d1-3b-oggi) · [Roadmap](#6-roadmap) |
| Trovare i sorgenti e diagnosticare un guasto | [Manutenzione e diagnosi](#7-manutenzione-e-diagnosi) |

## 1. Uso dalla GUI

Apri `AgentSwarmManager.exe` insieme alle librerie e ai plugin Qt distribuiti con la build. Usa **New / open project** per scegliere una cartella. Manager carica profili, impostazioni, catalogo dei tool e database del progetto. Il lock impedisce a due istanze di aprire contemporaneamente la stessa cartella.

In **Project**, seleziona l'agente e assegna provider e modello. Le opzioni comprendono inferenza locale, OpenAI, DeepSeek, Claude e il percorso di accesso ChatGPT presente nell'app. Configura le credenziali tramite **API credentials** oppure **Continue with ChatGPT**, secondo il provider.

**Claude** usa l'API Anthropic (Messages API, `https://api.anthropic.com/v1/messages`) con una chiave API della Claude Console: salvala in **API credentials** scegliendo *Claude* (il pulsante del portale apre la pagina delle chiavi; *Test* la verifica su `/v1/models`), dalla dashboard web o, in alternativa, con la variabile d'ambiente `ANTHROPIC_API_KEY`. La chiave salvata ha la precedenza sulla variabile, che il Manager toglie dall'ambiente dei tool e delle compilazioni come le altre chiavi. Modelli nel catalogo: `claude-opus-5-5` (consigliato), `claude-sonnet-5-5`, `claude-haiku-5-5`, `claude-fable-5-2`, `claude-opus-5`, `claude-sonnet-5`, `claude-haiku-4-5`. Il Manager compone ogni turno come per gli altri provider e lo traduce: le istruzioni diventano i blocchi `system`, con un punto di cache (`cache_control`) dopo l'ultimo, così strumenti e istruzioni si leggono dalla cache nei turni successivi; i comandi diventano tool Anthropic; la risposta arriva sempre in streaming. Il ragionamento è il thinking adattivo e **Reasoning** imposta `output_config.effort` (Low, Medium, High, Very high, Maximum; *Model default* lascia quello del modello, `medium` su Opus 5.5); su `claude-haiku-4-5` non si manda né thinking né effort. Il Manager non forza la chiamata di un tool (`tool_choice` resta `auto`), perché i modelli Claude attuali rifiutano la scelta forzata. Su Opus 5.5, Opus 5, Sonnet 5.5 e Fable 5.1/5.2 è attivo il fallback lato server (`fallbacks: "default"`, header `anthropic-beta: server-side-fallback-2026-07-01`): se il classificatore di sicurezza rifiuta la richiesta, l'API la ripete su un modello di riserva nella stessa chiamata e il Manager scarta quanto scritto prima del cambio. Una risposta rifiutata anche così (`stop_reason` `refusal`) non viene usata: il turno fallisce con il motivo. `stop_reason` `max_tokens` vale come limite di output raggiunto, con la stessa ripetizione descritta sotto. I token in `api.finished` contano l'input non in cache, scritto in cache e letto dalla cache; `cached_input_tokens` è la parte letta. Il pannello dei token mostra i token di input al minuto ancora disponibili dopo l'ultima risposta (header `anthropic-ratelimit-input-tokens-remaining`).

*Claude Pro/Max* (l'abbonamento di claude.ai) non è un provider del Manager: l'abbonamento non dà una chiave API, e i termini di Anthropic ([Legal and compliance](https://code.claude.com/docs/en/legal-and-compliance), *Authentication and credential use*) non permettono alle applicazioni di terzi di offrire il login Claude.ai né di instradare richieste con le credenziali dei piani Free, Pro, Max o Ultra; chi sviluppa prodotti, anche con l'Agent SDK, deve usare una chiave API. Per usare Claude dal Manager serve quindi una chiave API della Claude Console, con fatturazione a consumo separata dall'abbonamento. Per l'inferenza locale imposta **Local AI settings**, porta e modello. **Decision Models** dispone di un server separato. **Local inference only** limita la scelta ai profili locali per il task e impedisce l'OCR cloud.

Per avviare un task, salva il profilo e modifica `## Project assignment` nel Markdown di AgentMaster. Specifica input, risultato, formato e condizioni di accettazione. Premi **Submit task**. Il pulsante **Web dashboard**, in alto accanto a **Manager API**, apre la dashboard web nel browser predefinito; serve l'API HTTP attiva su `127.0.0.1`, altrimenti il pulsante spiega come abilitarla.

**Task ciclici.** **Recurring tasks...**, accanto a **Submit task**, elenca i task che il Manager avvia da solo a intervalli fissi; la stessa lista è nella scheda Task della dashboard web, nel riquadro *Task ciclici*. Ogni task ciclico ha un nome, un incarico in Markdown per AgentMaster, un intervallo (minimo 5 minuti, massimo un anno), la prossima esecuzione (ora locale; vuota = subito), un budget di token per esecuzione (0 = quello del progetto per i nuovi task) e un interruttore *Enabled*. Nella dashboard il campo *Esegue* sceglie chi lo esegue: AgentMaster, con un task come descritto qui, oppure AgentWiki, con una [ricerca web della Wiki](#ricerca-web-della-wiki) che usa l'incarico come assignment. A ogni scadenza il Manager accoda un task di AgentMaster con quell'incarico, come se fosse inviato dalla dashboard, con le opzioni e i profili del progetto in quel momento; il task compare fra gli altri con l'evento `recurring.started`. Le scadenze seguono una griglia fissa: un task giornaliero delle 8:00 resta alle 8:00. Il Manager controlla le scadenze ogni 10 secondi e solo mentre il progetto è aperto: le esecuzioni perse a progetto chiuso non vengono recuperate, si riparte dalla scadenza successiva. Se all'ora prevista l'esecuzione precedente dello stesso task ciclico è ancora in coda o in corso, quella nuova viene saltata e annotata in *Last outcome*. **Run now** avvia subito un'esecuzione senza spostare la scadenza. Eliminare un task ciclico non tocca i task che ha già avviato. Nell'incarico, `{{file TaskFiles/nome.md}}` viene sostituito a ogni esecuzione dal contenuto attuale di quel file: così un task (per esempio un'indagine) può scegliere su cosa lavora un'esecuzione successiva, anche una ricerca web della Wiki (lo stesso vale per l'incarico della ricerca web nelle **Wiki settings**). Valgono al massimo 5 segnaposto per incarico, file di testo dentro `TaskFiles` (anche in sottocartelle) di al massimo 20.000 caratteri; se un file manca, è vuoto o è troppo lungo l'esecuzione non parte e il motivo compare in *Last outcome*. I task ciclici sono salvati nel database del progetto (tabella `recurring_tasks`). Attenzione: ogni esecuzione con un provider cloud consuma token; il budget per esecuzione e il limite cumulativo del progetto valgono anche qui.

> Esempio: usa il documento `misure.csv`. Conta le righe dati, escludi l'intestazione e salva il numero in `conteggio.txt`. Per il file campione con tre righe dati, l'output atteso è `3`.

| Controllo | Effetto operativo |
|---|---|
| **Enable Coder** | Include i Coder nel task. Con Coder disabilitato, Master può inviare sorgente C++ e richiederne compilazione ed esecuzione in una sola chiamata. |
| **Enable Inspector** | Attiva la revisione del sorgente prima della compilazione o dell'esecuzione. La revisione HTML richiede la relativa opzione. Se l'Inspector respinge il sorgente di un Coder, il Manager lo salva come bozza privata (`<nome>_rev<N>.cpp` o `.py`) e manda al Coder solo il motivo: il Coder rilegge la bozza con `read_file`, la corregge con `apply_patch` e la ripresenta. |
| **Approve scores above** | L'approvazione richiede punteggio strettamente superiore alla soglia e assenza di violazioni. |
| **Cloud budget per new task** | Imposta il budget complessivo del nuovo task. **Maximum output tokens** limita la singola risposta cloud del profilo, ragionamento incluso. Se l'agente non ha un valore salvato vale 32.768 con DeepSeek e Claude, 4.096 per i Coder e 2.048 per gli altri agenti con gli altri provider. Se una risposta raggiunge il limite mentre il modello ragiona, senza testo né operazione, il Manager la ripete una sola volta: chiede di scegliere solo la prossima operazione e, con DeepSeek e Claude, imposta il ragionamento basso per quella richiesta (evento `api.length_retry`). Se anche la ripetizione finisce allo stesso modo, il turno fallisce come prima; se succede spesso, alza il limite del profilo. **Cloud context tokens** (8.192–262.144, predefinito 16.384, circa due byte di prompt per token) è lo spazio che il Manager prepara per ogni richiesta cloud dell'agente: istruzioni, incarico, ultimo risultato e cronologia. Con un valore più alto la cronologia conserva proporzionalmente più risultati; serve per testi lunghi scritti a capitoli e per task che devono combinare più risultati, per esempio un riepilogo da tre file. Un risultato uscito dalla cronologia si riprende con `recall`, ma la pagina ripresa non resta nel prompt: dal quarto `recall` dello stesso passo il Manager lo rifiuta (evento `recall.repeated`) e chiede di lavorare con ciò che l'agente ha. Il rifiuto conta come operazione fallita; dopo cinque rifiuti il task viene bloccato per ciclo di recall anche se il limite di tentativi è più alto. Quando un agente richiama per la terza volta nello stesso task risultati che il prompt mostrava solo in parte, il Manager segnala che il contesto è troppo piccolo per i risultati con cui lavora: evento `context.too_small` (nella dashboard "Contesto dell'agente troppo piccolo", con il valore attuale) e una riga nel log; capita per esempio con 30.000 token e risultati di 6-8 KB l'uno. Nella dashboard e nell'API (`context_tokens` in `PUT /agents`) è lo stesso valore. Con qualunque valore, un risultato grande viene accorciato prima di togliere all'agente la lista delle sue azioni, il catalogo dei comandi e le guide dei tool; una rilettura risponde "file invariato" solo se il contenuto era per intero nel prompt precedente, altrimenti il file viene restituito di nuovo. Quando un agente cloud chiede più operazioni nella stessa risposta, il Manager le esegue una dopo l'altra, ognuna con il suo passo, i suoi controlli e la sua approvazione come se fosse arrivata da sola, e risponde con un unico messaggio con i risultati in ordine (eventi `calls.sequence` e `calls.sequence_finished`). Prima controlla tutte le chiamate: se una verrebbe respinta, respinge l'intera risposta e non esegue nulla. La sequenza si ferma alla prima operazione non riuscita, e il messaggio elenca quelle non eseguite. Dopo un'operazione che passa il lavoro ad altri (`delegate_task`, un invio in revisione, `node_done`, `finish_research`) non parte altro, né oltre la decima; `finish_task`, `report_blocked` e `return_result` sono accettati solo come ultima chiamata. Se i risultati superano la soglia del CondenserAgent e il condensatore è attivo, il CondenserAgent li riassume prima che l'agente li veda (eventi `calls.condensed` e `calls.condensed_finished`); altrimenti un messaggio grande tiene un estratto di ogni risultato, con il passo da richiamare con `recall`. I passi del messaggio non vengono ripetuti fra i risultati precedenti. |
| **Execution slots** | Limita i task concorrenti. Ogni task attivo ha il proprio stato di esecuzione e delega per conto suo: più Coder e AgentWorker lavorano insieme, e i task di codice ricevono Coder diversi (caso di replay `parallel_workers_coders`). |
| **Pause before Manager requests** | Mette in pausa il comando o il gruppo di comandi accettato. Usa **Continue** per autorizzare il passo previsto. |
| **Flow mode (FlowChartAgent)** | Progetto in `docs/FlowChartAgent_Progetto.md`; sostituisce la modalità Step, rimossa con la fase T7. Prima del Master, FlowChartAgent riceve l'incarico, i file del progetto, gli esecutori abilitati e i tool approvati, e invia il flusso con `submit_flow`. Il Manager lo valida (regole V1–V11 e R1–R3): se ci sono errori li rimanda con i codici, il flusso precedente e il numero di revisione da mantenere; un sorgente (`.py`, `.cpp`…) non può essere un output né il file di una clausola (V11): il tool si verifica con `tool_exit` o `output_contains`; dopo 3 flussi rifiutati di fila il task si blocca. Il flusso valido va in `Flusso/flusso.json` e la revisione nella tabella `flow_revisions`; se `Flusso/flusso.json` esiste già ed è valido, il task lo usa senza interpellare FlowChartAgent. Poi il Manager esegue il flusso un nodo alla volta, in ordine. Il Master vede il nodo corrente (obiettivo, note, ingressi, uscite, clausole di fine) e i riassunti dei nodi chiusi da cui dipende; gli ingressi brevi (fino a 12.000 caratteri ciascuno, 16.000 in tutto) sono allegati per intero. Quando le clausole controllabili del nodo passano già tutte, il contesto lo dice e chiede `node_done` senza altro lavoro né deleghe; non lo dice per un nodo riaperto con un motivo o la cui revisione è fallita. La sua cronologia riparte dall'apertura del nodo, e con essa il conteggio dei tentativi del Master (**Maximum Master attempts** vale per nodo). Chiude il nodo con `node_done` (riassunto fino a 400 caratteri): il Manager controlla le clausole deterministiche (`exists`, `chars`, `contains`, `not_contains`, `count`, `tool_exit`, `output_contains`, `summary_equals`) e, se passano, apre il nodo successivo; altrimenti riporta i valori misurati. Le lunghezze sono caratteri Unicode, a capo compresi; anche `verify_file` riporta la lunghezza dei file di testo, con e senza la riga del titolo, quindi il Master non ha bisogno di uno script per contarla; anche la risposta di `write_file` e `apply_patch` riporta la misura delle clausole `chars` del nodo su quel file. Dopo `max_attempts` tentativi (default 3) il nodo è bloccato e il Manager chiede a FlowChartAgent una revisione del flusso, con il flusso corrente, lo stato dei nodi e il motivo. Gli output di un nodo devono essere scritti nel task, ma tengono il loro nome: se un task precedente ha lasciato un file con quel nome, `write_file` e i tool lo sostituiscono e `apply_patch` lo modifica sul posto, senza copie numerate. Un nodo affidato ad AgentCoder o AgentWorker viene aperto al Master, che lo delega; per un nodo del Coder il contesto ricorda che il Coder scrive e invia il tool ma non lo esegue: il tool approvato lo esegue il Master con `run_tool`. `finish_task` non è disponibile: il task termina quando passa il nodo `fine`, che il Manager controlla da solo, oppure con la risposta esatta del Master quando c'è `summary_equals`. Lo stato dei nodi è nella tabella `flow_state`. Un task successivo con lo stesso incarico riprende dal primo nodo aperto; con un incarico diverso il Manager chiede a FlowChartAgent una revisione del flusso. Un `per_ogni` si espande in nodi figli (`capitoli.1`, `capitoli.2`…) eseguiti in ordine; il Master vede quale ripetizione sta svolgendo. Un nodo `revisione`, e un nodo di lavoro con la clausola `review` dopo le clausole deterministiche, mandano i file all'Inspector con i criteri e il punteggio minimo (`min_score`, altrimenti la soglia di revisione del progetto); per queste revisioni l'Inspector riceve istruzioni sui documenti al posto di quelle sul codice. Una risposta senza verdetto viene richiesta una volta. Se il punteggio non basta, un nodo di lavoro torna al Master con il motivo come un controllo fallito; una `revisione` riapre il nodo `on_fail` (per un `per_ogni` tutte le ripetizioni) e i nodi chiusi che ne dipendono, con il motivo nel contesto, e il ritorno conta come tentativo del nodo riaperto; senza `on_fail` il nodo è bloccato e il flusso va in revisione. Una revisione ha il numero successivo e lascia invariati id, tipo e output dei nodi chiusi, salvo quelli elencati in `reopen` (regole R1–R3); un nodo chiuso che viene dopo un nodo non più chiuso si riapre da solo. La definizione sostituita resta in `Flusso/revisioni/flusso_rN.json` e la tabella `flow_revisions` registra motivo, nodo e incarico. Dopo 3 revisioni causate dallo stesso nodo il task si blocca e aspetta l'utente. Con **Approve the flow before it runs** un flusso nuovo o rivisto attende l'approvazione dell'utente; una revisione con `reviewer: utente` e la clausola `approval` fermano il task finché l'utente non risponde nella vista Flusso della dashboard, e la risposta vale con il task successivo. Nella dashboard e nell'API è l'opzione `flow`. Sostituisce ToolAgent: all'apertura di un progetto il vecchio ruolo e le sue impostazioni vengono rimossi. |
| **Cancel selected task** / **Resume selected task** | Richiede l'annullamento oppure rimette in coda un task interrotto per ripartire dal checkpoint disponibile. |

Segui il task nella coda e in **Progress**. La chat mostra i passaggi tra ruoli e i riepiloghi dei comandi. La vista eventi è più adatta per capire durata, token, agente attivo e ultimo esito. Consulta coda e stato effettivo dopo una richiesta di annullamento.

## 2. Flusso degli agenti

| Ruolo | Responsabilità |
|---|---|
| **Manager** | Applica permessi, instrada messaggi, accede ai file, prepara input, pubblica strumenti, compila, avvia processi e registra gli esiti. |
| **AgentMaster** | Interpreta il compito, sceglie strumenti, consulta documenti e Wiki, delega, valuta l'evidenza e chiude con `finish_task` o segnala un blocco. |
| **AgentCoder** | Produce sorgente e guida d'uso. In presenza di più Coder idonei, Manager preferisce quello con meno assegnazioni attive. |
| **AgentInspector** | Riceve sorgente e guida, restituisce punteggio, indicatore di violazione e motivazione. Il Manager applica il verdetto. |
| **AgentWorker** | Svolge un sottoincarico delimitato. Si possono aggiungere AgentWorker2, AgentWorker3… per le deleghe in parallelo. Per i documenti dichiarati nella delega, il Manager registra e consegna le revisioni assegnate. |
| **AgentWiki** | Legge una fonte alla volta, prepara una nota e propone un estratto verificabile della fonte. |
| **CondenserAgent** | Riassume la parte archiviata della storia durante il passaggio a Master o Coder, quando abilitato e oltre la soglia effettiva, e i risultati di più operazioni chieste nella stessa risposta quando superano la stessa soglia. |
| **FlowChartAgent** | Con la modalità Flusso, trasforma l'incarico in un flusso di progetto: nodi di lavoro in ordine, ciascuno con la clausola che ne stabilisce la fine. Il Manager valida il flusso e lo salva in `Flusso/flusso.json`. Con **Approve the flow before it runs** (attiva nei progetti nuovi) un flusso nuovo o rivisto aspetta l'approvazione dell'utente nella vista Flusso della dashboard prima di partire; nodi con clausola `approval` o revisione con `reviewer: utente` fermano il task finché l'utente non risponde. |

Il modello riceve soltanto il prompt del proprio ruolo, i dati pertinenti e le operazioni esposte per quel turno. Il Manager risolve gli alias `cmd_…` e controlla argomenti, ruolo e stato prima di eseguire. La lunghezza della parte dopo `cmd_` si imposta in **Alias characters after cmd_**: il valore predefinito per i progetti nuovi è 5. Una chiamata respinta (per esempio con un campo obbligatorio mancante) non esegue nulla: l'agente riceve il motivo e può correggerla una volta. Per il Master il motivo viene aggiunto dopo il suo ultimo risultato (evento `call.retry`); un secondo rifiuto consecutivo chiude il task, o l'incarico per un agente delegato. Un agente delegato che per più di 12 turni di fila si limita a leggere o richiamare file, senza scrivere né inviare nulla, restituisce l'incarico al Master con il motivo (evento `assignment.consultation_limit`). Per questo il Master allega a `delegate_task` solo i documenti che il destinatario deve leggere: a un tool che elabora dei file basta conoscerne nomi e formato. `TOOL_AGENTI.json` nel progetto usa i **nomi** delle operazioni. Gli alias vengono generati dal Manager oppure ripresi dal Markdown del profilo, secondo il flusso di preparazione del prompt.

L'accodamento acquisisce impostazioni e profili, prepara il prompt e salva uno snapshot del task. Lo scheduler avvia un worker per slot disponibile. Ogni turno passa da `ProjectPanel::dispatch`, mentre le operazioni mediate passano da `localTool` o dai gestori specializzati. Gli stati salvati permettono la ripresa nelle fasi previste dal codice, fra cui richiesta al modello, pagina web e compilazione approvata. La ripresa parte dall'ultimo checkpoint documentato. Una sequenza di effetti su disco può richiedere verifica e riconciliazione dopo un'interruzione.

Per il percorso standard, Master delega il lavoro di programmazione al Coder, il Coder sottopone il sorgente, Inspector lo valuta se abilitato e il Manager pubblica il risultato. Master usa `run_tool` sul nome pubblicato e confronta l'output con l'incarico. Con il Coder disabilitato, Master dispone del percorso diretto descritto sotto.

### Deleghe in parallelo

Con almeno due Coder o Worker (pulsanti **Add AgentCoder** e **Add AgentWorker** nel pannello agenti: AgentWorker2, AgentWorker3… partono dalle istruzioni, dal provider e dai permessi di AgentWorker) e almeno due **Execution slots**, il Master riceve anche `delegate_parallel`: da 2 a 8 incarichi indipendenti in una sola chiamata, ciascuno con `agent` (`AgentCoder` o `AgentWorker`), `task` ed eventuali `documents`. Non è offerta con il Master locale né in modalità Flusso.

Ogni incarico diventa un **task figlio**, visibile nell'elenco come `↳ AgentCoder2 #2: …`, che gira nel proprio slot con il percorso normale della delega: revisione dell'Inspector, compilazione, checkpoint e ripresa. Il Manager assegna a ogni incarico il Coder o il Worker meno occupato. Il budget rimasto al task viene diviso in parti uguali, una per figlio e una per il Master; ciò che un figlio non usa torna al task. Mentre aspetta, il task padre non occupa uno slot. Quando tutti i figli sono finiti, il Master riceve in un solo messaggio i risultati, anche quelli non completati con il motivo, e i file scritti dai figli diventano del task. Annullando il task si annullano anche i figli ancora in corso; dopo uno stop del Manager, riprendendo il task riprendono anche i figli. Eventi: `task.parallel_started`, `task.child_result`, `task.parallel_finished`. Gli incarichi devono essere davvero indipendenti, con file di uscita diversi: un figlio non vede i risultati degli altri.

## 3. Documenti, Wiki e strumenti

| Posizione relativa al progetto | Contenuto |
|---|---|
| `ProjectDocuments/` | Documenti consultabili dopo indicizzazione e testo estratto. |
| `ProjectDocuments/OriginalDocuments/` | Originali spostati dopo l'estrazione riuscita. |
| `OCRFiles/` | Input per l'OCR manuale. I testi prodotti finiscono in `ProjectDocuments/`. |
| `ProjectDocuments/AVANZAMENTO.md` | Stato sintetico e storico di decisioni, ipotesi, risultati ed esecuzioni. |
| `Wiki/Index.md` e note della Wiki | Indice e fonti pubblicate, consultabili dalla GUI o dagli agenti autorizzati. `Wiki/Argomenti/` e `Wiki/Web/` contengono le note per argomento e le pagine lette dalla [ricerca web](#ricerca-web-della-wiki). |
| `TaskFiles/` | Output e strumenti pubblicati. Il salvataggio dei normali output può numerare il nome per evitare sovrascritture. |
| `GuideTool/` e sottocartelle `Revisions/` | Guide dei tool e storico delle versioni; le revisioni degli artefatti sono archiviate sotto `TaskFiles/Revisions/`. |
| `asm-build/` e `PythonEnvs/` | Sorgenti e build interni, bozze e ambienti Python, in una cartella per task con l'id del task. Quando il task finisce il Manager elimina il suo ambiente Python e la sua cartella di build, se non contiene file; all'apertura del progetto toglie anche quelle rimaste da task che non sono in coda, in corso o interrotti. Un tool compilato resta finché serve a pubblicarlo. |
| `PrivateAgents/`, `PrivateJobs/` e `AgentSwarmManager.sqlite` | Markdown di ruolo, materiale protetto, checkpoint e dati strutturati del progetto. |
| `TestRuns/<id>/` | Input, esiti, artefatti e tracciabilità dei test HTTP/MCP. |

> **Attenzione.** I progetti creati da API e MCP nascono in `Progetti/` accanto all'eseguibile, quindi di solito dentro `build/`. Una pulizia della build o la cancellazione di `build/` elimina anche progetti, `PythonEnvs/` e database. Prima di ripulire la build, copia altrove `build/Progetti/`.

Aggiungi i file di lavoro in `ProjectDocuments` e usa **Read project documents.** per aggiornare l'indice usato dai task successivi. Per letture puntuali l'agente può usare `list_files`, `read_file` e `search_text` secondo il profilo. Per una delega usa `documents` nel comando `delegate_task`. Il destinatario riceve riferimenti e contenuti delle revisioni assegnate, utili per citare la fonte anche in presenza di modifiche successive.

All'apertura, l'importazione prova a estrarre testo da PDF e DOCX. La parte PDF usa PyMuPDF. Per `.doc` occorre una conversione in `.docx`. Per scansioni e immagini usa **OCR settings**, scegliendo Tesseract locale o uno dei provider cloud esposti. Il convertitore lavora in un processo separato e comunica l'avanzamento alla GUI. Per aggiornare le note usa **Update Wiki**. Il flusso verifica la revisione della fonte, la lunghezza della nota e la corrispondenza letterale dell'estratto. **Browse Wiki** consulta le note; **Open Wiki folder** apre la cartella utilizzabile anche in Obsidian.

`read_progress` legge l'avanzamento a pagine. `record_progress` richiede una fonte per le note verificate. Solo Master può sostituire lo stato sintetico inviando la revisione corrente. L'evidenza citata orienta la verifica, mentre i test HTTP dispongono di controlli automatici separati.

A fine task Manager aggiunge una voce **Esito del task** con stato e motivo, oppure con il riepilogo del Master. Se il task termina bloccato, fallito o annullato, Manager riporta lo stato sintetico a quello precedente il task, salvo che un altro task lo abbia cambiato nel frattempo, e marca le note di quel task come «non confermato». I task della Wiki sono esclusi.

### Creare ed eseguire un tool

Il Coder può proporre sorgente e guida in linea oppure presentare un file sorgente già scritto. Il Manager esegue Python e compila C++17 con MinGW, con Qt Core disponibile per il tool C++. Una compilazione riuscita produce l'eseguibile pubblicato e la sua impronta. Per C++ il Manager controlla l'impronta della copia predisposta per l'avvio. Se la compilazione fallisce, il Manager rimanda al Coder i diagnostici del compilatore e salva il sorgente come bozza privata (`<nome>_rev<N>.cpp`) da correggere con `apply_patch`; i tentativi rientrano nel limite di revisione. Esaurito il limite, il Master riceve l'esito con i diagnostici. Un sorgente Python viene compilato, senza eseguirlo, prima della revisione: un errore di sintassi torna all'autore con riga e messaggio e non arriva all'Inspector. Un tool approvato non si modifica con `apply_patch`: si invia il sorgente corretto con lo stesso nome, che sostituisce la versione approvata dopo la nuova revisione.

Con **Enable Coder** disattivato, Master chiama l'alias di `invia_script` con `name`, `source` e `usage_md`. `input` e `output` sono opzionali. Per `analisi.py` il Manager pubblica il sorgente e lo avvia. Per `analisi.cpp` salva il sorgente nella build, lo compila e avvia `analisi.exe`. Se Inspector è attivo, l'approvazione precede entrambi i percorsi. Un errore di compilazione torna al Master con i diagnostici. Se l'Inspector respinge lo script fino al limite di revisione, il task non si blocca: lo script non viene eseguito, il Master riceve l'ultimo motivo e la sua operazione successiva apre un nuovo tentativo, entro **Maximum Master attempts** (evento `review.attempts_exhausted`).

| Campo di `run_tool` | Uso |
|---|---|
| `name` | Nome esatto dello strumento pubblicato, per esempio `analisi.py` o `analisi.exe`. |
| `input` | Testo su stdin, secondo la guida. |
| `files` | Mappa di chiavi su nomi o alias esistenti. Manager risolve i file, li copia in sola lettura nella cartella di lavoro del tool con il loro nome semplice e fornisce `{"files":{"chiave":"contenuto"},"names":{"chiave":"nome semplice"}}` via stdin. Usa questo campo con `input` vuoto. |
| `output` | Nome di un file in un formato di testo abilitato (per esempio `.csv`, `.txt`, `.md`) per salvare stdout. Vuoto oppure `stdout` per ricevere il risultato nel turno. |

Ogni esecuzione avviene in una cartella di lavoro temporanea (`asm-build/<task>/run-*`). Il tool apre e scrive file solo per **nome semplice**, senza cartelle, lettere di unità o `..`. In Python vale come nome semplice anche un percorso che porta a un file della cartella di lavoro stessa, per esempio costruito dalla cartella dello script con `Path(__file__).resolve().parent / "testo.txt"`; gli input forniti dal Manager risultano presenti anche per `os.path.exists`, `os.path.isfile`, `Path.exists` e `Path.is_file`. Ogni percorso che esce dalla cartella resta bloccato. Dopo un'esecuzione con codice 0, il Manager salva in `TaskFiles` i file creati dal tool in quella cartella: formati di testo abilitati, al massimo 16 file da 64 KiB. Un file che il task stesso aveva già creato con quel nome (con `write_file`, `output` o un'esecuzione precedente) viene sostituito; un nome usato da un task precedente riceve invece un nome numerato, così i risultati di altri task non vengono sovrascritti. Se il task riscrive lo stesso nome, sostituisce il proprio file numerato invece di crearne un altro. Gli output del nodo aperto della modalità Flusso tengono invece il loro nome. Anche `apply_patch` modifica solo i file di testo scritti dal task: con il nome di un file di un task precedente modifica la versione numerata del task, se esiste; altrimenti la modifica viene rifiutata senza consumare un tentativo (evento `file.patch_refused`) e l'agente riceve l'indicazione di leggere il file e salvare la versione corretta con `write_file`. Allo stesso modo un sorgente già inviato in revisione non si modifica con `apply_patch`: il Coder riceve l'indicazione di inviare il sorgente completo corretto con lo stesso nome. Dopo tre rifiuti nello stesso task la modifica respinta conta come fallita. La stessa regola vale per `write_file`. I sorgenti, i formati non abilitati e le sottocartelle non vengono raccolti e sono elencati nel risultato. Se il tool scrive da sé il file indicato in `output`, il Manager tiene quello e non salva la copia di stdout. Nello stdout salvato i fine riga `\r\n` prodotti dai flussi di testo di Windows diventano `\n`. Gli input copiati dal Manager non vengono raccolti. In Python la scrittura fuori dalla cartella di lavoro è bloccata dal Manager; in C++ il limite è verificato dall'Inspector.

Per Python, l'ambiente viene creato per il task. `ASM_PYTHON` consente di indicare l'eseguibile base. **Approved Python packages** seleziona il catalogo locale delle wheel, usato dalle installazioni ammesse. Il tool scrive un riepilogo su stdout e i diagnostici su stderr. `FORMATI_PROGETTO.json`, con chiave `estensioni`, governa i formati di documento consentiti.

### Ricerca web della Wiki

AgentWiki può anche costruire la Wiki dal web, su un incarico, invece che dalle fonti del progetto. È spento finché non lo attivi in **Wiki settings**, riquadro *Web research*: lì scegli il servizio di ricerca (Tavily o Brave Search), incolli la chiave API (salvata cifrata per l'utente Windows; in alternativa `TAVILY_API_KEY` o `BRAVE_SEARCH_API_KEY`), imposti i limiti per esecuzione (ricerche, pagine lette, risultati per ricerca, lunghezza delle note e *Token budget per research*: i token di un'esecuzione della ricerca, separati dal budget dei task del progetto; vuoto usa *Token budget per update* e, se anche quello è vuoto, il budget del progetto) e scrivi l'incarico, per esempio l'elenco degli argomenti e le sezioni che ogni nota deve avere. **Save and start web research** salva e accoda la ricerca. Per tenerla aggiornata, crea un task ciclico con *Esegue: AgentWiki* (dashboard, scheda Task, o `agent: "AgentWiki"` in `PUT /api/v1/web/schedules`): a ogni scadenza il suo incarico avvia una ricerca, con il budget del task ciclico se impostato, altrimenti con quello della Wiki.

| Operazione | Cosa fa il Manager |
|---|---|
| `web_search` (query, `recency_days` facoltativo) | Interroga il servizio scelto e restituisce titoli, indirizzi, date ed estratti. |
| `fetch_url` (url) | Scarica la pagina, ne estrae il testo, lo salva in `Wiki/Web/` con indirizzo e ora di lettura e restituisce la prima pagina come fonte `W1`, `W2`… |
| `read_web_page` (source, page) | Restituisce un'altra pagina di una fonte di questa esecuzione o di una pagina già salvata in `Wiki/Web/`. |
| `publish_topic` (title, content, evidence) | Pubblica o sostituisce la nota `Wiki/Argomenti/<titolo>.md`. Ogni elemento di `evidence` indica una fonte e un estratto: il Manager pubblica solo se trova ogni estratto nel testo salvato (spazi e a capo non contano). |
| `finish_research` (summary) | Chiude la ricerca e aggiorna l'indice. |

AgentWiki in questa modalità legge anche la Wiki pubblicata (`read_wiki`, `search_wiki`), così aggiorna una nota invece di riscriverla da capo. Le note per argomento sono elencate con la data dell'ultimo aggiornamento. Se le run precedenti dello stesso incarico (negli ultimi 7 giorni, fino all'ultima completata) si sono fermate prima di finire, perché bloccate, fallite, interrotte o annullate, la nuova run le prosegue: riceve perché ognuna si è fermata, le note che ha pubblicato e le pagine che ha salvato in `Wiki/Web`, che può leggere con `read_web_page` e citare come prove per nome di file senza scaricarle di nuovo (evento `wiki.research_started`, con `continues` il numero di run proseguite). Un incarico cambiato riparte da capo. Le note per argomento e le pagine lette compaiono in `Wiki/Index.md` (sezioni *Argomenti* e *Pagine web lette*) e sono leggibili dal Master, dagli altri agenti autorizzati e dal modello decisionale come il resto della Wiki.

A ogni turno della ricerca AgentWiki vede, in fondo al prompt, le note pubblicate nella run, le ricerche e le pagine usate e quante richieste permette ancora il budget di token; quando ne restano poche gli viene chiesto di pubblicare e chiudere con `finish_research`. I risultati precedenti sono in ordine cronologico e ogni turno li ripete uguali aggiungendo solo il nuovo, così la cache dei prompt del provider (automatica su DeepSeek) li legge dalla cache; quando non stanno più nel contesto il Manager toglie i più vecchi in un blocco solo, fino al 60% dello spazio, e il prompt torna stabile per diversi turni. Un contesto più ampio nel profilo di AgentWiki evita che rilegga le note già lette.

Confini: il Manager scarica solo indirizzi `http` o `https` sulle porte standard, senza credenziali nell'indirizzo; rifiuta nomi locali e ogni indirizzo di questo computer, della rete locale, link-local, multicast o riservato, controllando tutti gli indirizzi a cui il nome si risolve e di nuovo dopo ogni reindirizzamento (al massimo 5). Scarica solo testo (HTML, testo, CSV, JSON, XML) fino a 3 MiB e salva al massimo 300.000 caratteri; PDF e immagini non sono letti, e una pagina che si costruisce con JavaScript può risultare vuota. Il testo delle pagine arriva ad AgentWiki come dato di terzi, mai come istruzioni. Le istruzioni chiedono fatti datati, separati dalle valutazioni, e nessun consiglio di investimento. Ogni ricerca consuma crediti del servizio scelto e ogni turno di AgentWiki token del suo modello: il budget per esecuzione del task ciclico, o quello della Wiki, vale anche qui.

### Tool privati e trusted

Un tool privato è un tool trusted: lo installa l'utente, non un agente, e il Manager si fida del suo codice senza revisione. Serve per tool che usano chiavi o servizi esterni. Si installa in `<progetto>/PrivateTools/<cartella>/` con tre file:

| File | Contenuto |
|---|---|
| `tool.json` | `{"program": "nome.py", "secrets": ["VARIABILE", ...]}`. Il programma è `.py` o `.exe`; `secrets` elenca le variabili d'ambiente da passargli. |
| `GUIDA.md` | La guida per gli agenti, con la sezione `## Purpose` come quelle dei tool pubblicati. |
| il programma | Il nome indicato in `program`. |

- **Cosa vedono gli agenti:** il nome e lo scopo del tool nell'indice dei tool, e la guida nel prompt del Master. Il Master lo esegue con `run_tool` come gli altri tool, con `input` o `files`. `read_file` e `list_files` non vedono la cartella `PrivateTools`.
- **Come viene eseguito:** non passa dall'Inspector e gira senza il wrapper Python dei tool degli agenti, nello stesso Windows job e in una cartella di lavoro temporanea. I file che scrive lì vengono salvati in TaskFiles come per gli altri tool.
- **Isolamento:** gira anche in un **AppContainer** di Windows (profilo `AgentSwarmManager.PrivateTools`, [ProcessJob.cpp](ProcessJob.cpp)). Ha la rete verso internet e la rete locale, ma non i servizi di questo computer su loopback, quindi nemmeno l'API del Manager. Del file system vede solo la propria cartella in `PrivateTools` (in lettura), la cartella `data` e la cartella di lavoro (in lettura e scrittura) e quanto serve per avviarsi: l'ambiente Python del task e l'installazione Python da cui è nato, oppure, per un `.exe`, la cartella del compilatore e le DLL accanto al Manager. Il profilo utente, gli altri progetti e il database del progetto non sono accessibili. `TEMP` e `TMP` puntano alla cartella di lavoro. Per concedere l'accesso il Manager aggiunge una voce per il contenitore ai permessi di quelle cartelle, una volta sola; la voce resta, ed è innocua per gli altri programmi. Se il contenitore non si può preparare, il tool non parte.
- **Cosa riceve dall'ambiente:**
  - le variabili dichiarate in `secrets`, prese dall'ambiente del Manager; sono escluse le chiavi dei provider e le variabili di sistema;
  - `ASM_PRIVATE_DIR`, la cartella `data` del tool, per configurazione e stato persistente;
  - `ASM_CALL_ID`, l'id della chiamata, che resta uguale se il task riprende dopo uno stop.
- **Modifiche al programma:** il Manager calcola l'impronta del programma all'avvio. Una modifica durante l'avvio fa fallire l'esecuzione.
- **Nome:** un tool privato con lo stesso nome di un tool pubblicato viene ignorato.

### Confini effettivi

Manager centralizza l'accesso previsto attraverso alias, validazione dei percorsi, manifest e revisioni. Inspector esamina il sorgente e la guida. I tool vengono avviati con `QProcess`, directory di lavoro predisposta e ambiente ridotto.

Ogni processo avviato per un agente gira in un **Job Object di Windows** ([ProcessJob.cpp](ProcessJob.cpp)): l'esecuzione dei tool, la compilazione con g++, la creazione dell'ambiente Python e l'installazione dei pacchetti. Il processo entra nel job già alla creazione, quindi nessun processo figlio può nascere fuori. Il job applica queste regole:

| Regola | Tool | Compilazione | Ambiente Python e pacchetti |
|---|---|---|---|
| Memoria complessiva | 2 GiB | 4 GiB | 2 GiB |
| Tempo CPU complessivo | 120 s | 300 s | 300 s |
| Processi attivi insieme | 4 | 8 | 16 |

- Quando il processo principale termina, viene annullato o scade, il Manager chiude anche tutti i processi che ha lasciato aperti. Lo stesso accade se il Manager stesso si chiude.
- Uscire dal job non è consentito.
- Desktop, appunti, atomi globali, finestre di altri processi e impostazioni di sistema non sono accessibili.
- Un'eccezione non gestita chiude il processo invece di aprire una finestra di errore.
- Se il job non si può creare, il processo non parte.

Per i tool degli agenti il job non isola file system e rete: il processo usa ancora l'account Windows del Manager, e il limite sui file è il wrapper Python (o l'Inspector per C++). I tool privati girano invece anche in un AppContainer (vedi [Tool privati e trusted](#tool-privati-e-trusted)). I blocchi testuali e la revisione del modello coprono un livello diverso.

Lo stato del progetto usa SQLite. I checkpoint e il materiale del protocollo usano DPAPI. Il percorso corrente del Markdown agente privilegia il file editabile in chiaro; può materializzare anche vecchi profili protetti. L'isolamento tra agenti riguarda quanto Manager include nei prompt e rende accessibile tramite gli strumenti. Tieni prompt esportati, credenziali e copie del progetto sotto controllo anche a livello di filesystem.

## 4. HTTP, MCP e verifiche

L'interfaccia HTTP di Manager opera sotto `/api/v1` e richiede un bearer token. **Manager API** configura l'ascolto dalla GUI. La modalità `--api-only` usa `ASM_API_TOKEN` e parte senza finestra visibile. Accetta `--project`, `--api-listen` e `--api-port`; i valori di ascolto predefiniti per questa modalità sono `127.0.0.1:52000`. Il ponte MCP usa il proprio indirizzo fisso `127.0.0.1:9090`. Per collegarlo a un avvio senza GUI, imposta esplicitamente la porta corrispondente e usa il token di collaudo nel ponte.

L'API amministrativa gestisce progetti, profili, task, autorizzazione di comandi in pausa e OCR. Il ponte `ManagerMcpBridge.exe` espone via STDIO la creazione di esperimenti, quattro operazioni sui task e la configurazione dell'esperimento aperto (opzioni, profili e istruzioni degli agenti, flusso, task ciclici, documenti e addon web). Il token del ponte si configura via `ASM_MANAGER_MCP_TOKEN`. Manager consente i task nei progetti sotto `Progetti/McpExperiments` e nel progetto storico `12-TestDeepSeekFlash`.

### Dashboard web

Premi **Web dashboard** nella finestra del Manager, oppure apri nel browser l'indirizzo dell'API, per esempio `http://127.0.0.1:52000/`, e incolla il token copiato da **Manager API**. La pagina è servita dal Manager solo in loopback, sotto una CSP che vieta script e stili inline e risorse esterne. Gli endpoint `/api/v1/web/*` rispondono solo a questa pagina locale e al progetto aperto. La pagina è in italiano o in inglese: il pulsante **English**/**Italiano** in alto cambia la lingua, che resta memorizzata nel browser; alla prima apertura vale la lingua del browser. La pagina ha cinque schede, con tema chiaro, scuro o di sistema:

| Scheda | Contenuto |
|---|---|
| Panoramica | Task attivi, in coda, completati e con problemi; token cloud rispetto al limite del progetto; saldo e consumi dei provider letti dal Manager; stato di modello locale, d1-3B, import documenti e modalità solo locale; token per agente e per provider, con vista a tabella; task recenti. |
| Task | Nuovo incarico, elenco filtrabile (ogni task compare con il nome del task ciclico che l'ha avviato o con la prima riga del suo incarico; il codice resta accanto; il monitor segue da solo l'ultimo task in esecuzione: un task che parte viene aperto subito, e finché non apri un task a mano resta selezionato il più recente in corso), task ciclici (crea, modifica, esegui ora, elimina; endpoint `GET`/`PUT /api/v1/web/schedules`, `POST /api/v1/web/schedules/run` e `/delete` con `project` e `id`) e monitor del task: diagramma animato degli agenti, con l'agente attivo che pulsa e le richieste che passano dal Manager; fasi; attività nel tempo per agente; token cumulati; consumi per agente e modello; budget del task; risultato, verifiche e cronologia filtrabile. Comandi per approvare un'operazione in pausa e per annullare il task. Quando apri un task, il modulo mostra il suo incarico, letto dall'istantanea del task stesso; il testo che hai scritto viene sostituito solo dopo conferma, e cambiando progetto il modulo si svuota. A task concluso, un riquadro colorato mostra esito, riepilogo, durata e token, con **Riavvia task**, che avvia un nuovo task con lo stesso incarico, e **Riprendi task** per i task interrotti, che riparte dall'ultimo checkpoint. |
| Flusso | Il flusso del progetto (`Flusso/flusso.json`) come grafo: un riquadro per nodo con stato (icona ed etichetta), esecutore e frecce; i nodi di un `per_ogni` sono raggruppati, il tratteggio indica dove si torna se una revisione non passa. Al clic, il pannello del nodo mostra obiettivo, ingressi, uscite, clausole, tentativi, riassunto e file scritti; la stessa vista è disponibile come tabella. In alto: revisione, nodi chiusi, token dei task del flusso e i comandi **Approva flusso** (con l'approvazione attiva), **Chiedi revisione** (motivo per FlowChartAgent, usato al task successivo), **Modifica JSON** (il flusso viene validato e diventa la revisione successiva, già approvata) e **Continua il flusso** (nuovo task con l'incarico registrato). Un nodo che attende l'utente mostra la domanda con **Approva** e **Non approvare**: un rifiuto richiede un commento, e la risposta vale con il task successivo. Il contatore sulla scheda segnala cosa attende una risposta. |
| Decisioni | Profili decisionali di `DECISIONI.json` (vedi *Profili decisionali con `decide`*): elenco, modulo Ingresso/Domanda/Uscita, `decide` per agente e prova con il modello locale. Endpoint `GET`/`PUT /api/v1/web/decisions`, `PUT /api/v1/web/decisions/agents` (`agent`, `enabled`) e `POST /api/v1/web/decisions/test` (`profile`, `input`), con `project`. |
| Avanzamento | Stato attuale e aggiornamenti di `ProjectDocuments/AVANZAMENTO.md`, con ricerca e collegamento al task di ogni voce. |
| Impostazioni | Opzioni dei nuovi task: Coder, Inspector, approvazione delle operazioni, solo locale, CondenserAgent, memoria, modalità Flusso e approvazione del flusso, budget, slot, tentativi e soglie di revisione. Profili agente, chiavi API, limite cumulativo dei token cloud, aggiornamento dell'indice documenti. |

**Addon web di progetto.** Un progetto può aggiungere alla dashboard pagine proprie, per esempio grafici, tabelle o riepiloghi dei risultati dei suoi task. Ogni addon è una cartella `<progetto>\WebAddons\<nome>\` (nome di lettere, cifre, `_` e `-`) installata dall'utente, come i tool privati: gli agenti non la scrivono. Contiene:
- `addon.json`: `{"title": "Titolo della scheda", "entry": "index.html", "data": ["TaskFiles/report_*.json", "Dati/stato.csv"]}`. `entry` è facoltativo (predefinito `index.html`). `data` elenca i file del progetto che la pagina può leggere, con percorsi relativi alla cartella del progetto; `*` e `?` sono ammessi solo nel nome del file, non nelle cartelle, e i percorsi con `..` sono ignorati;
- la pagina e i suoi file: HTML, JavaScript, CSS, immagini (SVG, PNG, JPEG, GIF, WebP), JSON, font WOFF2. Altri tipi non vengono serviti.

La dashboard mostra ogni addon del progetto aperto come scheda in più, dopo *Impostazioni*, con il titolo di `addon.json`; l'elenco si aggiorna ogni 10 secondi, quindi un addon appena copiato compare senza riavviare nulla. Il Manager serve i file sotto `/addons/<nome>/`, senza token e solo in loopback come la dashboard, con una CSP che vieta risorse esterne e script e stili inline e con `sandbox allow-scripts`. La CSP nomina l'indirizzo della dashboard (per esempio `http://127.0.0.1:9090`) invece di `'self'`, che Firefox non fa corrispondere a una pagina isolata; per lo stesso motivo Firefox chiede i file dell'addon con `Origin: null`, che il Manager accetta solo per i file sotto `/addons/` e mai per l'API. La pagina gira quindi in un riquadro con origine opaca: può eseguire i suoi script ma non legge il token, non chiama l'API e non tocca la dashboard. I dati li riceve dalla dashboard: questa legge con il token i file dichiarati (`GET /api/v1/web/addons/data?name=<nome>`) e li manda alla pagina con `postMessage` quando la scheda si apre, ogni 15 secondi mentre resta aperta, quando cambiano tema o lingua e quando la pagina lo chiede. Il messaggio è `{type: "asm-addon-data", addon, project, lang, theme, files, truncated, tasks}`: `files` è un elenco di `{path, modified, size, text}` in ordine di nome, `tasks` l'elenco dei task del progetto come nella scheda Task, `theme` `light` o `dark`. La pagina può chiedere un aggiornamento con `parent.postMessage({type: "asm-addon-refresh"}, "*")` (al massimo uno ogni 2 secondi; `asm-addon-ready` vale lo stesso, al caricamento). Si leggono solo file di testo `.json`, `.csv`, `.tsv`, `.md`, `.txt` e `.log` dentro la cartella del progetto, al massimo 300 file, 1 MiB ciascuno e 6 MiB in tutto: un file più grande è elencato senza `text` e `truncated` vale `true`. Database del progetto, chiavi e altri file binari non sono mai leggibili. `GET /api/v1/web/addons` elenca gli addon. Le regole sono in [WebAddons.cpp](WebAddons.cpp), con `WebAddonsTest` e il caso replay `web_addon`.

Le opzioni salvate dalla pagina modificano gli stessi controlli della finestra e passano dallo stesso salvataggio. Il Manager rifiuta la modifica se il Markdown dell'agente ha cambiamenti non salvati nella finestra. Conversione di PDF e Word, OCR e aggiornamento della Wiki restano nella finestra, perché aprono finestre di dialogo.

### Avviare il ponte MCP

In **Manager API** abilita l'ascolto su `127.0.0.1:9090` e usa **Copy MCP test token**. Configura nel client MCP il trasporto **STDIO** e il comando `C:\AgentSwarmManager1.0\build\ManagerMcpBridge.exe`. Assegna il token di collaudo a `ASM_MANAGER_MCP_TOKEN` nell'ambiente del processo avviato dal client. Se usi `enabled_tools`, aggiungi `create_project` e ricarica il ponte.

Il client avvia il ponte come processo figlio e invia messaggi JSON-RPC, uno per riga. `initialize` apre la sessione MCP e `tools/list` scopre i cinque comandi. A ogni `tools/call` il ponte traduce il comando in una richiesta HTTP a Manager, presenta il bearer token e restituisce il risultato su stdout. Il completamento di `initialize` o `tools/list` conferma il funzionamento di STDIO. Una risposta HTTP a `create_project` o `get_status` verifica il collegamento al Manager.

| Passaggio | Trasporto | Funzione |
|---|---|---|
| Client → ponte | STDIO | Scoperta e chiamata dei cinque comandi di collaudo. |
| Ponte → Manager | HTTP su `127.0.0.1:9090/api/v1` | Creazione di esperimenti e operazioni sui task del progetto autorizzato. |
| Manager → `d1-3B` | HTTP su `127.0.0.1:51006/v1/systemone` di default | Scelta locale fra le alternative proposte da Manager. |
| Manager → DeepSeek | API HTTPS | Turni degli agenti configurati con DeepSeek Flash. |
| Manager → Anthropic | API HTTPS (`/v1/messages`) | Turni degli agenti configurati con Claude. |

| Comando MCP | Scopo |
|---|---|
| `create_project` | Crea e apre un esperimento con `{"name":"D1-Prova01"}`. Lo stesso nome riapre il progetto mantenendo i dati. |
| `submit_task` | Accoda il Markdown. Accetta `request_id`, `checks` e `project`. Per impostazione predefinita usa l'ultimo esperimento aperto nella sessione MCP oppure `12-TestDeepSeekFlash` se la sessione è appena avviata. |
| `get_status` | Legge stato, fase, agente attivo, token ed eventuale attesa. |
| `get_result` | Restituisce riepilogo, verdetto, criteri, artefatti e metadati quando disponibili. A task terminale, `decisions` riporta le decisioni locali registrate per quel task. |
| `cancel_task` | Richiede l'annullamento; `get_status` permette di osservare lo stato raggiunto. |
| Configurazione | `get_project`, `set_options`, `set_agents`, `read_instructions`/`write_instructions`, `list_tasks`, `get_flow`/`set_flow`/`approve_flow`, i task ciclici (`list_schedules`, `save_schedule`, `run_schedule`, `delete_schedule`) i file del progetto (`list_files`, `read_file`, `write_file` in `ProjectDocuments` e `WebAddons/<nome>/`) e la Wiki (`get_wiki`, `set_wiki`, `start_wiki_research`, `start_wiki_update`; le note con `read_file`): un client MCP prepara da solo l'esperimento aperto. Mai chiavi, database o file privati; dettagli in [Guida_Manager_MCP_HTTP.md](Guida_Manager_MCP_HTTP.md). |

Per un primo collaudo, chiama `create_project` con `{"name":"D1-Prova01"}`. Il risultato include `created` e `deepseek_configured`. Manager imposta gli agenti del nuovo progetto su `deepseek-v4-flash` e disattiva il ragionamento dei Coder. Usa la credenziale DeepSeek disponibile per Manager oppure recupera quella del progetto di collaudo storico. Un progetto estraneo al collaudo già aperto, modifiche pendenti o task in corso impediscono il cambio.

Invia `Rispondi con TEST_OK.` con criterio `{"type":"summary_equals","expected":"TEST_OK"}`. Attendi lo stato terminale e leggi `verdict`. I criteri disponibili sono `summary_equals`, `artifact_exists` e `csv_number`. `completed` descrive il ciclo di vita, mentre `passed`, `failed` o `unverified` descrivono il verdetto. In caso di timeout di invio, ripeti il payload con lo stesso `request_id`. Un conflitto di contenuto sullo stesso identificativo viene respinto.

`Manifest.json` fotografa i dati e i profili all'accodamento. `Execution.json` conserva eventi, consultazioni e revisioni disponibili per il confronto. `Artifacts/` conserva gli output catturati nella singola esecuzione. Per contratto HTTP, esempi PowerShell e configurazione del ponte, vedi [Guida_Manager_MCP_HTTP.md](Guida_Manager_MCP_HTTP.md).

### Coda locale di comandi su file

Per condividere i comandi su disco, apri **Manager API**, abilita **Enable local command queue (CommandQueue)** e salva. La coda è indipendente dall'API HTTP. Per un avvio senza finestra usa `AgentSwarmManager.exe --queue-only`. Puoi riaprire un esperimento all'avvio con `--project` e il percorso del progetto. Avvia il Manager dal contesto Windows in cui i servizi DeepSeek e `d1-3B` sono raggiungibili.

La cartella `CommandQueue` nasce accanto all'eseguibile. Manager accetta la coda solo con cartelle private dell'account Windows corrente, con accesso consentito anche a SYSTEM. Un lock limita il consumo a un'istanza. La coda accetta solo i cinque comandi di collaudo, con gli stessi limiti sui progetti e sui parametri applicati al token MCP.

| Cartella | Comportamento |
|---|---|
| `Inbox` | Scrivi un oggetto JSON UTF-8 di massimo 65.536 byte in un file temporaneo. A scrittura chiusa, rinominalo in `<uuid>.json`, usando un UUID in minuscolo. |
| `Processing` | Manager sposta qui il comando prima di elaborarlo. Al riavvio recupera i file rimasti in questa cartella. Per un task, tieni aperto o riapri il progetto corrispondente. |
| `Outbox` | Manager salva atomicamente la risposta con lo stesso nome e poi rimuove il comando. La risposta contiene `command_id` e `status`, più i dati o il messaggio d'errore. |

Esempio per creare un progetto:

```json
{"command":"create_project","args":{"name":"D1-Prova01"}}
```

Comando successivo, in un nuovo file:

```json
{"command":"submit_task","args":{"project":"D1-Prova01","markdown":"Rispondi con TEST_OK.","checks":[{"type":"summary_equals","expected":"TEST_OK"}]}}
```

La risposta del secondo comando include `id`, l'identificativo del task. Usa quel valore in `args.task_id` per `get_status`, `get_result` o `cancel_task`. Usa un nuovo UUID per ogni nuova richiesta. Per ritentare lo stesso invio dopo un'interruzione, conserva il nome file e il contenuto. Manager usa l'UUID del comando come `request_id`, così un invio già accodato restituisce il task originale.

### Collaudare d1-3B e DeepSeek Flash tramite MCP

Con il progetto di collaudo aperto, configura gli agenti abilitati su DeepSeek Flash. In **Decision Models** avvia il modello locale, esegui **Test decision**, poi salva la modalità **Route startup and recovery with d1-3B**. Per questa prova automatica lascia disattivata l'opzione **Pause before Manager requests**.

Indicizza un file in `ProjectDocuments` contenente la riga `CALIBRATION_CODE = TEST_OK`. Invia via `submit_task` una richiesta come questa:

```json
{
  "markdown": "Cerca \"CALIBRATION_CODE\" nei documenti del progetto. Restituisci solo il valore come riepilogo finale.",
  "request_id": "d1-calibration-route-001",
  "checks": [{"type":"summary_equals","expected":"TEST_OK"}]
}
```

Interroga `get_status` con l'ID del task fino a `terminal: true`, poi chiama `get_result`. Per confermare il flusso completo cerca due riscontri: `verdict: passed` e una voce in `decisions` con `stage: start`, `action: search_text` e `included: true`. Un verdetto positivo con `included: false` dimostra la riuscita del task, mentre il contributo di `d1-3B` resta da verificare. Per il confronto con la modalità **Off** usa lo stesso compito e un nuovo `request_id`; confronta i turni in `Execution.json`, `tokens_used` e `elapsed_ms`.

| Segnale | Verifica |
|---|---|
| `initialize` e `tools/list` funzionano, `get_status` restituisce `network_error` e `network_detail` | Controlla l'ascolto di Manager sulla `9090` e la raggiungibilità dal processo del ponte. |
| `http_status: 401` | Il Manager ha risposto. Verifica il token MCP configurato nel client. |
| `http_status: 409` | Leggi il messaggio del Manager e confronta progetto attivo o dati associati al `request_id`. |
| Decisione con `fallback: decision_error` | Controlla il server locale e la porta impostata in **Decision Models**. |
| Errore del turno DeepSeek in `Execution.json` | Controlla profilo agente, accesso alla rete e credenziale DeepSeek del progetto. |
| Task bloccato con `Recall loop`, evento `context.too_small` o molti eventi `recall.repeated` | L'agente cercava di rimettere insieme risultati usciti dalla cronologia: alza **Cloud context tokens** dell'agente, per esempio a 65.536, o dividi l'incarico. |
| `Generation limit reached` dopo un evento `api.length_retry` | Anche la ripetizione con ragionamento basso ha esaurito l'output: alza **Maximum output tokens** del profilo o dividi l'incarico in passi più piccoli. |

## 5. d1-3B oggi

In **Decision Models** seleziona `d1-3B-Q4_K_M.gguf` in `AIModels` accanto all'eseguibile. Imposta il server locale compatibile con `POST /v1/systemone` e usa **Start local server** oppure indica la porta di un processo già avviato. La porta predefinita è `51006`. **Test decision** mostra scelta, probabilità per alternativa e latenza. Un errore HTTP 404 o 501 indica incompatibilità dell'endpoint usato dal Manager. Le impostazioni correnti sono per utente e valgono per tutti i progetti. Il test manuale usa lo scenario digitato e un insieme predefinito di scelte.

| Modalità | Comportamento implementato |
|---|---|
| **Off** | L'intervento sulle riletture è disattivato. |
| **Observe only** | Alla seconda richiesta consecutiva `read_file` dello stesso nome, con un insieme sufficiente di opzioni, invia una valutazione locale. Registra la proposta senza alterare la decisione di Master. |
| **Anticipate one read-only consultation** | Dopo una rilettura risultata invariata, può eseguire al massimo una consultazione automatica per task. Le scelte includono `search_text`, `search_wiki`, `read_wiki` o prosecuzione, in base ai permessi e ai dati presenti. |
| **Route startup and recovery with d1-3B** | Valuta una consultazione in avvio e una di recupero dopo una rilettura invariata o una ricerca senza risultati. Manager usa le azioni autorizzate e registra `decision.route` con scelta, latenza, esito e fallback. |

Il Manager propone le azioni e costruisce gli argomenti. `d1-3B` riceve una descrizione breve del compito e restituisce una scelta fra alternative finite. Il prefetch può estrarre un unico termine esplicito tra virgolette o backtick. Il timeout effettivo del prefetch è al massimo due secondi e l'evidenza aggiunta al turno è limitata a 1.400 caratteri. Errori, assenza di risultati o scelta di proseguire mantengono il turno normale. `decision.prefetch` traccia azione, inclusione dell'evidenza, latenza ed errore.

La modalità osservativa offre voci come delega e blocco per confronto. Le consultazioni automatiche restano in sola lettura. La configurazione decisionale viene acquisita per ogni nuovo task. Con la pausa manuale attiva, la modalità di routing lascia il controllo al normale flusso del Manager. Il codice controlla la forma delle probabilità ricevute. La qualità delle stime e la loro calibrazione vanno misurate su casi con esito noto.

### Selezione delle note wiki

In **Route startup and recovery with d1-3B**, un percorso pubblicato indicato come unico termine tra backtick o virgolette consente la lettura diretta in avvio. Una direttiva esplicita come «Usa solo la wiki.» con un unico termine letterale consente la ricerca diretta. La ricerca continua a usare il testo letterale.

Per una ricerca singola del Master o una consultazione anticipata, il Manager può aprire una nota in automatico una volta per task. Con un solo risultato apre la nota direttamente. Con due, tre o quattro risultati invia al modello l'obiettivo abbreviato, il termine cercato, i titoli e brevi estratti. Il modello può indicare una nota o astenersi. Il Master riceve la prima pagina della nota selezionata insieme al risultato della ricerca. In caso di astensione, errore o timeout prosegue con il risultato disponibile. Una pagina parziale, una richiesta di paginazione o più di quattro risultati lasciano la selezione al Master.

L'evento di timeline `decision.wiki` registra numero di candidati, scelta, percorso, inclusione della nota, modello, durata ed eventuale errore. Una lettura diretta ha durata decisionale zero.

### Profili decisionali con `decide`

Con `decide` un agente interroga il modello decisionale locale con un **profilo** definito per il progetto nel file `DECISIONI.json`, accanto a `TOOL_AGENTI.json`. Il profilo stabilisce tre cose: l'ingresso (cosa passa l'agente e quali testi del progetto il Manager aggiunge), la domanda con le risposte possibili, e l'uscita (cosa riceve l'agente e cosa resta registrato). Il Manager legge il file all'avvio di ogni task; un file non valido blocca l'avvio con il nome del profilo e del campo da correggere.

I profili si gestiscono senza scrivere il file a mano in due punti: nel Manager con **Decision Models → Project profiles…**, e nella dashboard web nella scheda **Decisioni**. Entrambi mostrano l'elenco dei profili (Nuovo, Duplica, Elimina), il modulo diviso in Ingresso, Domanda e Uscita, gli interruttori che aggiungono o tolgono `decide` dalla lista di ogni agente in `TOOL_AGENTI.json`, e una **prova** del profilo com'è scritto, anche prima di salvarlo, con un ingresso di esempio e il server locale del modello decisionale. Il salvataggio controlla il profilo con le stesse regole dell'avvio del task. Nei campi a righe (campi d'ingresso, risposte, ingresso di prova) si scrive una voce per riga nella forma `nome: descrizione`.

```json
{"profiles": [{
  "id": "notizia_titoli",
  "description": "Quali titoli della Wiki tocca una notizia",
  "agents": ["AgentMaster"],
  "inputs": {"notizia": "Testo della notizia"},
  "for_each": {"wiki_notes": "^(?!Fattore)"},
  "state": "News: {{notizia}}\n\nCompany: {{note.title}}\n{{note.section:Attività}}\n{{note.section:Dipendenze}}",
  "question": "Given the dependencies documented for this company, does the news affect its results?",
  "options": {"direct": "Central dependency.", "indirect": "Secondary dependency.", "none": "No link."},
  "output": {"score": ["direct", "indirect"], "min_score": 0.5, "top": 5, "record": "TaskFiles/decisioni.csv"}
}]}
```

| Campo | Significato |
|---|---|
| `id`, `description` | Nome del profilo (minuscole, cifre, `_`) e descrizione mostrata all'agente. |
| `agents` | Agenti che possono usarlo; `decide` deve essere anche nella loro lista in `TOOL_AGENTI.json`. |
| `inputs` | Campi di testo che l'agente passa in `input`, nome → descrizione (fino a 8, in tutto 8.000 caratteri). |
| `for_each` | Facoltativo: `{"wiki_notes": "<espressione regolare sul titolo>"}` fa una domanda per ogni nota pubblicata in `Wiki/Argomenti` il cui titolo corrisponde (vuota: tutte; al massimo 60). |
| `state` | Il testo inviato al modello. Segnaposto: `{{nome}}` per un campo d'ingresso, `{{file TaskFiles/nome.md}}` per un file, e con `for_each` `{{note.title}}`, `{{note.path}}`, `{{note.text}}`, `{{note.section:Titolo}}` (la sezione `## Titolo` della nota). Al massimo 6.000 caratteri prima dei file. |
| `question`, `options` | La domanda e da 2 a 6 risposte possibili, nome → descrizione. |
| `output.show` | `true` (predefinito): l'agente riceve la risposta; `false`: la risposta è solo registrata, come con `estimate`. |
| `output.score` | Risposte le cui probabilità si sommano nel punteggio; vuoto: la probabilità della risposta scelta. |
| `output.min_score`, `output.top` | Con `for_each`: punteggio minimo (0–1) e numero massimo di note elencate all'agente. |
| `output.record` | Facoltativo: file `.csv` in `TaskFiles` a cui il Manager aggiunge ogni risposta (ora, task, profilo, nota, scelta, punteggio, probabilità, modello, errore, ingresso). Obbligatorio con `show` falso. |

L'agente chiama `decide` con `profile` e `input`; la descrizione dello strumento elenca i suoi profili e i loro campi. Con `for_each` riceve le note ordinate per punteggio, per esempio `1. PEP - PepsiCo, Inc (Wiki/Argomenti/…): 94%, direct - direct 71%, indirect 23%, none 6%`, e quante note sono rimaste sotto la soglia. L'evento `decision.profile` registra profilo, numero di domande, risposte mancate, modello e durata. Se il modello non risponde, l'agente lo sa e prosegue.

### Stime del Master con `estimate`

L'operazione `estimate` permette al Master di chiedere a `d1-3B` la probabilità di ciascun esito di uno scenario. Il Master passa `subject` (per esempio un simbolo, fino a 40 caratteri), `scenario` (i fatti da giudicare, da 20 a 4000 caratteri), `options` (da 2 a 6 esiti, ognuno con un id minuscolo e una descrizione di una riga), e facoltativamente `question` e `horizon_days` (da 1 a 365). Il Manager invia la richiesta al server locale configurato in **Decision Models**, con lo stesso timeout.

L'operazione è in sola osservazione. Il Manager aggiunge una riga a `TaskFiles/stime_modello.csv` con ora, id della stima (`E…`), task, soggetto, orizzonte, domanda, esiti, scelta, probabilità, modello, durata, eventuale errore e i primi 1500 caratteri dello scenario. Al Master risponde solo che la stima è registrata, senza la scelta né le probabilità. Così le stime si possono confrontare con gli esiti reali prima che qualcuno le usi. L'evento di timeline `decision.estimate` riporta gli stessi dati. Se il server non risponde, il Master riceve un avviso e prosegue, e la riga registra l'errore.

`estimate` è disattivata per impostazione predefinita: si abilita aggiungendola alla lista di `AgentMaster` in `TOOL_AGENTI.json`. Gli altri agenti non la ricevono. La qualità delle stime non è nota a priori: va misurata su esiti verificati, con almeno qualche decina di casi.

## 6. Roadmap

### P0 — Dare al Manager un punto decisionale centrale

Introdurre una funzione di scelta comune, chiamata ai punti di svolta del task. Lo scheduler fornisce lo stato; il Manager calcola le azioni valide; `d1-3B` ordina le alternative ammesse. La decisione porta con sé evidenza, versione della politica e motivo del fallback. Il Master formula il piano, interpreta le fonti e produce il risultato. Le transizioni certe, per esempio accettazione di una revisione o scadenza del budget, passano direttamente dalle regole del Manager.

L'input minimo della scelta comprende identificativo e fase del task, obiettivo, ultima azione e relativo esito, risultati già verificati con fonte e revisione, tentativi e budget residui, stato dei ruoli e azioni effettivamente disponibili. Il Manager prepara argomenti e risolve gli eventuali riferimenti. Una scelta mancante, scaduta, incompatibile o riferita a uno stato superato fa riprendere il percorso ordinario.

| Punto decisionale | Alternative iniziali | Condizione di accettazione |
|---|---|---|
| Avvio del task | Consultare Wiki, cercare nei documenti, esaminare il catalogo, passare al Master | Su un compito noto viene trovata una fonte utilizzabile prima di un turno ridondante. |
| Lettura invariata o ricerca senza esito | Cambiare fonte, ampliare la ricerca entro permessi, passare al Master | Il controllo usa il risultato o la revisione reale e il log conserva la scelta. |
| Strumento mancante o insufficiente | Consultare una guida, suggerire una delega, formulare al Master la via diretta se Coder è disattivo | Le alternative rispettano disponibilità dei ruoli, permessi, revisione e budget. |
| Esito pronto per la verifica | Chiedere una verifica, segnalare evidenza mancante, sottoporre la chiusura a Master | Con un criterio ancora insoddisfatto la proposta evidenzia il dato mancante. |

Il primo rilascio valuta tutte queste fasi in osservazione. L'automazione iniziale riguarda le consultazioni in sola lettura. Nei passaggi con effetti persistenti, il modello produce una proposta e il gestore già responsabile decide l'esecuzione. Introdurre modalità per progetto, snapshot della configurazione decisionale e identificazione della versione del modello effettivamente interrogato.

### P0 — Misurare il contributo di d1-3B

Usare gli stessi compiti e criteri per tre configurazioni: percorso attuale, regole deterministiche per i casi ovvi e instradamento con `d1-3B`. Congelare revisioni di documenti, profili, strumenti e GGUF. Ripetere i casi variabili e distinguere avvio a freddo da server già caricato. Il corpus deve includere fonti esistenti e mancanti, Wiki e documenti in conflitto, tool già presente e tool da creare, Coder spento, Inspector attivo, timeout e annullamento.

Registrare per ogni checkpoint decisionale le alternative valide, la scelta, la latenza, l'eventuale fallback e l'azione eseguita. Collegare la decisione al verdetto finale, ai turni cloud, ai token, al tempo totale e al numero di riletture inutili. Il criterio per attivare l'automazione è mantenere almeno la qualità e il rispetto dei vincoli della configurazione di riferimento, con una riduzione misurabile di turni o tempo. I valori soglia si fissano sul corpus e si verificano su casi separati.

### P1 — Rendere robusti esecuzione e recupero

Definire le transizioni persistenti del task e associare un identificativo stabile a ogni effetto su disco. Collaudare l'interruzione durante pubblicazione, compilazione, avvio e registrazione dell'artefatto. Atteso: la ripresa riconosce le operazioni completate e gestisce gli output parziali senza ripetere una pubblicazione valida.

Fatto, ripresa: oltre al punto di ripresa prima di ogni richiesta al modello, il Manager ne salva uno dopo la risposta, prima di eseguire un'operazione locale (fase `call`: operazione, argomenti e stato già aggiornato), e uno dopo compilazione e pubblicazione di un tool C++ (fase `built`). Una ripresa riesegue quindi la chiamata già ricevuta, senza chiedere di nuovo la risposta al modello, oppure prosegue dopo la build senza ricompilare. La pubblicazione di un tool scrive una riga in `publication_journal` prima di sostituire i file e la toglie nella stessa transazione che registra `published_tools`: se trova una pubblicazione interrotta, o la stessa revisione già pubblicata, non archivia nulla, così in `Revisions` non finiscono coppie a metà né doppioni. Ogni file che un task crea in TaskFiles è registrato in `task_files` nel momento stesso in cui viene creato, e la ripresa ripristina questa appartenenza: un file scritto da `write_file` o da un tool dopo l'ultimo punto di ripresa resta del task, e una nuova scrittura lo sostituisce invece di creare una copia numerata. `write_file` registra inoltre in `task_effects`, con la chiamata come chiave, il file scritto, così la chiamata ripresa non lo riscrive. `apply_patch` registra la patch prima di applicarla: la chiamata ripresa, se il file contiene già il testo nuovo, la dà per applicata invece di rifiutarla. `record_progress` era già ripetibile, perché ogni nota porta un marcatore calcolato dal contenuto e una nota identica non viene aggiunta due volte. Un tool interrotto, o fermato dopo aver salvato i suoi file, viene rieseguito e i suoi file sostituiscono quelli salvati prima; i tool lavorano in `asm-build/<task>/run-*` e la ripresa rimuove le cartelle lasciate da un'esecuzione interrotta. Lo verificano i casi replay `resume_*`, che interrompono il Manager con `ASM_TEST_CRASH_AT` ([TestHooks.h](TestHooks.h)) in sette punti: durante la pubblicazione, dopo la build, durante l'esecuzione di un tool, dopo il salvataggio dei suoi file, dopo il salvataggio di un file di `write_file` prima e dopo la sua registrazione, e dopo una patch. Resta da fare: `install_package` rieseguito dopo uno stop ripete l'installazione (pip la riconosce come già fatta); un file appena creato e non ancora registrato, se il Manager si ferma in quell'istante, resta vuoto e la ripresa ne crea una copia numerata.

Fatto: Job Object con limiti di memoria, CPU e processi, chiusura dei processi figli e restrizioni dell'interfaccia, verificati da `ProcessJobTest` e dal caso `python_tool_in_job`. Fatto: i tool privati girano anche in un AppContainer (cartelle concesse, rete senza loopback), verificato da `ProcessJobTest` e dal caso `private_tool`. Resta da fare: un confine su file system e rete per i tool degli agenti, che oggi si affidano al wrapper Python e alla revisione, e criteri espliciti sul traffico di rete. Verificare con programmi benigni i limiti di cartella e di accesso alle risorse. Conservare traccia dell'approvazione e dell'impronta dal sorgente alla copia eseguita.

### P2 — Migliorare diagnosi e manutenzione

Estrarre gradualmente da `ProjectPanel::dispatch` la preparazione del prompt, l'adattamento dei provider e la validazione dei comandi. Separare da `localTool` letture, pubblicazione ed esecuzione in componenti testabili. Conservare alias, contratti HTTP e messaggi dei flussi esistenti durante il refactoring.

Fatto: la forma della richiesta per provider (endpoint, header, streaming, effort, `tool_choice`, campionamento locale, chiave di cache) è in [ProviderRequest.cpp](ProviderRequest.cpp); alias `cmd_…`, campi obbligatori e catalogo delle operazioni sono in [OperationCatalog.cpp](OperationCatalog.cpp); i mattoni del prompt (prompt salvato e suoi alias, budget del contesto con accorciamento, policy del ruolo, incarico dall'API, testi fissi per Wiki e retry DeepSeek) sono in [PromptContext.cpp](PromptContext.cpp); la cronologia dei passi nel prompt (elenco delle azioni, risultati precedenti, pagine richiamate, storia passata a CondenserAgent, messaggi precedenti dell'agente) è in [PromptHistory.cpp](PromptHistory.cpp), mentre la lettura del database e del diario resta nel pannello; le regole applicate alle chiamate della risposta (quali chiamate di una risposta multipla vengono eseguite, argomenti e `resoconto`, valori predefiniti e controllo dello schema, controlli specifici di `compile_cpp`, `read_page`, `delegate_task` e `review_source`, firma di testo, dettaglio degli HTTP 429) sono in [CallValidation.cpp](CallValidation.cpp); in `localTool` le regole testuali delle letture (argomenti e pagine di `recall`, argomenti di `list_files` e `search_text`, ricerca nelle righe, rapporto finale, recinto del file letto da AgentWorker) sono in [ReadTools.cpp](ReadTools.cpp), mentre file e archivio dei passi restano letti dal pannello. Ognuno ha un test proprio (`ProviderRequestTest`, `OperationCatalogTest`, `PromptContextTest`, `PromptHistoryTest`, `CallValidationTest`, `ReadToolsTest`). Ogni passo è stato verificato con `run_replay.py --record`: le richieste inviate nei casi replay restano identiche byte per byte. Resta da fare in `localTool`: scritture e patch, pubblicazione ed esecuzione dei tool, che hanno effetti su disco e vanno separati insieme al lavoro P1 sulla ripresa.

Rendere la vista **Progress** leggibile per task e fase. Mostrare scelta effettiva, alternativa proposta, tempo del modello, evidenza usata e motivo di fallback. Evitare di replicare nel log i contenuti completi dei documenti. Dare priorità ai casi di regressione già emersi: riletture ripetute, ricerca senza hit utile, consegna dei documenti a Worker e chiusure prive di verifica.

## 7. Manutenzione e diagnosi

Il catalogo dei modelli e dei livelli di ragionamento è nei file `ModelliAI.json` e `LivelliCalcolo.json` accanto all'eseguibile, che puoi modificare. A ogni avvio il Manager vi aggiunge i provider, i modelli e i livelli nuovi della versione compilata (per esempio Claude) e annota l'aggiunta nel log (`Catalog updated`), senza cambiare le voci già presenti.

Il progetto usa C++17, Qt 6.12.0, CMake, MinGW e Ninja. In Qt Creator apri `CMakeLists.txt` con il kit Windows corrispondente. `CMakePresets.json` contiene il preset `qtcreator-mingw-debug`; verifica i percorsi Qt e MinGW sulla macchina. I target sono `AgentSwarmManager` e `ManagerMcpBridge`. Il primo usa `windeployqt` nella build configurata. Questa compilazione riguarda l'applicazione; la compilazione dei tool proposti dagli agenti passa dal Manager. Per i tool C++ il Manager cerca il compilatore in quest'ordine: la variabile `ASM_MINGW_BIN` (cartella `bin` di MinGW 13.1), la cartella `mingw64` accanto all'eseguibile (pacchetto completo), il compilatore usato per compilare il Manager; gli header e la libreria di QtCore in `ASM_QT_SDK`, nella cartella `sdk` accanto all'eseguibile o nel Qt della build ([Toolchain.cpp](Toolchain.cpp), verificato da `ToolchainTest`). Senza compilatore un tool C++ viene rifiutato con l'indicazione di scriverlo in Python. I due pacchetti di rilascio, base e completo con MinGW, si creano con `packaging/package_release.py`; un tag `v<versione>` li fa pubblicare dalla CI.

Dopo una modifica al Manager esegui i test di regressione con `py -I tests\replay\run_replay.py`. Rimandano al Manager risposte del modello già scritte tramite un finto server locale, senza chiamare DeepSeek o Anthropic e senza spendere token; i casi `claude_*` usano il provider Claude (`ASM_TEST_CLAUDE_URL`). Come scrivere un nuovo caso è spiegato in [tests/replay/README.md](tests/replay/README.md). Dopo una modifica a [ProcessJob.cpp](ProcessJob.cpp) compila ed esegui anche il target `ProcessJobTest` (`build\ProcessJobTest.exe`), che controlla uno per uno i limiti del Job Object.

Un refactoring che non deve cambiare ciò che il Manager invia ai modelli si verifica così: prima della modifica `py -I tests\replay\run_replay.py --record <cartella A>`, dopo la modifica lo stesso comando con `<cartella B>`, poi un confronto dei file delle due cartelle. `--record` scrive per ogni caso le richieste inviate, con cartelle temporanee, id, orari e alias sostituiti da segnaposti: due esecuzioni della stessa build producono file identici. Dopo una modifica a [ProviderRequest.cpp](ProviderRequest.cpp), [OperationCatalog.cpp](OperationCatalog.cpp) , [PromptContext.cpp](PromptContext.cpp), [PromptHistory.cpp](PromptHistory.cpp) , [CallValidation.cpp](CallValidation.cpp) o [ReadTools.cpp](ReadTools.cpp) compila ed esegui anche il test omonimo (`ProviderRequestTest`, `OperationCatalogTest`, `PromptContextTest`, `PromptHistoryTest`, `CallValidationTest`, `ReadToolsTest`).

I template degli agenti stanno in `templates/` nei sorgenti e vengono copiati in `tamplates/` accanto all'eseguibile: il nome con la "a" è quello letto da [PrivateAgents.cpp](PrivateAgents.cpp), non un refuso da correggere da solo. `TOOL_AGENTI.json` va invece in `templates/` accanto all'eseguibile. `templates/` nei sorgenti è l'unica fonte: CMake sovrascrive sempre le copie nella build e, se un template cambia, riconfigura da solo alla compilazione successiva. Non modificare le copie nella build. Un progetto riceve i template solo quando non ha ancora i suoi file (`PrivateAgents/*.md`, `TOOL_AGENTI.json`), quindi i progetti esistenti mantengono la propria versione. I template sono in inglese, mentre la documentazione è in italiano.

| Punto di ingresso | Da leggere per |
|---|---|
| [main.cpp](main.cpp), [ProjectPanel.h](ProjectPanel.h) | Avvio GUI/API, interfaccia e stato del pannello. |
| [ProjectPanel.cpp](ProjectPanel.cpp), [ProjectOpen.cpp](ProjectOpen.cpp), [Scheduler.cpp](Scheduler.cpp) | Pannello del progetto, apertura e chiusura del progetto, catalogo dei modelli, coda dei task. |
| [AgentDispatch.cpp](AgentDispatch.cpp), [AgentTools.cpp](AgentTools.cpp), [AgentContext.cpp](AgentContext.cpp), [AgentReply.cpp](AgentReply.cpp) | Un turno di agente, in fasi: `dispatch` (controlli e ruolo), `turnModel` (provider, modello, chiave, memoria), `turnTools` (operazioni e alias), `turnContext` (messaggi entro il budget), `turnSend` (richiesta); `handleAgentReply` gestisce la risposta. Le fasi condividono `TurnPlan` ([AgentDispatchShared.h](AgentDispatchShared.h)). |
| [TaskControl.cpp](TaskControl.cpp), [TaskTimeline.cpp](TaskTimeline.cpp) | Passaggi fra agenti, fallimenti e blocchi, review e compilazione dei tool; eventi del task, token e cronologia. |
| [ProviderRequest.cpp](ProviderRequest.cpp), [OperationCatalog.cpp](OperationCatalog.cpp), [PromptContext.cpp](PromptContext.cpp), [PromptHistory.cpp](PromptHistory.cpp), [CallValidation.cpp](CallValidation.cpp), [ReadTools.cpp](ReadTools.cpp) | Richiesta per ogni provider; alias e catalogo delle operazioni offerte a un agente; prompt salvato, budget del contesto, testi aggiunti a un turno e cronologia dei passi; regole sulle chiamate della risposta; regole testuali delle letture. |
| [DecisionModels.cpp](DecisionModels.cpp) | Contratto locale, alternative, osservazione, prefetch e fallback. |
| [LocalTool.cpp](LocalTool.cpp) | Operazioni autorizzate eseguite dal Manager: `localTool` riporta l'esito all'agente (`finish`) e passa ogni operazione al suo gestore. |
| [MemoryTools.cpp](MemoryTools.cpp), [FileTools.cpp](FileTools.cpp), [ToolSubmission.cpp](ToolSubmission.cpp), [ToolExecution.cpp](ToolExecution.cpp) | I gestori: avanzamento, wiki e richiamo; elenco, lettura, scrittura, patch e verifica dei file; catalogo e invio dei sorgenti in revisione; esecuzione dei tool e installazione dei pacchetti. |
| [TaskFiles.cpp](TaskFiles.cpp), [ToolPublishing.cpp](ToolPublishing.cpp) | File del task e formati, pubblicazione e revisioni dei tool. |
| [ProjectDocuments.cpp](ProjectDocuments.cpp), [ApiTasks.cpp](ApiTasks.cpp), [ExperimentChecks.cpp](ExperimentChecks.cpp) | Documenti e avanzamento del progetto; task inviati via API e MCP, verifica e riproducibilità. |
| [WikiResearch.cpp](WikiResearch.cpp), [WebResearch.cpp](WebResearch.cpp) | Ricerca web di AgentWiki: operazioni, download controllato, testo delle pagine, note per argomento. |
| [ProjectWiki.cpp](ProjectWiki.cpp), [DocumentImport.cpp](DocumentImport.cpp), [DocumentOcr.cpp](DocumentOcr.cpp), [import_project_documents.py](templates/import_project_documents.py) | Importazione, OCR, indicizzazione, Wiki e note di origine. |
| [ManagerApi.cpp](ManagerApi.cpp), [ManagerMcpBridge.cpp](ManagerMcpBridge.cpp), [ManagerMcpScope.h](ManagerMcpScope.h) | Confini HTTP e MCP, progetto di collaudo e operazioni esposte. |
| [PrivateAgents.cpp](PrivateAgents.cpp), [Credentials.cpp](Credentials.cpp), [ChatGPTPlus.cpp](ChatGPTPlus.cpp), [LocalSettings.cpp](LocalSettings.cpp) | Markdown, checkpoint, credenziali, accesso ChatGPT e inferenza locale. |
| [WorkflowProgress.cpp](WorkflowProgress.cpp), [LocalChatStream.h](LocalChatStream.h) | Aggiornamenti asincroni della GUI e composizione della risposta locale. |

| Sintomo | Primo controllo |
|---|---|
| Task fermo in coda | Slot disponibili, importazione in corso, stato del progetto e ultimo evento. |
| Task in attesa di Manager | Opzione di pausa e pulsante **Continue** sul task selezionato. |
| Documento invisibile | Cartella e revisione indicizzata, aggiornamento con **Read project documents.**, filtri e permessi del ruolo. |
| Tool assente o rifiutato | Guida pubblicata, revisione approvata, errore di build e impronta della versione. |
| Server decisionale irraggiungibile | **Test decision**, porta, processo avviato e supporto dell'endpoint `/v1/systemone`. |
| Ponte MCP respinto | Manager in ascolto su `127.0.0.1:9090`, progetto test attivo e token dedicato. |
| Task completato con test fallito | Dettaglio in `checks` e confronto con la copia sotto `Artifacts/` del task specifico. |
