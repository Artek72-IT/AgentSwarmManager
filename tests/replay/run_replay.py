"""Regression tests for AgentSwarmManager that replay scripted model responses.

Each fixture in tests/replay/cases/*.json describes a task, the project settings, the sequence of model responses
(one per request the Manager sends) and the expected outcome. The script:

1. creates a throw-away project in a temporary folder;
2. starts AgentSwarmManager.exe --api-only with ASM_TEST_DEEPSEEK_URL and ASM_TEST_CLAUDE_URL pointing at a local replay
   server, so no request reaches DeepSeek or Anthropic and no tokens are spent;
3. submits the task through the HTTP API and waits for a terminal state;
4. checks the task state, the events in the project database and the prompts the Manager sent.

A case with "crash": {"at": "<point>"} starts the Manager with ASM_TEST_CRASH_AT=<point> (see TestHooks.h): the Manager
ends abruptly there, as on a power loss. The script then starts it again, checks that the task is interrupted, resumes
it as the dashboard does and waits for the outcome, so the expectations describe the task after the resume.

A case with "settings": {"provider": "Claude"} runs its agents on Claude: the replay server then answers on /v1/messages
in the Anthropic Messages format, streamed as server-sent events, and checks the x-api-key and anthropic-version headers.
Its steps may use "finish_reason" ("length" is stop_reason max_tokens) or "stop_reason" directly, and
"fallback_after": "<text>" to stream that text from a declined model, then a fallback block, before the scripted answer.

Usage (from the repository root):
    py -I tests/replay/run_replay.py                 run every case
    py -I tests/replay/run_replay.py nonzero_exit    run the cases whose file name contains the text
    py -I tests/replay/run_replay.py --keep          keep the temporary projects for inspection

ASM_REPLAY_HTTP_TIMEOUT sets how many seconds one request to the Manager may take (default 10); the CI raises it because
its machines are slower. Failed cases keep their project in the temporary folder.
"""

