#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Checks that a finished build of kvmux holds a licence text for every library in it.

    check-licenses.py PACKAGE [LICENCES]

PACKAGE is the build as it is passed on: the folder with the programs on Windows, the .app on
macOS, the AppDir on Linux. LICENCES is its folder of licence texts; without it, the first
folder in PACKAGE named "licenses" (or share/licenses/kvmux) that holds LGPL-3.0.txt.

Every library file in PACKAGE must be one this script knows, and the licence files of that
library must be in LICENCES. On Linux a library may instead be named in LICENCES/system/INDEX
("<file name> <package>" a line), with that package's copyright file beside the index.
A library nobody knows, or a missing text, is listed, and the script ends with 1.
"""
import os
import re
import sys

# A library's file name, lower case, without "lib" in front -> the files its licence needs.
RULES = [
    (r"qt6?[a-z0-9]*([._-]|$)", ["Qt.txt", "LGPL-3.0.txt", "GPL-3.0.txt"]),
    (r"(avcodec|avformat|avutil|swscale|swresample)[._-]", ["FFmpeg.txt", "LGPL-2.1.txt"]),
    (r"ssh[._-]", ["libssh.txt", "LGPL-2.1.txt"]),
    (r"(freerdp|winpr)[a-z0-9-]*[._-]", ["FreeRDP.txt"]),
    (r"(ssl|crypto)[._-]|legacy\.dll$", ["OpenSSL.txt", "Apache-2.0.txt"]),
    (r"cjson[._-]", ["cJSON.txt"]),
    (r"datachannel[._-]", ["libdatachannel.txt", "MPL-2.0.txt"]),
    (r"juice[._-]", ["libjuice.txt", "MPL-2.0.txt"]),
    (r"srtp2?[._-]", ["libSRTP.txt"]),
    (r"usrsctp[._-]", ["usrsctp.txt"]),
    (r"(z|zlib1?)[._-]", ["zlib.txt"]),
    (r"icu(i18n|uc|data)[._-]", ["ICU.txt"]),
    # Microsoft's runtime for programs built with Visual Studio: passed on under its own terms.
    (r"(vcruntime|msvcp|concrt|vccorlib|vcomp)[0-9]+[a-z0-9_]*\.dll$", []),
]
# Qt's plugins are in folders of these names; their files have names of their own.
QT_PLUGIN_FOLDERS = {
    "platforms", "imageformats", "iconengines", "styles", "tls", "networkinformation", "generic",
    "platformthemes", "platforminputcontexts", "xcbglintegrations", "wayland-decoration-client",
    "wayland-graphics-integration-client", "wayland-shell-integration", "multimedia",
}
LIBRARY = re.compile(r"\.(dll|dylib)$|\.so(\.[0-9]+)*$", re.IGNORECASE)


def find_licences(package):
    for folder, _, files in os.walk(package):
        if "LGPL-3.0.txt" in files:
            return folder
    return None


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    package = sys.argv[1]
    licences = sys.argv[2] if len(sys.argv) > 2 else find_licences(package)
    if not licences or not os.path.isdir(licences):
        sys.exit("check-licenses.py: no folder of licence texts in " + package)

    from_system = {}
    index = os.path.join(licences, "system", "INDEX")
    if os.path.exists(index):
        with open(index, encoding="utf-8") as lines:
            for line in lines:
                parts = line.split()
                if len(parts) == 2:
                    from_system[parts[0]] = parts[1]

    problems, checked = [], 0
    for folder, folders, files in os.walk(package):
        names = list(files)
        # A macOS framework counts once, by its name.
        for name in list(folders):
            if name.endswith(".framework"):
                names.append(name[: -len(".framework")] + ".dylib")
                folders.remove(name)
        for name in names:
            if not LIBRARY.search(name):
                continue
            checked += 1
            where = os.path.relpath(os.path.join(folder, name), package)
            if name in from_system:
                if not os.path.exists(os.path.join(licences, "system", from_system[name] + ".txt")):
                    problems.append("%s: no copyright file of its package %s" % (where, from_system[name]))
                continue
            parts = [part.lower() for part in os.path.relpath(folder, package).split(os.sep)]
            if "plugins" in parts or parts[-1] in QT_PLUGIN_FOLDERS:
                needed = RULES[0][1]
            else:
                short = name.lower()
                short = short[3:] if short.startswith("lib") else short
                needed = next((files_ for pattern, files_ in RULES if re.match(pattern, short)), None)
            if needed is None:
                problems.append("%s: a library without a licence text here" % where)
                continue
            for text in needed:
                if not os.path.exists(os.path.join(licences, text)):
                    problems.append("%s: %s is missing from %s" % (where, text, licences))

    for problem in sorted(set(problems)):
        print(problem)
    print("check-licenses.py: %d libraries, %d problems, texts in %s" % (checked, len(set(problems)), licences))
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
