# kvmux

A native desktop viewer and controller for IP KVMs, built to take new device types easily.

Status: early. It logs in to a GL.iNet Comet (GLKVM firmware), decodes its H.264 stream on the
GPU, shows it in a window, and sends keyboard, mouse and pasted text. The device list, several
devices at once, actions and the MCP server are still to come.

## Layout

| Folder | What it is |
|---|---|
| `src/core` | The headless core: the `Device` interface, the driver registry, the video decoder. |
| `src/core/drivers` | One folder per driver. `glkvm` is GL.iNet's Comet family. |
| `src/cli` | `kvmux-cli`: the core without windows. `snapshot` saves one picture. |
| `src/app` | `kvmux`: the GUI. |

## Build

Needs Qt 6.8 or later, CMake, Ninja and a C++20 compiler. FFmpeg (LGPL build) is downloaded on
Windows and taken from the system (`pkg-config`) on macOS and Linux.

Every build needs `KVMUX_QT_DIR`: the Qt kit to build against, for example
`C:\Qt\6.x.y\msvc2022_64`. Set it in your environment, or in a `CMakeUserPresets.json` of your own
(git ignores that file).

Windows, from any prompt:

```
set KVMUX_QT_DIR=C:\Qt\6.x.y\msvc2022_64
scripts\build-windows.bat
```

In Qt Creator, open `CMakeLists.txt` and pick the `windows-msvc` preset.

macOS and Linux:

```
KVMUX_QT_DIR=/path/to/Qt/6.x/<kit> cmake --preset unix
cmake --build --preset unix
```

## Run

```
build\windows-msvc\bin\kvmux.exe --url https://kvm.example --password-file password.txt --insecure
build\windows-msvc\bin\kvmux-cli.exe snapshot --url https://kvm.example --password-file password.txt --insecure --out shot.png
```

`--insecure` accepts the device's self-signed certificate. The password comes from the file's
first line, or from the environment variable `KVMUX_PASSWORD`.

While the picture has the focus, every key and the mouse go to the device. Ctrl+Alt+Enter toggles
full screen, Ctrl+Alt+V types the clipboard's text, and the Keys menu sends combinations such as
Ctrl+Alt+Delete. `kvmux-cli` also has `move`, `click`, `tap` and `paste`; see `kvmux-cli --help`.

## Adding a driver

Implement `kvmux::Device` (`src/core/device.h`) in a new folder under `src/core/drivers`, and
register it in `registerBuiltinDrivers()` (`src/core/driverregistry.cpp`).

## Licence rule

Only Qt modules that the open-source edition offers under the LGPL, and an LGPL build of FFmpeg,
both linked dynamically. The allowed Qt modules are listed in the top `CMakeLists.txt`.