import argparse
import ctypes
import json
import os
import re
import secrets
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CASES = Path(__file__).resolve().parent / "cases"
DEFAULT_EXE = ROOT / "build" / "AgentSwarmManager.exe"
HTTP_TIMEOUT = float(os.environ.get("ASM_REPLAY_HTTP_TIMEOUT") or 10)


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class ReplayServer:
    """OpenAI-compatible /chat/completions endpoint, and Anthropic-compatible /v1/messages endpoint, that answer with
    the fixture's scripted responses in order."""

    def __init__(self, steps, web=None):
        self.steps = list(steps)
        # AgentWiki's web research: "web": {"search": [Tavily results], "pages": {"/path": {"type", "body"}}}. The
        # Manager searches at /search and downloads pages from this server; "{web}" in texts is its address.
        self.web = web or {}
        self.searches = []
        # The local decision model (estimate): "decision": {"choice", "probabilities"} answers POST /v1/systemone.
        self.decision = None
        self.decisions = []
        self.decisions_by_state = []  # [{"contains", "choice", "probabilities"}]: the first whose text is in the state
        self.position = 0
        # Steps with a "task" marker belong to tasks that run at the same time (see answer); "delay_s" holds a
        # response that long, so requests of different tasks overlap. intervals: (actor, task, start, end) per request.
        self.parallel = any("task" in step for step in self.steps)
        self.used = set()
        self.intervals = []
        self.local = threading.local()  # the step answered by this request's thread
        self.failures = []
        self.requests = []
        self.lock = threading.Lock()
        server = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, *args):
                pass

            def reply(self, status, kind, data):
                self.send_response(status)
                self.send_header("Content-Type", kind)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_GET(self):
                if self.path == "/v1/models":  # the local server's model list, read before a local request
                    self.reply(200, "application/json", json.dumps({"data": [{"id": "replay-local"}]}).encode("utf-8"))
                    return
                page = server.web.get("pages", {}).get(self.path)
                if page is None:
                    self.reply(404, "text/plain", b"not found")
                    return
                self.reply(page.get("status", 200), page.get("type", "text/html; charset=utf-8"),
                           server.with_address(page.get("body", "")).encode("utf-8"))

            def do_POST(self):
                length = int(self.headers.get("Content-Length", "0"))
                body = json.loads(self.rfile.read(length) or b"{}")
                if self.path == "/v1/systemone":
                    with server.lock:
                        server.decisions.append(body)
                    state = body.get("state", "")
                    route = next((rule for rule in server.decisions_by_state if rule["contains"] in state), None)
                    route = {k: v for k, v in route.items() if k != "contains"} if route else (server.decision or {})
                    answer = {"model": "replay-decision", "answers": {"route": route}}
                    self.reply(200, "application/json", json.dumps(answer).encode("utf-8"))
                    return
                if self.path == "/search":
                    with server.lock:
                        server.searches.append({"body": body, "authorization": self.headers.get("Authorization", "")})
                    results = json.loads(server.with_address(json.dumps(server.web.get("search", []))))
                    self.reply(200, "application/json", json.dumps({"query": body.get("query"), "results": results}).encode("utf-8"))
                    return
                claude = self.path.startswith("/v1/messages")
                # Which provider sent it: Claude, OpenAI (ASM_TEST_OPENAI_URL), the local server (ASM_TEST_LOCAL_PORT)
                # or DeepSeek.
                provider = ("Claude" if claude else "OpenAI" if self.path.startswith("/openai/") else
                            "Locale" if self.path.startswith("/v1/chat/completions") else "DeepSeek")
                started = time.time()
                status, payload = server.answer(self.headers, body, claude, provider)
                step = server.steps[server.local.index] if server.local.index >= 0 else {}
                time.sleep(step.get("delay_s", 0))
                with server.lock:
                    server.intervals.append((self.headers.get("X-ASM-Test-Actor", ""), step.get("task", ""), started, time.time()))
                if claude and status == 200 and body.get("stream"):
                    data, kind = claude_events(payload).encode("utf-8"), "text/event-stream"
                else:
                    data, kind = json.dumps(payload).encode("utf-8"), "application/json"
                self.send_response(status)
                self.send_header("Content-Type", kind)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

        class Server(ThreadingHTTPServer):
            def handle_error(self, request, client_address):
                if not isinstance(sys.exc_info()[1], ConnectionError):  # a Manager stopped at a crash point
                    super().handle_error(request, client_address)

        self.port = free_port()
        self.httpd = Server(("127.0.0.1", self.port), Handler)
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)

    def with_address(self, text):
        return text.replace("{web}", f"http://127.0.0.1:{self.port}")

    def start(self):
        self.thread.start()

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()

    def answer(self, headers, body, claude=False, provider=""):
        self.local.index = -1
        with self.lock:
            actor = headers.get("X-ASM-Test-Actor", "")
            operations = {}
            for pair in filter(None, headers.get("X-ASM-Test-Operations", "").split(",")):
                alias, _, operation = pair.partition("=")
                operations[operation] = alias
            if claude:
                prompt = "\n".join([b.get("text", "") for b in body.get("system", [])] +
                                    [claude_text(m.get("content", "")) for m in body.get("messages", [])])
            else:
                prompt = "\n".join(str(m.get("content", "")) for m in body.get("messages", []))
            self.requests.append({"actor": actor, "provider": provider, "operations": sorted(operations), "prompt": prompt,
                                  "aliases": {alias: operation for operation, alias in operations.items()},
                                  "body": body})
            index = self.position
            if self.parallel:
                # Tasks running at the same time: the step is the first unused one of the request's task (its "task"
                # marker is in the prompt) and actor, whatever the order of the requests.
                index = next((i for i, s in enumerate(self.steps) if i not in self.used and s["task"] in prompt
                              and actor.startswith(s.get("actor", ""))), len(self.steps))
            limit = body.get("max_tokens")
            if not claude and isinstance(limit, int) and not 1 <= limit <= 393216:  # as DeepSeek answers
                self.failures.append(f"request from {actor}: max_tokens {limit} outside [1, 393216]")
            if index >= len(self.steps):
                self.failures.append(f"request {index + 1} from {actor}: no scripted response left")
                return 500, {"error": {"message": "replay: no scripted response left"}}
            step = self.steps[index]
            self.used.add(index)
            self.local.index = index
            self.position += 1
            if claude:
                if not headers.get("x-api-key") or headers.get("Authorization"):
                    self.failures.append(f"step {index + 1} ({actor}): Claude key must be sent in x-api-key only")
                if not headers.get("anthropic-version"):
                    self.failures.append(f"step {index + 1} ({actor}): missing anthropic-version header")
            expected = step.get("actor", "")
            if expected and not actor.startswith(expected):
                self.failures.append(f"step {index + 1}: request from {actor}, expected {expected}")
                return 500, {"error": {"message": "replay: unexpected actor"}}
            if step.get("expect_provider") and step["expect_provider"] != provider:
                self.failures.append(f"step {index + 1} ({actor}): sent to {provider}, expected {step['expect_provider']}")
            for text in step.get("expect_prompt", []):
                if text not in prompt:
                    self.failures.append(f"step {index + 1} ({actor}): prompt does not contain {text!r}")
            for text in step.get("reject_prompt", []):
                if text in prompt:
                    self.failures.append(f"step {index + 1} ({actor}): prompt unexpectedly contains {text!r}")
            for key, value in step.get("expect_body", {}).items():  # top-level request fields
                if body.get(key) != value:
                    self.failures.append(f"step {index + 1} ({actor}): request {key} is {body.get(key)!r}, expected {value!r}")
            for key in step.get("reject_body", []):
                if key in body:
                    self.failures.append(f"step {index + 1} ({actor}): request unexpectedly has {key}={body[key]!r}")
            if claude:
                schemas = {t["name"]: t.get("input_schema", {}).get("properties", {}) for t in body.get("tools", [])}
            else:
                schemas = {t["function"]["name"]: t["function"].get("parameters", {}).get("properties", {})
                           for t in body.get("tools", [])}
            calls = []
            for number, call in enumerate(step.get("calls", []), 1):
                alias = operations.get(call["op"], call.get("alias"))
                if not alias:
                    self.failures.append(f"step {index + 1} ({actor}): operation {call['op']} not offered; "
                                         f"offered: {', '.join(sorted(operations))}")
                    alias = "cmd_not_offered_" + call["op"]
                args = json.loads(self.with_address(json.dumps(call.get("args", {}))))
                # A null resoconto in the case means the model left the field out: nothing is filled in.
                if "resoconto" in args and args["resoconto"] is None:
                    del args["resoconto"]
                elif "resoconto" in schemas.get(alias, {}) and "resoconto" not in args:
                    args["resoconto"] = f"Replay step {index + 1}: {call['op']}."
                calls.append({"id": f"call_{index + 1}_{number}", "type": "function",
                              "function": {"name": alias, "arguments": json.dumps(args, ensure_ascii=False)}})
            if claude:
                return 200, claude_message(index, body, step, calls)
            message = {"role": "assistant", "content": step.get("content", "")}
            if calls:
                message["tool_calls"] = calls
            finish = step.get("finish_reason", "tool_calls" if calls else "stop")
            return 200, {"id": f"replay-{index + 1}", "object": "chat.completion", "model": body.get("model", ""),
                         "choices": [{"index": 0, "finish_reason": finish, "message": message}],
                         "usage": step.get("usage", {"prompt_tokens": 100, "completion_tokens": 50, "total_tokens": 150})}


