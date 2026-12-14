# Test di regressione a costo zero

Questi test rimandano al Manager risposte del modello già scritte, al posto di DeepSeek. Non spendono token e non escono dalla macchina: il Manager parla con un finto server su `127.0.0.1`.

```powershell
py -I tests\replay\run_replay.py
```

Opzioni: un testo filtra i casi per nome del file (`run_replay.py nonzero`); `--keep` conserva i progetti temporanei per controllarli; `--exe` indica un altro `AgentSwarmManager.exe`; `--record CARTELLA` scrive in CARTELLA, per ogni caso, le richieste inviate al finto server, normalizzate (cartelle temporanee, id, orari, pid e alias sostituiti da segnaposti) così che due esecuzioni della stessa build diano file identici: serve a verificare che un refactoring non cambi prompt, strumenti e corpo delle richieste. Prima di lanciarli compila il Manager.

## Come funziona

1. Per ogni caso lo script crea un progetto in una cartella temporanea e avvia `AgentSwarmManager.exe --api-only`.
2. La variabile `ASM_TEST_DEEPSEEK_URL=http://127.0.0.1:<porta>` manda le richieste DeepSeek al finto server ([TestHooks.h](../../TestHooks.h)). Il Manager accetta solo indirizzi `http://127.0.0.1`, e in questa modalità salta anche la lettura del saldo DeepSeek.
3. Il finto server risponde a ogni richiesta con il passo successivo del caso. Il Manager gli passa l'agente che chiede e l'alias di ogni operazione, così il caso può usare i nomi delle operazioni (`compile_cpp`, `run_tool`…) invece degli alias.
4. Lo script invia il task via HTTP, aspetta la fine e controlla stato, eventi nel database del progetto e testo dei prompt.

## Scrivere un caso

Un file JSON in `cases/`:

| Campo | Contenuto |
|---|---|
| `title` | Cosa verifica il caso. |
| `settings` | `coder`, `inspector`, `master_limit`, `review_limit`, `budget`, `model`, `context_tokens` (token di contesto cloud per agente, per esempio `{"AgentMaster": 49152}`), `flow` (modalità Flusso), `flow_approval` (approvazione del flusso prima che parta, spenta se assente). Valori predefiniti: Coder attivo, Inspector spento, 3 tentativi del Master, modalità Flusso spenta. |
| `task_files` | Facoltativo: file da mettere in `TaskFiles` prima del task, come se li avesse lasciati un task precedente (`{"nome.md": "testo"}`). |
| `project_files` | Facoltativo: altri file del progetto, con percorso relativo alla cartella del progetto (`{"Flusso/flusso.json": {...}}`); un oggetto viene scritto come JSON. |
| `markdown` | L'incarico inviato al Master. |
| `tasks` | Facoltativo, al posto di `markdown` ed `expect`: task consecutivi nello stesso progetto, ognuno con il suo `markdown` e il suo `expect`, e con `before` facoltativo: chiamate all'API web fatte prima di quel task, ognuna `{"method", "path", "body", "expect_error"}` (`"{project}"` nel corpo diventa il nome del progetto; con `expect_error` la chiamata deve fallire). Le `responses` sono una sola lista per tutti i task; il conteggio delle risposte usate si controlla dopo l'ultimo. |
| `responses` | Un passo per ogni richiesta del Manager al modello, nell'ordine. |
| `expect` | `state` finale, `events` presenti, `absent_events`, `event_details` (`type` + testo `contains` nei dettagli), `terminated_child_pattern` (espressione regolare che cattura nei prompt il PID di un processo figlio lasciato dal tool: il test controlla che non sia più vivo), `files` (`path` relativo al progetto e testi `contains` che il file deve contenere), `absent_files` (un nome con `*` è un modello, per esempio `asm-build/*/run-*`), `pending` (facoltativo: un caso che descrive un comportamento non ancora implementato; lo script lo esegue, ne mostra i difetti con `PEND` e non lo conta come errore, e lo segnala come errore quando inizia a passare, perché il segno va tolto), `event_counts` (lista di `{"type", "contains" facoltativo, "count"}`: quante volte un evento deve comparire, per esempio una sola compilazione). |
| `crash` | Facoltativo: `{"at": "<punto>"}`. Il Manager parte con `ASM_TEST_CRASH_AT=<punto>` e si chiude di colpo la prima volta che lo raggiunge, come per un'interruzione di corrente; lo script controlla che si sia fermato lì, lo riavvia, verifica che il task risulti interrotto e lo riprende come la dashboard. `expect` descrive il task dopo la ripresa. I punti sono elencati in [TestHooks.h](../../TestHooks.h). |
| `timeout_s` | Attesa massima del task, 120 secondi se assente. |

