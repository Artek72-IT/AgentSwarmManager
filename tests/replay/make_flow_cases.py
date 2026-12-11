"""Writes the flow_* replay cases in tests/replay/cases. Run: py -I tests/replay/make_flow_cases.py

The flows and the scripted answers live here, so a change to the flow schema or to the Manager's wording is one edit.
Rewrite the cases with this script instead of editing their JSON by hand.
"""
import copy, json, pathlib, sys

ROOT = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "tests" / "replay" / "cases"

SCHEDA = ("Protagonista: Elena, custode del faro di Capo Bianco. Luogo: un promontorio battuto dal vento. "
          "Conflitto: una nave in difficoltà nella notte di tempesta. Capitolo 1: la tempesta e la scelta di Elena.")
CAP_SHORT = "# Capitolo 1 — La tempesta\n\nElena accese la lanterna."
CAP_LONG = ("# Capitolo 1 — La tempesta\n\n" +
            "Il vento piegava l'erba del promontorio quando Elena salì i gradini del faro, contandoli come ogni sera. "
            "Dal mare arrivava un rombo sordo, e tra le onde una luce rossa si accendeva e si spegneva. "
            "Elena capì che la nave cercava la costa sbagliata: accese la lanterna grande e la fece ruotare verso nord, "
            "dove l'acqua era profonda e il porto vicino.")

NOVEL = {
    "schema": 1, "title": "Il faro in miniatura", "goal": "Un racconto di un capitolo, preceduto da una scheda.", "revision": 1,
    "nodes": [
        {"id": "scheda", "type": "lavoro", "title": "Scheda della storia", "executor": "AgentMaster",
         "goal": "Scrivi scheda.md: protagonista, luogo, conflitto e piano del capitolo.", "outputs": ["scheda.md"],
         "done": [{"chars": {"file": "scheda.md", "min": 100, "max": 600}}]},
        {"id": "capitolo", "type": "lavoro", "title": "Capitolo 1", "executor": "AgentMaster", "after": ["scheda"],
         "goal": "Scrivi capitolo_01.md seguendo la scheda.", "inputs": ["scheda.md"], "outputs": ["capitolo_01.md"],
         "notes": "Titolo '# Capitolo 1 — ...', terza persona, passato remoto.",
         "done": [{"chars": {"file": "capitolo_01.md", "min": 200, "max": 800, "exclude_title": True}},
                  {"contains": {"file": "capitolo_01.md", "text": "# Capitolo 1"}}]},
        {"id": "fine", "type": "fine", "title": "Racconto consegnato", "after": ["capitolo"],
         "done": [{"count": {"glob": "capitolo_*.md", "equals": 1}}, {"summary_equals": "CAPITOLI=1"}]},
    ],
}
NOTE = {
    "schema": 1, "title": "Nota del giorno", "goal": "Una nota breve in nota.md sul tema di tema.txt.", "revision": 1,
    "nodes": [
        {"id": "nota", "type": "lavoro", "title": "Scrivi la nota", "executor": "AgentMaster",
         "goal": "Scrivi nota.md: tre frasi sul tema del file tema.txt.", "inputs": ["tema.txt"], "outputs": ["nota.md"],
         "done": [{"chars": {"file": "nota.md", "min": 40, "max": 600}}]},
        {"id": "fine", "type": "fine", "title": "Nota consegnata", "after": ["nota"], "done": [{"exists": "nota.md"}]},
    ],
}
NOTE_TEXT = "Il faro di Capo Bianco guida le navi. La sua luce ruota ogni notte. La custode non lo lascia mai spento."
NO_END = copy.deepcopy(NOTE)
NO_END["nodes"].pop()
BAD_INPUT = copy.deepcopy(NOTE)
BAD_INPUT["nodes"][0]["inputs"] = ["appunti.txt"]
ONE_TRY = copy.deepcopy(NOTE)
ONE_TRY["nodes"][0]["max_attempts"] = 1
REVIEW = copy.deepcopy(NOTE)
REVIEW["nodes"].insert(1, {"id": "controlla", "type": "revisione", "title": "Controllo", "after": ["nota"],
                           "files": ["nota.md"], "criteria": "Tre frasi chiare.", "reviewer": "AgentInspector",
                           "done": [{"review": {"criteria": "Chiarezza", "min_score": 70}}]})
REVIEW["nodes"][2]["after"] = ["controlla"]

CAP_TWO = ("# Capitolo 2 — Il mattino\n\n" +
           "Al mattino il mare era liscio come una lastra. Anna tornò sul promontorio e vide la nave ormeggiata nel porto, "
           "con le vele strappate ma lo scafo intero. I marinai la salutarono dal molo, e il capitano salì fino al faro "
           "per ringraziarla. Lei gli mostrò la lanterna, ancora calda, e gli raccontò dei gradini contati ogni sera.")