def claude_text(content):
    """The text of an Anthropic message content: text blocks and tool results."""
    if isinstance(content, str):
        return content
    parts = []
    for block in content:
        if block.get("type") == "text":
            parts.append(block.get("text", ""))
        elif block.get("type") == "tool_result":
            parts.append(claude_text(block.get("content", "")))
    return "\n".join(parts)


CLAUDE_STOP = {"stop": "end_turn", "length": "max_tokens", "tool_calls": "tool_use"}


def claude_message(index, body, step, calls):
    """The scripted step as an Anthropic Messages response."""
    content = [{"type": "thinking", "thinking": "", "signature": "replay"}]
    if step.get("fallback_after"):
        content += [{"type": "text", "text": step["fallback_after"]},
                    {"type": "fallback", "from": {"model": body.get("model", "")}, "to": {"model": "claude-opus-4-8"}}]
    if step.get("content"):
        content.append({"type": "text", "text": step["content"]})
    for call in calls:
        content.append({"type": "tool_use", "id": "toolu_" + call["id"], "name": call["function"]["name"],
                        "input": json.loads(call["function"]["arguments"])})
    stop = step.get("stop_reason") or CLAUDE_STOP.get(step.get("finish_reason", "tool_calls" if calls else "stop"))
    message = {"id": f"msg_replay_{index + 1}", "type": "message", "role": "assistant", "model": body.get("model", ""),
               "content": content, "stop_reason": stop, "stop_sequence": None,
               "usage": {"input_tokens": 40, "cache_creation_input_tokens": 0, "cache_read_input_tokens": 60,
                         "output_tokens": 50}}
    if stop == "refusal":
        message["stop_details"] = {"type": "refusal", "category": "cyber", "explanation": "replay refusal"}
    return message


