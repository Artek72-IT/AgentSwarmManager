# Test dello schema del flusso

Verificano lo schema del flusso di progetto, l'espansione dei nodi `per_ogni` e il validatore (`FlowSpec.cpp`). Le regole sono descritte nel documento [FlowChartAgent_Progetto.md](../../docs/FlowChartAgent_Progetto.md), sezioni 5–7. I test non avviano il Manager e non usano alcun modello.

Prima compila il test, poi lancialo dalla cartella del repository:

```powershell
$env:Path = "C:\Qt\Tools\mingw1310_64\bin;C:\Qt\6.12.0\mingw_64\bin;$env:Path"
& 'C:\Qt\Tools\CMake_64\bin\cmake.exe' --build build --target FlowSpecTest
build\FlowSpecTest.exe
```

Per lanciare solo alcuni casi, aggiungi la cartella dei casi e un filtro sul nome:

```powershell
build\FlowSpecTest.exe tests\flow\cases v5_
```

## I casi

I file in `cases/` li genera `make_cases.py`: modifica lo script, non i JSON.

```powershell
py -I tests\flow\make_cases.py
```

Quasi tutti i casi partono dal flusso del romanzo (sezione 10 del documento) e cambiano una sola cosa, così il caso mostra quale regola viene violata.

Un caso è un oggetto con quattro campi.

| Campo | Contenuto |
|---|---|
| `title` | Cosa verifica il caso. |
| `flow` | Il flusso da validare. |
| `context` | Lo stato del progetto: tabella sotto. |
| `expect` | Il risultato atteso: tabella sotto. |

Campi di `context`:

| Campo | Contenuto |
|---|---|
| `files` | File già presenti nel progetto. Il confronto ignora maiuscole e minuscole. |
| `executors` | Ruoli abilitati. Se manca, sono abilitati tutti e quattro. |
| `previous` | Flusso precedente, solo per le revisioni. |
| `closed` | Id dei nodi chiusi nel flusso precedente. |

Campi di `expect`:

| Campo | Contenuto |
|---|---|
| `ok` | Se il flusso deve essere valido. |
| `codes` | Insieme esatto dei codici di errore attesi (V1–V10, R1–R3). |
| `messages` | Testi che devono comparire nei messaggi di errore. |
| `order` | Ordine di esecuzione atteso, con gli id già espansi. |
| `nodes` | Campi attesi dei nodi espansi, per esempio `capitoli.3.outputs`. |

| Gruppo | Cosa coprono |
|---|---|
| `valid_*` | Il flusso del romanzo e un filmato con elementi di testo, ripetizioni indipendenti e un'approvazione dell'utente. |
| `v1_*` … `v10_*` | Un caso o più per ogni regola di validazione. |
| `r_*`, `r1_*` … `r3_*` | Revisioni: nodi chiusi conservati, `reopen` e numero di revisione. |
