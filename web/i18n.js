'use strict';
// Languages of the dashboard: Italian (the text written in index.html and dashboard.js) and English.
// t() takes the Italian text, with {name} placeholders, and returns it in the chosen language; static page text is
// translated by translatePage(), which remembers the Italian original of every text node and attribute it changes.

const EN = {
  // Project reset
  "Reset del progetto": "Project reset",
  "Cancella il lavoro svolto: storico dei task, log,": "Deletes the work done: task history, logs,",
  "(tranne i tool pubblicati),": "(except the published tools),",
  "e il testo dell'OCR. Restano agenti, impostazioni, documenti, tool privati e pubblicati, add-on, task ciclici e la Wiki. Prima viene fatto un backup in": "and the OCR text. Agents, settings, documents, private and published tools, add-ons, recurring tasks and the Wiki stay. A backup goes first to",
  ". Rifiutato se un task è in coda o in corso.": ". Refused while a task is queued or running.",
  "Cancella anche la Wiki": "Also delete the Wiki",
  "Reset del progetto…": "Reset project…",
  "{n} file": "{n} files",
  "Reset del progetto {name}?": "Reset the project {name}?",
  "Vengono cancellati lo storico di {tasks} task (eventi, messaggi, checkpoint, uso dei token, esecuzioni degli add-on), i log del progetto e questi file:": "Deleted: the history of {tasks} tasks (events, messages, checkpoints, token use, add-on runs), the project logs and these files:",
  "Restano: {kept}.": "Kept: {kept}.",
  "Prima viene fatto un backup in {folder}. Il conteggio dei token cloud del progetto riparte da zero.": "A backup goes first to {folder}. The project's cloud token count starts again from zero.",
  "Per confermare scrivi il nome del progetto: {name}": "To confirm, type the project name: {name}",
  "Nome del progetto non corrispondente: reset annullato.": "The project name does not match: reset cancelled.",
  "Reset eseguito. Backup: {path}": "Project reset. Backup: {path}",
  "Non cancellati: {list}": "Not deleted: {list}",
  // Long runs of web add-ons
  "Avviare questa esecuzione?": "Start this run?",
  "La pagina {addon} ha chiesto di aprire un link che non dichiara.": "The {addon} page asked to open a link it does not declare.",
  "Nessun modello e nessun token: il Manager avvia il programma del tool privato, isolato come i tool privati, con i limiti dichiarati in tool.json. Una sola esecuzione alla volta per progetto.": "No model and no tokens: the Manager starts the private tool's program, isolated like private tools, with the limits declared in tool.json. One run at a time per project.",
  "Avvia": "Start",
  "Ferma": "Stop",
  "Richiesta dalla pagina {addon}: {title}.": "Asked by the page {addon}: {title}.",
  "Richiesta dalla pagina {addon}.": "Asked by the page {addon}.",
  "Tool privato": "Private tool",
  "Limiti": "Limits",
  "{p} processi, {m} MB, al massimo {h} ore": "{p} processes, {m} MB, at most {h} hours",
  "Esecuzione avviata: {title}.": "Run started: {title}.",
  "Fermare l'esecuzione in corso?": "Stop the run in progress?",
  // Decision profiles
  "Decisioni": "Decisions",
  "Profili decisionali": "Decision profiles",
  "Ogni profilo dice cosa chiedere al modello decisionale locale con": "Each profile says what to ask the local decision model through",
  ": l'ingresso, la domanda con le risposte possibili e l'uscita. Valgono per i task avviati dopo il salvataggio.": ": the input, the question with its possible answers and the output. They apply to the tasks started after saving.",
  "Duplica": "Duplicate",
  "decide abilitato per": "decide enabled for",
  "Aggiunge o toglie": "Adds or removes",
  "dalla lista dell'agente in": "from the agent's list in",
  ". Un agente lo riceve solo se un profilo lo elenca.": ". An agent receives it only when a profile lists it.",
  "Ingresso": "Input",
  "Id": "Id",
  "Descrizione": "Description",
  "Agenti che possono usarlo": "Agents that may use it",
  "Campi che passa l'agente": "Fields the agent passes",
  "uno per riga, nome: descrizione": "one per line, name: description",
  "Una domanda per ogni nota pubblicata in Wiki/Argomenti il cui titolo corrisponde": "One question per note published in Wiki/Argomenti whose title matches",
  "Filtro sul titolo": "Title filter",
  "espressione regolare, vuoto = tutte": "regular expression, empty = all",
  "Stato inviato al modello": "State sent to the model",
  "segnaposto: {{campo}}, {{file TaskFiles/nome.md}}, {{note.title}}, {{note.path}}, {{note.text}}, {{note.section:Titolo}}": "placeholders: {{field}}, {{file TaskFiles/name.md}}, {{note.title}}, {{note.path}}, {{note.text}}, {{note.section:Heading}}",
  "Domanda": "Question",
  "Risposte possibili": "Possible answers",
  "da 2 a 6, una per riga, nome: descrizione": "2 to 6, one per line, name: description",
  "Uscita": "Output",
  "Mostra la risposta all'agente (altrimenti è solo registrata)": "Show the answer to the agent (otherwise it is only recorded)",
  "Risposte nel punteggio": "Answers in the score",
  "separate da virgola": "comma separated",
  "Punteggio minimo (0–1)": "Minimum score (0–1)",
  "Note elencate al massimo": "Notes listed at most",
  "0 = tutte": "0 = all",
  "Registra in": "Record in",
  "facoltativo": "optional",
  "Salva profili": "Save profiles",
  "Prova": "Test",
  "Prova il profilo com'è scritto qui sopra, anche prima di salvarlo, con il server locale del modello decisionale. Nessun task viene avviato.": "Tests the profile as written above, also before saving it, with the local decision model server. No task is started.",
  "Ingresso di prova": "Sample input",
  "uno per riga, nome: valore": "one per line, name: value",
  "Prova con il modello locale": "Test with the local model",
  "DECISIONI.json non è valido: {error}": "DECISIONI.json is not valid: {error}",
  "(senza id)": "(no id)",
  "una domanda per nota": "one question per note",
  "Nessun profilo: il progetto non ha ancora DECISIONI.json.": "No profiles: the project has no DECISIONI.json yet.",
  "Eliminare il profilo \"{id}\"? Viene tolto da DECISIONI.json quando salvi.": "Delete the profile \"{id}\"? It is removed from DECISIONI.json when you save.",
  "Profili salvati: valgono per i task avviati da adesso.": "Profiles saved: they apply to the tasks started from now.",
  "Chiedo al modello locale…": "Asking the local model…",
  "Prova non riuscita: {error}": "Test failed: {error}",
  // Header, login, project switch
  'Progetto': 'Project', 'Apri': 'Open', '+ Nuovo': '+ New', 'Disconnesso': 'Disconnected',
  'Tema chiaro o scuro': 'Light or dark theme', 'Cambia tema': 'Change theme', 'Esci': 'Sign out',
  'Nome del nuovo progetto': 'New project name', 'es. 15-AnalisiMisure': 'e.g. 15-MeasureAnalysis', 'Crea': 'Create',
  'Annulla': 'Cancel', 'Collega il Manager': 'Connect the Manager', 'Incolla il token che trovi in': 'Paste the token you find in',
  'con il pulsante': 'with the', '. La pagina resta su questo computer e parla solo con il Manager.':
    'button. The page stays on this computer and talks only to the Manager.',
  'Collega': 'Connect', 'Progetto aperto': 'Open project', 'Sezioni': 'Sections', 'Panoramica': 'Overview',
  'Flusso': 'Flow', 'Avanzamento': 'Progress', 'Impostazioni': 'Settings',
  'Lingua': 'Language', 'Passa all\'inglese': 'Switch to Italian',
  // Overview
  'Task in esecuzione': 'Running tasks', 'In coda': 'Queued', 'Completati': 'Completed',
  'Falliti, bloccati o interrotti': 'Failed, blocked or interrupted', 'Crediti e limiti': 'Credits and limits',
  'Token cloud del progetto': 'Project cloud tokens',
  'Token cloud usati rispetto al limite del progetto': 'Cloud tokens used against the project limit',
  'Saldo e consumi dei provider vengono letti dal Manager ogni pochi minuti, quando le chiavi sono configurate.':
    'The Manager reads provider balance and usage every few minutes, when the keys are configured.',
  'Servizi': 'Services', 'Token per agente': 'Tokens by agent', 'Tabella': 'Table', 'Nascondi tabella': 'Hide table',
  'Tutte le richieste del progetto, cloud e locali.': 'All the project\'s requests, cloud and local.',
  'Agente': 'Agent', 'Richieste': 'Requests', 'Token': 'Tokens', 'di cui cloud': 'of which cloud',
  'Token per provider': 'Tokens by provider',
  'Le richieste senza dati di consumo sono indicate a parte.': 'Requests without usage data are listed separately.',
  'Senza dati': 'Without data', 'Task recenti': 'Recent tasks', 'Apri la sezione Task →': 'Open the Tasks section →',
  'su {n} slot disponibili': 'of {n} available slots', '{n} in attesa di approvazione': '{n} waiting for approval',
  'nessuno in attesa di approvazione': 'none waiting for approval', '{n} % dei task terminati': '{n} % of finished tasks',
  'nessun task terminato': 'no finished task', '{n} annullati': '{n} canceled', '{a} di {b}': '{a} of {b}',
  'Restano {n} token prima del limite del progetto.': '{n} tokens left before the project limit.',
  '{n} · nessun limite': '{n} · no limit',
  'Il progetto non ha un limite cumulativo: impostalo nella sezione Impostazioni.':
    'The project has no cumulative limit: set it in the Settings section.',
  'Budget per nuovo task': 'Budget per new task', '{n} token': '{n} tokens',
  'nessun dato ancora disponibile': 'no data available yet',
  'disattivato': 'off', 'solo osservazione': 'observation only', 'consultazione anticipata': 'early consultation',
  'instradamento attivo': 'routing on', 'Modello locale': 'Local model', 'in ascolto sulla porta {n}': 'listening on port {n}',
  'server non avviato': 'server not started', 'caricamento del modello in corso': 'loading the model', 'd1-3B decisionale': 'd1-3B decision model', 'porta {n}': 'port {n}',
  'avviato dal Manager': 'started by the Manager', 'server esterno': 'external server',
  'Import documenti e OCR': 'Document import and OCR', 'in corso': 'in progress', 'fermo': 'idle',
  'Solo modelli locali': 'Local models only', 'attivo: nessuna richiesta cloud': 'on: no cloud requests',
  'Dashboard e API': 'Dashboard and API', 'collegate a questo Manager': 'connected to this Manager',
  'attivo': 'on', 'non attivo': 'off', '{n} richieste': '{n} requests', '{n} senza dati': '{n} without data',
  'Nessuna richiesta registrata.': 'No request recorded.',
  // Tasks
  // Recurring tasks
  'Task ciclici': 'Recurring tasks',
  'Esegue': 'Runs', 'AgentMaster: un task': 'AgentMaster: a task', 'AgentWiki: ricerca web per la Wiki': 'AgentWiki: web research for the Wiki',
  'ricerca web per la Wiki': 'web research for the Wiki',
  'Il Manager avvia da solo ogni task ciclico, a intervalli fissi, finché il progetto resta aperto. Salta un\'esecuzione se la precedente è ancora in coda o in corso; non recupera quelle perse a progetto chiuso.':
    'The Manager starts each recurring task by itself, at fixed intervals, while the project stays open. It skips a run while the previous one is still queued or running, and does not make up runs missed while the project was closed.',
  'Nome': 'Name', 'Ogni': 'Every', 'Unità': 'Unit', 'minuti': 'minutes', 'ore': 'hours', 'giorni': 'days',
  'Prossima esecuzione': 'Next run', 'vuoto = subito': 'empty = now',
  'Budget token per esecuzione': 'Token budget per run', '0 = budget del progetto': '0 = project budget',
  'Salva task ciclico': 'Save recurring task', 'Salva modifiche': 'Save changes', 'Nuovo': 'New',
  'sospeso': 'paused', 'ogni {n}': 'every {n}', 'prossimo {t}': 'next {t}', 'ultimo {t}': 'last {t}',
  'giorno': 'day', '{n} giorni': '{n} days', 'ora': 'hour', '{n} ore': '{n} hours', '{n} min': '{n} min',
  'Esegui ora': 'Run now', 'Modifica': 'Edit', 'Elimina': 'Delete', 'Task ciclico salvato.': 'Recurring task saved.',
  'Eliminare il task ciclico "{name}"? I task già avviati restano.': 'Delete the recurring task "{name}"? Tasks it already started are kept.',
  'Nuovo incarico': 'New assignment', 'Svuota': 'Clear', 'Incarico in Markdown': 'Assignment in Markdown',
  'Risultato richiesto, file di input, vincoli e come verificare che sia fatto.':
    'Required result, input files, constraints and how to check that it is done.',
  'Risposta esatta attesa': 'Expected exact answer', 'facoltativa, per la verifica automatica': 'optional, for the automatic check',
  'Predefinito': 'Default', 'Attivo': 'On', 'Disattivato': 'Off', 'Salva nel Markdown di AgentMaster': 'Save in the AgentMaster Markdown',
  '▶ Esegui': '▶ Run', 'Filtra i task': 'Filter the tasks', 'Tutti': 'All', 'In corso': 'In progress',
  'Con problemi': 'With problems', 'Seleziona o avvia un task': 'Select or start a task', 'Approva e continua': 'Approve and continue',
  'Annulla task': 'Cancel task', '▶ Riprendi task': '▶ Resume task', '↻ Riavvia task': '↻ Restart task',
  'Durata': 'Duration', 'Token usati': 'Tokens used', 'Richieste al modello': 'Model requests', 'Verifica': 'Check',
  'Flusso tra gli agenti': 'Flow between agents',
  'Il cerchio pulsante è l\'agente al lavoro; i punti che si muovono sono le richieste e i risultati che passano dal Manager.':
    'The pulsing circle is the agent at work; the moving dots are the requests and results that pass through the Manager.',
  'Agenti del task e scambi con il Manager': 'Task agents and exchanges with the Manager', 'Fasi del task': 'Task stages',
  'Attività nel tempo': 'Activity over time',
  'Barre: richieste al modello e operazioni del Manager. Passa sopra per i dettagli.':
    'Bars: model requests and Manager operations. Hover for details.',
  'Token cumulati': 'Cumulative tokens', 'Consumi per agente e modello': 'Usage by agent and model', 'Modello': 'Model',
  'Risultato': 'Result', 'Cronologia': 'Event log', 'Filtra la cronologia': 'Filter the event log', 'Tutto': 'All',
  'Strumenti': 'Tools', 'Deleghe': 'Delegations', 'Problemi': 'Problems',
  'browser/API': 'browser/API', 'finestra Manager': 'Manager window', 'Nessun task.': 'No tasks.',
  'Nessun task nel progetto.': 'No tasks in the project.', 'Task': 'Tasks', '({a} di {b})': '({a} of {b})',
  'Sostituire il testo che hai scritto con l\'incarico del task {id}?': 'Replace the text you wrote with the assignment of task {id}?',
  'Il task {id} è un aggiornamento della Wiki: non ha un incarico in Markdown.':
    'Task {id} is a Wiki update: it has no Markdown assignment.',
  'Il task {id} non ha un incarico in Markdown.': 'Task {id} has no Markdown assignment.',
  'Incarico del task {id}{source}. Modificalo se serve e premi Esegui per avviare un nuovo task.':
    'Assignment of task {id}{source}. Edit it if needed and press Run to start a new task.',
  ' (dal Markdown di AgentMaster)': ' (from the AgentMaster Markdown)',
  'Incarico del task {id} non disponibile: {error}': 'Assignment of task {id} not available: {error}',
  'Contesto dell\'agente troppo piccolo': 'Agent context too small',
  '{n} richiami di risultati tagliati: alza il contesto del modello locale': '{n} recalls of cut results: raise the local model context',
  '{n} richiami di risultati tagliati: alza il contesto dell\'agente (ora {c} token) nelle impostazioni degli agenti': '{n} recalls of cut results: raise the agent\'s context (now {c} tokens) in the agent settings',
  'Task completato': 'Task completed', 'Task fallito': 'Task failed', 'Task bloccato': 'Task blocked',
  'Task interrotto': 'Task interrupted', 'Task annullato': 'Task canceled', 'In attesa della tua approvazione': 'Waiting for your approval',
  'Completato': 'Completed', 'Fallito': 'Failed', 'Bloccato': 'Blocked', 'Interrotto': 'Interrupted', 'Annullato': 'Canceled',
  'In esecuzione': 'Running', 'In attesa di approvazione': 'Waiting for approval',
  'Il Manager si è fermato prima della fine. Puoi riprenderlo dall\'ultimo passo salvato oppure riavviarlo da capo.':
    'The Manager stopped before the end. You can resume it from the last saved step or restart it from the beginning.',
  'Il Manager attende la tua approvazione prima di eseguire la prossima operazione. Usa "Approva e continua".':
    'The Manager waits for your approval before running the next operation. Use "Approve and continue".',
  'verifica superata': 'check passed', 'verifica fallita': 'check failed',
  'Aggiornamento Wiki': 'Wiki update', 'Task del Master': 'Master task', 'budget {b} · restano {r}': 'budget {b} · {r} left',
  '✓ Superata': '✓ Passed', '✕ Fallita': '✕ Failed', 'Non verificato': 'Not checked', 'In attesa': 'Waiting',
  'Nessuna richiesta': 'No requests', 'Nessun risultato disponibile.': 'No result available.', 'Il task è in corso.': 'The task is running.',
  'superata': 'passed', 'fallita': 'failed', 'permessi ed esecuzione': 'permissions and execution',
  '{n} agenti · ': '{n} agents · ', '{n} rich. · {t} tok': '{n} req. · {t} tok', 'coinvolto': 'involved',
  '{n} richieste al modello · {t} token': '{n} model requests · {t} tokens', 'nessuna richiesta al modello': 'no model requests',
  'Avvio': 'Start', 'Revisione': 'Review', 'Compilazione': 'Build', 'Esito': 'Outcome',
  'Nessuna attività registrata.': 'No activity recorded.', 'Attività degli agenti nel tempo': 'Agent activity over time',
  'Richiesta al modello': 'Model request', 'Operazione del Manager': 'Manager operation', 'Lettura pagina web': 'Web page read',
  'da {start} per {length}': 'from {start} for {length}', ' (in corso)': ' (running)', '✕ esito negativo': '✕ failed',
  'a {t}': 'at {t}', 'Nessuna risposta del modello con dati di consumo.': 'No model response with usage data.',
  'Token cumulati: {n}': 'Cumulative tokens: {n}', '+{n} token · totale {t}': '+{n} tokens · total {t}', 'Inizio del task': 'Task start',
  '({n} eventi)': '({n} events)', 'Annullare il task {id}?': 'Cancel task {id}?',
  'Riprendere il task {id} dall\'ultimo passo salvato?\nIl passo interrotto viene ripetuto: una richiesta al modello potrebbe essere già stata addebitata.':
    'Resume task {id} from the last saved step?\nThe interrupted step is repeated: a model request may already have been charged.',
  'Questo task non ha un incarico da riavviare.': 'This task has no assignment to restart.',
  'Avviare un nuovo task con lo stesso incarico del task {id}?': 'Start a new task with the same assignment as task {id}?',
  'Scrivi l\'incarico.': 'Write the assignment.', 'Incarico del task {id}, appena avviato.': 'Assignment of task {id}, just started.',
  'Task avviato, ma l\'incarico non è stato salvato nel Markdown di AgentMaster: {error}':
    'Task started, but the assignment was not saved in the AgentMaster Markdown: {error}',
  'tentativo {n}': 'attempt {n}', 'eseguito {a}, non eseguiti: {b}': 'run {a}, not run: {b}', 'esito negativo': 'failed',
  'Errore HTTP {n}': 'HTTP error {n}', 'Connesso · aggiornato {t}': 'Connected · updated {t}',
  'Aggiornamento sospeso · {error}': 'Updates paused · {error}', 'Nessun progetto aperto': 'No project open',
  'Tema scuro': 'Dark theme', 'Tema del sistema': 'System theme',
  // Phases
  'In attesa del modello': 'Waiting for the model', 'Elaborazione della risposta': 'Processing the response', 'Delega': 'Delegation',
  'Esecuzione di uno strumento': 'Running a tool', 'Elaborazione del risultato': 'Processing the result',
  'Lettura di un documento': 'Reading a document', 'Scelta del modello locale': 'Local model choice', 'Annullamento': 'Canceling',
  // Events
  'Task in coda': 'Task queued', 'Avvio del task': 'Task started', 'Ripresa del task': 'Task resumed',
  'Risposta del modello': 'Model response', 'Operazione avviata': 'Operation started', 'Operazione conclusa': 'Operation finished',
  'Letture raggruppate': 'Grouped reads', 'Uscita con codice diverso da 0': 'Exit with a non-zero code',
  'Rilettura dello stesso file': 'Same file read again', 'Input del tool': 'Tool input', 'Versione del tool usata': 'Tool version used',
  'Input dell\'esecuzione': 'Run input', 'Wiki in coda': 'Wiki queued', 'Comandi non eseguiti': 'Commands not run',
  'Delega fallita': 'Delegation failed', 'Risultato inoltrato': 'Result forwarded', 'Tentativo del Master': 'Master attempt',
  'Revisione richiesta': 'Review requested', 'Revisione approvata': 'Review approved', 'Correzioni richieste': 'Corrections requested',
  'Revisione saltata': 'Review skipped', 'Compilazione avviata': 'Build started', 'Compilazione conclusa': 'Build finished',
  'Errori di compilazione al Coder': 'Build errors sent to the Coder', 'File creato': 'File created', 'File sostituito': 'File replaced',
  'Errore di sintassi Python': 'Python syntax error', 'Piano accettato': 'Plan accepted', 'Piano rivisto': 'Plan revised',
  'Passo completato': 'Step completed', 'Controllo del passo non superato': 'Step check failed',
  'Operazione rinviata (modalità Step)': 'Operation deferred (Step mode)',
  'Revisioni esaurite, il task continua': 'Reviews exhausted, the task continues',
  'Modifica rifiutata: file di un task precedente': 'Edit refused: file of an earlier task',
  'Chiamata respinta, il Master la corregge': 'Call rejected, the Master corrects it',
  'Troppe sole letture, incarico restituito al Master': 'Too many reads only, assignment returned to the Master',
  'Flusso richiesto a FlowChartAgent': 'Flow requested from FlowChartAgent',
  'Flusso respinto, FlowChartAgent lo corregge': 'Flow refused, FlowChartAgent corrects it', 'Flusso creato': 'Flow created',
  'Flusso caricato': 'Flow loaded', 'Esecuzione del flusso': 'Flow running', 'Flusso completato': 'Flow completed',
  'Nodo aperto': 'Node opened', 'Nodo chiuso': 'Node closed', 'Clausole del nodo non superate': 'Node clauses not met',
  'Nodo bloccato': 'Node blocked', 'Nodo riaperto dalla revisione': 'Node reopened by the review',
  'Operazione rinviata (modalità Flusso)': 'Operation deferred (Flow mode)', 'Revisione del flusso richiesta': 'Flow revision requested',
  'Flusso rivisto': 'Flow revised', 'Il flusso attende l\'approvazione': 'The flow waits for approval',
  'Flusso approvato dall\'utente': 'Flow approved by the user', 'Il nodo attende l\'utente': 'The node waits for the user',
  'Documento letto': 'Document read', 'Chiusura richiesta dal Master': 'Completion requested by the Master',
  'Annullamento richiesto': 'Cancellation requested', 'Task terminato': 'Task finished', 'Approvato': 'Approved',
  'Scelta di d1-3B': 'd1-3B choice', 'Consultazione anticipata': 'Early consultation', 'Nota Wiki scelta da d1-3B': 'Wiki note chosen by d1-3B',
  'Pagina web letta': 'Web page read', 'Avanzamento aggiornato': 'Progress updated',
  // Flow tab
  'Nessun flusso nel progetto': 'No flow in the project', 'Nodi chiusi': 'Closed nodes', 'Token dei task del flusso': 'Tokens of the flow\'s tasks',
  'Modifica JSON': 'Edit JSON', 'Chiedi revisione': 'Request revision', 'Approva flusso': 'Approve flow',
  'Continua il flusso': 'Continue the flow', 'Chiedi una revisione a FlowChartAgent': 'Ask FlowChartAgent for a revision',
  'La richiesta parte all\'avvio del prossimo task del flusso, prima di ogni altro nodo. I nodi chiusi restano chiusi, salvo quelli che FlowChartAgent riapre.':
    'The request is sent when the next flow task starts, before any other node. Closed nodes stay closed, except those FlowChartAgent reopens.',
  'Che cosa va cambiato': 'What should change', 'Salva la richiesta': 'Save the request', 'Modifica il flusso': 'Edit the flow',
  'Il Manager lo controlla come una revisione: diventa la revisione successiva, già approvata. I nodi chiusi mantengono id, tipo e uscite, salvo quelli elencati in':
    'The Manager checks it as a revision: it becomes the next revision, already approved. Closed nodes keep their id, type and outputs, except those listed in',
  'Definizione JSON': 'JSON definition', 'Salva la revisione': 'Save the revision', 'Nodi': 'Nodes', 'Nodo': 'Node', 'Stato': 'State',
  'Tentativi': 'Attempts', 'Esecutore': 'Executor',
  'Aperto: riprende con il prossimo task': 'Open: resumes with the next task', 'Chiuso': 'Closed', 'Da ritentare': 'To retry',
  'Bloccato: il flusso va rivisto': 'Blocked: the flow needs a revision', 'Attende la tua risposta': 'Waits for your answer',
  'Risposta data: vale con il prossimo task': 'Answered: applies with the next task',
  'Lavoro': 'Work', 'Per ogni': 'For each', 'Fine': 'End', 'Utente': 'User',
  'almeno {n}': 'at least {n}', 'al massimo {n}': 'at most {n}', '{v} esiste': '{v} exists',
  '{file}: {range} caratteri{title}': '{file}: {range} characters{title}', ' senza titolo': ' without the title',
  '{file} contiene «{text}»': '{file} contains «{text}»', '{file} non contiene «{text}»': '{file} does not contain «{text}»',
  'file {glob}: {count}': 'files {glob}: {count}', 'esattamente {n}': 'exactly {n}', '{tool} termina con codice {code}': '{tool} ends with code {code}',
  '{tool} stampa «{text}»': '{tool} prints «{text}»', 'risposta finale esattamente «{v}»': 'final answer exactly «{v}»',
  'revisione dell\'Inspector: {criteria}{score}': 'Inspector review: {criteria}{score}', ' (almeno {n})': ' (at least {n})',
  'approvazione dell\'utente: {v}': 'user approval: {v}',
  'Il primo task in modalità Flusso chiede a FlowChartAgent di scrivere il flusso dall\'incarico.':
    'The first task in Flow mode asks FlowChartAgent to write the flow from the assignment.',
  'Attiva la modalità Flusso nelle Impostazioni: il primo task chiederà a FlowChartAgent di scrivere il flusso.':
    'Turn on Flow mode in Settings: the first task will ask FlowChartAgent to write the flow.',
  'scritta da te': 'written by you', 'scritta da {who}': 'written by {who}', 'già presente nel progetto': 'already in the project',
  'Revisione {n} · {author}{when}': 'Revision {n} · {author}{when}', 'Flusso del progetto': 'Project flow', '{n} task': '{n} tasks',
  'Il flusso non è valido: {issue}. Correggilo con Modifica JSON o chiedi una revisione.':
    'The flow is not valid: {issue}. Fix it with Edit JSON or request a revision.',
  'Il flusso attende la tua approvazione: controlla i nodi, poi approvalo o chiedi una revisione. Dopo l\'approvazione, continua il flusso.':
    'The flow waits for your approval: check the nodes, then approve it or request a revision. After the approval, continue the flow.',
  'Il nodo «{node}» attende la tua risposta: {question}': 'Node «{node}» waits for your answer: {question}',
  'Risposta registrata: il flusso la usa con il prossimo task. Avvialo con «Continua il flusso».':
    'Answer recorded: the flow uses it with the next task. Start it with «Continue the flow».',
  'Flusso approvato: parte con il prossimo task. Avvialo con «Continua il flusso».':
    'Flow approved: it runs with the next task. Start it with «Continue the flow».',
  'Revisione chiesta: «{reason}». FlowChartAgent la scrive all\'avvio del prossimo task.':
    'Revision requested: «{reason}». FlowChartAgent writes it when the next task starts.',
  'Un task sta eseguendo il progetto.': 'A task is running the project.', 'Flusso completato.': 'Flow completed.',
  'Un nodo è bloccato: il prossimo task chiede a FlowChartAgent di rivedere il flusso.':
    'A node is blocked: the next task asks FlowChartAgent to revise the flow.',
  'Il flusso è fermo: riprende dal primo nodo aperto con il prossimo task.': 'The flow is stopped: it resumes from the first open node with the next task.',
  '▌ colore della barra: esecutore': '▌ bar color: executor', '⤺ tratteggio: si torna indietro se la revisione non passa':
    '⤺ dashed: goes back if the review does not pass',
  'Grafo del flusso': 'Flow graph', '{title} · {n} ripetizioni{seq}': '{title} · {n} repetitions{seq}', ' in sequenza': ' in sequence',
  'Scegli un nodo nel grafo.': 'Choose a node in the graph.', ' · tentativi {a} di {b}': ' · attempts {a} of {b}',
  'Revisione affidata a te': 'Review assigned to you', 'Approvazione richiesta': 'Approval requested',
  'Commento (obbligatorio se non approvi)': 'Comment (required if you do not approve)', 'Commento per il nodo {node}': 'Comment for node {node}',
  'Approva': 'Approve', 'Non approvare': 'Do not approve', 'Scrivi che cosa va corretto.': 'Write what should be corrected.',
  'Risposta registrata: {answer}{comment}. Vale con il prossimo task del flusso.':
    'Answer recorded: {answer}{comment}. It applies with the next flow task.',
  'approvato': 'approved', 'non approvato': 'not approved', 'Tipo': 'Type', ' · ripetizione {n} di {m}': ' · repetition {n} of {m}',
  'Criteri': 'Criteria', 'Obiettivo': 'Goal', 'Note': 'Notes', 'Ingressi': 'Inputs', 'Uscite': 'Outputs', 'Clausole di fine': 'End clauses',
  'Se non passa': 'If it does not pass', 'si torna a {node}': 'goes back to {node}', 'Riassunto': 'Summary', 'File scritti': 'Files written',
  'Ultimo aggiornamento': 'Last update', 'Approvare la revisione {n} del flusso? Il prossimo task la esegue.':
    'Approve revision {n} of the flow? The next task runs it.',
  'Il flusso non ha un incarico registrato: avvia un task dalla scheda Task con l\'incarico del progetto.':
    'The flow has no recorded assignment: start a task from the Tasks tab with the project assignment.',
  'Avviare un nuovo task con l\'incarico del flusso? Riprende dal primo nodo aperto.':
    'Start a new task with the flow\'s assignment? It resumes from the first open node.',
  'JSON non valido: {error}': 'Invalid JSON: {error}',
  'Revisione {n} salvata{kept}. Il prossimo task la esegue.': 'Revision {n} saved{kept}. The next task runs it.',
  ', nodi chiusi mantenuti: {nodes}': ', closed nodes kept: {nodes}',
  // Progress tab
  'Stato attuale del progetto': 'Current project state', 'Scritto dal Master in': 'Written by the Master in',
  '. Se un task non si conclude, il Manager ripristina lo stato precedente.': '. If a task does not finish, the Manager restores the previous state.',
  'Aggiornamenti': 'Updates', 'Cerca negli aggiornamenti': 'Search the updates', 'Nessuno stato registrato.': 'No state recorded.',
  'Nessun aggiornamento.': 'No updates.',
  // Settings tab
  'Opzioni dei nuovi task': 'Options for new tasks',
  'Valgono per i task avviati da adesso. Sono le stesse impostazioni della finestra del Manager.':
    'They apply to tasks started from now on. They are the same settings as in the Manager window.',
  'AgentCoder attivo': 'AgentCoder enabled', 'Revisione con AgentInspector': 'Review by AgentInspector',
  'Chiedi approvazione prima di ogni operazione': 'Ask for approval before each operation',
  'Riassunto della storia (CondenserAgent)': 'History summary (CondenserAgent)', 'Memoria in Markdown': 'Markdown memory',
  'Modalità Flusso (FlowChartAgent)': 'Flow mode (FlowChartAgent)', 'Approva il flusso prima che parta': 'Approve the flow before it runs',
  'Budget token per task': 'Token budget per task', 'Task in parallelo': 'Parallel tasks', 'Tentativi del Master': 'Master attempts',
  'Revisioni respinte ammesse': 'Rejected reviews allowed', 'Approva punteggi sopra': 'Approve scores above', 'Salva opzioni': 'Save options',
  'Profilo agente': 'Agent profile', 'Ragionamento': 'Reasoning', 'Token massimi in uscita': 'Maximum output tokens',
  'Contesto preparato per ogni richiesta cloud: istruzioni, incarico, ultimo risultato e cronologia. Il valore predefinito 16.384 tiene le richieste piccole; alzalo per testi lunghi.':
    'Context prepared for each cloud request: instructions, assignment, latest result and history. The default 16,384 keeps requests small; raise it for long texts.',
  'Token di contesto cloud': 'Cloud context tokens', 'Salva agente': 'Save agent', 'Chiavi API': 'API keys', 'Nuova chiave': 'New key',
  'Salva chiave': 'Save key', 'Limite token cloud del progetto': 'Project cloud token limit',
  'Limite cumulativo (0 = nessun limite)': 'Cumulative limit (0 = no limit)', 'Salva limite': 'Save limit',
  'Documenti del progetto': 'Project documents', 'Aggiorna l\'indice dei file in': 'Update the index of the files in',
  'usato dagli agenti. Conversione di PDF e Word, OCR e aggiornamento della Wiki si avviano dalla finestra del Manager.':
    'used by the agents. PDF and Word conversion, OCR and Wiki updates start from the Manager window.',
  'Aggiorna indice documenti': 'Update document index', 'Token cloud già usati: {n}': 'Cloud tokens already used: {n}',
  'Come Master': 'Same as Master', 'chiave salvata': 'key saved', 'nessuna chiave salvata': 'no key saved',
  'Il progetto è cambiato: riapri la sezione Impostazioni.': 'The project changed: open the Settings section again.',
  'Opzioni salvate: valgono per i prossimi task.': 'Options saved: they apply to the next tasks.',
  'Profilo agente salvato.': 'Agent profile saved.', 'Chiave salvata in modo cifrato nel progetto.': 'Key saved, encrypted, in the project.',
  'Limite del progetto salvato.': 'Project limit saved.', 'Indice aggiornato.': 'Index updated.',
  'Scegli un progetto dal menu.': 'Choose a project from the menu.'
};

