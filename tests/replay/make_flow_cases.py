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
def revised(flow, revision, **first_node):
    """The same flow under a new revision number, with optional changes to its first node."""
    result = copy.deepcopy(flow)
    result["revision"] = revision
    result["nodes"][0].update(first_node)
    return result


NOVEL_TASK = "Scrivi un racconto di un capitolo. Alla fine rispondi CAPITOLI=1."
TWO_NOTES = copy.deepcopy(NOTE)
TWO_NOTES["revision"] = 2
TWO_NOTES["goal"] = "Due note brevi: nota.md e nota2.md che la continua."
TWO_NOTES["nodes"] = [copy.deepcopy(NOTE["nodes"][0]),
                      {"id": "nota2", "type": "lavoro", "title": "Seconda nota", "executor": "AgentMaster", "after": ["nota"],
                       "goal": "Scrivi nota2.md che continua nota.md.", "inputs": ["nota.md"], "outputs": ["nota2.md"],
                       "done": [{"chars": {"file": "nota2.md", "min": 40, "max": 600}}]},
                      {"id": "fine", "type": "fine", "title": "Note consegnate", "after": ["nota2"],
                       "done": [{"exists": "nota2.md"}]}]
BAD_CLOSED = copy.deepcopy(TWO_NOTES)
BAD_CLOSED["nodes"][0]["outputs"] = ["nota_a.md"]
BAD_CLOSED["nodes"][0]["done"] = [{"chars": {"file": "nota_a.md", "min": 40, "max": 600}}]
BAD_CLOSED["nodes"][1]["inputs"] = ["nota_a.md"]
REVIEWED_NOTE = copy.deepcopy(NOTE)
REVIEWED_NOTE["nodes"][0]["done"].append({"review": {"criteria": "Cita la custode del faro.", "min_score": 80}})
APPROVED_NOTE = copy.deepcopy(NOTE)
APPROVED_NOTE["nodes"][0]["done"].append({"approval": "La nota va bene?"})
USER_REVIEW = copy.deepcopy(NOTE)
USER_REVIEW["nodes"].insert(1, {"id": "lettura", "type": "revisione", "title": "Lettura dell'utente", "after": ["nota"],
                                "files": ["nota.md"], "criteria": "La nota parla della custode.", "reviewer": "utente",
                                "on_fail": "nota", "done": [{"exists": "nota.md"}]})
USER_REVIEW["nodes"][2]["after"] = ["lettura"]
EDITED_NOTE = copy.deepcopy(NOTE)
EDITED_NOTE["title"] = "Nota del giorno, corretta"
SOURCE_OUTPUT = copy.deepcopy(NOTE)
SOURCE_OUTPUT["nodes"][0]["outputs"] = ["nota.md", "conta.py"]
SOURCE_OUTPUT["nodes"][0]["done"].append({"exists": "conta.py"})
CODER_FLOW = {
    "schema": 1, "title": "Conteggio del tema", "goal": "esito.txt con il numero di caratteri di tema.txt.", "revision": 1,
    "nodes": [
        {"id": "conta", "type": "lavoro", "title": "Tool di conteggio", "executor": "AgentCoder",
         "goal": "Scrivi conta_tema.py, che legge tema.txt e scrive esito.txt; poi eseguilo.", "inputs": ["tema.txt"],
         "outputs": ["esito.txt"],
         "done": [{"contains": {"file": "esito.txt", "text": "CARATTERI="}}, {"tool_exit": {"tool": "conta_tema.py", "code": 0}}]},
        {"id": "fine", "type": "fine", "title": "Esito consegnato", "after": ["conta"], "done": [{"exists": "esito.txt"}]},
    ],
}
CODER_TOOL = {"name": "conta_tema.py",
              "source": "import json, sys\nnames = json.load(sys.stdin)[\"names\"]\n"
                        "with open(names[\"t\"], encoding=\"utf-8\") as f:\n    text = f.read()\n"
                        "with open(\"esito.txt\", \"w\", encoding=\"utf-8\") as f:\n    f.write(f\"CARATTERI={len(text)}\\n\")\n"
                        "print(f\"CARATTERI={len(text)}\")\n",
              "usage_md": "## Purpose\nCounts the characters of a text file.\n\n**Input.** files: t, the text file.\n\n"
                          "**Output.** Writes esito.txt and prints `CARATTERI=<n>`.\n\n"
                          "**Example.** run_tool name=conta_tema.py files={\"t\":\"tema.txt\"} prints `CARATTERI=25`."}
