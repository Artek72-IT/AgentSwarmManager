"""Checks the automatic start of the local model server when a project opens (LocalServer.cpp), without any model.

A stand-in for llama.exe (FakeLlama) loads for 2.5 seconds; the Manager runs without a window, with the test hook
ASM_TEST_LOCAL_MODEL in place of the user's model. The cases run at the same time, each in its own project.

Usage (from the repository root):  py -I tests/localmodel/local_model_check.py [--build DIR]
"""
import argparse
import concurrent.futures
import http.server
import json
import os
import pathlib
import secrets
import shutil
import sqlite3
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[2]


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Case:
    def __init__(self, build, model="model.gguf", provider="Locale"):
        self.folder = pathlib.Path(tempfile.mkdtemp(prefix="asm-local-model-"))
        self.project = self.folder / "project"
        self.project.mkdir()
        self.model = self.folder / model
        if model != "missing.gguf":
            self.model.write_bytes(b"GGUF test")
        self.exe, self.log = build / "AgentSwarmManager.exe", self.folder / "llama.txt"
        self.local, self.api, self.token, self.process = free_port(), free_port(), secrets.token_hex(24), None
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("ASM_") and not k.endswith("_API_KEY")}
        self.env |= {"ASM_API_TOKEN": self.token, "FAKE_LLAMA_LOG": str(self.log),
                     "PATH": str(build / "testtools") + os.pathsep + str(build) + os.pathsep + os.environ["PATH"]}
        self.start(hook=False)  # the first start creates the project's database
        self.stop()
        with sqlite3.connect(self.project / "AgentSwarmManager.sqlite") as con:
            con.execute("UPDATE networking SET port=?", (self.local,))
            con.execute("UPDATE agents SET provider=?", (provider,))
        con.close()

    def start(self, hook=True):
        env = self.env | ({"ASM_TEST_LOCAL_MODEL": str(self.model)} if hook else {})
        self.process = subprocess.Popen([str(self.exe), "--api-only", "--project", str(self.project), "--api-port", str(self.api)],
                                        env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        until = time.time() + 30
        while time.time() < until:
            try:
                self.call("GET", "/web/overview")
                return
            except OSError:
                time.sleep(0.1)
        raise RuntimeError("the Manager did not start")

    def stop(self):
        if self.process and self.process.poll() is None:
            self.process.terminate()
            self.process.wait(10)

    def call(self, method, path, body=None):
        request = urllib.request.Request(f"http://127.0.0.1:{self.api}/api/v1{path}", method=method,
                                         data=None if body is None else json.dumps(body).encode(),
                                         headers={"Authorization": f"Bearer {self.token}", "Content-Type": "application/json"})
        with urllib.request.urlopen(request, timeout=10) as answer:
            return json.loads(answer.read() or b"{}")

    def status(self):
        return self.call("GET", "/web/overview")["services"]["local_model"]

    def wait(self, text, seconds=20):
        until, state = time.time() + seconds, {}
        while time.time() < until:
            state = self.status()
            if text in state["status"]:
                return state
            time.sleep(0.1)
        raise AssertionError(f"expected {text!r}, the state is {state}")

    def llama(self):
        return self.log.read_text(encoding="utf-8").splitlines() if self.log.exists() else []

    def server_answers(self):
        with socket.socket() as s:
            s.settimeout(3)
            return s.connect_ex(("127.0.0.1", self.local)) == 0

    def close(self):
        self.stop()
        shutil.rmtree(self.folder, ignore_errors=True)


def starts_and_holds_tasks(build):
    case = Case(build)
    try:
        case.start()
        first = case.status()
        assert first["loading"] and not first["running"], f"while loading: {first}"
        case.call("POST", "/tasks", {"project": "project", "markdown": "Test.", "routing_mode": "off"})
        assert case.call("GET", "/web/tasks")["tasks"][0]["state"] == "queued", "the task must wait for the model"
        state = case.wait("ready")
        assert state["running"] and "model" in state["status"], state
        until = time.time() + 10
        while time.time() < until and not any(line.startswith("chat") for line in case.llama()):
            time.sleep(0.1)
        lines = case.llama()
        assert sum(line.startswith("start") for line in lines) == 1, lines
        assert "chat ready" in lines and "chat loading" not in lines, f"requests: {lines}"
        case.stop()  # abruptly, as in a crash: the server must not stay in memory
        time.sleep(1)
        assert not case.server_answers(), "the server outlived the Manager"
    finally:
        case.close()


def reports_why_it_failed(build):
    case = Case(build, "unsupported.gguf")
    try:
        case.start()
        case.wait("unknown model architecture")
    finally:
        case.close()


def reports_a_missing_model(build):
    case = Case(build, "missing.gguf")
    try:
        case.start()
        case.wait("missing.gguf was not found")
        assert not case.llama()
    finally:
        case.close()


def leaves_cloud_projects_alone(build):
    case = Case(build, provider="DeepSeek")
    try:
        case.start()
        time.sleep(4)
        assert case.status()["status"] == "not used by this project" and not case.llama(), case.status()
    finally:
        case.close()


def starts_when_an_agent_becomes_local(build):
    """With the project open: a disabled local agent does not count; switching it on, or moving one to Local, does."""
    case = Case(build, provider="DeepSeek")
    try:
        with sqlite3.connect(case.project / "AgentSwarmManager.sqlite") as con:
            con.execute("UPDATE agents SET provider='Locale' WHERE id='AgentInspector'")
            con.execute("UPDATE task_agent_roles SET inspector=0")
        con.close()
        case.start()
        time.sleep(1)
        assert case.status()["status"] == "not used by this project", case.status()
        case.call("PUT", "/web/options", {"project": "project", "options": {"inspector": True}})
        case.wait("ready")
        assert sum(line.startswith("start") for line in case.llama()) == 1, case.llama()
    finally:
        case.close()
    case = Case(build, provider="DeepSeek")
    try:
        case.start()
        model = next(iter(case.call("GET", "/agents")["catalog"]["Locale"]))
        case.call("PUT", "/agents", {"project": "project", "agents": [{"id": "AgentWorker", "provider": "Locale", "model": model, "reasoning": ""}]})
        case.wait("ready")
    finally:
        case.close()


def without_a_window_nothing_starts(build):
    case = Case(build)
    try:
        case.start(hook=False)
        time.sleep(4)
        assert case.status()["status"] == "not used by this project" and not case.llama(), case.status()
    finally:
        case.close()


def uses_a_server_already_running(build):
    case = Case(build)

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):  # as LM Studio or Ollama: no /health
            body = json.dumps({"data": [{"id": "other-server"}]}).encode() if self.path == "/v1/models" else b"{}"
            self.send_response(200 if self.path == "/v1/models" else 404)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", case.local), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        case.start()
        assert "other-server" in case.wait("ready")["status"]
        assert not case.llama(), "a second server was started"
        server.shutdown()
        server.server_close()
        case.wait("not running", 30)  # the window says so when that server goes away
    finally:
        case.close()


CASES = [starts_and_holds_tasks, reports_why_it_failed, reports_a_missing_model, leaves_cloud_projects_alone, starts_when_an_agent_becomes_local,
         without_a_window_nothing_starts, uses_a_server_already_running]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", default=str(ROOT / "build"))
    build = pathlib.Path(parser.parse_args().build).resolve()
    if not (build / "testtools" / "llama.exe").is_file():
        sys.exit("build the FakeLlama target first")
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        runs = [(case, pool.submit(case, build)) for case in CASES]
        for case, run in runs:
            try:
                run.result()
                print(f"ok    {case.__name__.replace('_', ' ')}", flush=True)
            except Exception as error:
                failed += 1
                print(f"FAIL  {case.__name__.replace('_', ' ')}: {error!r}", flush=True)
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
