# Flusso di progetto e FlowChartAgent: documento di progetto

Stato: proposta, da approvare prima dell'implementazione. Data: 11 dicembre 2026.

## 1. Perché

Le run del progetto 16 (romanzo di cinque capitoli) mostrano il limite della modalità Step: il Master scrive il piano, lo esegue e dichiara chiusi i passi, portandosi dietro la cronologia di tutto il task.

| Run | Esito | Token | Dove si è perso |
|---|---|---|---|
| 16s | completata dopo una ripresa | 1,03 M | nomi numerati, script di conteggio |
| 16c | fallita al passo 6 di 8 | 612 k | una `complete_step` senza riassunto chiude il task |
| 16d | bloccata sul budget | 1,96 M | il Coder rilegge i capitoli in ciclo |
| 16e | completata | 813 k | 760 k del Master, ~11.500 token in ingresso a chiamata |

L'obiettivo è separare tre responsabilità che oggi stanno tutte nel Master:

- **pianificare**: FlowChartAgent scrive il flusso di lavoro del progetto;
- **dirigere**: il Manager esegue il flusso in modo deterministico e verifica le clausole di fine;
- **eseguire**: ogni nodo va a un esecutore con un contesto fresco e limitato a quel nodo.

Il flusso è disegnato nella pagina Web e vale per qualsiasi compito lungo: un libro, un filmato, un progetto software.

## 2. Decisioni

| # | Decisione | Stato |
|---|---|---|
| D1 | Il flusso appartiene al **progetto**, non al task: un compito lungo può durare molti task e molte sessioni. | deciso |
| D2 | **FlowChartAgent** sostituisce ToolAgent; il ruolo ne prende profilo, colore e posto nelle opzioni. | deciso |
| D3 | La **modalità Flusso** sostituisce la modalità Step. | deciso |
| D4 | Il flusso è un grafo orientato **senza cicli**; i ritentativi sono limitati e appartengono al nodo, non al grafo. | proposto |
| D5 | Approvazione del flusso prima dell'esecuzione: **opzione, attiva di default**. | proposto |
| D6 | L'esecutore è scelto per nodo; di default i nodi di testo vanno al Master, i tool al Coder. | proposto |
| D7 | Grafo disegnato in **SVG generato dalla dashboard**, senza librerie esterne. | proposto |

## 3. Ruoli

| Ruolo | Nel flusso |
|---|---|
| **FlowChartAgent** | Legge l'incarico e scrive il flusso in JSON. Lo rivede quando un nodo si blocca. Non esegue nodi e non vede i file prodotti, solo i riassunti. |
| **Manager** | Valida il flusso, sceglie il prossimo nodo, prepara il contesto, controlla le clausole, ritenta, chiede revisioni, registra lo stato. Nessuna decisione presa da un modello. |
| **AgentMaster** | Esegue i nodi di lavoro che richiedono giudizio o scrittura. Non decide più quando un passo è chiuso. |
| **AgentCoder** | Esegue i nodi che producono un tool, con il percorso di revisione attuale. |
| **AgentWorker** | Esegue nodi delimitati, quando il flusso lo indica. |
| **AgentInspector** | Valuta le clausole qualitative (`revisione`) con punteggio e soglia. |
| **Utente** | Approva il flusso, lo corregge, risponde alle clausole `approvazione`. |

## 4. Dove vive il flusso

```
<progetto>/
  Flusso/
    flusso.json            definizione corrente (leggibile e modificabile)
    revisioni/
      flusso_r1.json       definizioni precedenti, mai modificate
      flusso_r2.json
  AgentSwarmManager.sqlite
    flow_state             stato dei nodi (una riga per nodo espanso)
    flow_revisions         motivo, autore e data di ogni revisione
```

- La **definizione** sta in un file: si legge, si versiona, si può correggere a mano o dalla pagina Web.
- Lo **stato** sta nel database: si aggiorna in modo atomico ed è il punto di ripresa dopo un'interruzione.
- Un progetto ha **un solo flusso attivo**. Un nuovo incarico che cambia l'obiettivo genera una revisione, non un secondo flusso.

### File prodotti dal flusso

Oggi un file scritto da un task precedente non si sovrascrive: il nuovo task ne salva una versione numerata (`capitolo_01_1.md`). Con un flusso che attraversa più task questa regola romperebbe i nomi.

Regola nuova: **gli output dichiarati da un nodo appartengono al flusso**. Il nodo che li dichiara li scrive e li riscrive col nome canonico, in qualsiasi task. Gli altri file seguono la regola attuale.

## 5. Schema del flusso

### 5.1 Struttura

```json
{
  "schema": 1,
  "title": "La custode di Capo Bianco",
  "goal": "Romanzo breve di cinque capitoli, consegnato in Markdown e HTML.",
  "revision": 1,
  "nodes": [ ... ],
  "reopen": [ ... ]
}
```