def claude_events(message):
    """An Anthropic Messages response as the server-sent events of a streamed reply."""
    events = []

    def event(kind, data):
        events.append(f"event: {kind}\ndata: {json.dumps(dict(type=kind, **data), ensure_ascii=False)}\n\n")

    start = dict(message, content=[], stop_reason=None, usage=dict(message["usage"], output_tokens=1))
    event("message_start", {"message": start})
    event("ping", {})
    for number, block in enumerate(message["content"]):
        kind = block["type"]
        if kind == "text":
            event("content_block_start", {"index": number, "content_block": {"type": "text", "text": ""}})
            text = block["text"]
            for piece in (text[:len(text) // 2], text[len(text) // 2:]):
                event("content_block_delta", {"index": number, "delta": {"type": "text_delta", "text": piece}})
        elif kind == "tool_use":
            event("content_block_start", {"index": number, "content_block": dict(block, input={})})
            arguments = json.dumps(block["input"], ensure_ascii=False)
            for piece in (arguments[:len(arguments) // 2], arguments[len(arguments) // 2:]):
                event("content_block_delta", {"index": number, "delta": {"type": "input_json_delta", "partial_json": piece}})
        elif kind == "thinking":
            event("content_block_start", {"index": number, "content_block": {"type": "thinking", "thinking": ""}})
            event("content_block_delta", {"index": number, "delta": {"type": "signature_delta", "signature": "replay"}})
        else:
            event("content_block_start", {"index": number, "content_block": block})
        event("content_block_stop", {"index": number})
    delta = {"stop_reason": message["stop_reason"], "stop_sequence": None}
    if "stop_details" in message:
        delta["stop_details"] = message["stop_details"]
    event("message_delta", {"delta": delta, "usage": {"output_tokens": message["usage"]["output_tokens"]}})
    event("message_stop", {})
    return "".join(events)


class Manager:
    def __init__(self, exe, project, env, logs):
        self.exe, self.project, self.env, self.logs = exe, project, env, logs
        self.port = free_port()
        self.token = env["ASM_API_TOKEN"]
        self.process = None
        self.starts = 0

    def start(self, crash_at=None):
        """Start the Manager; with crash_at it ends abruptly at that test point (TestHooks.h)."""
        self.starts += 1
        env = dict(self.env)
        env.pop("ASM_TEST_CRASH_AT", None)
        if crash_at:
            env["ASM_TEST_CRASH_AT"] = crash_at
        log = open(self.logs / f"manager-{self.port}-{self.starts}.log", "wb")
        self.process = subprocess.Popen([str(self.exe), "--api-only", "--project", str(self.project),
                                         "--api-port", str(self.port)], env=env, stdout=log, stderr=log)
        deadline = time.time() + 30
        while time.time() < deadline:
            if self.process.poll() is not None:
                raise RuntimeError(f"Manager exited with code {self.process.returncode}; see {log.name}")
            try:
                if self.call("GET", "/status").get("project_open"):
                    return
            except (urllib.error.URLError, ConnectionError):
                pass
            time.sleep(0.3)
        raise RuntimeError("Manager did not open the project within 30 s")

    def stop(self):
        if self.process and self.process.poll() is None:
            self.process.terminate()
            self.process.wait(10)

    def call(self, method, path, body=None):
        data = json.dumps(body).encode("utf-8") if body is not None else None
        request = urllib.request.Request(f"http://127.0.0.1:{self.port}/api/v1{path}", data=data, method=method,
                                         headers={"Authorization": f"Bearer {self.token}"})
        if data is not None:
            request.add_header("Content-Type", "application/json")
        try:
            with urllib.request.urlopen(request, timeout=HTTP_TIMEOUT) as response:
                return json.loads(response.read() or b"{}")
        except urllib.error.HTTPError as error:
            raise RuntimeError(f"{method} {path}: HTTP {error.code} {error.read().decode('utf-8', 'replace')}")


def check_page(port, action):
    """Fetch a page the Manager serves without the token (dashboard, web add-ons) and compare it with the action."""
    request = urllib.request.Request(f"http://127.0.0.1:{port}{action['get']}", headers=action.get("request_headers", {}))
    try:
        with urllib.request.urlopen(request, timeout=HTTP_TIMEOUT) as response:
            status, headers, body = response.status, response.headers, response.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as error:
        status, headers, body = error.code, error.headers, error.read().decode("utf-8", "replace")
    failures = []
    if status != action.get("status", 200):
        failures.append(f"GET {action['get']}: HTTP {status}, expected {action.get('status', 200)}")
    for header, wanted in action.get("headers", {}).items():
        if wanted not in (headers.get(header) or ""):
            failures.append(f"GET {action['get']}: header {header} is {headers.get(header)!r}, lacks {wanted!r}")
    failures += [f"GET {action['get']}: body lacks {wanted!r}" for wanted in action.get("body_contains", []) if wanted not in body]
    failures += [f"GET {action['get']}: body contains {unwanted!r}" for unwanted in action.get("body_absent", []) if unwanted in body]
    return failures


def configure(database, settings):
    """Apply the fixture's project settings directly in the project database (the Manager is stopped)."""
    con = sqlite3.connect(database)
    with con:
        con.execute("UPDATE task_agent_roles SET inspector=?, coder=?",
                    (int(settings.get("inspector", False)), int(settings.get("coder", True))))
        con.execute("UPDATE attempt_limits SET master=?, reviews=?",
                    (settings.get("master_limit", 3), settings.get("review_limit", 2)))
        con.execute("UPDATE settings SET budget=?", (settings.get("budget", 1000000),))
        con.execute("UPDATE flow_options SET enabled=?", (int(settings.get("flow", False)),))
        con.execute("UPDATE flow_approval_options SET enabled=?", (int(settings.get("flow_approval", False)),))
        condenser = settings.get("condenser")  # {"trigger_tokens", "summary_tokens"}: the condenser on, with these limits
        con.execute("UPDATE memory_options SET condenser=?", (int(bool(condenser)),))
        if condenser:
            con.execute("UPDATE condenser_settings SET trigger_tokens=?", (condenser.get("trigger_tokens", 0),))
            con.execute("UPDATE condenser_summary_settings SET max_tokens=?", (condenser.get("summary_tokens", 0),))
        con.execute("UPDATE manager_pause_options SET enabled=0")
        con.execute("UPDATE scheduler SET capacity=?", (settings.get("slots", 1),))  # tasks run at the same time
        provider = settings.get("provider", "DeepSeek")
        default_model = "claude-opus-5-5" if provider == "Claude" else "deepseek-v4-flash"
        con.execute("UPDATE agents SET provider=?, model=? WHERE id<>'AgentManager'",
                    (provider, settings.get("model", default_model)))
        # "agents": a provider and model per agent, e.g. {"AgentCoder1": {"provider": "OpenAI", "model": "gpt-6.2-astra"}}.
        for agent, profile in settings.get("agents", {}).items():
            con.execute("UPDATE agents SET provider=?, model=? WHERE id=?", (profile["provider"], profile.get("model", ""), agent))
        if "wiki" in settings:  # Wiki settings, e.g. {"webResearch": true}
            con.execute("INSERT OR REPLACE INTO wiki_settings(id, options) VALUES(1, ?)", (json.dumps(settings["wiki"]),))
        for agent, tokens in settings.get("output_tokens", {}).items():
            con.execute("INSERT OR REPLACE INTO agent_cloud_output(id, max_tokens) VALUES(?, ?)", (agent, tokens))
        for agent, tokens in settings.get("context_tokens", {}).items():
            con.execute("INSERT OR REPLACE INTO agent_cloud_context(id, max_tokens) VALUES(?, ?)", (agent, tokens))
    con.close()


def schedule_last_task(manager, schedule_id):
    for entry in manager.call("GET", "/web/schedules")["schedules"]:
        if entry["id"] == schedule_id:
            return entry.get("last_task_id", "")
    raise RuntimeError(f"schedule {schedule_id} not listed")


def wait_scheduled_run(manager, schedule_id, previous, timeout=40):
    """Wait until the schedule records a run other than `previous` and return its task id."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        last = schedule_last_task(manager, schedule_id)
        if last and last != previous:
            return last
        time.sleep(0.5)
    raise RuntimeError(f"the recurring task did not start a run within {timeout} s")


def check(expect, task, database, replay, final=True):
    failures = list(replay.failures) if final else []
    if "state" in expect and task.get("state") != expect["state"]:
        failures.append(f"state {task.get('state')!r}, expected {expect['state']!r} (reason: {task.get('reason')})")
    if final and replay.position < len(replay.steps):
        failures.append(f"only {replay.position} of {len(replay.steps)} scripted responses were requested")
    con = sqlite3.connect(f"file:{database}?mode=ro", uri=True)
    if "child_states" in expect:  # the states of the task's parallel assignments (delegate_parallel), in order
        states = [row[0] for row in con.execute("SELECT j.state FROM parallel_children c JOIN jobs j ON j.id=c.child "
                                                "WHERE c.parent=? ORDER BY c.position", (task["id"],))]
        if states != expect["child_states"]:
            failures.append(f"parallel assignments are {states}, expected {expect['child_states']}")
    events = con.execute("SELECT type, details_json FROM task_events WHERE task_id=? ORDER BY seq",
                         (task["id"],)).fetchall()
    con.close()
    types = [t for t, _ in events]
    if "title" in expect:  # the title the dashboard shows for the task
        con = sqlite3.connect(f"file:{database}?mode=ro", uri=True)
        row = con.execute("SELECT title FROM job_titles WHERE task_id=?", (task["id"],)).fetchone()
        con.close()
        if not row or row[0] != expect["title"]:
            failures.append(f"task title {row[0] if row else None!r}, expected {expect['title']!r}")
    if "budget" in expect:  # token budget the Manager gave the task
        con = sqlite3.connect(f"file:{database}?mode=ro", uri=True)
        row = con.execute("SELECT budget FROM job_budgets WHERE task_id=?", (task["id"],)).fetchone()
        con.close()
        if not row or row[0] != expect["budget"]:
            failures.append(f"token budget {row[0] if row else None}, expected {expect['budget']}")
    for wanted in expect.get("events", []):
        if wanted not in types:
            failures.append(f"missing event {wanted}")
    for unwanted in expect.get("absent_events", []):
        if unwanted in types:
            failures.append(f"unexpected event {unwanted}")
    for rule in expect.get("event_details", []):
        details = [d or "" for t, d in events if t == rule["type"]]
        if not any(rule["contains"] in d for d in details):
            failures.append(f"no {rule['type']} event containing {rule['contains']!r}")
    for rule in expect.get("event_counts", []):  # {"type", optional "contains", "count"}: how often it happened
        count = sum(1 for t, d in events if t == rule["type"] and rule.get("contains", "") in (d or ""))
        if count != rule["count"]:
            what = rule["type"] + (f" with {rule['contains']!r}" if "contains" in rule else "")
            failures.append(f"{count} {what} events, expected {rule['count']}")
    if "terminated_child_pattern" in expect:
        # A tool reported the pid of a child it left running: the Manager's job must have terminated it.
        found = [m for r in replay.requests for m in re.findall(expect["terminated_child_pattern"], r["prompt"])]
        if not found:
            failures.append("no child pid found in the prompts")
        for pid in sorted(set(found)):
            if process_alive(int(pid)):
                failures.append(f"child process {pid} left by the tool is still running")
    project = Path(database).parent
    for rule in expect.get("searches", []):  # web searches the Manager sent: {"query", optional "time_range"}
        if not any(q["body"].get("query") == rule["query"] and q["body"].get("time_range") == rule.get("time_range")
                   for q in replay.searches):
            failures.append(f"no search for {rule['query']!r} with time_range {rule.get('time_range')!r}: "
                            f"{[q['body'] for q in replay.searches]}")
    for rule in expect.get("decisions", []):  # requests to the decision model: texts the state must contain
        if not any(rule in d.get("state", "") for d in replay.decisions):
            failures.append(f"no decision request whose state contains {rule!r}")
    for rule in expect.get("files", []):  # files the task must leave in the project, with optional text
        # a path with * is a pattern: the first file it matches is checked; "lacks" lists texts the file must not contain
        matches = sorted(p for p in project.glob(rule["path"]) if p.is_file()) if "*" in rule["path"] else [project / rule["path"]]
        path = matches[0] if matches else None
        if path is None or not path.is_file():
            failures.append(f"missing file {rule['path']}")
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for wanted in rule.get("contains", []):
            if wanted not in text:
                failures.append(f"{rule['path']} does not contain {wanted!r}")
        for unwanted in rule.get("lacks", []):
            if unwanted in text:
                failures.append(f"{rule['path']} contains {unwanted!r}")
    for name in expect.get("absent_files", []):  # a name with * is a pattern
        found = list(project.glob(name)) if "*" in name else [project / name] if (project / name).exists() else []
        if found:
            failures.append(f"unexpected file {found[0].relative_to(project).as_posix()}")
    return failures, types


def process_alive(pid):
    kernel = ctypes.windll.kernel32
    kernel.OpenProcess.restype = ctypes.c_void_p
    handle = kernel.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
    if not handle:
        return False
    try:
        return kernel.WaitForSingleObject(ctypes.c_void_p(handle), 3000) == 0x102  # WAIT_TIMEOUT
    finally:
        kernel.CloseHandle(ctypes.c_void_p(handle))


def record_requests(requests, folder, out):
    """Write the requests the Manager sent, with what changes from run to run replaced by placeholders: the case's
    temporary folder, ids, times and the per-project aliases (named by their operation). Two runs of the same build give
    the same file, so a refactoring that must not change the requests can be checked with a plain comparison."""
    aliases = {}
    for request in requests:
        aliases.update(request["aliases"])
    text = json.dumps([{"actor": r["actor"], "body": r["body"]} for r in requests], ensure_ascii=False, indent=1)
    for variant in {str(folder), str(folder).replace("\\", "/"), json.dumps(str(folder))[1:-1]}:
        text = text.replace(variant, "<folder>")
    for alias in sorted(aliases, key=len, reverse=True):
        text = text.replace(alias, "<" + aliases[alias] + ">")
    # Aliases quoted in text without being offered in that request: numbered in order of appearance.
    seen = {}
    text = re.sub(r"\bcmd_[0-9a-f]+", lambda m: seen.setdefault(m.group(0), f"<alias{len(seen) + 1}>"), text)
    text = re.sub(r"\b[0-9a-f]{32,}\b", "<hash>", text)
    text = re.sub(r"\bCHILD=\d+", "CHILD=<pid>", text)
    text = re.sub(r"[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}", "<uuid>", text)
    text = re.sub(r"\b[0-9a-f]{8}\b(?=[^0-9a-f])", "<id8>", text)
    text = re.sub(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(\.\d+)?Z?", "<time>", text)
    text = re.sub(r"\b\d+(\.\d+)? ?(ms|s)\b", "<duration>", text)
    out.write_text(text, encoding="utf-8", newline="\n")


def run_parallel(case, manager, replay, project, name):
    """Tasks submitted together and run at the same time ("parallel": [{"markdown", "expect"}], with "slots" in the
    settings); the steps of each are found by its "task" marker. "expect_concurrent": [[actor, ...]] lists groups of
    agents whose requests must all have been in flight at one moment (an actor may appear more than once)."""
    failures, ids = [], []
    for number, item in enumerate(case["parallel"], 1):
        ids.append(manager.call("POST", "/tasks", {"project": name, "markdown": item["markdown"], "routing_mode": "off",
                                                   "request_id": f"replay-{name}-{number}"})["id"])
    deadline = time.time() + case.get("timeout_s", 120)
    states = {}
    while time.time() < deadline:
        states = {task_id: manager.call("GET", f"/tasks/{task_id}") for task_id in ids}
        if all(task.get("terminal") for task in states.values()):
            break
        time.sleep(0.5)
    else:
        failures.append("tasks not finished within the time limit: " +
                        ", ".join(f"{i[:8]} {s.get('state')}" for i, s in states.items()))
    manager.stop()
    for number, (item, task_id) in enumerate(zip(case["parallel"], ids), 1):
        found, _ = check(item.get("expect", {}), states.get(task_id, {"id": task_id}) | {"id": task_id},
                         project / "AgentSwarmManager.sqlite", replay, number == len(ids))
        failures += [f"task {number}: {failure}" for failure in found]
    return failures + concurrency_failures(case, replay)


def concurrency_failures(case, replay):
    """"expect_concurrent": [[actor, ...]]: groups of agents whose requests were all in flight at one moment."""
    failures = []
    for group in case.get("expect_concurrent", []):
        best = []
        for _, _, start, _ in replay.intervals:
            active = [actor for actor, _, begin, end in replay.intervals if begin <= start < end]
            missing = list(group)
            for actor in active:
                match = next((wanted for wanted in missing if actor.startswith(wanted)), None)
                if match:
                    missing.remove(match)
            if not missing:
                break
            if len(active) > len(best):
                best = active
        else:
            failures.append(f"never in flight together: {', '.join(group)} (at most: {', '.join(best) or 'none'})")
    return failures


def run_case(path, exe, keep, record=None):
    case = json.loads(path.read_text(encoding="utf-8"))
    name = path.stem
    folder = Path(tempfile.mkdtemp(prefix=f"asm-replay-{name}-"))
    project = folder / name
    project.mkdir()
    env = dict(os.environ)
    env.update({"ASM_API_TOKEN": secrets.token_urlsafe(32).replace("-", "_")[:40],
                "DEEPSEEK_API_KEY": "replay_test_key_not_valid_0000",
                "ANTHROPIC_API_KEY": "replay_test_key_not_valid_0000",
                "ASM_TEST_DEEPSEEK_URL": "", "ASM_TEST_CLAUDE_URL": ""})
    env.pop("OPENAI_API_KEY", None)
    env.pop("OPENAI_ADMIN_KEY", None)
    replay = ReplayServer(case["responses"], case.get("web"))
    replay.decision = case.get("decision")
    replay.decisions_by_state = case.get("decisions_by_state", [])
    replay.start()
    for variable in ("TAVILY_API_KEY", "BRAVE_SEARCH_API_KEY"):
        env.pop(variable, None)
    if "web" in case:
        env["ASM_TEST_SEARCH_URL"] = f"http://127.0.0.1:{replay.port}"
    if "decision" in case:
        env["ASM_TEST_DECISION_PORT"] = str(replay.port)
    env["ASM_TEST_DEEPSEEK_URL"] = f"http://127.0.0.1:{replay.port}"
    env["ASM_TEST_CLAUDE_URL"] = f"http://127.0.0.1:{replay.port}"
    # OpenAI and the agents' local server answer from the replay server too; OpenAI gets a fake key.
    env["ASM_TEST_OPENAI_URL"] = f"http://127.0.0.1:{replay.port}"
    env["ASM_TEST_LOCAL_PORT"] = str(replay.port)
    env["OPENAI_API_KEY"] = "replay_test_key_not_valid_0000"
    env.update(case.get("env", {}))  # variables of the Manager's own environment, e.g. a private tool's test secret
    manager = Manager(exe, project, env, folder)
    task, failures, types = {}, [], []
    try:
        manager.start()          # first start creates the project database
        manager.stop()
        # "coders": N adds AgentCoder2..N, with AgentCoder1's instructions, as the Add button of the agents panel.
        # "workers": N adds AgentWorker2..N the same way, with AgentWorker's instructions.
        coders = case.get("settings", {}).get("coders", 1)
        workers = case.get("settings", {}).get("workers", 1)
        if coders > 1 or workers > 1:
            con = sqlite3.connect(project / "AgentSwarmManager.sqlite")
            with con:
                copies = [("AgentCoder1", f"AgentCoder{n}") for n in range(2, coders + 1)] + \
                         [("AgentWorker", f"AgentWorker{n}") for n in range(2, workers + 1)]
                for source, copy in copies:
                    shutil.copyfile(project / "PrivateAgents" / f"{source}.md", project / "PrivateAgents" / f"{copy}.md")
                    con.execute("INSERT INTO agents(id, md) VALUES(?, '')", (copy,))
            con.close()
        configure(project / "AgentSwarmManager.sqlite", case.get("settings", {}))
        # Commands added to agents in TOOL_AGENTI.json, e.g. {"AgentMaster": ["estimate"]}.
        for agent, commands in case.get("settings", {}).get("agent_tools_add", {}).items():
            tools_path = project / "TOOL_AGENTI.json"
            tools = json.loads(tools_path.read_text(encoding="utf-8"))
            tools[agent] = tools.get(agent, []) + [c for c in commands if c not in tools.get(agent, [])]
            tools_path.write_text(json.dumps(tools, indent=2), encoding="utf-8", newline="\n")
        for file_name, text in case.get("task_files", {}).items():  # files left by an earlier task
            (project / "TaskFiles").mkdir(exist_ok=True)
            (project / "TaskFiles" / file_name).write_text(text, encoding="utf-8", newline="\n")
        for file_name, text in case.get("project_files", {}).items():  # other project files, e.g. Flusso/flusso.json
            (project / file_name).parent.mkdir(parents=True, exist_ok=True)
            (project / file_name).write_text(text if isinstance(text, str) else json.dumps(text, ensure_ascii=False),
                                             encoding="utf-8", newline="\n")
        manager.start()
        if "parallel" in case:
            failures += run_parallel(case, manager, replay, project, name)
        # Consecutive tasks in the same project share one list of scripted responses; each has its own expectations.
        tasks = [] if "parallel" in case else case.get("tasks") or [
            {"markdown": case["markdown"], "expect": case.get("expect", {}), "crash": case.get("crash")} |
            ({"cancel_after_s": case["cancel_after_s"]} if "cancel_after_s" in case else {})]
        schedule_agent = None  # the agent of the recurring task created by the case, for its later runs
        for number, step in enumerate(tasks, 1):
            label = f"task {number}: " if len(tasks) > 1 else ""
            # Dashboard calls made before the task, as the user would in the Flow view: {"method", "path", "body",
            # "expect_error"}; "{project}" in a body string is the project name.
            # "expect_json" lists texts the JSON answer must contain. {"get": "/addons/..."} instead fetches a page as
            # the browser does, without the token and with "request_headers" if given, and checks "status", "headers" (texts
    # each header must contain),
            # "body_contains" and "body_absent".
            for action in step.get("before", []):
                if "get" in action:
                    failures += [label + f for f in check_page(manager.port, action)]
                    continue
                body = json.loads(json.dumps(action.get("body", {})).replace("{project}", name))
                try:
                    answer = manager.call(action["method"], action["path"], None if action["method"] == "GET" else body)
                    # "until_json": repeat the call (every 0.5 s, up to "timeout_s", default 30) until the answer contains
                    # all these texts, for something that ends later, such as a run started from an add-on.
                    until = time.time() + action.get("timeout_s", 30)
                    while action.get("until_json") and time.time() < until and not all(
                            wanted in json.dumps(answer, ensure_ascii=False) for wanted in action["until_json"]):
                        time.sleep(0.5)
                        answer = manager.call(action["method"], action["path"], None if action["method"] == "GET" else body)
                    if action.get("until_json"):
                        text = json.dumps(answer, ensure_ascii=False)
                        failures += [f"{label}{action['path']} never contained {wanted!r}: {text[:400]}"
                                     for wanted in action["until_json"] if wanted not in text]
                    if action.get("expect_error"):
                        failures.append(f"{label}{action['method']} {action['path']} succeeded, expected an error")
                    text = json.dumps(answer, ensure_ascii=False)
                    failures += [f"{label}{action['path']} answer lacks {wanted!r}: {text[:300]}"
                                 for wanted in action.get("expect_json", []) if wanted not in text]
                    failures += [f"{label}{action['path']} answer contains {unwanted!r}"
                                 for unwanted in action.get("reject_json", []) if unwanted in text]
                except RuntimeError as error:
                    if action.get("expect_error", "\0") not in str(error):
                        failures.append(f"{label}{error}")
            crash = step.get("crash")
            if crash:  # this task runs with the crash point armed
                manager.stop()
                manager.start(crash_at=crash["at"])
            if "schedule" in step:  # a recurring task: the Manager queues the run by itself (RecurringTasks.cpp)
                schedule_agent = step["schedule"].get("agent")
                saved = manager.call("PUT", "/web/schedules", dict(step["schedule"], project=name))
                schedule_id = saved["id"]
                task_id = wait_scheduled_run(manager, schedule_id, "")
            elif step.get("schedule_run"):  # "Run now" on the schedule created by an earlier task of the case
                previous = schedule_last_task(manager, schedule_id)
                manager.call("POST", "/web/schedules/run", {"project": name, "id": schedule_id})
                task_id = wait_scheduled_run(manager, schedule_id, previous)
            else:
                task = manager.call("POST", "/tasks", {"project": name, "markdown": step["markdown"], "routing_mode": "off",
                                                       "request_id": f"replay-{name}" + (f"-{number}" if number > 1 else "")})
                task_id = task["id"]
            task = {"id": task_id}
            # An AgentWiki run is not an API task: the dashboard route reads any task of the project.
            status_path = (f"/web/tasks/{task_id}" if (step.get("schedule") or ({"agent": schedule_agent} if step.get("schedule_run") else {})).get("agent") == "AgentWiki"
                           else f"/tasks/{task_id}")
            crashed = False
            deadline = time.time() + case.get("timeout_s", 120)
            # "cancel_after_s": the user cancels the task that many seconds after it was submitted.
            cancel_at = time.time() + step["cancel_after_s"] if "cancel_after_s" in step else None
            while time.time() < deadline:
                if cancel_at and time.time() >= cancel_at:
                    cancel_at = None
                    manager.call("POST", f"/tasks/{task_id}/cancel")
                if crash and not crashed and manager.process.poll() is not None:
                    if manager.process.returncode != 97:
                        failures.append(f"{label}Manager exited with code {manager.process.returncode}, "
                                        f"not at the crash point {crash['at']}")
                        break
                    crashed = True
                    manager.start()  # the crash point is no longer armed
                    task = manager.call("GET", status_path)
                    if task.get("state") != "interrupted":
                        failures.append(f"{label}after the crash the task is {task.get('state')!r}, expected 'interrupted'")
                        break
                    manager.call("POST", f"/web/tasks/{task_id}/resume")
                    continue
                try:
                    task = manager.call("GET", status_path)
                except OSError:
                    if crash and not crashed:
                        try:  # the Manager stopped at the crash point while answering
                            manager.process.wait(10)
                            continue
                        except subprocess.TimeoutExpired:
                            pass
                    raise
                if task.get("terminal") and not (crash and not crashed and task.get("state") == "interrupted"):
                    break
                time.sleep(0.5)
            else:
                failures.append(f"{label}task not finished within {case.get('timeout_s', 120)} s (state {task.get('state')})")
            if crash and not crashed:
                failures.append(f"{label}the Manager never reached the crash point {crash['at']}")
            last = number == len(tasks)
            if last:
                manager.stop()
            found, types = check(step.get("expect", {}), task, project / "AgentSwarmManager.sqlite", replay, last)
            failures += [label + failure for failure in found]
            if last:
                failures += concurrency_failures(case, replay)
            for key, value in step.get("expect_schedule", {}).items():  # the schedule after this task
                row = sqlite3.connect(f"file:{project / 'AgentSwarmManager.sqlite'}?mode=ro", uri=True)
                current = row.execute(f"SELECT {key} FROM recurring_tasks WHERE id=?", (schedule_id,)).fetchone()
                row.close()
                if not current or current[0] != value:
                    failures.append(f"{label}schedule {key} is {current[0] if current else None!r}, expected {value!r}")
            if "next_run_after_minutes" in step:  # the next run moved forward by about this much from now
                con = sqlite3.connect(f"file:{project / 'AgentSwarmManager.sqlite'}?mode=ro", uri=True)
                next_run = con.execute("SELECT next_utc FROM recurring_tasks WHERE id=?", (schedule_id,)).fetchone()[0]
                con.close()
                ahead = (datetime.fromisoformat(next_run.replace("Z", "+00:00")) - datetime.now(timezone.utc)).total_seconds() / 60
                wanted = step["next_run_after_minutes"]
                if not wanted - 5 <= ahead <= wanted + 1:
                    failures.append(f"{label}next run in {ahead:.1f} minutes, expected about {wanted}")
    except Exception as error:  # report setup problems as a failed case
        failures.append(f"{type(error).__name__}: {error}")
    finally:
        manager.stop()
        replay.stop()
    if record:
        record_requests(replay.requests, folder, record / f"{name}.json")
    passed = not failures
    # A case marked "pending" describes behaviour not implemented yet: its failures are shown but expected. Once it
    # passes it is reported as a failure, so the mark is removed and the case guards the new behaviour.
    pending = case.get("pending")
    label = ("PEND" if failures else "FIXED?") if pending else ("PASS" if passed else "FAIL")
    print(f"{label}  {name}  ({case.get('title', '')})")
    if pending and not failures:
        print(f"      - marked pending ({pending}) but it passes: remove \"pending\" from the case")
    for failure in failures:
        print(f"      - {failure}")
    if not passed:
        print(f"      events: {', '.join(types) or 'none'}")
        for number, request in enumerate(replay.requests, 1):
            print(f"      request {number}: {request['actor']}")
    if (passed or pending) and not keep:
        shutil.rmtree(folder, ignore_errors=True)
    elif keep or not passed:
        print(f"      project kept in {folder}")
    return ("pending" if failures else "fixed") if pending else passed


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("filter", nargs="?", default="", help="run only cases whose file name contains this text")
    parser.add_argument("--exe", default=str(DEFAULT_EXE), help="path of AgentSwarmManager.exe")
    parser.add_argument("--keep", action="store_true", help="keep the temporary projects")
    parser.add_argument("--record", metavar="FOLDER", help="write the normalized requests of each case to FOLDER")
    args = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    exe = Path(args.exe)
    if not exe.is_file():
        sys.exit(f"Manager not found: {exe}")
    cases = sorted(p for p in CASES.glob("*.json") if args.filter in p.stem)
    if not cases:
        sys.exit("No replay cases found.")
    record = Path(args.record) if args.record else None
    if record:
        record.mkdir(parents=True, exist_ok=True)
    results = [run_case(path, exe, args.keep, record) for path in cases]
    pending = results.count("pending")
    checked = [r for r in results if r != "pending"]
    passed = sum(1 for r in checked if r is True)
    print(f"\n{passed}/{len(checked)} cases passed" + (f", {pending} pending" if pending else ""))
    sys.exit(0 if passed == len(checked) else 1)


if __name__ == "__main__":
    main()
