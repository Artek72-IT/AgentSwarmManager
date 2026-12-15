"""Install the parts of Qt the CI build needs from the official Qt online repository, without the Qt installer.

Qt 6.12 moved its packages into one repository per compiler (desktop/qt6_6120/qt6_6120_mingw), a layout aqtinstall
3.3.0 cannot read. This script reads each repository's Updates.xml, downloads the named archives of the listed packages,
checks each against the .sha1 file published beside it and extracts it with 7-Zip where the package's own Extract
operation says (@TargetDir@ = the output folder), as the Qt installer would.

Usage:  python -I .github/scripts/install_qt.py C:\\Qt
"""

import hashlib
import subprocess
import sys
import tempfile
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path

BASE = "https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/"
# (repository, package, archive name prefixes to install; empty = all archives of the package)
PACKAGES = [
    ("qt6_6120/qt6_6120_mingw", "qt.qt6.6120.win64_mingw", ["qtbase-", "qttools-"]),  # qttools: windeployqt in older layouts
    ("tools_mingw1310", "qt.tools.win64_mingw1310", []),
    ("tools_ninja", "qt.tools.ninja", []),
]
EXPECTED = ["6.12.0/mingw_64/lib/cmake/Qt6/Qt6Config.cmake", "6.12.0/mingw_64/bin/windeployqt.exe",
            "Tools/mingw1310_64/bin/c++.exe", "Tools/Ninja/ninja.exe"]


def fetch(url):
    with urllib.request.urlopen(url, timeout=120) as response:
        return response.read()


def main():
    target = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as scratch:
        for repository, name, prefixes in PACKAGES:
            root = ET.fromstring(fetch(f"{BASE}{repository}/Updates.xml"))
            package = next((p for p in root.iter("PackageUpdate") if p.findtext("Name") == name), None)
            if package is None:
                sys.exit(f"{name} is not listed in {repository}/Updates.xml")
            version = package.findtext("Version")
            archives = [a.strip() for a in (package.findtext("DownloadableArchives") or "").split(",") if a.strip()]
            destinations = {}
            for operation in package.iter("Operation"):
                arguments = [a.text or "" for a in operation.findall("Argument")]
                if operation.get("name") == "Extract" and len(arguments) == 2:
                    destinations[arguments[1]] = arguments[0]
            selected = [a for a in archives if not prefixes or any(a.startswith(p) for p in prefixes)]
            if not selected:
                sys.exit(f"{name}: no archive matches {prefixes}")
            for archive in selected:
                url = f"{BASE}{repository}/{name}/{version}{archive}"
                print(f"{name}: {archive}", flush=True)
                data = fetch(url)
                expected = fetch(url + ".sha1").decode("ascii").split()[0].lower()
                if hashlib.sha1(data).hexdigest() != expected:
                    sys.exit(f"SHA-1 mismatch for {url}")
                file = Path(scratch) / archive
                file.write_bytes(data)
                destination = destinations.get(archive, "@TargetDir@").replace("@TargetDir@", str(target))
                subprocess.run(["7z", "x", "-y", "-bso0", "-bsp0", f"-o{destination}", str(file)], check=True)
                file.unlink()
    missing = [path for path in EXPECTED if not (target / path).is_file()]
    if missing:
        sys.exit("Missing after installation: " + ", ".join(missing))
    print("Qt, MinGW and Ninja installed in", target)


if __name__ == "__main__":
    main()