`title` ha al massimo 120 caratteri e `goal` al massimo 1.000. `reopen` compare solo in una revisione (regola R2). Qualsiasi altro campo è un errore: così un refuso del modello non passa inosservato.

### 5.2 Campi comuni dei nodi

| Campo | Obbligatorio | Significato |
|---|---|---|
| `id` | sì | Identificativo stabile, `[a-z0-9_]{1,40}`, unico nel flusso. |
| `type` | sì | `lavoro`, `per_ogni`, `revisione`, `fine`. |
| `title` | sì | Etichetta breve per il grafo, al massimo 60 caratteri. |
| `after` | no | Nodi che devono essere chiusi prima. Assente = nessuna dipendenza. |
| `done` | sì, tranne `per_ogni` | Clausole di fine (sezione 6). Tutte devono passare. |
| `max_attempts` | no | Tentativi del nodo, da 1 a 5. Default 3. |

### 5.3 Tipi di nodo

**`lavoro`**: un compito da svolgere.

| Campo | Significato |
|---|---|
| `goal` | Cosa produrre, in al massimo 600 caratteri. |
| `executor` | `AgentMaster`, `AgentCoder` o `AgentWorker`. |
| `inputs` | File da leggere. Devono esistere o essere output di un nodo precedente. |
| `outputs` | File da produrre. Ogni file è output di un solo nodo. |
| `notes` | Indicazioni per l'esecutore: stile, vincoli, formato. |

**`per_ogni`**: ripete un nodo modello su una lista.

| Campo | Significato |
|---|---|
| `items` | Lista di valori (`[1,2,3,4,5]`, `["intro","demo","chiusura"]`) oppure `{"from":1,"to":12}`. Al massimo 50 elementi. |
| `sequential` | `true`: ogni ripetizione dipende dalla precedente (i capitoli). `false`: indipendenti. |
| `node` | Il nodo modello, di tipo `lavoro`, senza `id` né `after`. Nei suoi testi `{item}` diventa il valore corrente, `{n}` la posizione da 1, `{n:02}` la posizione su due cifre (fino a `{n:09}`). |

Il Manager espande il nodo in figli con id `capitoli.1` … `capitoli.5`. Con `sequential` (default `true`) ogni figlio dipende dal precedente e il primo dipende dall'`after` del gruppo; altrimenti tutti dipendono dall'`after` del gruppo. Il nodo `per_ogni` è chiuso quando tutti i figli sono chiusi. Il modello viene validato come la sua prima ripetizione, perché `capitolo_{n:02}.md` non è un nome di file valido e `capitolo_01.md` sì.

**`revisione`**: un giudizio su file già prodotti, senza scriverne di nuovi.

| Campo | Significato |
|---|---|
| `files` | File da valutare. |
| `criteria` | Cosa valutare, in al massimo 600 caratteri. |
| `reviewer` | `AgentInspector` oppure `utente`. |
| `on_fail` | Id del nodo da riaprire se il giudizio non passa. Deve essere un nodo precedente; il ritorno conta come tentativo di quel nodo. |

**`fine`**: la clausola di fine dell'intero compito. Unico, senza nodi dopo. Quando passa, il flusso è concluso.

## 6. Clausole di fine

Le clausole **deterministiche** le esegue il Manager; le **qualitative** le delega a un revisore e applicano solo il suo verdetto.

| Clausola | Tipo | Esempio |
|---|---|---|
| `exists` | det. | `{"exists": "scheda_storia.md"}` |
| `chars` | det. | `{"chars": {"file": "capitolo_{n:02}.md", "min": 3500, "max": 4000, "exclude_title": true}}` |
| `contains` / `not_contains` | det. | `{"contains": {"file": "romanzo.md", "text": "# Capitolo 5"}}` |
| `count` | det. | `{"count": {"glob": "capitolo_*.md", "equals": 5}}` |
| `tool_exit` | det. | `{"tool_exit": {"tool": "assembla.py", "code": 0}}` |
| `output_contains` | det. | `{"output_contains": {"tool": "assembla.py", "text": "TOTALE="}}` |
| `summary_equals` | det. | `{"summary_equals": "CAPITOLI=5"}`, solo nel nodo `fine` |
| `review` | qual. | `{"review": {"criteria": "Coerente con la scheda", "min_score": 70}}` |
| `approval` | umana | `{"approval": "Il montaggio è accettabile?"}` |

I conteggi dei caratteri usano la stessa regola di oggi (`AgentContents::characters` e `withoutTitle`). Una clausola fallita restituisce all'esecutore un messaggio con il valore misurato, per esempio "capitolo_03.md: 4.212 caratteri senza titolo, ammessi 3.500–4.000".

## 7. Validazione

Il Manager rifiuta un flusso che non rispetta queste regole e lo rimanda a FlowChartAgent con l'elenco degli errori. Dopo 3 rifiuti il task si blocca.

