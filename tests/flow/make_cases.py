"""Writes the FlowSpecTest cases in tests/flow/cases. Run: py -I tests/flow/make_cases.py

Most cases change one thing in the novel flow of docs/FlowChartAgent_Progetto.md (section 10), so each case shows
which rule it breaks. Rewrite the cases with this script instead of editing the JSON by hand.
"""
import copy
import json
import pathlib

OUT = pathlib.Path(__file__).resolve().parent / "cases"
CHAPTERS = [f"capitolo_{n:02d}.md" for n in range(1, 6)]

NOVEL = {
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
         "items": {"from": 1, "to": 5}, "sequential": True,
         "node": {"type": "lavoro", "title": "Capitolo {n}", "executor": "AgentMaster",
                  "goal": "Scrivi il capitolo {n} seguendo il piano della scheda.",
                  "inputs": ["scheda_storia.md"], "outputs": ["capitolo_{n:02}.md"],
                  "notes": "Titolo '# Capitolo {n} — ...', terza persona, passato remoto, con dialoghi.",
                  "done": [{"chars": {"file": "capitolo_{n:02}.md", "min": 3500, "max": 4000, "exclude_title": True}}]}},
        {"id": "coerenza", "type": "revisione", "title": "Coerenza della storia", "after": ["capitoli"],
         "files": ["scheda_storia.md"] + CHAPTERS,
         "criteria": "Personaggi, luoghi e fatti coerenti con la scheda; il finale chiude la trama.",
         "reviewer": "AgentInspector", "on_fail": "capitoli",
         "done": [{"review": {"criteria": "Coerenza", "min_score": 70}}]},
        {"id": "assembla", "type": "lavoro", "title": "Assemblaggio", "executor": "AgentCoder", "after": ["coerenza"],
         "goal": "Tool che unisce i cinque capitoli in romanzo.md e romanzo.html senza modificarli.",
         "inputs": CHAPTERS, "outputs": ["romanzo.md", "romanzo.html"],
         "done": [{"exists": "romanzo.md"}, {"exists": "romanzo.html"},
                  {"contains": {"file": "romanzo.md", "text": "# Capitolo 5"}}]},
        {"id": "fine", "type": "fine", "title": "Romanzo consegnato", "after": ["assembla"],
         "done": [{"count": {"glob": "capitolo_*.md", "equals": 5}}, {"summary_equals": "CAPITOLI=5"}]},
    ],
}
NOVEL_ORDER = ["scheda", "capitoli.1", "capitoli.2", "capitoli.3", "capitoli.4", "capitoli.5", "capitoli",
               "coerenza", "assembla", "fine"]

cases = {}


def novel():
    return copy.deepcopy(NOVEL)


def node(flow, node_id):
    return next(n for n in flow["nodes"] if n["id"] == node_id)


def case(name, title, flow, ok, codes=(), messages=(), context=None, **expect):
    body = {"ok": ok, "codes": sorted(set(codes))}
    if messages:
        body["messages"] = list(messages)
    body.update(expect)
    cases[name] = {"title": title, "flow": flow, "context": context or {}, "expect": body}


# Valid flows
case("valid_novel", "The novel flow of the design document is valid and expands into five sequential chapters",
     novel(), True, order=NOVEL_ORDER,
     nodes={"capitoli.1": {"after": ["scheda"], "title": "Capitolo 1", "item": "1", "parent": "capitoli", "max_attempts": 3},
            "capitoli.3": {"after": ["capitoli.2"], "outputs": ["capitolo_03.md"], "type": "lavoro",
                           "goal": "Scrivi il capitolo 3 seguendo il piano della scheda.",
                           "done": [{"chars": {"file": "capitolo_03.md", "min": 3500, "max": 4000, "exclude_title": True}}]},
            "capitoli": {"after": [f"capitoli.{n}" for n in range(1, 6)], "group_after": ["scheda"], "sequential": True},
            "coerenza": {"max_attempts": 3}})

