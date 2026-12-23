"""Run every automatic check of the Manager: the unit tests, the replay suite and the MCP configuration check.

None of them reaches a model provider or spends tokens. Build first (see .github/workflows/ci.yml for the commands):
the Manager, ManagerMcpBridge and the *Test targets.

Usage (from the repository root):  py -I tests/run_all.py [--build DIR] [--skip-replay]
Exit status 0 when everything passed. The GitHub Actions workflow runs this same script.
"""

import argparse
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
UNIT_TESTS = ["ProviderRequestTest", "OperationCatalogTest", "PromptContextTest", "PromptHistoryTest",
              "CallValidationTest", "ReadToolsTest", "RecurringScheduleTest", "CardsTest", "McpFilesTest", "WebAddonsTest", "WebResearchTest", "DecisionProfilesTest",
              "ToolchainTest", "FlowSpecTest", "ProcessJobTest"]


def run(name, command):
    print(f"\n=== {name}", flush=True)
    started = time.time()
    result = subprocess.run(command, cwd=ROOT)
    print(f"=== {name}: {'passed' if result.returncode == 0 else 'FAILED'} ({time.time() - started:.0f} s)", flush=True)
    return result.returncode == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", default=str(ROOT / "build"), help="build folder (default: build)")
    parser.add_argument("--skip-replay", action="store_true", help="run only the unit tests")
    args = parser.parse_args()
    build = Path(args.build).resolve()
    failed = []
    for test in UNIT_TESTS:
        exe = build / f"{test}.exe"
        if not exe.is_file():
            print(f"\n=== {test}: MISSING ({exe}); build the target first")
            failed.append(test)
        elif not run(test, [str(exe)]):
            failed.append(test)
    if not args.skip_replay:
        if not run("replay suite", [sys.executable, "-I", "-u", "tests/replay/run_replay.py",
                                    "--exe", str(build / "AgentSwarmManager.exe")]):
            failed.append("replay suite")
        if not run("MCP configuration check", [sys.executable, "-I", "-u", "tests/mcp/mcp_config_check.py",
                                               "--build", str(build)]):
            failed.append("MCP configuration check")
        if not run("local model check", [sys.executable, "-I", "-u", "tests/localmodel/local_model_check.py", "--build", str(build)]):
            failed.append("local model check")
    print("\nAll checks passed." if not failed else f"\nFailed: {', '.join(failed)}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
