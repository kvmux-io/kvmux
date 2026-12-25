<picture>
  <source media="(prefers-color-scheme: dark)" srcset="branding/github/readme-dark.svg">
  <img src="branding/github/readme-light.svg" alt="kvmux: Many machines. One console." width="640">
</picture>

# kvmux

A native desktop viewer and controller for IP KVMs, built to take new device types easily.

Status: early. It shows a device's screen in a window and sends keyboard, mouse and pasted text.
Devices are saved in a list, and several can be open at once. The machine's sound is played
too, where the device carries it. A session can be recorded into a video file, with its sound. An agent can use the devices too, through the built-in MCP server. A device can also carry actions of its own: web requests and commands,
for a power switch or a hardware KVM's port.

A device can also be a text console in place of a screen: a shell over SSH, a container's
console or a virtual machine's serial port on Proxmox. It opens in a terminal window.

| Device type | Driver | Notes |
|---|---|---|
| GL.iNet Comet (GLKVM firmware) | `glkvm` | H.264 or H.265, whichever the device is set to. The setting `video` (`h264` or `h265`) changes the device to that, for all its users. |
| Proxmox VE guest console | `proxmox` | The console of one VM or container (VNC through the Proxmox API). Log in with a user such as `root@pam`, or with an API token: `user@realm!token` as the user and the token's secret as the password. Pasted text is typed with a US keyboard layout. Leave the VM ID empty to save the whole server: Connect then lists the guests that login can see, and each one you pick opens in a window of its own. |
| VNC server | `vnc` | Any VNC server over TCP: `vnc://host`, port 5900 unless given. Log in with the VNC password, or with none. A server that offers encryption with a certificate (VeNCrypt's X509 kinds, as TigerVNC and QEMU have) is used encrypted, and may ask for a user name too; any other connection is not encrypted. macOS Screen Sharing is reached with a macOS user name and password (the login itself is protected, the picture and the keys after it are not); without a user name, its "VNC viewers may control screen with password" option is used. Not yet: anonymous TLS, RealVNC's own encryption. Pasted text goes as characters, whatever the server's keyboard layout. |
| SPICE server | `spice` | The screen of a virtual machine that QEMU or libvirt serves over SPICE, with its sound: `spice://host:5900`. Log in with the SPICE password, or with none. The setting `tls_port` names the server's encrypted port; without it the connection is not encrypted. kvmux has its own SPICE client, which reads the pictures a guest's display driver sends most (plain, LZ and JPEG ones, and video as MJPEG, H.264 or H.265) and asks the server for those. Not yet: the QUIC, GLZ and LZ4 picture kinds (a server that insists on one leaves holes in the picture), drawn text and lines, the guest agent (clipboard, screen size that follows the window), USB devices, the microphone. Pasted text is typed with a US keyboard layout. |
| Windows Remote Desktop (RDP) | `rdp` | A Windows machine's own remote desktop: a login session, not the machine's screen, so nothing before Windows runs. One monitor; the setting `size` gives its size: `window` (as large as the window that shows it, which new devices get), or a size such as `2560x1440` (1920 x 1080 when left out). Log in with a Windows user; `DOMAIN\user` for a domain account. The mouse pointer is not part of the picture: the window shows it as its own pointer, and pictures taken by the CLI or an agent have none. Copied text is shared through the clipboard: the setting `clipboard` is `send` (from this computer to the remote desktop; the default), `receive`, `both` or `off`. Text only, unless the setting `clipboard_images` says more: `yes` lets copied pictures cross too, and `files` pictures and files. Files copied on this computer cross when they are pasted on the remote desktop. Files copied there are fetched at once, into a temporary folder that is emptied at the next connection, and only up to the setting `clipboard_limit` in MB (256 when left out, `0` for any size); the window's status line says when a copy was too large. This computer's clipboard is told to the remote desktop only while its window is the active one. In builds with FreeRDP only (see Build). |
| SSH | `ssh` | A shell on a machine, as text: `ssh://server`, port 22 unless given, or a name from `~/.ssh/config`. That file is read as `ssh` reads it (host name, port, user, keys, jump hosts) unless the setting `config` is `no`. It logs in with the keys `ssh` would use, or the one the setting `key` names, then with the password, which is also tried as a key's passphrase. A host whose key is in your `known_hosts` is trusted; for any other, kvmux asks once and keeps the answer in its own file (`ssh_hosts`, beside the device list), never in `known_hosts`. The setting `command` runs a program in place of the login shell. The setting `host` names a host of `~/.ssh/config` in place of an address. **The hosts of `~/.ssh/config` are in the device list by themselves**, beside the SSH devices you add: they follow the file, are saved nowhere, and "Save as Device" in a host's menu makes one your own (for a password, a key or a program). Tools > Show the Hosts of ~/.ssh/config turns that off. The keys of the SSH agent are used too: the one `SSH_AUTH_SOCK` names, and on Windows the OpenSSH Authentication Agent service or a program that stands in for it on the same pipe (not PuTTY's Pageant). |

A Proxmox guest's text console is the same driver with the setting `console` at `text`: what
the web interface shows for a container, and for a virtual machine its serial port, when it has
one and its system puts a login there. A container picked from a server's guest list opens as
text by itself.

With `console` at `spice`, a Proxmox virtual machine's screen comes over SPICE in place of VNC,
which adds the machine's sound. The machine needs a SPICE display (Hardware > Display: SPICE)
and, for sound, an audio device with the SPICE back end. The connection goes through the
Proxmox server's SPICE proxy (port 3128), encrypted, and is checked against the certificate
authority the server names; the login needs the `VM.Console` right, as for VNC.

The device list can be searched, put in order (your own, by dragging; by type; by name; by last use) and shown as rows or as a grid. **Group by type**, the button beside those, gives each kind of device a heading with its count; a click on a heading closes or opens it, which is remembered, and a row is then dragged within its own kind.

## Layout

| Folder | What it is |
|---|---|
| `src/core` | The headless core: the `Device` interface, the driver registry, the video decoder, sessions. |
| `src/core/mcp` | The MCP server: the tools, and the HTTP transport. |
| `src/core/drivers` | One folder per driver: `glkvm`, `proxmox`, `vnc`, `spice`, `rdp`, `ssh`. |
| `src/core/spice` | The SPICE protocol: the client, its picture formats, the login ticket. |
| `src/core/rfb` | The RFB (VNC) protocol, without a transport, for drivers that carry it. |
| `src/cli` | `kvmux-cli`: the core without windows. `snapshot` saves one picture, `record` a video. |
| `src/app` | `kvmux`: the GUI. |
| `branding` | The logo and every icon made from it, with its own notes on use and rights. |
| `packaging` | What a system or a package needs: the Linux desktop entry, the macOS disk image's layout, the Windows installer's script, the Windows libraries' manifest for vcpkg. |

## Video

Compressed video is decoded on the GPU where the system offers it (Direct3D 11 or DXVA2,
VideoToolbox, VAAPI), in software otherwise. The picture is drawn by kvmux's own renderer on Qt's
drawing interface (Direct3D 11, Metal, OpenGL), which converts the colours in a shader. With
Direct3D 11 and with VideoToolbox the decoded picture never leaves the GPU; the status line
then says "no copy". `KVMUX_ZEROCOPY=0` turns that off and `KVMUX_HWDEC=0` decodes in software,
to compare or to get around a driver.

## Build

Needs Qt 6.12 or later, CMake, Ninja and a C++20 compiler. FFmpeg (LGPL build) is downloaded on
Windows and taken from the system (`pkg-config`) on macOS and Linux. On Linux, Qt's drawing
interface also needs the headers of libxkbcommon (Debian and Ubuntu: `libxkbcommon-dev`).

The RDP device type is built when FreeRDP 3 is found, and left out otherwise: `freerdp3-dev` on
Debian and Ubuntu, `freerdp` from Homebrew on macOS; on Windows, a FreeRDP 3 build (vcpkg has
one) with its folder, the one that holds `bin`, `lib` and `share`, in the environment variable
`KVMUX_FREERDP_DIR`. CMake says which it is ("kvmux: RDP driver: yes"). `-DKVMUX_RDP=ON`
makes a missing FreeRDP an error, `-DKVMUX_RDP=OFF` leaves the driver out.

The SSH device type is built when libssh is found ("kvmux: SSH driver: yes"): `libssh-dev` on
Debian and Ubuntu, `libssh` from Homebrew on macOS, vcpkg's `libssh` on Windows, found in the
same folder as FreeRDP. `-DKVMUX_SSH=ON` and `-DKVMUX_SSH=OFF` work as for RDP.

The sound of GL.iNet KVMs comes over WebRTC, and is built when libdatachannel is found (CMake:
"kvmux: KVM sound over WebRTC: yes"); without it those KVMs are silent and all else works.
Few systems package it: build it with `scripts/ci-build-libdatachannel.sh <folder>`, or take
it from vcpkg on Windows, and name the folder in `CMAKE_PREFIX_PATH`. `-DKVMUX_WEBRTC=ON` makes
a missing library an error, `-DKVMUX_WEBRTC=OFF` leaves the sound out.

Every build needs `KVMUX_QT_DIR`: the Qt kit to build against, for example
`C:\Qt\6.x.y\msvc2022_64` (on Windows on ARM: `msvc2022_arm64`). Set it in your environment, or in a `CMakeUserPresets.json` of your own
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

On Linux, `cmake --install build/unix --prefix <folder>` adds the desktop entry and the icons.

### The builds that ship

The automatic builds (`.github/workflows/build.yml`) make Linux x64, Linux ARM64, Windows x64,
Windows ARM64 and macOS (Apple Silicon, macOS 14 or later), each with the same four libraries of its own
making, so that none depends on what a system or a package manager offers:

- a small LGPL FFmpeg (`scripts/ci-build-ffmpeg.sh`) that decodes only H.264, H.265, MJPEG and
  Opus, and for recordings writes Matroska and MP4 and compresses with the system's H.264
  encoder, MPEG-4, Ut Video and AAC;
- FreeRDP with only its libraries (`scripts/ci-build-freerdp.sh`; on Windows from vcpkg, with
  the manifest and triplets in `packaging/vcpkg`);
- libdatachannel (`scripts/ci-build-libdatachannel.sh`; on Windows from vcpkg too), for the
  sound of GL.iNet KVMs;
- libssh, the client side only (`scripts/ci-build-libssh.sh`; on Windows from vcpkg too), for
  the SSH driver.

The scripts run on a developer's machine too: each takes the folder to install into, which is
then named in `PKG_CONFIG_PATH` (its `lib/pkgconfig`) and in `KVMUX_FREERDP_DIR`.

The Linux build is an AppImage (`scripts/ci-make-appimage.sh`): one file with Qt and the
libraries inside. The x64 one (`kvmux-x86_64.AppImage`) is built on Ubuntu 22.04, for systems
with glibc 2.35 or later; the ARM64 one (`kvmux-aarch64.AppImage`) on Ubuntu 24.04, for glibc
2.39 or later, such as Raspberry Pi OS 13. Make it executable and run it; with `cli` as the
first argument it is `kvmux-cli`:

```
chmod +x kvmux-x86_64.AppImage
./kvmux-x86_64.AppImage
./kvmux-x86_64.AppImage cli devices
```

**Tools > Install Command Line Tool...** makes `kvmux-cli` a command that terminals know. On
Windows it adds kvmux's folder to your Path (the installer offers the same); on macOS it makes
`/usr/local/bin/kvmux-cli` a link to the tool inside the application; on Linux it puts the
command into `~/.local/bin`.

The main window lists the devices. **Add...** and a row's menu (the three dots, or a right
click) open a device's settings in the same window, with a way back that asks before it drops
a change. Dragging a row puts the device elsewhere in the list. A device saved without a
password is asked for it when it connects. When a connection fails, its window says why over
the picture, with a button to try again; after a refused login it takes another password
there.

The Windows builds also come as one installer for both processors
(`packaging/windows/kvmux.iss`, for Inno Setup): it carries the x64 and the ARM64 build and
installs the one that fits the machine, for the current user without a question from Windows,
or for everyone when asked.

## Run

`kvmux` without arguments opens the device list: add your KVMs there, then double-click one to
open its window. Several can be open at once. The list is a JSON file in your configuration
folder (the window's status line shows where); passwords are in the system's password store,
never in that file: Credential Manager on Windows, the Keychain on macOS, the desktop's keyring
(a secret service such as GNOME Keyring or KWallet) on Linux. A Linux session that has no
keyring yet asks you to make one when the first password is saved.

A KVM with a self-signed certificate asks once whether to trust it. kvmux then accepts exactly
that certificate for that device, and warns if it ever changes.

In a device's window, while the picture has the focus, every key and the mouse go to the device.

| | |
|---|---|
| Ctrl+Alt+Enter | Full screen on and off |
| Ctrl+Alt+V | Type the clipboard's text on the device |
| Ctrl+Alt+R | Connect again, after a failure or a change on the device |
| Ctrl+Alt+Shift+R | Start a recording, or stop the one that runs |
| Ctrl+Alt+W | Close the session window |
| Keys menu | Combinations such as Ctrl+Alt+Delete; whether the Windows key, Alt+Tab and Alt+F4 go to the device (Windows only so far). Where they do not, Alt+F4 closes the session window and the device does not get it; the menu's own Alt+F4 sends it |
| View menu | Small local pointer; which screen edge the full-screen bar uses; relative mouse; match window size |
| Session menu | Start and stop a recording, its quality and its sound; mute the sound; virtual media; stream settings; connect again |

**Relative mouse** (View menu, GL.iNet KVMs, remembered for each device) is for machines that
ignore the usual mouse, which reports where the pointer is: some firmware screens and boot
menus, and programs that take the mouse for themselves. The KVM then reports how far the mouse
moved, and for that kvmux has to hold this computer's pointer in place. A click in the picture
captures it; pressing and releasing Ctrl+Alt alone frees it, and so does leaving the window.
Without relative mouse the pointer is never captured, in a window or in full screen. The kind
of mouse is a setting of the KVM for all its users; kvmux sets it back when the session ends.

**Sound**: the machine's sound plays on this computer's default output, unless the device's
Sound setting says otherwise (for Remote Desktop: at the remote machine; for a GL.iNet KVM: not
played). **Session > Mute Sound**, or the button in the window's status line, silences it for
the moment; that is remembered for each device. Remote Desktop has sound always. A GL.iNet KVM
has it when the machine sends sound through HDMI: choose the KVM as the sound output there. It comes over a second connection
(WebRTC) beside the video, which the KVM must be reachable for directly. SPICE has sound,
as a device of its own or as a Proxmox machine's console; VNC, and a Proxmox console over
VNC, have none.

**Match Window Size** (View menu, Remote Desktop; it is the device's Screen size setting, "As
large as the window") gives the remote desktop the size of the window's picture, a moment after the window stops
changing, and its scaling from this display's. While a recording runs the size stays as it
is, so that the recording stays one file; it follows when the recording stops.

**Stream Settings** (Session menu, GL.iNet KVMs): the bit rate of the KVM's video and how often
it sends a whole picture. They open in the pane at the side of the picture, as virtual media,
recording and the device's actions do (View > Side Panel; Esc closes it). These are settings of the KVM, for
everyone who watches it, and they stay. A recording of a KVM is the KVM's own video, so its
quality is set here: a higher bit rate for a cleaner recording. `kvmux-cli stream` shows and
sets the same.

**Recording** (Session > Start Recording...) writes what the device shows into a Matroska
(`.mkv`) or MP4 (`.mp4`) file, until Stop Recording or until the window closes; a red mark over
the picture and in the status line shows that it runs. Matroska is the default: such a file
stays playable when the program or the computer stops in the middle, an MP4 does not.

- A KVM's video is saved as it arrives, the very pictures the KVM made, at next to no cost.
  The recording begins with the stream's next key frame, a moment after the start.
- The pictures of VNC, SPICE, Remote Desktop and Proxmox consoles are compressed by kvmux: with the
  system's H.264 encoder (Media Foundation, VideoToolbox, VA-API), or with MPEG-4 where there
  is none. Session > Recording Quality chooses how: Standard (small files), High (about three
  times the bits, for sharp text and clean movement) or Lossless (every pixel, as Ut Video;
  very large, Matroska only). The mouse pointer, which these devices send apart from the
  picture, is drawn into the recording where the window's pointer is.
- When the screen changes its size, the recording goes on in a new file with a number added
  to its name.
- The sound is recorded with the pictures where the device has it (AAC; unpacked in a Lossless
  recording), whether or not it plays here. Session > Record Sound turns that off.

In full screen, rest the pointer on the top edge for a bar with every menu of the window, the
side panel and Exit Full Screen.

`kvmux-cli` does the same without windows, on the same saved devices:

```
kvmux-cli add --name desk --url https://kvm.example --password-file password.txt
kvmux-cli snapshot --device desk --trust --out shot.png
kvmux-cli latency --device desk
kvmux-cli record --device desk --out desk.mkv
```

`record` runs until Ctrl+C, or for `--seconds`; `--quality` is `standard`, `high` or `lossless`,
and `--no-sound` leaves the sound out.

`--trust` is needed once for a self-signed device. See `kvmux-cli --help` for `move`, `click`,
`tap` and `paste`. Both programs also take `--url` with `--password-file` for a device that is
not saved; `--insecure` then accepts any certificate.

`--driver` picks the device type (`glkvm` when left out), and `--set key=value` gives a setting
that only that type has:

```
kvmux-cli add --name build-vm --driver proxmox --url https://pve.example:8006 \
    --user root@pam --set vmid=100 --password-file password.txt
kvmux-cli add --name office-pc --driver rdp --url rdp://pc.example \
    --user alice --set size=2560x1440 --password-file password.txt
```

A device can have **actions**: what else belongs to the machine but is not the KVM's own doing,
such as a network socket that powers it or a switch in front of it. An action is a web request
(GET, POST or PUT, with headers and a body) or a command run on this computer. Add them in the
device's settings, under **Actions**; they then appear in the device's context menu and in its window's
**Actions** menu. `{host}` in an action stands for the host of the device's address. An action
can ask before it runs, and agents may run only those you open to them. Actions are saved in
the device list as plain text, so a token in a header is readable there.

```
kvmux-cli actions --device desk
kvmux-cli action "Power Cycle" --device desk
```

A Comet can play a USB drive for the machine behind it (virtual media), in the two ways its
own web page has: an image file from its store (an `.iso` as a CD, any other image as a flash
drive that cannot be written to), or the whole store as a flash drive that the machine reads
and writes. kvmux offers what the model has (the Comet Q has the flash
drive only). In a session window: **Session > Virtual Media**. From the command line:

```
kvmux-cli media --device desk                         what the machine sees, and the files in the store
kvmux-cli media upload boot.iso --device desk --timeout 600
kvmux-cli media insert boot.iso --device desk         the machine gets the image (an .iso as a CD)
kvmux-cli media share --device desk                   the machine gets the whole store as a flash drive
kvmux-cli media eject --device desk
kvmux-cli media remove boot.iso --device desk
```

A Proxmox server saved without `vmid` has several machines behind it. `kvmux-cli ports --device
NAME` lists them; add `--set vmid=ID` to another command to use one of them. An SSH device
without an address lists the hosts of `~/.ssh/config` the same way, and takes one with
`--set host=NAME`.

A text console has no picture. `text` sends it input and prints its screen:

```
kvmux-cli text 'uname -a\r' --driver ssh --url ssh://server.example
kvmux-cli text --driver ssh --url "" --set host=NAME        a host of ~/.ssh/config
kvmux-cli text '\r' --device pve --set vmid=100 --set console=text
```

## Agents (MCP)

kvmux is also an MCP server: an agent lists your saved devices, sees their screens, and uses
their keyboard and mouse. It is off until you switch it on.

In the app: **Agents > Let Agents Use the Devices (MCP Server)**. An MCP client then starts

```
kvmux-cli mcp
```

as its server (standard input and output). That finds the running kvmux by itself. With
**Show a Window When an Agent Uses a Device** on, a window opens on each device the agent uses:
you watch, your keyboard and mouse do not reach the device, and **Take Control** hands the
device to you; the agent's input is refused until you give control back or close the window.
With it off, the agent works in the background, and opening the device yourself shows the same
window.

Without a running kvmux, `kvmux-cli mcp` serves the devices itself, without windows.

A client that speaks HTTP can connect directly: **Agents > Copy the Connection Settings** gives
the address and the token it must send. The server listens on this computer only
(`127.0.0.1`), by default on port 18610 (Agents > Port... changes it), or on a free port when that one is
taken.
`kvmux-cli serve` is the same server without windows.

The token is in `mcp.json` beside `devices.json`. Whoever has it can use your devices.

| Tool | |
|---|---|
| `list_devices` | The saved devices, and who uses each |
| `connect`, `disconnect` | Optional: every tool connects by itself. `connect` can ask for a window or for none |
| `screenshot` | The screen, as JPEG or PNG, scaled down unless asked otherwise |
| `mouse_move`, `mouse_click`, `mouse_drag`, `mouse_scroll` | In pixels of the device's screen |
| `key` | Combinations such as `ctrl+alt+delete`, one after the other |
| `type_text` | Text, typed as key presses |
| `terminal_read`, `terminal_write` | For a text console, which has no picture: its screen as text, and input as it would be typed |
| `list_ports` | The computers behind a device that has several (a Proxmox server saved without a VM ID, an SSH device without an address). The other tools then take one of them in `port` |
| `list_actions`, `run_action` | The device's actions that you opened to agents |
| `media_status`, `media_mount_image`, `media_share_files`, `media_disconnect` | A Comet's virtual drive: an image as a CD, or the file store as a USB flash drive |
| `record_start`, `record_stop`, `record_status` | A recording of the screen, with its sound, into this computer's video folder. The agent ends only a recording it started; one it leaves running ends when it disconnects |
| `stream_settings`, `set_stream_setting` | A KVM's bit rate and key frame distance |

## Adding a driver

Implement `kvmux::Device` (`src/core/device.h`) in a new folder under `src/core/drivers`, and
register it in `registerBuiltinDrivers()` (`src/core/driverregistry.cpp`). The registration also
names the driver's own settings (`fields`), which the device dialog shows and `--set` fills.

A driver delivers its video in one of two ways: compressed packets (`videoPacket`), which the
core decodes, or finished pictures (`videoFrame`). `kvmux::VideoFeed` gives a front end the
newest picture either way.

A device that can show image files to the machine as a drive reports `Capability::VirtualMedia`
and implements the media calls (`mediaState`, `insertMedia`, `uploadMedia` and the rest).

A device that shares the machine's clipboard reports `Capability::Clipboard`: the window tells
it this computer's text with `setClipboardText` (or a picture with `setClipboardImage`, or
files with `setClipboardFiles`), and it sends the machine's with `clipboardTextReceived`,
`clipboardImageReceived` and `clipboardFilesReceived`.

A device whose picture has no mouse pointer in it sends the pointer's shape with
`pointerShapeChanged`; the window then shows that as its own pointer.

## Licence

kvmux is under the Apache License 2.0: see `LICENSE` and `NOTICE`.

The folder `licenses` has the copyright notice and the full licence text of every library a build holds, and says how the libraries under the LGPL can be replaced (`licenses/README.md`). Every build has that folder inside, and the program shows the texts in About. `scripts/check-licenses.py` fails a build that holds a library without its text.

The libraries it uses keep their own licences, and that sets a rule for the code: only Qt
modules that the open-source edition offers under the LGPL, and an LGPL build of FFmpeg, both
linked dynamically. The allowed Qt modules are listed in the top `CMakeLists.txt`.
FreeRDP, which the optional RDP driver uses, is under the Apache licence 2.0; libdatachannel,
for the sound of GL.iNet KVMs, under the Mozilla Public License 2.0; libssh, which the optional
SSH driver uses, under the LGPL 2.1, and is linked dynamically too.

The marks of Proxmox, GL.iNet and Windows in the device list are trademarks of their owners and
only say what kind of device a row is; kvmux is not affiliated with them. See `NOTICE`.