video = {
    "schema": 1, "title": "Filmato dimostrativo", "goal": "Filmato di tre scene con voce fuori campo.",
    "nodes": [
        {"id": "soggetto", "type": "lavoro", "title": "Soggetto", "executor": "AgentWorker",
         "goal": "Idea e struttura del filmato.", "inputs": ["brief.md"], "outputs": ["soggetto.md"],
         "done": [{"exists": "soggetto.md"}], "max_attempts": 2},
        {"id": "scene", "type": "per_ogni", "title": "Scene", "after": ["soggetto"], "sequential": False,
         "items": ["intro", "demo", "chiusura"],
         "node": {"title": "Scena {item}", "executor": "AgentMaster", "goal": "Testo e immagini della scena {item}.",
                  "inputs": ["soggetto.md"], "outputs": ["scena_{n:03}_{item}.md"],
                  "done": [{"chars": {"file": "scena_{n:03}_{item}.md", "max": 1500}}]}},
        {"id": "ok_utente", "type": "revisione", "title": "Approvazione", "after": ["scene"],
         "files": ["scena_001_intro.md", "scena_002_demo.md", "scena_003_chiusura.md"],
         "criteria": "Il ritmo è adatto a un filmato di due minuti?", "reviewer": "utente",
         "done": [{"approval": "Approvi le tre scene?"}]},
        {"id": "fine", "type": "fine", "title": "Fine", "after": ["ok_utente"],
         "done": [{"count": {"glob": "scena_*.md", "min": 3}}]},
    ],
}
case("valid_parallel_items", "Text items, {item} and {n:03}, independent repetitions and a review by the user",
     video, True, context={"files": ["Brief.md"], "executors": ["AgentMaster", "AgentWorker"]},
     order=["soggetto", "scene.1", "scene.2", "scene.3", "scene", "ok_utente", "fine"],
     nodes={"scene.2": {"after": ["soggetto"], "outputs": ["scena_002_demo.md"], "title": "Scena demo", "item": "demo"},
            "soggetto": {"max_attempts": 2}})

# V1: shape
f = novel(); node(f, "scheda")["descrizione"] = "x"
case("v1_unknown_field", "A field outside the schema is refused", f, False, ["V1"], ["Field descrizione is not allowed"])
f = novel(); del node(f, "assembla")["done"]
case("v1_missing_done", "A lavoro node without done", f, False, ["V1"], ["Field done must be a non-empty list"])
f = novel(); node(f, "scheda")["done"] = [{"chars": {"file": "scheda_storia.md", "min": 5000, "max": 4500}}]
case("v1_chars_bounds", "chars with min above max", f, False, ["V1"], ["with min not above max"])
f = novel(); node(f, "assembla")["done"].append({"summary_equals": "OK"})
case("v1_summary_outside_fine", "summary_equals only in the fine node", f, False, ["V1"], ["belongs only to the fine node"])
f = novel(); node(f, "assembla")["done"].append({"lunghezza": 3})
case("v1_unknown_clause", "An unknown clause lists the known ones", f, False, ["V1"], ["Unknown clause lunghezza"])
f = novel(); node(f, "assembla")["outputs"] = ["out/romanzo.md", "romanzo.html"]
case("v1_file_with_folder", "Output names are plain file names", f, False, ["V1"], ["invalid file name: out/romanzo.md"])
f = novel(); f["schema"] = 2
case("v1_schema", "Only schema 1 is accepted", f, False, ["V1"], ["Field schema must be 1"])
f = novel(); node(f, "scheda")["id"] = "Scheda"
case("v1_id_pattern", "Ids use a-z, 0-9 and _", f, False, ["V1"], ["Field id must be"])
f = novel(); node(f, "capitoli")["node"]["after"] = ["scheda"]
case("v1_template_after", "The per_ogni template has no id or after of its own", f, False, ["V1"],
     ["Field after is not allowed in a per_ogni template node"])

# V2: references and ids
f = novel(); node(f, "assembla")["after"] = ["revisione_finale"]
case("v2_missing_after", "after names a node that does not exist", f, False, ["V2"], ["after names revisione_finale"])
f = novel(); f["nodes"].insert(1, copy.deepcopy(node(f, "scheda")))
case("v2_duplicate_id", "Two nodes with the same id", f, False, ["V2"], ["The id scheda is used by more than one node"])
f = novel(); node(f, "coerenza")["on_fail"] = "capitolo"
case("v2_on_fail_missing", "on_fail names a node that does not exist", f, False, ["V2"], ["on_fail names capitolo"])