NOTE_TEXT_2 = "La custode di Capo Bianco accende il faro ogni sera. La luce guida le navi. Nessuna notte resta al buio."


def web(method, path, body=None, expect_error=None):
    """A dashboard call made before a task, as the user would in the Flow view."""
    action = {"method": method, "path": path, "body": dict({"project": "{project}"}, **(body or {}))}
    if expect_error:
        action["expect_error"] = expect_error
    return action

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


def rejection(score, reason):
    return {"actor": "AgentInspector", "calls": [{"op": "review_source",
            "args": {"score": score, "violation": True, "reason": reason}}]}


TWO_NOTES_R1 = copy.deepcopy(TWO_NOTES)
TWO_NOTES_R1["revision"] = 1
TITLE_FLOW = {
    "schema": 1, "title": "Un capitolo", "goal": "capitolo_01.md con un titolo e un corpo di 50-80 caratteri.", "revision": 1,
    "nodes": [
        {"id": "capitolo", "type": "lavoro", "title": "Capitolo 1", "executor": "AgentMaster",
         "goal": "Scrivi capitolo_01.md: titolo e corpo di 50-80 caratteri.", "outputs": ["capitolo_01.md"],
         "done": [{"chars": {"file": "capitolo_01.md", "min": 50, "max": 80, "exclude_title": True}}]},
        {"id": "fine", "type": "fine", "title": "Capitolo consegnato", "after": ["capitolo"],
         "done": [{"exists": "capitolo_01.md"}]},
    ],
}
TITLE_CHAPTER = ("# Capitolo 1 — La lampada spenta del vecchio faro sul promontorio\n\n"
                 "Elena salì le scale del faro e trovò la lampada spenta da anni ancora.\n")