Ogni passo di `responses` ha `actor` (inizio del nome dell'agente atteso, es. `AgentCoder`), `calls` (lista di `{"op": nome operazione, "args": {...}}`), `content` facoltativo, e i controlli `expect_prompt` / `reject_prompt` sul testo che il Manager ha mandato in quella richiesta. `expect_body` (mappa di campi con il valore atteso) e `reject_body` (lista di campi che non devono esserci) controllano invece i campi principali della richiesta, per esempio `reasoning_effort`. `finish_reason` facoltativo imposta il motivo di fine della risposta simulata, per esempio `length`. Il campo `resoconto` viene aggiunto da solo quando lo schema lo richiede.

Il caso fallisce se il Manager chiede più risposte di quelle scritte, ne chiede meno, le chiede all'agente sbagliato, o se un controllo non torna. In caso di errore lo script stampa gli eventi del task e conserva il progetto temporaneo.

## Casi presenti

| File | Verifica |
|---|---|
| `multi_call_deferred.json` | Con più operazioni nella stessa risposta parte la prima, e il Master viene avvisato di quelle non eseguite. |
| `rejected_field_retry.json` | Un comando respinto dice cosa non va e il Coder delegato ha un secondo tentativo. |
| `nonzero_exit_not_attempt.json` | Un tool che esce con codice diverso da 0 è un risultato: con limite di 1 tentativo il task si conclude. |
| `submit_cpp_inline_source.json` | `submit_cpp_file` usato con `source` viene respinto con l'indicazione di usare `compile_cpp`; al secondo tentativo il Coder compila. È l'errore originale del progetto 14. |
| `rejected_large_source_draft.json` | Un sorgente C++ di 16 KB respinto dall'Inspector torna al Coder come richiesta breve: il sorgente è salvato come bozza privata `log_stats_rev1.cpp`, il Coder la rilegge, la corregge con `apply_patch` e la ripresenta con `submit_cpp_file`. È il blocco "Insufficient context space" del progetto 15. |
| `build_error_back_to_coder.json` | Un errore di compilazione torna al Coder con i diagnostici del compilatore e la bozza `report_rev1.cpp`; il Coder la corregge e la ripresenta. `run_tool.output` salva stdout come `.csv`, e la lettura di `AVANZAMENTO.md` indica al Master `record_progress`. Sono i tre problemi del run 15b. |
| `tool_files_cpp.json` | Un tool C++ apre per nome semplice i file dichiarati in `files` (copiati in sola lettura nella sua cartella), scrive `somma.csv` e `somma.html` e il Manager li salva in TaskFiles; `extra.bin` resta fuori perché il formato non è abilitato. Con `output=somma.csv` vince il file scritto dal tool e lo stdout non viene salvato come `somma_1.csv`. |
| `coder_consultation_limit.json` | Blocco del progetto 16d: un Coder delegato che legge file per 13 turni di fila restituisce l'incarico al Master con il motivo, invece di consumare il budget. |
| `patch_submitted_source.json` | Blocco del progetto 16d: `apply_patch` su un sorgente già revisionato torna al Coder con l'indicazione di reinviarlo completo con lo stesso nome; l'incarico non fallisce. |
| `patch_earlier_task_file.json` | Dalla run 16s: `apply_patch` su un file lasciato da un task precedente viene rifiutato senza consumare l'unico tentativo del Master; con il nome di un file di un task precedente modifica la versione numerata del task; i file precedenti restano invariati. |
| `numbered_output_rewrite.json` | Rilancio del progetto 16s: `capitolo_01.md` esiste da un task precedente, il task lo salva come `capitolo_01_1.md` e una seconda scrittura sostituisce quel file (nessun `capitolo_01_2.md`); il file del task precedente resta invariato. |
| `python_syntax_and_replace.json` | Errori del progetto 16: un `except OSError come_errore:` torna al Coder con riga e messaggio prima della revisione; `esito.md` scritto due volte nello stesso task viene sostituito, senza `esito_1.md`; `apply_patch` su un tool approvato spiega come inviarne una revisione. |
| `long_text_context.json` | Il blocco del progetto 16: dopo aver scritto scheda e capitoli, il Master li rilegge tutti in un gruppo. Il risultato viene accorciato ma la lista delle azioni del Master resta nel prompt; la rilettura di un capitolo uscito dal contesto restituisce di nuovo il file invece di "The file is unchanged". |
| `long_text_context_large.json` | Con `context_tokens` 49152 per il Master, scheda e capitoli restano nella cronologia; la rilettura della scheda rimanda al passo precedente. |
| `tool_files_python.json` | Lo stesso con Python: i nomi arrivano da `names` su stdin, `py_out.csv` viene salvato e le scritture verso `../`, `C:/` e sottocartelle sono bloccate. |
| `reasoning_length_retry.json` | Dalla prova reale 19: una risposta che esaurisce l'output ragionando, senza testo né operazione, viene ripetuta una volta con `reasoning_effort` basso e la nota di scegliere la prossima operazione; la richiesta successiva torna normale. I campi `expect_body` e `reject_body` controllano i campi della richiesta. |
| `tool_absolute_paths.json` | Dalla prima prova reale di ripresa (progetto 17): un tool Python che costruisce i percorsi dalla propria cartella trova l'input anche con `exists`/`isfile`, lo legge e scrive il suo output; i percorsi fuori dalla cartella restano bloccati. |
| `python_tool_in_job.json` | Un tool Python gira nel Job Object del Manager: ambiente creato, limiti del job visti dal tool (4 processi, 2048 MiB) e processo figlio lasciato in vita chiuso a fine esecuzione. |
| `resume_*.json` | Roadmap P1, interruzione e ripresa: stop durante la pubblicazione di un tool Python (tool salvato, guida no), dopo compilazione e pubblicazione di un tool C++, durante l'esecuzione di un tool, dopo il salvataggio dei suoi file (la cartella di lavoro interrotta viene rimossa), subito dopo `write_file` prima e dopo la registrazione della chiamata, e dopo una patch non ancora registrata. La ripresa completa le operazioni interrotte senza richiedere di nuovo la risposta al modello, senza revisioni archiviate a metà, senza ricompilare e senza copie numerate. |
| `flow_*.json` | Modalità Flusso, generati da `make_flow_cases.py` (non modificarli a mano): |
| `flow_created`, `flow_invalid_then_fixed`, `flow_text_answer`, `flow_refused_three_times` | FlowChartAgent riceve incarico, file ed esecutori; un flusso con errori torna con i codici V e il flusso precedente; una risposta senza `submit_flow` riceve un promemoria; dopo 3 rifiuti il task si blocca senza salvare il flusso. |
| `flow_existing`, `flow_node_blocked` | Un `Flusso/flusso.json` già valido parte senza FlowChartAgent e il nodo `fine` lo controlla il Manager; un nodo che fallisce le clausole `max_attempts` volte chiede una revisione del flusso (con una revisione rifiutata per R3) e il flusso rivisto termina; `flow_revision_limit`: dopo 3 revisioni causate dallo stesso nodo il task si blocca. |
| `flow_novel_mini` | Romanzo in miniatura (scheda, capitolo, fine): contesto per nodo con i riassunti dei nodi chiusi e senza la cronologia precedente, capitolo troppo corto ritentato, risposta finale esatta (`summary_equals`). |
| `flow_per_ogni_review`, `flow_review_clause`, `flow_review_blocked` | `per_ogni` in sequenza; revisione negativa che riapre i capitoli con `on_fail` e poi passa; clausola `review` su un nodo di lavoro con nuova richiesta di verdetto all'Inspector; revisione negativa senza `on_fail` che chiede una revisione del flusso, la quale tiene il nodo chiuso. |
| `flow_resume_two_tasks`, `flow_new_assignment` | Tre task con lo stesso incarico: ripresa dal primo nodo aperto, `apply_patch` sul posto e `write_file` con nome canonico su un output lasciato da un task precedente, senza copie numerate. Due task con incarichi diversi: il secondo chiede una revisione, una revisione che cambia un nodo chiuso senza `reopen` viene rifiutata (R1), poi il nodo chiuso resta tale e il nodo `fine` si riapre dopo il nuovo lavoro. |
| `flow_approval` | Con l'approvazione accesa il primo task si ferma sul flusso nuovo; l'approvazione di una revisione che non è quella corrente viene rifiutata, quella giusta fa partire il flusso nel task successivo. |
| `flow_user_approval`, `flow_user_review` | Clausola `approval` e revisione con `reviewer: utente`: il task si ferma in attesa della risposta; un rifiuto senza commento e una risposta a un nodo che non attende vengono rifiutati; un rifiuto con commento ritenta il nodo o lo riapre con `on_fail`; l'approvazione lo chiude nel task successivo. |
| `flow_master_call_retry` | Blocco del progetto 16c: `node_done` senza `summary` viene respinto e il Master lo corregge vedendo ancora il suo ultimo risultato; un secondo rifiuto consecutivo chiude il task. |
| `flow_title_and_script` | Blocco del progetto 16s: lunghezza misurata senza la riga del titolo (`exclude_title`), `verify_file` che riporta i caratteri, uno script del Master respinto due volte dall'Inspector che torna al Master invece di bloccare il task. |
| `flow_master_attempts_per_node` | Blocco del progetto 16f: i tentativi del Master ripartono a ogni nodo (limite 2, un passo fallito in due nodi); la risposta di `write_file` riporta la misura della clausola `chars`; un ingresso breve è allegato al contesto del nodo. |
| `flow_coder_node_ready` | Blocco del progetto 16g: in un nodo del Coder il contesto dice che il tool approvato lo esegue il Master; dopo `run_tool` le clausole passano e il contesto chiede `node_done` senza nuove deleghe. |
| `flow_source_output_refused` | Run 16f: un flusso con un sorgente tra gli output è rifiutato con V11 e con il numero di revisione da mantenere; il flusso corretto viene eseguito. |
| `flow_user_edit` | Il flusso modificato dalla dashboard (`PUT /web/flow`): un flusso senza nodo `fine` viene rifiutato con i codici, uno valido diventa la revisione successiva già approvata; una richiesta di revisione vuota viene rifiutata, una valida porta FlowChartAgent a scrivere la revisione 3 nel task successivo, con le revisioni precedenti archiviate. |