CHAPTERS = {
    "schema": 1, "title": "Due capitoli", "goal": "Due capitoli coerenti con una scheda.", "revision": 1,
    "nodes": [
        copy.deepcopy(NOVEL["nodes"][0]),
        {"id": "capitoli", "type": "per_ogni", "title": "Capitoli", "after": ["scheda"], "items": {"from": 1, "to": 2},
         "sequential": True,
         "node": {"type": "lavoro", "title": "Capitolo {n}", "executor": "AgentMaster",
                  "goal": "Scrivi capitolo_{n:02}.md seguendo la scheda.", "inputs": ["scheda.md"],
                  "outputs": ["capitolo_{n:02}.md"],
                  "done": [{"chars": {"file": "capitolo_{n:02}.md", "min": 200, "max": 800, "exclude_title": True}}]}},
        {"id": "coerenza", "type": "revisione", "title": "Coerenza", "after": ["capitoli"],
         "files": ["scheda.md", "capitolo_01.md", "capitolo_02.md"], "criteria": "Nomi e fatti coerenti con la scheda.",
         "reviewer": "AgentInspector", "on_fail": "capitoli", "done": [{"review": {"criteria": "Coerenza", "min_score": 70}}]},
        {"id": "fine", "type": "fine", "title": "Capitoli consegnati", "after": ["coerenza"],
         "done": [{"count": {"glob": "capitolo_*.md", "equals": 2}}]},
    ],
}
REVIEWED_NOTE = copy.deepcopy(NOTE)
REVIEWED_NOTE["nodes"][0]["done"].append({"review": {"criteria": "Cita la custode del faro.", "min_score": 80}})

SETTINGS = {"flow": True, "coder": False, "inspector": True, "master_limit": 3, "review_limit": 2}
TASK = {"tema.txt": "Il faro di Capo Bianco.\n"}
MARKDOWN = "Scrivi una nota breve sul tema in tema.txt."


def submit(flow, **extra):
    return dict({"actor": "FlowChartAgent", "calls": [{"op": "submit_flow", "args": {"flow": flow}}]}, **extra)


def master(op, args, **extra):
    return dict({"actor": "AgentMaster", "calls": [{"op": op, "args": args}]}, **extra)


def inspector(score, reason, **extra):
    return dict({"actor": "AgentInspector", "calls": [{"op": "review_source",
                 "args": {"score": score, "violation": False, "reason": reason}}]}, **extra)


NOTE_WORK = [master("write_file", {"name": "nota.md", "text": NOTE_TEXT},
                    expect_prompt=["## Project flow: Nota del giorno", "Current node: nota", "nota.md has 40-600 characters"]),
             master("node_done", {"summary": "nota.md scritta: tre frasi sul faro."})]