COUNT_SCRIPT = {"name": "conta.py", "source": "import sys\nprint(len(sys.stdin.read()))\n",
                "usage_md": "## Purpose\nCounts characters.\n\n**Input.** Text on stdin.\n\n**Output.** The count.\n\n"
                            "**Example.** `ciao` prints `4`.",
                "input": "Elena salì le scale del faro e trovò la lampada spenta da anni ancora.", "output": ""}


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
                "capitolo_01.md has 200-800 characters without the title line",
                "### Inputs attached to this node", "#### Input scheda.md (complete, as in TaskFiles now)",
                "Conflitto: una nave in difficoltà"]),
            master("node_done", {"summary": "Capitolo 1 scritto."}, expect_prompt=[
                "Measured by the Manager: capitolo_01.md has", "the node requires 200-800 characters without the title line: "
                "outside the range, correct it."]),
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
        "title": "Flow mode, stage T5: a node that fails its end clauses max_attempts times asks FlowChartAgent for a "
                 "revision with the node states; a revision with the wrong number is refused, the next one runs",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "project_files": {"Flusso/flusso.json": ONE_TRY},
        "responses": [master("node_done", {"summary": "Fatto."}),
                      submit(revised(ONE_TRY, 1), expect_prompt=[
                          "## Current flow (revision 1)", "## Node states\n- nota: blocked, 1 attempts",
                          "Node nota is blocked. Flow node nota failed its end clauses 1 times | nota.md was not written in this task",
                          "with revision 2"]),
                      submit(revised(ONE_TRY, 2, max_attempts=2), expect_prompt=["R3", "keeps its revision number: it must be revision 2."]),
                      master("write_file", {"name": "nota.md", "text": NOTE_TEXT}, expect_prompt=["Current node: nota"]),
                      master("node_done", {"summary": "nota.md scritta."})],
        "expect": {"state": "completed",
                   "events": ["node.blocked", "flow.revision_requested", "flow.invalid", "flow.revised", "flow.completed"],
                   "absent_events": ["task.blocked"],
                   "files": [{"path": "Flusso/revisioni/flusso_r1.json", "contains": ["\"max_attempts\": 1"]},
                             {"path": "Flusso/flusso.json", "contains": ["\"revision\": 2", "\"max_attempts\": 2"]}]},
    },
    "flow_revision_limit": {
        "title": "Flow mode, stage T5: after three revisions caused by the same blocked node the task stops and waits for the user",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "project_files": {"Flusso/flusso.json": ONE_TRY},
        "responses": [master("node_done", {"summary": "Fatto."}), submit(revised(ONE_TRY, 2)),
                      master("node_done", {"summary": "Fatto."}), submit(revised(ONE_TRY, 3)),
                      master("node_done", {"summary": "Fatto."}), submit(revised(ONE_TRY, 4)),
                      master("node_done", {"summary": "Fatto."})],
        "expect": {"state": "blocked", "events": ["flow.revised", "node.blocked"], "absent_events": ["flow.completed"],
                   "event_details": [{"type": "task.blocked", "contains": "still blocked after 3 revisions"}]},
    },
    "flow_review_blocked": {
        "title": "Flow mode: a negative review on a revisione node without on_fail asks for a revision; the closed node is "
                 "kept and the revised flow ends without redoing it",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "project_files": {"Flusso/flusso.json": REVIEW},
        "responses": NOTE_WORK + [
            inspector(30, "La nota non parla del tema.", expect_prompt=[
                "Flow review | node controlla", "Criteria: Tre frasi chiare. | Chiarezza", "at least 70", "### nota.md", "La sua luce ruota"]),
            submit(revised(NOTE, 2), expect_prompt=[
                "Node controlla is blocked. Flow review controlla did not pass and has no on_fail node",
                "La nota non parla del tema.", "- nota: closed, 1 attempts | nota.md scritta"])],
        "expect": {"state": "completed", "events": ["review.revision_requested", "flow.revision_requested", "flow.revised", "flow.completed"],
                   "event_details": [{"type": "flow.revised", "contains": "\"kept\":\"nota\""}]},
    },
    "flow_approval": {
        "title": "Flow mode, stage T6: with approval on, a new flow waits for the user; approving another revision is "
                 "refused, approving the current one lets the next task run it",
        "settings": dict(SETTINGS, flow_approval=True), "task_files": TASK,
        "tasks": [
            {"markdown": MARKDOWN, "expect": {
                "state": "blocked", "events": ["flow.created", "flow.waiting_user"], "absent_events": ["flow.started"],
                "event_details": [{"type": "task.blocked", "contains": "waits for the user's approval"}],
                "files": [{"path": "Flusso/flusso.json", "contains": ["Nota del giorno"]}]}},
            {"markdown": MARKDOWN,
             "before": [web("POST", "/web/flow/approve", {"revision": 2}, expect_error="non è quella corrente"),
                        web("POST", "/web/flow/approve", {"revision": 1})],
             "expect": {"state": "completed", "events": ["flow.loaded", "flow.approved", "flow.completed"],
                        "absent_events": ["flow.requested", "flow.waiting_user"]}},
        ],
        "responses": [submit(NOTE, expect_prompt=["## Project assignment"])] + NOTE_WORK,
    },
    "flow_user_approval": {
        "title": "Flow mode, stage T6: an approval clause stops the task with the question; a refusal needs a comment "
                 "and sends the node back to the Master with it; the approval closes the node and the flow",
        "settings": SETTINGS, "task_files": TASK,
        "project_files": {"Flusso/flusso.json": APPROVED_NOTE},
        "tasks": [
            {"markdown": MARKDOWN, "expect": {
                "state": "blocked", "events": ["node.waiting_user"], "absent_events": ["node.closed"],
                "event_details": [{"type": "task.blocked", "contains": "Flow node nota waits for the user: La nota va bene?"}]}},
            {"markdown": MARKDOWN,
             "before": [web("POST", "/web/flow/nodes/nota/answer", {"approved": False}, expect_error="Scrivi che cosa va corretto"),
                        web("POST", "/web/flow/nodes/fine/answer", {"approved": True}, expect_error="non attende una risposta"),
                        web("POST", "/web/flow/nodes/nota/answer", {"approved": False, "comment": "Nomina la custode."})],
             "expect": {"state": "blocked", "events": ["review.revision_requested", "node.check_failed", "node.waiting_user"],
                        "absent_events": ["node.closed"]}},
            {"markdown": MARKDOWN,
             "before": [web("POST", "/web/flow/nodes/nota/answer", {"approved": True, "comment": "Ora va bene."})],
             "expect": {"state": "completed", "events": ["review.approved", "node.closed", "flow.completed"],
                        "event_details": [{"type": "node.closed", "contains": "user approved: Ora va bene."}],
                        "files": [{"path": "TaskFiles/nota.md", "contains": ["La custode di Capo Bianco"]}]}},
        ],
        "responses": NOTE_WORK + [
            master("write_file", {"name": "nota.md", "text": NOTE_TEXT_2}, expect_prompt=[
                "This node was reopened. The user did not approve the result: Nomina la custode."]),
            master("node_done", {"summary": "nota.md riscritta con la custode."}),
        ],
    },
    "flow_user_review": {
        "title": "Flow mode, stage T6: a revisione node with reviewer utente waits for the user; a refusal reopens its "
                 "on_fail node with the comment, the approval of the new text ends the flow",
        "settings": SETTINGS, "task_files": TASK,
        "project_files": {"Flusso/flusso.json": USER_REVIEW},
        "tasks": [
            {"markdown": MARKDOWN, "expect": {
                "state": "blocked", "events": ["node.closed", "node.waiting_user"],
                "event_details": [{"type": "task.blocked", "contains": "Review nota.md: La nota parla della custode."}]}},
            {"markdown": MARKDOWN,
             "before": [web("POST", "/web/flow/nodes/lettura/answer", {"approved": False, "comment": "Manca la custode."})],
             "expect": {"state": "blocked", "events": ["review.revision_requested", "node.reopened", "node.waiting_user"]}},
            {"markdown": MARKDOWN,
             "before": [web("POST", "/web/flow/nodes/lettura/answer", {"approved": True})],
             "expect": {"state": "completed", "events": ["review.approved", "flow.completed"],
                        "event_details": [{"type": "node.closed", "contains": "\"checks\":\"nota.md exists; user approved\""}]}},
        ],
        "responses": NOTE_WORK + [
            master("write_file", {"name": "nota.md", "text": NOTE_TEXT_2}, expect_prompt=[
                "This node was reopened. Review lettura did not pass: user did not approve: Manca la custode."]),
            master("node_done", {"summary": "nota.md riscritta con la custode."}),
        ],
    },
    "flow_user_edit": {
        "title": "Flow mode, stage T6: the user's own definition is validated as the next revision (an invalid one is "
                 "refused with the rule codes); a revision asked in the Flow view goes to FlowChartAgent at the next task",
        "settings": SETTINGS, "task_files": TASK,
        "project_files": {"Flusso/flusso.json": NOTE},
        "tasks": [
            {"markdown": MARKDOWN,
             "before": [web("PUT", "/web/flow", {"flow": NO_END}, expect_error="Il flusso non è valido"),
                        web("PUT", "/web/flow", {"flow": EDITED_NOTE}),
                        web("POST", "/web/flow/revise", {"reason": ""}, expect_error="Scrivi il motivo"),
                        web("POST", "/web/flow/revise", {"reason": "Aggiungi una seconda nota."})],
             "expect": {"state": "completed",
                        "events": ["flow.loaded", "flow.revision_requested", "flow.revised", "flow.completed"],
                        "absent_events": ["flow.invalid"],
                        "files": [{"path": "Flusso/revisioni/flusso_r1.json", "contains": ["\"Nota del giorno\""]},
                                  {"path": "Flusso/revisioni/flusso_r2.json", "contains": ["Nota del giorno, corretta"]},
                                  {"path": "Flusso/flusso.json", "contains": ["\"revision\": 3", "nota2.md"]}]}},
        ],
        "responses": [
            submit(dict(TWO_NOTES, revision=3), expect_prompt=[
                "## Current flow (revision 2)", "Nota del giorno, corretta", "The user asks for a revision: Aggiungi una seconda nota.",
                "with revision 3"]),
            master("write_file", {"name": "nota.md", "text": NOTE_TEXT}),
            master("node_done", {"summary": "nota.md scritta."}),
            master("write_file", {"name": "nota2.md", "text": NOTE_TEXT_2}),
            master("node_done", {"summary": "nota2.md scritta."}),
        ],
    },
    "flow_resume_two_tasks": {
        "title": "Flow mode, stage T5: later tasks with the same assignment resume the flow at the first open node; "
                 "the node's output is patched in place and rewritten under its canonical name, never as a numbered copy",
        "settings": SETTINGS,
        "tasks": [
            {"markdown": NOVEL_TASK, "expect": {"state": "blocked", "events": ["flow.created", "node.closed"]}},
            {"markdown": NOVEL_TASK, "expect": {
                "state": "blocked", "events": ["flow.loaded", "file.modified"], "absent_events": ["file.patch_refused"],
                "files": [{"path": "TaskFiles/capitolo_01.md", "contains": ["accese la lanterna grande"]}],
                "absent_files": ["TaskFiles/capitolo_01_1.md"]}},
            {"markdown": NOVEL_TASK, "expect": {
                "state": "completed", "events": ["flow.loaded", "flow.completed", "file.replaced"],
                "absent_events": ["flow.requested", "flow.revision_requested"],
                "event_details": [{"type": "task.completion_requested", "contains": "CAPITOLI=1"}],
                "files": [{"path": "TaskFiles/capitolo_01.md", "contains": ["verso nord"]}],
                "absent_files": ["TaskFiles/capitolo_01_1.md"]}},
        ],
        "responses": [
            submit(NOVEL),
            master("write_file", {"name": "scheda.md", "text": SCHEDA}),
            master("node_done", {"summary": "Scheda pronta."}),
            master("write_file", {"name": "capitolo_01.md", "text": CAP_SHORT}),
            master("report_blocked", {"reason": "Mi fermo qui per oggi."}),
            master("apply_patch", {"name": "capitolo_01.md", "before": "accese la lanterna.",
                                   "after": "accese la lanterna grande."}),
            master("report_blocked", {"reason": "Riprendo domani."}),
            master("write_file", {"name": "capitolo_01.md", "text": CAP_LONG}, expect_prompt=[
                "1 of 3 nodes are closed", "Current node: capitolo | Capitolo 1", "- scheda (Scheda della storia): Scheda pronta."],
                reject_prompt=["Mi fermo qui"]),
            master("node_done", {"summary": "Capitolo 1 scritto."}, expect_prompt=[
                "outputs of the current flow node keep their name"]),
            master("node_done", {"summary": "CAPITOLI=1"}),
        ],
    },
    "flow_new_assignment": {
        "title": "Flow mode, stage T5: a new assignment asks FlowChartAgent to revise the flow; a revision that changes a "
                 "closed node without reopen is refused (R1), the next one keeps the closed node and adds the new work",
        "settings": SETTINGS, "task_files": TASK,
        "tasks": [
            {"markdown": MARKDOWN, "expect": {"state": "completed", "events": ["flow.created", "flow.completed"]}},
            {"markdown": "Aggiungi una seconda nota in nota2.md che continua nota.md.", "expect": {
                "state": "completed", "events": ["flow.revision_requested", "flow.invalid", "flow.revised", "flow.completed"],
                "event_details": [{"type": "flow.revised", "contains": "\"kept\":\"nota\""}],
                "files": [{"path": "Flusso/revisioni/flusso_r1.json", "contains": ["Nota del giorno"]},
                          {"path": "Flusso/flusso.json", "contains": ["\"revision\": 2", "nota2.md"]}]}},
        ],
        "responses": [submit(NOTE)] + NOTE_WORK + [
            submit(BAD_CLOSED, expect_prompt=[
                "## Project assignment\n\nAggiungi una seconda nota", "## Current flow (revision 1)",
                "- nota: closed, 1 attempts | nota.md scritta", "different assignment", "with revision 2"]),
            submit(TWO_NOTES, expect_prompt=["R1", "keeps its revision number: it must be revision 2."]),
            master("write_file", {"name": "nota2.md", "text": NOTE_TEXT + " Il giorno dopo il mare era calmo."},
                   expect_prompt=["1 of 3 nodes are closed", "Current node: nota2", "- nota (Scrivi la nota): nota.md scritta"]),
            master("node_done", {"summary": "nota2.md scritta."}),
        ],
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
                "Current node: capitoli.1", "This node was reopened. Review coerenza did not pass", "Elena è chiamata Anna"],
                reject_prompt=["they all pass"]),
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
                "Passed: nota.md has", "Failed checks for this node: 1 of 3"], reject_prompt=["they all pass"]),
            master("node_done", {"summary": "nota.md con la custode."}),
            inspector(90, "Completa."),
        ],
        "expect": {"state": "completed", "events": ["call.retry", "review.revision_requested", "review.approved", "flow.completed"],
                   "event_details": [{"type": "node.closed", "contains": "review 90/100 (minimum 80)"}]},
    },
    # Stage T7: the step mode cases, rewritten for the flow.
    "flow_master_call_retry": {
        "title": "Flow mode, stage T7: a node_done with missing fields is rejected once and corrected, keeping the latest "
                 "result (project 16c failure); a second rejection in a row still ends the task",
        "settings": dict(SETTINGS, inspector=False), "task_files": TASK, "markdown": MARKDOWN,
        "project_files": {"Flusso/flusso.json": TWO_NOTES_R1},
        "responses": [
            master("write_file", {"name": "nota.md", "text": NOTE_TEXT}, expect_prompt=["Current node: nota"]),
            master("node_done", {}, expect_prompt=["File created: nota.md"]),
            master("node_done", {"summary": "nota.md scritta."}, expect_prompt=[
                "Your last call was rejected and nothing was executed", "missing fields: summary", "File created: nota.md"]),
            master("node_done", {}, expect_prompt=["Node nota closed", "Node nota2 is open"],
                   reject_prompt=["Your last call was rejected"]),
            master("node_done", {}, expect_prompt=["Your last call was rejected"]),
        ],
        "expect": {"state": "failed", "events": ["call.retry", "node.closed"], "absent_events": ["flow.completed"],
                   "event_details": [{"type": "node.closed", "contains": "\"node\":\"nota\""}]},
    },
    "flow_title_and_script": {
        "title": "Flow mode, stage T7: a length clause without the title line; verify_file reports both lengths; a Master "
                 "script rejected up to the review limit returns to the Master instead of blocking the task (project 16s block)",
        "settings": SETTINGS, "markdown": "Scrivi capitolo_01.md: titolo e un corpo di 50-80 caratteri senza il titolo.",
        "project_files": {"Flusso/flusso.json": TITLE_FLOW}, "timeout_s": 180,
        "responses": [
            master("write_file", {"name": "capitolo_01.md", "text": TITLE_CHAPTER}, expect_prompt=[
                "capitolo_01.md has 50-80 characters without the title line", "Do not write a tool to count them"]),
            master("verify_file", {"name": "capitolo_01.md", "contains": ""}),
            master("invia_script", COUNT_SCRIPT, expect_prompt=["Length: ", "70 without the title line"]),
            rejection(10, "The guide promises an output parameter the source does not implement."),
            master("invia_script", COUNT_SCRIPT, expect_prompt=["invia_script rejected by Inspector", "Revise the source"]),
            rejection(20, "Still inconsistent with the guide."),
            master("node_done", {"summary": "Capitolo 1 scritto."}, expect_prompt=[
                "rejected by Inspector 2 times, the review limit", "The task continues"]),
        ],
        "expect": {"state": "completed", "events": ["review.attempts_exhausted", "node.closed", "flow.completed"],
                   "absent_events": ["task.blocked", "node.check_failed"],
                   "event_details": [{"type": "node.closed",
                                      "contains": "capitolo_01.md has 70 characters without the title line"}]},
    },
    # Fixes from the first real T8 run (project 16f).
    "flow_master_attempts_per_node": {
        "title": "Flow mode, 16f fix: the Master's attempts count per node, so failed steps in two nodes do not use up "
                 "the task's limit (project 16f blocked on its third delegation); write_file reports the node's lengths",
        "settings": dict(SETTINGS, inspector=False, master_limit=2), "task_files": TASK, "markdown": MARKDOWN,
        "project_files": {"Flusso/flusso.json": TWO_NOTES_R1},
        "responses": [
            master("write_file", {"name": "nota.md", "text": NOTE_TEXT}, expect_prompt=["Current node: nota"]),
            master("read_file", {"name": "assente.md"}, expect_prompt=[
                f"Measured by the Manager: nota.md has {len(NOTE_TEXT)} characters; the node requires 40-600 characters: "
                "within the range."]),
            master("node_done", {"summary": "nota.md scritta."}, expect_prompt=[
                "read_file failed", "The Manager checked the end clauses now and they all pass (nota.md has"]),
            master("write_file", {"name": "nota2.md", "text": NOTE_TEXT_2}, expect_prompt=[
                "Node nota closed", "Current node: nota2", "#### Input nota.md (complete, as in TaskFiles now)",
                "La custode non lo lascia mai spento."]),
            master("read_file", {"name": "assente.md"}),
            master("node_done", {"summary": "nota2.md scritta."}, expect_prompt=["read_file failed"]),
        ],
        "expect": {"state": "completed", "events": ["master.attempt", "node.closed", "flow.completed"],
                   "absent_events": ["task.blocked"],
                   "event_details": [{"type": "node.closed", "contains": "\"node\":\"nota2\""}]},
    },
    "flow_source_output_refused": {
        "title": "Flow mode, 16f fix: a flow that lists a tool's source as a node output is refused (V11) with the "
                 "revision number to keep; the corrected flow is accepted",
        "settings": SETTINGS, "task_files": TASK, "markdown": MARKDOWN,
        "responses": [submit(SOURCE_OUTPUT),
                      submit(NOTE, expect_prompt=["## Your previous flow was refused", "V11", "conta.py is the source of a tool",
                                                  "A corrected flow keeps its revision number: it must be revision 1."])] + NOTE_WORK,
        "expect": {"state": "completed", "events": ["flow.invalid", "flow.created", "flow.completed"]},
    },
    # Fixes from the second real T8 run (project 16g).
    "flow_coder_node_ready": {
        "title": "Flow mode, 16g fix: a node given to the Coder tells the Master that it runs the approved tool itself; once "
                 "the tool has written the outputs, the node context says every clause passes and asks for node_done",
        "settings": dict(SETTINGS, coder=True, inspector=False), "task_files": TASK, "markdown": MARKDOWN,
        "project_files": {"Flusso/flusso.json": CODER_FLOW}, "timeout_s": 240,
        "responses": [
            master("delegate_task", {"agent": "AgentCoder", "task": "Crea conta_tema.py: legge tema.txt e scrive esito.txt."},
                   expect_prompt=["This node is assigned to AgentCoder", "it cannot run tools",
                                  "run it yourself with run_tool"],
                   reject_prompt=["they all pass"]),
            {"actor": "AgentCoder", "calls": [{"op": "submit_python", "args": CODER_TOOL}]},
            master("run_tool", {"name": "conta_tema.py", "files": {"t": "tema.txt"}}, reject_prompt=["they all pass"]),
            master("node_done", {"summary": "conta_tema.py eseguito: esito.txt scritto."}, expect_prompt=[
                "CARATTERI=", "The Manager checked the end clauses now and they all pass",
                "without further work or delegations"]),
        ],
        "expect": {"state": "completed", "events": ["node.closed", "flow.completed"],
                   "absent_events": ["task.blocked", "node.check_failed"],
                   "files": [{"path": "TaskFiles/esito.txt", "contains": ["CARATTERI="]}]},
    },
}
for name, body in cases.items():
    (OUT / f"{name}.json").write_text(json.dumps(body, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    print("wrote", name)