| Codice | Regola |
|---|---|
| V1 | JSON valido, `schema` = 1, campi obbligatori presenti, tipi corretti. |
| V2 | Id unici; ogni `after` e ogni `on_fail` punta a un nodo esistente. |
| V3 | Nessun ciclo negli archi `after`. |
| V4 | `on_fail` punta solo a un nodo che precede la revisione. |
| V5 | Ogni `input` esiste già nel progetto oppure è output di un nodo da cui il nodo dipende, direttamente o no. |
| V6 | Ogni output è dichiarato da un solo nodo. |
| V7 | Esattamente un nodo `fine`, raggiungibile da tutti gli altri nodi. |
| V8 | Ogni `lavoro` ha almeno una clausola deterministica sui propri output. |
| V9 | Limiti: al massimo 60 nodi dopo l'espansione, 50 ripetizioni per `per_ogni`, 5 tentativi per nodo. |
| V10 | Il nodo `lavoro` con un esecutore non abilitato nel progetto (per esempio il Coder spento) è un errore. |
| V11 | Un file sorgente (`.py`, `.cpp`, `.c`, `.h`…) non è un output di un nodo né il file di una clausola: il Coder lo invia in revisione e il Manager pubblica il tool approvato, che non è un file del task. Il tool si verifica con `tool_exit` o `output_contains`, i file che scrive con `exists`, `chars` o `contains`. Aggiunta dopo la run 16f. |

In una revisione vale in più:

| Codice | Regola |
|---|---|
| R1 | I nodi chiusi restano con lo stesso id, lo stesso tipo e gli stessi output. |
| R2 | Un nodo chiuso si può riaprire o modificare solo dichiarandolo in `reopen` (`[{"node": id, "reason": testo}]`), con un motivo di al massimo 300 caratteri. |
| R3 | La revisione è numerata `revision` del flusso precedente + 1; il primo flusso di un progetto ha `revision` 1 e nessun `reopen`. |

Implementazione: `FlowSpec.cpp`, verificata da `tests/flow/FlowSpecTest.cpp` (vedi `tests/flow/README.md`). Se un `per_ogni` è malformato, i controlli sul grafo non vengono eseguiti, perché i riferimenti al gruppo darebbero errori fuorvianti.

## 8. Esecuzione

### 8.1 Stati di un nodo

```
in_attesa ──(dipendenze chiuse)──> pronto ──> in_corso ──> verifica ──┬─> chiuso
                                                ^                     │
                                                └──(clausola fallita, tentativi rimasti)
                                                                      └─> bloccato
```

- `bloccato`: tentativi esauriti. Il Manager chiede una revisione a FlowChartAgent; dopo 3 revisioni per lo stesso nodo il flusso si ferma e attende l'utente.
- `in_attesa_utente`: una clausola `approval`, o un `review` con `reviewer: utente`, aspetta una risposta dalla pagina Web.

### 8.2 Un task in modalità Flusso

1. Se il progetto non ha un flusso, il Manager chiama FlowChartAgent con l'incarico, il catalogo dei tool e l'elenco dei file.
2. Il Manager valida il flusso. Con l'approvazione attiva, il task si ferma in `in_attesa_utente` finché l'utente non lo approva.
3. Il Manager sceglie il primo nodo `pronto` in ordine topologico (uno alla volta nella prima versione).
4. Prepara il contesto dell'esecutore:
   - obiettivo del progetto e titolo del flusso;
   - il nodo: obiettivo, note, ingressi, uscite, clausole di fine;
   - i riassunti dei nodi chiusi da cui dipende, al massimo 400 caratteri ciascuno;
   - se è un nuovo tentativo, l'esito delle clausole fallite.

   Nessuna cronologia di altri nodi.
5. L'esecutore lavora con le operazioni consuete e chiude con **`node_done {summary}`**. Questa operazione sostituisce `complete_step` e `finish_task`.
6. Il Manager controlla le clausole. Se passano chiude il nodo; altrimenti ritenta o lo blocca.
7. Il task termina quando:
   - il nodo `fine` passa, e il flusso è concluso;
   - il budget del task è esaurito;
   - il flusso aspetta l'utente o è bloccato.

   Il task successivo riprende dal primo nodo aperto.

### 8.3 Eventi

`flow.created`, `flow.invalid`, `flow.approved`, `flow.revised`, `node.started`, `node.check_failed`, `node.closed`, `node.blocked`, `node.reopened` (da un `on_fail`), `node.waiting_user`, `flow.completed`. Ogni evento di nodo porta `node`, `attempt`, `executor` e i token spesi.

## 9. Pagina Web

**Vista Flusso**, una nuova scheda della dashboard per il progetto selezionato:

- **Grafo a livelli in SVG.**
  - Un nodo per riquadro, frecce per `after`, archi tratteggiati per `on_fail`.
  - I figli di un `per_ogni` stanno in una riga raggruppata, che si può comprimere.
- **Stato per nodo**, con colore, icona ed etichetta (mai solo il colore):
  - in attesa: grigio;
  - in corso: accento, animato;
  - chiuso: verde ✓;
  - fallito: arancione ↻ con il numero del tentativo;
  - bloccato: rosso ⛔;
  - in attesa dell'utente: giallo ✋.
