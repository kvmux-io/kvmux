# Licences of what kvmux is built from

kvmux itself is under the Apache License 2.0: `LICENSE` and `NOTICE` at the top of its sources,
and beside these files in a build.

A build of kvmux holds the libraries below. Each has a file here with its copyright notice and
its licence, or with a pointer to the licence's text in this folder. The same texts are in the
program: About, "License texts".

| Library | Licence | File | In which builds |
|---|---|---|---|
| Qt | LGPL-3.0 | `Qt.txt`, `LGPL-3.0.txt`, `GPL-3.0.txt` | all |
| FFmpeg | LGPL-2.1-or-later | `FFmpeg.txt`, `LGPL-2.1.txt` | all |
| QtKeychain | BSD-3-Clause | `QtKeychain.txt` | all |
| zlib | Zlib | `zlib.txt` | all |
| libvterm | MIT | `libvterm.txt` | all |
| libssh | LGPL-2.1 | `libssh.txt`, `LGPL-2.1.txt` | with the SSH driver |
| FreeRDP and WinPR | Apache-2.0 | `FreeRDP.txt` | with the Remote Desktop driver |
| OpenSSL | Apache-2.0 | `OpenSSL.txt`, `Apache-2.0.txt` | with FreeRDP or libssh |
| cJSON | MIT | `cJSON.txt` | with FreeRDP on Windows |
| libdatachannel | MPL-2.0 | `libdatachannel.txt`, `MPL-2.0.txt` | with sound from KVMs |
| libjuice | MPL-2.0 | `libjuice.txt`, `MPL-2.0.txt` | with libdatachannel |
| libSRTP | BSD-3-Clause | `libSRTP.txt` | with libdatachannel |
| usrsctp | BSD-3-Clause | `usrsctp.txt` | with libdatachannel |
| plog | MIT | `plog.txt` | with libdatachannel |
| ICU | Unicode-3.0 | `ICU.txt` | Linux, with Qt |
| Space Grotesk (typeface, in pictures only) | OFL-1.1 | `Space-Grotesk.txt` | all |
| Simple Icons (outlines of two marks) | CC0-1.0 | `Simple-Icons.txt`, `CC0-1.0.txt` | all |

## The libraries under the LGPL

Qt, FFmpeg and libssh are under the GNU Lesser General Public License. kvmux links to them
dynamically and changes nothing in them: each is a file of its own in the build (a DLL beside
the programs on Windows, a library or framework in `Contents/Frameworks` of the macOS app, a
library in `usr/lib` of the Linux AppImage). You may replace any of them with your own build of
the same version; on macOS the app must be signed again after that, which `codesign --force
--deep --sign -` does for your own computer.

Their sources are where their files here say. The exact versions and build options of a release
are in kvmux's own sources at that release's tag: `scripts/ci-build-ffmpeg.sh`,
`scripts/ci-build-libssh.sh`, `packaging/vcpkg` and `.github/workflows/build.yml`.

## What else a build may hold

- **Linux AppImage**: libraries of the system it was built on (X11 and Wayland client libraries,
  fonts, and others). The folder `system` beside these files has each one's copyright file as
  its Debian package gives it, and `system/INDEX` says which library came from which package.
- **Windows**: Microsoft's Visual C++ runtime libraries (`vcruntime140*.dll`, `msvcp140*.dll`
  and their like), which Microsoft lets programs built with Visual Studio pass on.

`scripts/check-licenses.py` checks a finished build against this folder: a library in the build
that no file here stands for fails it.