const LANGS = {it: 'it-IT', en: 'en-GB'};
let LANG = localStorage.getItem('asm-lang') || ((navigator.language || 'it').toLowerCase().startsWith('it') ? 'it' : 'en');
if (!LANGS[LANG]) LANG = 'it';
const locale = () => LANGS[LANG];

function t(text, params) {
  let result = LANG === 'en' && Object.hasOwn(EN, text) ? EN[text] : text;
  if (params) result = result.replace(/\{(\w+)\}/g, (all, key) => Object.hasOwn(params, key) ? String(params[key]) : all);
  return result;
}

// Static text of the page: every text node and translatable attribute keeps its Italian original, so the page can
// switch language any number of times.
const ORIGINAL_TEXT = new Map(), ORIGINAL_ATTRS = new Map();
const ATTRS = ['title', 'placeholder', 'aria-label'];
function collectPage(root) {
  const walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT);
  for (let node = walker.nextNode(); node; node = walker.nextNode()) {
    if (node.parentElement?.closest('script,style,[data-i18n-skip]')) continue;
    const text = node.nodeValue.trim();
    if (text && Object.hasOwn(EN, text)) ORIGINAL_TEXT.set(node, node.nodeValue);
  }
  for (const element of root.querySelectorAll('*'))
    for (const attr of ATTRS) {
      const value = element.getAttribute(attr);
      if (value && Object.hasOwn(EN, value)) ORIGINAL_ATTRS.set(element, {...ORIGINAL_ATTRS.get(element), [attr]: value});
    }
}
function translatePage() {
  for (const [node, original] of ORIGINAL_TEXT) {
    const text = original.trim(), lead = original.slice(0, original.indexOf(text)), tail = original.slice(original.indexOf(text) + text.length);
    node.nodeValue = lead + t(text) + tail;
  }
  for (const [element, attrs] of ORIGINAL_ATTRS) for (const [attr, value] of Object.entries(attrs)) element.setAttribute(attr, t(value));
  document.documentElement.lang = LANG;
  const button = document.getElementById('lang');
  if (button) {
    button.textContent = LANG === 'it' ? 'English' : 'Italiano';
    button.title = LANG === 'it' ? 'Passa all\'inglese' : 'Switch to Italian';
    button.setAttribute('aria-label', button.title);
  }
}
collectPage(document.body);
translatePage();