- **Pannello del nodo**, al clic: obiettivo, esecutore, ingressi e uscite (con link ai file), clausole con l'ultimo esito, tentativi, riassunto, token.
- **Barra in alto**:
  - avanzamento ("6 di 9 nodi chiusi");
  - token totali e per nodo;
  - pulsanti *Approva flusso*, *Chiedi revisione* e *Modifica JSON*.
- **Aggiornamento in tempo reale** dagli eventi `node.*`, come oggi per la cronologia del task.

**API** (stessa autenticazione della dashboard):

| Metodo | Percorso | Uso |
|---|---|---|
| GET | `/api/v1/web/flow?project=` | Definizione corrente + stato dei nodi |
| GET | `/api/v1/web/flow/revisions?project=` | Elenco delle revisioni |
| POST | `/api/v1/web/flow/approve` | Approva la definizione corrente (`{project, revision}`) |
| POST | `/api/v1/web/flow/revise` | Chiede a FlowChartAgent una revisione al prossimo task (`{project, reason}`) |
| PUT | `/api/v1/web/flow` | Sostituisce la definizione (validata come una revisione); 409 con un task attivo, 422 con i codici se non è valida |
| POST | `/api/v1/web/flow/nodes/<id>/answer` | Risponde a una clausola `approval` o a una revisione dell'utente (`{project, approved, comment}`) |

Un'anteprima statica del grafo, con il flusso del progetto 16, è in [flusso_anteprima.html](flusso_anteprima.html).

## 10. Esempio: il romanzo del progetto 16

```json
{
  "schema": 1,
  "title": "La custode di Capo Bianco",
  "goal": "Romanzo breve di cinque capitoli in italiano, consegnato in romanzo.md e romanzo.html.",
  "revision": 1,
  "nodes": [
    {"id": "scheda", "type": "lavoro", "title": "Scheda della storia", "executor": "AgentMaster",
     "goal": "Trama, personaggi, luoghi e piano dei cinque capitoli.",
     "outputs": ["scheda_storia.md"],
     "done": [{"chars": {"file": "scheda_storia.md", "min": 1200, "max": 4500}}]},
    {"id": "capitoli", "type": "per_ogni", "title": "Capitoli", "after": ["scheda"],
     "items": {"from": 1, "to": 5}, "sequential": true,
     "node": {"type": "lavoro", "title": "Capitolo {n}", "executor": "AgentMaster",
              "goal": "Scrivi il capitolo {n} seguendo il piano della scheda.",
              "inputs": ["scheda_storia.md"], "outputs": ["capitolo_{n:02}.md"],
              "notes": "Titolo '# Capitolo {n} — ...', terza persona, passato remoto, con dialoghi.",
              "done": [{"chars": {"file": "capitolo_{n:02}.md", "min": 3500, "max": 4000, "exclude_title": true}}]}},
    {"id": "coerenza", "type": "revisione", "title": "Coerenza della storia", "after": ["capitoli"],
     "files": ["scheda_storia.md", "capitolo_01.md", "capitolo_02.md", "capitolo_03.md", "capitolo_04.md", "capitolo_05.md"],
     "criteria": "Personaggi, luoghi e fatti coerenti con la scheda; il finale chiude la trama.",
     "reviewer": "AgentInspector", "on_fail": "capitoli",
     "done": [{"review": {"criteria": "Coerenza", "min_score": 70}}]},
    {"id": "assembla", "type": "lavoro", "title": "Assemblaggio", "executor": "AgentCoder", "after": ["coerenza"],
     "goal": "Tool che unisce i cinque capitoli in romanzo.md e romanzo.html senza modificarli.",
     "inputs": ["capitolo_01.md", "capitolo_02.md", "capitolo_03.md", "capitolo_04.md", "capitolo_05.md"],
     "outputs": ["romanzo.md", "romanzo.html"],
     "done": [{"exists": "romanzo.md"}, {"exists": "romanzo.html"},
              {"contains": {"file": "romanzo.md", "text": "# Capitolo 5"}}]},
    {"id": "fine", "type": "fine", "title": "Romanzo consegnato", "after": ["assembla"],
     "done": [{"count": {"glob": "capitolo_*.md", "equals": 5}}, {"summary_equals": "CAPITOLI=5"}]}
  ]
}
```

Altri esempi da preparare per il prompt di FlowChartAgent:

- **Filmato breve**: soggetto → sceneggiatura → `per_ogni` scena (descrizione, prompt immagini, testo voce) → revisione del ritmo → montaggio con tool → approvazione dell'utente → fine.
- **Progetto software**: requisiti → architettura → `per_ogni` modulo (codice e test) → test d'integrazione con `tool_exit` → documentazione → fine.

## 11. Cosa si rimuove

### ToolAgent