cases = {
    "flow_novel_mini": {
        "title": "Flow mode, stage T3: the mini novel (scheda, capitolo, fine) runs one node at a time; a short chapter "
                 "fails its length clause and is retried, the fine node needs the exact answer",
        "settings": SETTINGS, "markdown": "Scrivi un racconto di un capitolo. Alla fine rispondi CAPITOLI=1.",
        "responses": [
            submit(NOVEL),
            master("write_file", {"name": "scheda.md", "text": SCHEDA}, expect_prompt=[
                "## Project flow: Il faro in miniatura", "0 of 3 nodes are closed", "Current node: scheda | Scheda della storia",
                "Outputs to write in this task: scheda.md", "scheda.md has 100-600 characters",
                "Node scheda is open"]),
            master("node_done", {"summary": "Scheda: Elena, il faro, la nave nella tempesta."}),
            master("write_file", {"name": "capitolo_01.md", "text": CAP_SHORT}, expect_prompt=[
                "Node scheda closed. Manager checks passed: scheda.md has", "Node capitolo is open",
                "### Closed nodes this node builds on", "- scheda (Scheda della storia): Scheda: Elena, il faro, la nave nella tempesta. | Files: scheda.md",
                "Current node: capitolo | Capitolo 1", "Inputs: scheda.md",
                "capitolo_01.md has 200-800 characters without the title line"],
                reject_prompt=["Conflitto: una nave in difficoltà"]),
            master("node_done", {"summary": "Capitolo 1 scritto."}),
            master("write_file", {"name": "capitolo_01.md", "text": CAP_LONG}, expect_prompt=[
                "node_done failed | Node capitolo is not done: capitolo_01.md has", "required 200-800 characters without the title line",
                "Passed: capitolo_01.md contains", "Failed checks for this node: 1 of 3"]),
            master("node_done", {"summary": "Capitolo 1: Elena guida la nave verso il porto."}),
            master("node_done", {"summary": "CAPITOLI=2"}, expect_prompt=[
                "Node capitolo closed", "Node fine is open", "This is the fine node",
                "- capitolo (Capitolo 1): Capitolo 1: Elena guida la nave verso il porto. | Files: capitolo_01.md"]),
            master("node_done", {"summary": "CAPITOLI=1"}, expect_prompt=[
                "the summary is \"CAPITOLI=2\", required exactly \"CAPITOLI=1\"", "Passed: 1 files match capitolo_*.md"]),
        ],
        "expect": {"state": "completed",
                   "events": ["flow.created", "flow.started", "node.started", "node.check_failed", "node.closed", "flow.completed"],
                   "absent_events": ["task.blocked"],
                   "event_details": [{"type": "task.completion_requested", "contains": "CAPITOLI=1"},
                                     {"type": "node.check_failed", "contains": "\"node\":\"capitolo\""},
                                     {"type": "node.closed", "contains": "\"node\":\"fine\""}],
                   "files": [{"path": "TaskFiles/capitolo_01.md", "contains": ["verso nord"]}]},
    },
    "flow_created": {
        "title": "Flow mode: FlowChartAgent receives the assignment, project files and executors; the valid flow is saved "
                 "in Flusso/flusso.json and its nodes run",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "responses": [submit(NOTE, expect_prompt=[
            "You plan long tasks", "## Project assignment", "Scrivi una nota breve sul tema", "## Files already in the project",
            "tema.txt", "## Enabled executors and reviewers\nAgentInspector, AgentMaster", "submit_flow"],
            reject_prompt=["## Your previous flow was refused"])] + NOTE_WORK,
        "expect": {"state": "completed", "events": ["flow.requested", "flow.created", "flow.completed"],
                   "absent_events": ["flow.invalid"],
                   "event_details": [{"type": "flow.created", "contains": "Flusso/flusso.json"},
                                     {"type": "task.completion_requested", "contains": "Flow completed: Nota del giorno"}],
                   "files": [{"path": "Flusso/flusso.json", "contains": ["\"nota\"", "\"revision\": 1"]}]},
    },
    "flow_invalid_then_fixed": {
        "title": "Flow mode: a flow with errors comes back with the rule codes and the previous flow; the corrected flow is accepted",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "responses": [submit(BAD_INPUT),
                      submit(NOTE, expect_prompt=["## Your previous flow was refused", "V5", "appunti.txt",
                                                  "Previous flow:", "Scrivi una nota breve sul tema"])] + NOTE_WORK,
        "expect": {"state": "completed", "events": ["flow.invalid", "flow.created", "flow.completed"],
                   "files": [{"path": "Flusso/flusso.json", "contains": ["tema.txt"]}]},
    },
    "flow_refused_three_times": {
        "title": "Flow mode: after three refused flows the task stops and no flow is saved",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "responses": [submit(NO_END), submit(NO_END, expect_prompt=["V7"]), submit(NO_END, expect_prompt=["V7"])],
        "expect": {"state": "blocked", "events": ["flow.invalid", "task.blocked"], "absent_events": ["flow.created"],
                   "event_details": [{"type": "flow.invalid", "contains": "\"attempt\":3"}],
                   "absent_files": ["Flusso/flusso.json"]},
    },
    "flow_text_answer": {
        "title": "Flow mode: an answer without submit_flow is refused with a reminder, then the flow is accepted",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "responses": [{"actor": "FlowChartAgent", "content": "Ecco il flusso: prima la nota, poi la fine."},
                      submit(NOTE, expect_prompt=["The answer had no submit_flow call"])] + NOTE_WORK,
        "expect": {"state": "completed", "events": ["flow.invalid", "flow.created", "flow.completed"]},
    },
    "flow_existing": {
        "title": "Flow mode: a valid flow already in Flusso/flusso.json runs without asking FlowChartAgent; the fine node "
                 "without an exact answer is checked by the Manager alone",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "project_files": {"Flusso/flusso.json": NOTE},
        "responses": NOTE_WORK,
        "expect": {"state": "completed", "events": ["flow.loaded", "flow.started", "flow.completed"],
                   "absent_events": ["flow.requested"],
                   "event_details": [{"type": "node.closed", "contains": "\"checks\":\"nota.md exists\""}]},
    },
    "flow_node_blocked": {
        "title": "Flow mode: a node whose end clauses fail max_attempts times blocks the task with the measured reason",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "project_files": {"Flusso/flusso.json": ONE_TRY},
        "responses": [master("node_done", {"summary": "Fatto."})],
        "expect": {"state": "blocked", "events": ["node.check_failed", "node.blocked"], "absent_events": ["flow.completed"],
                   "event_details": [{"type": "task.blocked", "contains": "nota.md was not written in this task"}]},
    },
    "flow_review_blocked": {
        "title": "Flow mode: a negative review on a revisione node without on_fail blocks the task with the Inspector's reason",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "project_files": {"Flusso/flusso.json": REVIEW},
        "responses": NOTE_WORK + [inspector(30, "La nota non parla del tema.", expect_prompt=[
            "Flow review | node controlla", "Criteria: Tre frasi chiare. | Chiarezza", "at least 70", "### nota.md", "La sua luce ruota"])],
        "expect": {"state": "blocked", "events": ["review.requested", "review.revision_requested", "node.blocked"],
                   "absent_events": ["flow.completed"],
                   "event_details": [{"type": "task.blocked", "contains": "has no on_fail node"}]},
    },
    "flow_per_ogni_review": {
        "title": "Flow mode, stage T4: per_ogni chapters run in sequence; a negative review reopens them through on_fail, "
                 "the corrected chapters pass the second review",
        "settings": SETTINGS, "markdown": "Scrivi due capitoli brevi e falli controllare.",
        "responses": [
            submit(CHAPTERS),
            master("write_file", {"name": "scheda.md", "text": SCHEDA}),
            master("node_done", {"summary": "Scheda pronta."}),
            master("write_file", {"name": "capitolo_01.md", "text": CAP_LONG}, expect_prompt=[
                "Current node: capitoli.1 | Capitolo 1", "Repetition 1 of 2 in capitoli (item: 1)",
                "capitolo_01.md has 200-800 characters"]),
            master("node_done", {"summary": "Capitolo 1: Elena guida la nave."}),
            master("write_file", {"name": "capitolo_02.md", "text": CAP_TWO}, expect_prompt=[
                "Current node: capitoli.2 | Capitolo 2", "Repetition 2 of 2 in capitoli (item: 2)",
                "- capitoli.1 (Capitolo 1): Capitolo 1: Elena guida la nave."]),
            master("node_done", {"summary": "Capitolo 2: il mattino dopo."}),
            inspector(40, "capitolo_02.md: Elena è chiamata Anna, in contrasto con la scheda.", expect_prompt=[
                "Flow review | node coerenza", "### scheda.md", "### capitolo_01.md", "### capitolo_02.md", "at least 70"],
                reject_prompt=["You review source code"]),
            master("node_done", {"summary": "Capitolo 1 invariato."}, expect_prompt=[
                "The review of node coerenza did not pass: review 40/100 (minimum 70)", "Reopened: capitoli.1, capitoli.2, capitoli",
                "Current node: capitoli.1", "This node was reopened. Review coerenza did not pass", "Elena è chiamata Anna"]),
            master("write_file", {"name": "capitolo_02.md", "text": CAP_TWO.replace("Anna", "Elena")}),
            master("node_done", {"summary": "Capitolo 2 corretto: Elena."}),
            inspector(85, "Coerente con la scheda."),
        ],
        "expect": {"state": "completed",
                   "events": ["review.revision_requested", "node.reopened", "review.approved", "flow.completed"],
                   "event_details": [{"type": "node.closed", "contains": "\"node\":\"coerenza\""},
                                     {"type": "node.reopened", "contains": "\"by\":\"coerenza\""}],
                   "files": [{"path": "TaskFiles/capitolo_02.md", "contains": ["Elena tornò"]}]},
    },
    "flow_review_clause": {
        "title": "Flow mode, stage T4: a review clause on a work node sends its outputs to the Inspector after the "
                 "deterministic clauses; an answer without a verdict is asked again, a low score goes back to the Master",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "project_files": {"Flusso/flusso.json": REVIEWED_NOTE},
        "responses": NOTE_WORK + [
            {"actor": "AgentInspector", "content": "La nota mi sembra buona."},
            inspector(60, "Manca il riferimento alla custode.", expect_prompt=[
                "Your last answer was not accepted: no review_source call."]),
            master("write_file", {"name": "nota.md", "text": NOTE_TEXT + " La custode è Elena."}, expect_prompt=[
                "node_done failed | Node nota is not done: review 60/100 (minimum 80): Manca il riferimento alla custode.",
                "Passed: nota.md has", "Failed checks for this node: 1 of 3"]),
            master("node_done", {"summary": "nota.md con la custode."}),
            inspector(90, "Completa."),
        ],
        "expect": {"state": "completed", "events": ["call.retry", "review.revision_requested", "review.approved", "flow.completed"],
                   "event_details": [{"type": "node.closed", "contains": "review 90/100 (minimum 80)"}]},
    },
}
for name, body in cases.items():
    (OUT / f"{name}.json").write_text(json.dumps(body, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    print("wrote", name)
