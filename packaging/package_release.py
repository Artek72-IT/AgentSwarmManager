"""Build the two Windows release packages of AgentSwarmManager from a finished build.

  AgentSwarmManager-<version>-win64.zip       the Manager, the MCP bridge, the Qt runtime, the agent templates and sdk/
                                              (the QtCore headers and import library the agents' C++ tools link against)
  AgentSwarmManager-<version>-win64-full.zip  the same plus mingw64/, the MinGW 13.1 compiler, so C++ tools work at once

Without mingw64/ the Manager looks for a compiler through ASM_MINGW_BIN (Toolchain.cpp) and otherwise refuses C++ tools
with a message that points the agents to Python.

Usage (from the repository root, after building AgentSwarmManager and ManagerMcpBridge):
  py -I packaging/package_release.py --version 0.3 --qt C:/Qt/6.12.0/mingw_64 --mingw C:/Qt/Tools/mingw1310_64
Options: --build DIR (default build), --out DIR (default dist), --base-only (skip the full package).
"""

import argparse
import os
import stat
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
AGENT_TEMPLATES = ["AgentMaster", "AgentCoder", "AgentInspector", "AgentWorker", "AgentWiki", "CondenserAgent",
                   "FlowChartAgent"]
# Parts of MinGW the compiler does not need: the debugger with its Python and Tcl (opt/, gdb*), documentation.
MINGW_SKIPPED = shutil.ignore_patterns("opt", "share", "gdb*.exe", "gdb-add-index")
DOCUMENTS = ["README.md", "LICENSE", "AgentSwarmManager_Manuale_e_Roadmap.md", "Guida_Manager_MCP_HTTP.md"]


def third_party(version, qt_version, full):
    compiler = """- MinGW-w64 13.1 with GCC and binutils in mingw64/ (the compiler for the agents' C++ tools), as packaged by
  The Qt Company. GCC and binutils are under the GNU GPL v3, the runtime libraries under the GCC Runtime Library
  Exception, MinGW-w64 under its own licenses: the texts are in mingw64/licenses. Source code: https://gcc.gnu.org,
  https://sourceware.org/binutils, https://www.mingw-w64.org.
""" if full else ""
    missing = "" if full else """- MinGW-w64 13.1, to compile the C++ tools written by the agents: download the -full package instead, or set
  ASM_MINGW_BIN to the bin folder of a MinGW 13.1 installation. Without it the agents write Python tools only.
"""
    return f"""AgentSwarmManager {version} for Windows x64{" (full package)" if full else ""}

Third-party components shipped in this folder

- Qt {qt_version} (Qt6Core, Qt6Gui, Qt6Widgets, Qt6Network, Qt6Sql, Qt6Svg and the plugins in the subfolders, and the
  QtCore headers and import library in sdk/), used under the GNU Lesser General Public License v3.
  Source code and license: https://www.qt.io/ . The Qt libraries are linked dynamically and can be replaced with
  compatible builds.
- MinGW-w64 / GCC runtime (libgcc_s_seh-1.dll, libstdc++-6.dll, libwinpthread-1.dll), under the GCC Runtime
  Library Exception and the MinGW-w64 licenses.
- D3Dcompiler_47.dll and opengl32sw.dll (Mesa llvmpipe), redistributed with Qt for software rendering.
{compiler}
AgentSwarmManager itself is released under the GNU General Public License v3 (see LICENSE).

Requirements not included
- Python 3 on PATH (or ASM_PYTHON set to python.exe), to run Python tools written by the agents.
{missing}- Model access: an API key of a cloud provider (OpenAI, DeepSeek or Claude), set in the Manager, or local models
  placed in an AIModels folder beside AgentSwarmManager.exe.

Start AgentSwarmManager.exe: projects are created in the Progetti folder beside it.
"""


def remove(folder):
    def writable(function, path, _error):  # MinGW ships read-only files
        os.chmod(path, stat.S_IWRITE)
        function(path)
    if folder.exists():
        shutil.rmtree(folder, onexc=writable)


def zip_folder(folder, target):
    target.unlink(missing_ok=True)
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for path in sorted(folder.rglob("*")):
            if path.is_file():
                archive.write(path, Path(folder.name) / path.relative_to(folder))
    print(f"{target.name}: {target.stat().st_size / 1e6:.1f} MB", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--version", required=True)
    parser.add_argument("--qt", required=True, help="the Qt kit the build used, e.g. C:/Qt/6.12.0/mingw_64")
    parser.add_argument("--mingw", required=True, help="the MinGW folder the build used, e.g. C:/Qt/Tools/mingw1310_64")
    parser.add_argument("--build", default=str(ROOT / "build"))
    parser.add_argument("--out", default=str(ROOT / "dist"))
    parser.add_argument("--base-only", action="store_true")
    args = parser.parse_args()
    qt, mingw, build, out = (Path(p).resolve() for p in (args.qt, args.mingw, args.build, args.out))
    qt_version = qt.parent.name
    for required in (build / "AgentSwarmManager.exe", build / "ManagerMcpBridge.exe", qt / "bin" / "windeployqt.exe",
                     qt / "lib" / "libQt6Core.a", mingw / "bin" / "g++.exe"):
        if not required.is_file():
            sys.exit(f"Missing {required}")

    stage = out / "AgentSwarmManager"
    remove(stage)
    stage.mkdir(parents=True)
    for exe in ("AgentSwarmManager.exe", "ManagerMcpBridge.exe"):
        shutil.copy2(build / exe, stage / exe)
    env = dict(os.environ, PATH=f"{qt / 'bin'};{mingw / 'bin'};{os.environ.get('PATH', '')}")
    for exe in ("AgentSwarmManager.exe", "ManagerMcpBridge.exe"):
        subprocess.run([str(qt / "bin" / "windeployqt.exe"), "--qtpaths", str(qt / "bin" / "qtpaths.exe"),
                        "--release", "--no-translations", "--compiler-runtime",
                        "--include-plugins", "qwindows,qoffscreen,qsqlite", str(stage / exe)], env=env, check=True)
    (stage / "templates").mkdir()
    shutil.copy2(ROOT / "templates" / "TOOL_AGENTI.json", stage / "templates")
    (stage / "tamplates").mkdir()  # the folder name the Manager reads (PrivateAgents.cpp)
    for role in AGENT_TEMPLATES:
        shutil.copy2(ROOT / "templates" / f"{role}.default.md", stage / "tamplates")
    shutil.copytree(qt / "include" / "QtCore", stage / "sdk" / "include" / "QtCore")
    (stage / "sdk" / "lib").mkdir(parents=True)
    shutil.copy2(qt / "lib" / "libQt6Core.a", stage / "sdk" / "lib")
    for document in DOCUMENTS:
        shutil.copy2(ROOT / document, stage / document)

    (stage / "THIRD_PARTY.txt").write_text(third_party(args.version, qt_version, False), encoding="utf-8", newline="\r\n")
    zip_folder(stage, out / f"AgentSwarmManager-{args.version}-win64.zip")
    if not args.base_only:
        shutil.copytree(mingw, stage / "mingw64", ignore=MINGW_SKIPPED)
        (stage / "THIRD_PARTY.txt").write_text(third_party(args.version, qt_version, True), encoding="utf-8",
                                               newline="\r\n")
        zip_folder(stage, out / f"AgentSwarmManager-{args.version}-win64-full.zip")
    remove(stage)


if __name__ == "__main__":
    main()
