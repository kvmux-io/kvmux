#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Downloads a Qt kit for Windows from Qt's own server and unpacks it. For CI.

    ci-get-qt-windows.py VERSION KIT OUTDIR [MODULE...]
    ci-get-qt-windows.py 6.12.1 msvc2022_64 C:/Qt qtwebsockets
    ci-get-qt-windows.py 6.12.1 msvc2022_arm64 C:/Qt qtwebsockets

The kit lands in OUTDIR/VERSION/KIT. Needs 7z on the path. Each file is checked against the
SHA-1 the server publishes beside it.
"""
import hashlib
import re
import subprocess
import sys
import urllib.request
from pathlib import Path

# Parts of the base package that a build of kvmux does not use.
SKIPPED = ("qtdoc-", "qtdeclarative-", "opengl32sw-")


def fetch(url: str) -> bytes:
    with urllib.request.urlopen(url, timeout=120) as response:
        return response.read()


def main() -> int:
    if len(sys.argv) < 4:
        print(__doc__)
        return 2
    version, kit, out = sys.argv[1], sys.argv[2], Path(sys.argv[3])
    modules = sys.argv[4:]
    digits = version.replace(".", "")
    # The kits that run on ARM64 are in a folder of their own, with all of a version in one place.
    folder = f"windows_arm64/desktop/qt6_{digits}/qt6_{digits}" if kit.endswith("_arm64") \
        else f"windows_x86/desktop/qt6_{digits}/qt6_{digits}_{kit}"
    base = f"https://download.qt.io/online/qtsdkrepository/{folder}"
    wanted = {f"qt.qt6.{digits}.win64_{kit}"} | {f"qt.qt6.{digits}.addons.{m}.win64_{kit}" for m in modules}
    updates = fetch(f"{base}/Updates.xml").decode("utf-8")
    found = set()
    kit_dir = out / version / kit
    kit_dir.mkdir(parents=True, exist_ok=True)
    for block in re.findall(r"<PackageUpdate>(.*?)</PackageUpdate>", updates, re.S):
        name = re.search(r"<Name>(.*?)</Name>", block).group(1)
        if name not in wanted:
            continue
        found.add(name)
        package_version = re.search(r"<Version>(.*?)</Version>", block).group(1)
        archives = re.search(r"<DownloadableArchives>(.*?)</DownloadableArchives>", block, re.S)
        for archive in [a.strip() for a in (archives.group(1) if archives else "").split(",") if a.strip()]:
            if archive.startswith(SKIPPED):
                continue
            url = f"{base}/{name}/{package_version}{archive}"
            print(f"{name}: {archive}", flush=True)
            data = fetch(url)
            expected = fetch(url + ".sha1").decode("ascii").split()[0]
            if hashlib.sha1(data).hexdigest() != expected:
                print(f"The file does not match its SHA-1: {url}")
                return 1
            file = out / archive
            file.write_bytes(data)
            subprocess.run(["7z", "x", "-y", f"-o{kit_dir}", str(file)], check=True, stdout=subprocess.DEVNULL)
            file.unlink()
    missing = wanted - found
    if missing:
        print("Not on the server: " + ", ".join(sorted(missing)))
        return 1
    print(f"Qt {version} {kit} is in {kit_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