# V3: cycles
f = novel(); node(f, "scheda")["after"] = ["assembla"]
case("v3_cycle", "after links that form a cycle", f, False, ["V3"], ["form a cycle among: scheda"])

# V4: on_fail goes back
f = novel(); node(f, "coerenza")["on_fail"] = "assembla"
case("v4_on_fail_forward", "on_fail must name an earlier node", f, False, ["V4"], ["on_fail must name a node that comes before"])

# V5: inputs
f = novel(); node(f, "scheda")["inputs"] = ["appunti.md"]
case("v5_missing_input", "An input that is neither in the project nor produced", f, False, ["V5"],
     ["appunti.md is not in the project and no node produces it"])
case("v5_input_in_project", "The same input is fine when the project has the file (case-insensitive)", f, True,
     context={"files": ["Appunti.MD"]}, order=NOVEL_ORDER)
f = novel(); node(f, "assembla")["after"] = ["scheda"]; node(f, "fine")["after"] = ["assembla", "coerenza"]
case("v5_input_not_before", "An input produced by a node that does not come before", f, False, ["V5"],
     ["capitolo_01.md comes from capitoli.1, which does not come before this node"])

# V6: one producer per output
f = novel(); node(f, "assembla")["outputs"].append("scheda_storia.md")
case("v6_two_producers", "Two nodes declare the same output", f, False, ["V6"],
     ["scheda_storia.md is already an output of scheda"])
f = novel(); tpl = node(f, "capitoli")["node"]; tpl["outputs"] = ["capitolo.md"]
tpl["done"] = [{"chars": {"file": "capitolo.md", "min": 3500, "max": 4000}}]
case("v6_template_without_placeholder", "A repeated node whose output has no placeholder", f, False, ["V5", "V6"],
     ["capitolo.md is already an output of capitoli.1"])

# V7: the fine node
f = novel(); f["nodes"] = [n for n in f["nodes"] if n["id"] != "fine"]
case("v7_no_fine", "A flow without fine node", f, False, ["V7"], ["needs one fine node"])
f = novel(); extra = copy.deepcopy(node(f, "fine")); extra["id"] = "fine_bis"; f["nodes"].append(extra)
case("v7_two_fine", "A flow with two fine nodes", f, False, ["V7"], ["more than one fine node"])
f = novel(); f["nodes"].insert(1, {"id": "copertina", "type": "lavoro", "title": "Copertina", "executor": "AgentMaster",
                                  "goal": "Testo della copertina.", "outputs": ["copertina.md"], "done": [{"exists": "copertina.md"}]})
case("v7_dangling_node", "A node that does not lead to the fine node", f, False, ["V7"],
     ["These nodes do not lead to the fine node: copertina"])
f = novel(); f["nodes"].append({"id": "dopo", "type": "lavoro", "title": "Dopo la fine", "executor": "AgentMaster",
                                "after": ["fine"], "goal": "x", "outputs": ["dopo.md"], "done": [{"exists": "dopo.md"}]})
case("v7_after_fine", "No node comes after the fine node", f, False, ["V7"], ["No node can come after the fine node"])

# V8: each lavoro checks its own outputs
f = novel(); node(f, "scheda")["done"] = [{"review": {"criteria": "Scheda completa", "min_score": 70}}]
case("v8_no_deterministic_check", "A lavoro node checked only by a review", f, False, ["V8"],
     ["No deterministic clause checks an output of this node"])

# V9: limits
f = novel(); node(f, "capitoli")["items"] = {"from": 1, "to": 60}
case("v9_too_many_items", "A per_ogni with more than 50 repetitions", f, False, ["V9"], ["repeats at most 50 times"])
f = novel(); node(f, "scheda")["max_attempts"] = 9
case("v9_max_attempts", "max_attempts above 5", f, False, ["V9"], ["max_attempts must be a whole number from 1 to 5"])
f = novel(); node(f, "capitoli")["items"] = {"from": 1, "to": 50}
f["nodes"].insert(2, {"id": "illustrazioni", "type": "per_ogni", "title": "Illustrazioni", "after": ["scheda"],
                      "items": {"from": 1, "to": 20},
                      "node": {"title": "Illustrazione {n}", "executor": "AgentWorker", "goal": "Descrivi l'illustrazione {n}.",
                               "outputs": ["illustrazione_{n:02}.md"], "done": [{"exists": "illustrazione_{n:02}.md"}]}})
