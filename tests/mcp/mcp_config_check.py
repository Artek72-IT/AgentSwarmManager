"""End-to-end check of the MCP bridge's configuration tools (ManagerMcpBridge.exe -> ManagerMcpConfig.cpp).

Starts AgentSwarmManager.exe --api-only on a temporary MCP experiment (build/Progetti/McpExperiments/zz-mcpcheck-*),
with test hooks so it runs beside the user's own Manager and can reach no model: ASM_TEST_MCP_PORT moves the MCP port off
9090 and ASM_TEST_DEEPSEEK_URL / ASM_TEST_CLAUDE_URL / ASM_TEST_SEARCH_URL point at a closed local port. The Wiki runs
it starts fail at their first request or are cancelled, and no test task is submitted, so no tokens are spent. Then drives the bridge over STDIO, checks each tool and the refused paths, stops both and deletes the experiment.

Usage (from the repository root):  py -I tests/mcp/mcp_config_check.py [--build DIR]
"""

import argparse
import hashlib
import hmac
import json
import os
import secrets
import shutil
import socket
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CONTEXT = b"AgentSwarmManager/MCP/12-TestDeepSeekFlash/v1"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Bridge:
    def __init__(self, env):
        self.process = subprocess.Popen([str(BRIDGE)], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE)
        self.next_id = 0

    def rpc(self, method, params=None):
        self.next_id += 1
        message = {"jsonrpc": "2.0", "id": self.next_id, "method": method, "params": params or {}}
        self.process.stdin.write((json.dumps(message) + "\n").encode("utf-8"))
        self.process.stdin.flush()
        return json.loads(self.process.stdout.readline())

    def call(self, tool_name, /, **arguments):
        result = self.rpc("tools/call", {"name": tool_name, "arguments": arguments})["result"]
        return json.loads(result["content"][0]["text"]), result["isError"]

    def close(self):
        self.process.stdin.close()
        self.process.wait(10)


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", default=str(ROOT / "build"), help="build folder (default: build)")
    build = Path(parser.parse_args().build).resolve()
    global BRIDGE
    EXE, BRIDGE = build / "AgentSwarmManager.exe", build / "ManagerMcpBridge.exe"
    for exe in (EXE, BRIDGE):
        if not exe.is_file():
            sys.exit(f"Missing {exe}: build AgentSwarmManager and ManagerMcpBridge first.")
    name = "zz-mcpcheck-" + secrets.token_hex(4)
    folder = build / "Progetti" / "McpExperiments" / name
    folder.mkdir(parents=True)
    admin = secrets.token_hex(32)
    api_port, closed_port = free_port(), free_port()
    env = dict(os.environ)
    env.update({"ASM_API_TOKEN": admin, "ASM_TEST_MCP_PORT": str(api_port),
                "ASM_TEST_DEEPSEEK_URL": f"http://127.0.0.1:{closed_port}",
                "ASM_TEST_CLAUDE_URL": f"http://127.0.0.1:{closed_port}",
                "ASM_TEST_SEARCH_URL": f"http://127.0.0.1:{closed_port}"})
    # A machine without a saved key (the CI) would block the AgentWiki run at once, while the user's own key keeps it
    # queued: a fake key, used only for env and against the closed port, makes both behave the same. A saved key wins.
    env.setdefault("DEEPSEEK_API_KEY", "mcp_check_key_not_valid_0000")
    env.setdefault("ANTHROPIC_API_KEY", "mcp_check_key_not_valid_0000")
    for variable in ("TAVILY_API_KEY", "BRAVE_SEARCH_API_KEY"):  # the user's own keys stay out of the check
        env.pop(variable, None)
    log = open(folder.parent / f"{name}.log", "wb")
    manager = subprocess.Popen([str(EXE), "--api-only", "--project", str(folder), "--api-port", str(api_port)],
                               env=env, stdout=log, stderr=log)
    failures = []

    def expect(ok, what):
        print(("PASS  " if ok else "FAIL  ") + what)
        if not ok:
            failures.append(what)

    bridge = None
    try:
        deadline = time.time() + 30
        while True:
            try:
                request = urllib.request.Request(f"http://127.0.0.1:{api_port}/api/v1/status",
                                                 headers={"Authorization": "Bearer " + admin})
                if json.loads(urllib.request.urlopen(request, timeout=3).read()).get("project_open"):
                    break
            except OSError:
                pass
            if time.time() > deadline or manager.poll() is not None:
                raise RuntimeError("the Manager did not open the experiment")
            time.sleep(0.3)

        # A new project gives AgentWiki the local provider: with no local model (the CI) its runs are blocked at once,
        # with one (a user's machine) they wait. On DeepSeek, with the fake key and the closed port, every machine waits.
        def admin_call(method, path, body=None):
            data = json.dumps(body).encode() if body is not None else None
            request = urllib.request.Request(f"http://127.0.0.1:{api_port}/api/v1{path}", data=data, method=method,
                                             headers={"Authorization": "Bearer " + admin, "Content-Type": "application/json"})
            return json.loads(urllib.request.urlopen(request, timeout=10).read())
        catalog = admin_call("GET", "/agents")["catalog"]
        deepseek = next(iter(catalog.get("DeepSeek", {})), "")
        admin_call("PUT", "/agents", {"project": name, "agents": [{"id": "AgentWiki", "provider": "DeepSeek", "model": deepseek, "reasoning": ""}]})
        bridge_env = dict(env, ASM_MANAGER_MCP_TOKEN=hmac.new(admin.encode(), CONTEXT, hashlib.sha256).hexdigest())
        bridge = Bridge(bridge_env)
        bridge.rpc("initialize", {"protocolVersion": "2025-06-18"})
        tools = {t["name"] for t in bridge.rpc("tools/list")["result"]["tools"]}
        wanted = {"get_project", "set_options", "set_agents", "read_instructions", "write_instructions", "list_tasks",
                  "get_flow", "set_flow", "approve_flow", "list_schedules", "save_schedule", "run_schedule",
                  "delete_schedule", "list_files", "read_file", "write_file", "create_project", "submit_task",
                  "get_wiki", "set_wiki", "start_wiki_research", "start_wiki_update"}
        expect(wanted <= tools, f"tools listed ({len(tools)})")
        opened, error = bridge.call("create_project", name=name)
        expect(not error and opened.get("name") == name, "create_project reopens the experiment")

        project, error = bridge.call("get_project")
        expect(not error and "AgentMaster" in project["agent_ids"] and "options" in project, "get_project")
        expect(all(isinstance(v, bool) for v in project["credentials_configured"].values()), "credentials as booleans only")
        expect("key" not in json.dumps(project["credentials_configured"]).lower().replace("api_key", ""), "no key values")

        options, error = bridge.call("set_options", options={"inspector": True, "master_limit": 4})
        expect(not error and options["options"]["inspector"] is True and options["options"]["master_limit"]["value"] == 4,
               "set_options")
        _, error = bridge.call("set_options", options={"unknown": 1})
        expect(error, "set_options refuses an unknown option")

        agents_reply, error = bridge.call("set_agents", agents=[{"id": "AgentMaster", "provider": "Claude",
                                                                  "model": "claude-opus-5-5", "reasoning": "high",
                                                                  "max_output_tokens": 32000}])
        project, _ = bridge.call("get_project")
        master = project["agents"]["AgentMaster"] if isinstance(project["agents"], dict) else \
            next(a for a in project["agents"] if a.get("id") == "AgentMaster")
        expect(not error and master.get("provider") == "Claude" and master.get("reasoning") == "high",
               "set_agents" + ("" if not error and master.get("provider") == "Claude" else f": {agents_reply} {master}"))
        # Switched to a cloud provider: a limit given is kept, the other rises to the cloud minimum (65536 context)
        expect(master.get("max_output_tokens") == 32000 and master.get("context_tokens") == 65536,
               f"switch keeps the output limit given and raises the context: {master}")
        _, error = bridge.call("set_agents", agents=[{"id": "AgentWorker", "provider": "Claude",
                                                      "model": "claude-opus-5-5", "reasoning": ""}])
        project, _ = bridge.call("get_project")
        worker = project["agents"]["AgentWorker"] if isinstance(project["agents"], dict) else \
            next(a for a in project["agents"] if a.get("id") == "AgentWorker")
        expect(not error and worker.get("max_output_tokens") == 32768 and worker.get("context_tokens") == 65536,
               f"Locale to Claude raises both limits: {worker}")
        _, error = bridge.call("set_agents", agents=[{"id": "AgentMaster", "provider": "Nessuno", "model": "x", "reasoning": ""}])
        expect(error, "set_agents refuses a provider outside the catalog")

        text = "# Coder\n\nScrivi tool piccoli e verificabili.\n"
        _, error = bridge.call("write_instructions", agent="AgentCoder1", markdown=text)
        read, error2 = bridge.call("read_instructions", agent="AgentCoder1")
        expect(not error and not error2 and read["markdown"] == text, "write and read instructions")
        _, error = bridge.call("read_instructions", agent="AgentManager")
        expect(error, "AgentManager instructions not reachable")

        written, error = bridge.call("write_file", path="WebAddons/prova/addon.json",
                                     text=json.dumps({"title": "Prova", "entry": "index.html", "data": []}))
        _, error2 = bridge.call("write_file", path="WebAddons/prova/index.html", text="<!doctype html><p>ok</p>")
        expect(not error and not error2 and (folder / "WebAddons/prova/index.html").is_file(), "write add-on files")
        _, error = bridge.call("write_file", path="ProjectDocuments/note.md", text="# Nota\n")
        expect(not error and (folder / "ProjectDocuments/note.md").read_text(encoding="utf-8") == "# Nota\n", "write document")
        listed, error = bridge.call("list_files", folder="WebAddons")
        expect(not error and any(f["path"] == "WebAddons/prova/index.html" for f in listed["files"]), "list_files")
        read, error = bridge.call("read_file", path="ProjectDocuments/note.md")
        expect(not error and read["text"] == "# Nota\n", "read_file")
        for path in ("PrivateAgents/AgentMaster.md", "../escape.md", "TaskFiles/x.md", "ProjectDocuments/run.py",
                     "C:/Windows/win.ini", "AgentSwarmManager.sqlite"):
            _, error = bridge.call("write_file", path=path, text="x")
            expect(error, f"write refused: {path}")
        for path in ("PrivateAgents/AgentMaster.md", "AgentSwarmManager.sqlite", "../" + name + ".log"):
            _, error = bridge.call("read_file", path=path)
            expect(error, f"read refused: {path}")
        expect(not (folder.parent / "escape.md").exists(), "nothing written outside the experiment")

        saved, error = bridge.call("save_schedule", name="Prova ciclica", markdown="Scrivi una nota.", every_minutes=60,
                                   start="2030-01-01T08:00", enabled=False)
        expect(not error and saved.get("enabled") is False, "save_schedule (disabled)")
        listed, error = bridge.call("list_schedules")
        expect(not error and len(listed["schedules"]) == 1, "list_schedules")
        _, error = bridge.call("save_schedule", name="x", markdown="m", every_minutes=1)
        expect(error, "save_schedule refuses a 1-minute interval")
        deleted, error = bridge.call("delete_schedule", id=saved["id"])
        expect(not error and deleted.get("deleted"), "delete_schedule")
        wiki_schedule, error = bridge.call("save_schedule", name="Ricerca", markdown="Cerca notizie.", every_minutes=1440,
                                           start="2030-01-01T08:00", enabled=False, agent="AgentWiki")
        expect(not error and wiki_schedule.get("agent") == "AgentWiki", "save_schedule for AgentWiki")
        _, error = bridge.call("save_schedule", name="x", markdown="m", every_minutes=60, agent="AgentCoder1")
        expect(error, "save_schedule refuses another agent")
        bridge.call("delete_schedule", id=wiki_schedule.get("id", ""))

        wiki, error = bridge.call("get_wiki")
        expect(not error and "researchBrief" in wiki.get("settings", {}) and wiki.get("search_key_configured") is False
               and wiki.get("runs") == [], "get_wiki")
        changed, error = bridge.call("set_wiki", settings={"webResearch": True, "searchesPerRun": 3, "pagesPerRun": 9999,
                                                           "researchBrief": "Notizie su Acme."})
        saved_settings = changed.get("settings", {}) if isinstance(changed, dict) else {}
        expect(not error and saved_settings.get("webResearch") is True and saved_settings.get("searchesPerRun") == 3
               and saved_settings.get("pagesPerRun") == 500, "set_wiki saves, numbers kept within range")
        for bad in ({"unknown": 1}, {"webResearch": "yes"}, {"searchService": "Altavista"}):
            _, error = bridge.call("set_wiki", settings=bad)
            expect(error, f"set_wiki refuses {bad}")
        run, error = bridge.call("start_wiki_research")
        expect(not error and run.get("task_id"), "start_wiki_research with the saved brief")
        _, error = bridge.call("start_wiki_research", brief="Altro.")
        expect(error, "a second Wiki run is refused while one is queued or running")
        status, error = bridge.call("get_status", task_id=run.get("task_id", ""))
        expect(not error and "state" in status, "get_status reads an AgentWiki run")
        bridge.call("cancel_task", task_id=run.get("task_id", ""))
        deadline = time.time() + 20
        while time.time() < deadline:
            status, _ = bridge.call("get_status", task_id=run.get("task_id", ""))
            if status.get("terminal"):
                break
            time.sleep(0.5)
        expect(status.get("terminal") is True, f"the AgentWiki run ends ({status.get('state')})")
        result, error = bridge.call("get_result", task_id=run.get("task_id", ""))
        expect(not error and result.get("terminal") is True, "get_result reads the ended AgentWiki run")
        wiki, error = bridge.call("get_wiki")
        expect(not error and len(wiki.get("runs", [])) == 1, "get_wiki lists the run")
        update, error = bridge.call("start_wiki_update")
        expect(not error and update.get("task_id"), "start_wiki_update queues the unpublished document")
        bridge.call("cancel_task", task_id=update.get("task_id", ""))
        _, error = bridge.call("read_file", path="Wiki/Argomenti/Merck & Co., Inc.md")
        expect(error, "a missing Wiki note is reported")

        flow, error = bridge.call("get_flow")
        expect(not error and isinstance(flow, dict), "get_flow")
        _, error = bridge.call("set_flow", flow={"schema": 1})
        expect(error, "set_flow refuses an invalid flow")
        tasks, error = bridge.call("list_tasks")
        expect(not error and tasks.get("tasks") == [], "list_tasks")

        _, error = bridge.call("get_project", project="12-TestDeepSeekFlash")
        expect(error, "another project name is refused")
        _, error = bridge.call("read_file", path="TaskFiles/a.md", extra=1)
        expect(error, "unknown argument refused")
    except Exception as error:  # report setup problems as a failure
        failures.append(f"{type(error).__name__}: {error}")
        print(f"FAIL  {type(error).__name__}: {error}")
    finally:
        if bridge:
            bridge.close()
        if manager.poll() is None:
            manager.terminate()
            manager.wait(10)
        log.close()
    if failures:
        print(f"\n{len(failures)} checks failed; experiment kept in {folder}")
        sys.exit(1)
    shutil.rmtree(folder, ignore_errors=True)
    (folder.parent / f"{name}.log").unlink(missing_ok=True)
    print("\nAll MCP configuration checks passed.")


if __name__ == "__main__":
    main()