| Dove | Cosa |
|---|---|
| `ProjectPanel.cpp` (57 occorrenze), `ProjectPanel.h` | Preparazione del catalogo, cache `toolAgentCacheWriter`, `toolAgentMarkdown`, `useToolAgent` |
| `forms/ProjectPanel.ui` | Casella `useToolAgent` → `useFlow` |
| Database | `tool_agent_options` → `flow_options` (migrazione all'apertura del progetto) |
| Profili | Riga `ToolAgent` rinominata `FlowChartAgent`, conservando provider e modello |
| `templates/ToolAgent.default.md` | → `templates/FlowChartAgent.default.md` |
| `Scheduler.cpp`, `ManagerApi.cpp`, `TaskTools.cpp`, `PrivateAgents.cpp`, `main.cpp` | Riferimenti e opzione API `tool_agent` → `flow` |
| `web/` | Opzione, etichette, colore `--a-tool` → `--a-flow` |
| Manuale, README, `run_replay.py` | Testi e configurazione |

Il riassunto del catalogo non serve più: FlowChartAgent riceve l'elenco dei tool con le guide brevi, e gli esecutori hanno `list_tools`.

### Modalità Step

- `StepMode.cpp` diventa `Flow.cpp`. Si riusano:
  - il controllo delle lunghezze;
  - la ricerca degli output nei nomi del task;
  - la cronologia limitata;
  - il blocco del contesto prima dell'ultimo risultato.
- Si rimuovono `submit_plan`, `complete_step`, `revise_plan`, `snapshot["stepPlan"]`, l'opzione `stepMode` e la tabella `step_mode_options`.
- I casi di replay `step_mode_*` vengono riscritti come casi `flow_*` con gli stessi controlli.

## 12. Tappe

Ogni tappa termina con la suite di replay verde e un commit; le run reali solo dove indicato.

| Tappa | Contenuto | Verifica |
|---|---|---|
| T1 ✓ | Schema, espansione di `per_ogni`, validatore V1–V11, R1–R3 | `FlowSpecTest`: 41 casi, flussi validi e almeno uno per ogni errore |
| T2 ✓ | FlowChartAgent al posto di ToolAgent: prompt, profilo, migrazione, generazione e ripetizione in caso di flusso non valido | Replay con flusso scritto a mano come risposta del modello: 5 casi `flow_*` |
| T3 ✓ | Esecuzione di `lavoro` e `fine`, clausole deterministiche, `node_done`, contesto per nodo, stato nel database | Replay del romanzo in miniatura (3 nodi): `flow_novel_mini` e altri 7 casi `flow_*` |
| T4 ✓ | `per_ogni`, `revisione` con Inspector, `on_fail`, ritentativi | Replay con una clausola fallita e una revisione negativa: `flow_per_ogni_review`, `flow_review_clause`, `flow_review_blocked` |
| T5 ✓ | Revisione del flusso, ripresa tra task diversi, output del flusso con nome canonico | Replay su più task consecutivi: `flow_resume_two_tasks`, `flow_new_assignment`; revisioni: `flow_node_blocked`, `flow_revision_limit`, `flow_review_blocked` |
| T6 ✓ | Vista Flusso nella dashboard e API, approvazione del flusso (D5), clausola `approval` e revisione con `reviewer: utente` | Replay `flow_approval`, `flow_user_approval`, `flow_user_review`, `flow_user_edit`; prova nel browser integrato con un flusso di replay: approvazione, risposta a un nodo, modifica JSON, richiesta di revisione, tema scuro |
| T7 ✓ | Rimozione della modalità Step e del codice ToolAgent rimasto; manuale | Suite completa: i casi `step_mode_*` e `master_rejected_call_retry` diventano `flow_master_call_retry`, `flow_title_and_script` e `numbered_output_rewrite` |
| T8 ✓ | **Run reale del progetto 16** in un progetto pulito | Romanzo valido con `check_romanzo.py`; obiettivo < 500 k token. Prima run (16f): romanzo valido ma task bloccato sull'assemblaggio, 1,0 M token. Seconda (16g, con le correzioni): romanzo valido, di nuovo bloccato sull'assemblaggio, 0,73 M token. **Terza (16h): task completato, romanzo valido, 440 k token in 9 minuti**; vedi sotto |

Stato provvisorio dopo T7:
- **modalità Step rimossa**: `StepMode.cpp`, l'opzione del pannello e della dashboard, i comandi `submit_plan`, `complete_step` e `revise_plan` e `snapshot["stepPlan"]` non esistono più. All'apertura del progetto la tabella `step_mode_options` viene eliminata; un `TOOL_AGENTI.json` che elenca ancora quei comandi non li fa offrire, e l'API web rifiuta `step_mode` come impostazione sconosciuta. La dashboard conserva solo le etichette degli eventi `step.*`, per la cronologia dei task già eseguiti;
- del codice ToolAgent restano solo le migrazioni all'apertura del progetto: eliminazione di `tool_agent_options` e `tool_agent_cache`, del profilo `ToolAgent` e dei suoi Markdown; una voce `ToolAgent` ancora presente in `TOOL_AGENTI.json` viene ignorata;
- *finish_task* non viene offerto al Master mentre il flusso è in corso: il task termina con il nodo `fine`;
- **approvazione del flusso (D5)**: opzione *Approva il flusso prima che parta* nel pannello del progetto e nelle impostazioni della dashboard (`flow_approval_options`, accesa nei progetti nuovi). Una revisione scritta da FlowChartAgent con l'opzione accesa resta `pending` in `flow_revisions.approval`: il task si ferma (`flow.waiting_user`) e riparte dopo *Approva flusso* con il task successivo. Con l'opzione spenta la revisione è `auto`; un flusso modificato nella dashboard è già `approved`;
- **risposte dell'utente**: un nodo con clausola `approval` o una revisione con `reviewer: utente` passano in `waiting_user` dopo le clausole deterministiche (e dopo l'Inspector, se c'è una clausola `review`), con la domanda in `flow_user`, e il task si ferma (`node.waiting_user`). La risposta si dà nella vista Flusso e vale con il task successivo: l'approvazione chiude il nodo (`review.approved`, attore `utente`); un rifiuto, sempre con un commento, ritenta un nodo di lavoro o `fine` con il commento come motivo, oppure segue `on_fail` / la revisione del flusso come una revisione negativa;
- **richiesta di revisione** dalla dashboard: resta in `flow_requests` e al task successivo diventa una richiesta a FlowChartAgent con il motivo dell'utente;
- **modifica JSON**: il flusso viene validato come una revisione (R1–R3 compresi), diventa la revisione N+1 con autore `utente`, conserva l'incarico registrato e i nodi chiusi; non è possibile con un task attivo;
- *Continua il flusso* avvia un task con l'incarico registrato nella revisione corrente;
- un flusso salvato viene riletto senza i controlli R1–R3 sulla sua stessa revisione (`Context.saved`): prima di T6 un flusso alla revisione 2 o con `reopen` veniva rifiutato al task successivo;
- la vista si aggiorna leggendo `/web/flow` ogni 2 secondi mentre è aperta (ogni 8 secondi per il contatore sulla scheda), non dagli eventi; mancano ancora i token per nodo e il gruppo `per_ogni` comprimibile;
- l'Inspector riceve al massimo 80.000 caratteri di file per revisione, 24.000 per file; il resto viene tagliato con un avviso;
- una revisione passa con punteggio pari o superiore a `min_score` e nessuna violazione; senza `min_score` vale la soglia del progetto (strettamente superiore), come per i tool;
- dopo un `on_fail` le uscite già scritte nel task soddisfano subito le clausole deterministiche: è la nuova revisione a decidere;
- un nodo con esecutore AgentCoder o AgentWorker è aperto al Master, che lo delega e lo chiude con `node_done`;
- gli output di un nodo devono essere scritti nel task corrente: un file con lo stesso nome lasciato da un task precedente non conta finché il nodo non lo riscrive. Gli output del nodo aperto tengono il nome canonico: `write_file` e i file dei tool sostituiscono la versione precedente, `apply_patch` la modifica sul posto. Gli altri file restano con la regola dei nomi numerati, e `count` conta anche le copie numerate lasciate prima di T5;
- un nodo bloccato (tentativi finiti, revisione negativa senza `on_fail`, nodo `fine` che non passa) chiede a FlowChartAgent la revisione N+1 con flusso, stati dei nodi e motivo. Dopo 3 revisioni causate dallo stesso nodo (contate in `flow_revisions.node`) il task si blocca;
- in una revisione accettata il flusso sostituito va in `Flusso/revisioni/flusso_rN.json` e gli stati chiusi passano alla nuova revisione, tranne i nodi in `reopen`, le loro ripetizioni e i nodi chiusi che vengono dopo un nodo non chiuso;
- `tool_exit` e `output_contains` guardano l'ultima esecuzione del tool nel task corrente;
- un task successivo salta i nodi chiusi (`flow_state`); un nodo rimasto aperto riparte con i tentativi già contati. `flow_revisions.assignment` registra l'incarico di ogni revisione: un task con un incarico diverso chiede una revisione invece di riprendere;
- FlowChartAgent non ha memoria tra le richieste: ogni richiesta porta incarico, file, esecutori, tool approvati e, nei tentativi, gli errori e il flusso precedente;
- i suoi soli comandi sono `submit_flow` e `report_blocked`, indipendenti da `TOOL_AGENTI.json`.

### Prima run reale di T8 (progetto 16f, 11/12/2026)

Progetto pulito `16f-RomanzoFlusso`, DeepSeek `deepseek-v4-flash` per tutti gli agenti, Coder e Inspector attivi, approvazione del flusso spenta.

**Esito.** Il romanzo è valido per `check_romanzo.py`: cinque capitoli da 3.728 a 3.946 caratteri, 19.284 in totale, più `romanzo.md` e `romanzo.html`. Il task però si è **bloccato** con 1.006.647 token, contro un obiettivo di 500.000.

| Fase | Token | Note |
|---|---|---|
| Flusso (FlowChartAgent) | 26.439 | 3 tentativi: V5 (`assembla` senza `after`), poi R3 perché la correzione portava la revisione a 2 |
| Scheda | 64.563 | 6 chiamate del Master |
| Capitoli 1–5 | 480.041 | tutti chiusi al primo tentativo; da 5 a 10 chiamate del Master per capitolo, circa 10.000 token di ingresso ciascuna |
| Assemblaggio | 435.604 | il tool era approvato e i file prodotti già al primo tentativo |

**Cause del blocco.**
1. **Sorgente come output di un nodo.** FlowChartAgent ha messo `assembla.py` tra gli output del nodo, con la clausola `exists`. Un tool approvato non è un file scritto nel task, e neppure `write_file` su un sorgente lo è: il nodo non poteva passare. La revisione 2 ha ripetuto l'errore.
2. **Tentativi del Master per task.** Ogni nuova delega del nodo bloccato ha consumato un tentativo del Master (*Maximum Master attempts* = 3). Al terzo, un incarico fallito del Coder ha chiuso il task mentre il flusso era appena stato rivisto. Nel flusso i tentativi sono già contati per nodo con `max_attempts`.
3. **Coder senza scopo.** Alla terza delega il Coder ha letto per 13 turni `INCARICO.md`, la guida e i capitoli, senza scrivere niente.

**Correzioni applicate** (verificate con `FlowSpecTest` e con i replay, non ancora con una nuova run reale).
- **Validatore, regola V11.** Un file sorgente (`.py`, `.cpp`…) non può essere un output né il file di `exists`, `chars` o `contains`: il tool si verifica con `tool_exit` e `output_contains`. Il prompt di FlowChartAgent riceve la stessa regola (regola 5).
- **Tentativi del Master.** Con il flusso in corso il contatore dei tentativi del Master riparte a ogni nodo aperto. Il limite del nodo resta `max_attempts`.
- **Riscrittura del flusso.** Ogni messaggio di rifiuto ricorda il numero di revisione che il flusso corretto deve mantenere, anche per il primo flusso.
- **Costo dei capitoli.** Il Master rileggeva la scheda a ogni capitolo, poi ripeteva `verify_file` e `read_file` per controllare la lunghezza. Ora:
  - la risposta di `write_file` e `apply_patch` riporta le misure delle clausole `chars` del nodo aperto su quel file, con l'esito rispetto all'intervallo;
  - gli ingressi del nodo fino a 6.000 caratteri ciascuno, 12.000 in tutto, sono allegati al contesto del nodo, così non serve `read_file`.
- **Coder senza scopo.** Non corretto in questo giro: da rivedere dopo la prossima run, insieme al limite dei turni di sola consultazione.

### Seconda run reale di T8 (progetto 16g, 11/12/2026)

Stesso incarico e stessa configurazione della 16f, con le correzioni del commit 2a443bd.

**Esito.** Il romanzo è di nuovo valido per `check_romanzo.py`: capitoli da 3.806 a 3.977 caratteri, 19.462 in totale, più `romanzo.md` e `romanzo.html`. Il task però si è **bloccato** di nuovo sull'assemblaggio, con 732.556 token (−27% rispetto alla 16f) in 9 minuti.

| Fase | Token 16g | Token 16f | Note |
|---|---|---|---|
| Flusso | 19.863 | 26.439 | 2 tentativi: il primo rifiutato per V1, V4 e V5 (`after` mancanti); nessun errore V11 o R3 |
| Scheda | 34.218 | 64.563 | 3 chiamate del Master |
| Capitoli 1–5 | 400.885 | 480.041 | tutti chiusi al primo tentativo; da 5 a 8 chiamate del Master per capitolo |
| Assemblaggio | 277.590 | 435.604 | tool approvato (100/100) e file prodotti al primo tentativo |

**Cosa hanno fatto le correzioni.**
- V11 ha funzionato: il nodo `assembla` ha come output `romanzo.md` e `romanzo.html` e controlla il tool con `tool_exit` e `output_contains`.
- I tentativi per nodo hanno funzionato: il blocco è arrivato solo dopo tre deleghe dello stesso nodo.
- Gli ingressi allegati non sono serviti: `scheda_storia.md` ha circa 10.000 caratteri, oltre il limite di 6.000, e il Master l'ha riletta a ogni capitolo.

**Causa del blocco.** Dopo la prima delega il Master ha eseguito `assembla.py` (exit 0, `TOTALE: 19462`) e ha verificato i due file: tutte le clausole di `assembla` erano soddisfatte. Invece di `node_done` ha delegato di nuovo al Coder «l'esecuzione» del tool. Il contesto del nodo dice infatti, a ogni turno, che il nodo è assegnato ad AgentCoder e va delegato. Il Coder non ha un'operazione per eseguire i tool: alla seconda delega ha letto per 13 turni, alla terza l'ha detto. Il `node_done` successivo era il quarto tentativo del Master sul nodo, e il task si è bloccato.

**Altri costi.**
- Ogni capitolo costa ancora da 60.000 a 114.000 token. Il Master rilegge la scheda, a volte il capitolo precedente, e chiama `record_progress` perché le note dei nodi chiedono di «annotare lo stato del progetto».
- Il Master riscrive il capitolo da 2 a 3 volte per stare nell'intervallo di lunghezza.

**Correzioni applicate** (verificate con i replay, non ancora con una nuova run reale).
- **Clausole verificate a ogni turno.** Il contesto del nodo `lavoro` riporta le clausole che il Manager può controllare subito (tutte tranne `review`, `approval` e i nodi con `summary_equals`). Se passano tutte, chiede `node_done` senza altro lavoro né deleghe. Non lo fa per un nodo riaperto con un motivo, né per un nodo con revisione già fallita.
- **Esecuzione dei tool.** Il contesto di un nodo affidato al Coder dice che il Coder scrive e invia il tool ma non lo esegue: il tool approvato lo esegue il Master con `run_tool`, senza nuove deleghe. Il prompt di FlowChartAgent diceva che il Coder «scrive ed esegue» i tool: corretto.
- **Ingressi allegati.** Il limite sale a 12.000 caratteri per file e 16.000 in tutto, così la scheda è allegata.
- **Riassunto del nodo.** Il prompt di FlowChartAgent dice che il riassunto di `node_done` è già lo stato del progetto: obiettivi e note dei nodi non chiedono di registrare l'avanzamento. Dice anche che gli ingressi fino a circa 12.000 caratteri arrivano interi al nodo.

### Terza run reale di T8 (progetto 16h, 11/12/2026)

Stesso incarico e stessa configurazione, con le correzioni del commit fd02e7a.

**Esito.** Il task è **completato** con la risposta `CAPITOLI=5` e il controllo `summary_equals` superato: 440.011 token in 9 minuti, sotto l'obiettivo di 500.000. Il romanzo è valido per `check_romanzo.py`: capitoli da 3.713 a 3.991 caratteri, 19.524 in totale, più `romanzo.md` e `romanzo.html`. Ogni nodo si è chiuso al primo tentativo.

| Fase | 16h | 16g | 16f |
|---|---|---|---|
| Flusso | 19.584 | 19.863 | 26.439 |
| Scheda | 54.443 | 34.218 | 64.563 |
| Capitoli 1–5 | 245.971 | 400.885 | 480.041 |
| Assemblaggio | 110.243 | 277.590 | 435.604 |
| Fine | 9.770 | — | — |
| **Totale** | **440.011** | 732.556 (bloccato) | 1.006.647 (bloccato) |

Per attore: Master 370.631 (27 chiamate, ingresso medio circa 10.600 token), Coder 42.048 (3 chiamate), FlowChartAgent 19.584, Inspector 7.748.

**Cosa hanno fatto le correzioni.**
- La scheda (5.928 caratteri) è arrivata allegata a ogni capitolo: nessun `read_file` della scheda e nessun `record_progress` durante i capitoli.
- Nell'assemblaggio il Coder ha scritto il tool in una sola delega e l'Inspector l'ha approvato. Il Master l'ha eseguito con `run_tool` e ha chiuso il nodo, senza nuove deleghe.
- Il primo flusso è stato rifiutato solo per regole di forma (V1, obiettivi oltre 600 caratteri; V5); il secondo è stato accettato.

**Costi che restano.**
- Il Master riscrive ancora il capitolo da 1 a 3 volte per stare nell'intervallo di lunghezza (11 scritture per 5 capitoli). Ogni riscrittura costa una chiamata con il capitolo intero in uscita.
- La scheda è stata scritta due volte (54.443 token).

T8 è chiusa: il progetto 16 è completato in flow mode con un costo inferiore all'obiettivo.

## 13. Rischi e punti aperti

- **Coerenza tra nodi con contesto fresco.** Un capitolo vede la scheda e i riassunti dei capitoli precedenti, non il loro testo. Se non basta:
  - riassunti più lunghi per i nodi `sequential`;
  - in ingresso anche il capitolo precedente intero.

  Da misurare in T8.
- **Qualità del flusso generato.** Dipende dal prompt e dagli esempi di FlowChartAgent. La validazione ferma i flussi rotti, non quelli poveri: per questo l'approvazione è attiva di default.
- **Esecuzione parallela** dei nodi indipendenti: lo schema la permette (`sequential: false`, nodi senza `after` comune). La prima versione esegue un nodo alla volta.
- **Budget per nodo.** Da decidere se aggiungere `max_tokens` al nodo o lasciare solo il budget del task.
- **Modifica del flusso a mano.** La prima versione offre un editor JSON con validazione; la modifica grafica (trascinare nodi, aggiungere archi) è rimandata.