node(f, "fine")["after"] = ["assembla", "illustrazioni"]
case("v9_too_many_nodes", "More than 60 nodes after expansion", f, False, ["V9"], ["at most 60 are allowed"])

# V10: executors enabled in the project
case("v10_coder_disabled", "A node for the Coder when the project has no Coder", novel(), False, ["V10"],
     ["AgentCoder is not enabled"], context={"executors": ["AgentMaster", "AgentInspector"]})
case("v10_inspector_disabled", "A review by the Inspector when the Inspector is off", novel(), False, ["V10"],
     ["AgentInspector is not enabled"], context={"executors": ["AgentMaster", "AgentCoder"]})

# V11: a tool's source is neither an output nor a file to check (first real run of T8, project 16f)
f = novel(); node(f, "assembla")["outputs"].append("assembla.py")
node(f, "assembla")["done"].append({"exists": "assembla.py"})
case("v11_source_output", "The tool's source as an output and in an exists clause", f, False, ["V11"],
     ["assembla.py is the source of a tool, not an output", "Clause exists reads assembla.py, the source of a tool"])
f = novel(); node(f, "assembla")["done"].append({"contains": {"file": "assembla.py", "text": "TOTALE"}})
case("v11_source_clause", "A contains clause on the tool's source", f, False, ["V11"],
     ["Clause contains reads assembla.py"])
f = novel(); node(f, "assembla")["done"].append({"tool_exit": {"tool": "assembla.py", "code": 0}})
case("v11_tool_exit_allowed", "The tool itself is checked with tool_exit", f, True, order=NOVEL_ORDER)

# Revisions
closed = ["scheda", "capitoli.1", "capitoli.2"]
f = novel(); f["revision"] = 2; node(f, "capitoli")["items"] = {"from": 1, "to": 6}
node(f, "capitoli")["node"]["done"][0]["chars"]["max"] = 4200
node(f, "fine")["done"][0]["count"]["equals"] = 6
node(f, "coerenza")["files"].append("capitolo_06.md"); node(f, "assembla")["inputs"].append("capitolo_06.md")
case("r_valid_revision", "A revision that adds a chapter and keeps the closed nodes", f, True,
     context={"previous": novel(), "closed": closed})
f = novel(); f["revision"] = 2; node(f, "scheda")["outputs"] = ["scheda.md"]
node(f, "scheda")["done"] = [{"exists": "scheda.md"}]
for n in ("capitoli",): node(f, n)["node"]["inputs"] = ["scheda.md"]
node(f, "coerenza")["files"][0] = "scheda.md"
case("r1_closed_output_changed", "A closed node keeps its outputs", f, False, ["R1"], ["scheda is closed"],
     context={"previous": novel(), "closed": closed})
f2 = copy.deepcopy(f); f2["reopen"] = [{"node": "scheda", "reason": "La scheda va rinominata per coerenza con il progetto."}]
case("r2_reopen_allows_change", "A closed node listed in reopen with a reason may change", f2, True,
     context={"previous": novel(), "closed": closed})
f3 = novel(); f3["revision"] = 2; f3["reopen"] = [{"node": "assembla", "reason": "Rifare."}]
case("r2_reopen_open_node", "reopen names only closed nodes", f3, False, ["R2"], ["reopen names assembla, which is not a closed node"],
     context={"previous": novel(), "closed": closed})
f = novel(); f["revision"] = 3
case("r3_revision_number", "A revision is numbered previous + 1", f, False, ["R3"], ["must have revision 2"],
     context={"previous": novel(), "closed": closed})
f = novel(); f["reopen"] = []
case("v1_reopen_first_flow", "reopen belongs only to a revision", f, False, ["V1"], ["belongs only to a revision"])
case("saved_revision_read_back", "A saved revision read back (revision 2 with reopen) is not checked as a first flow", f2, True,
     context={"saved": True})

OUT.mkdir(exist_ok=True)
for old in OUT.glob("*.json"):
    old.unlink()
for name, body in cases.items():
    (OUT / f"{name}.json").write_text(json.dumps(body, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
print(f"{len(cases)} cases written to {OUT}")
