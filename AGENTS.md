# kvmux: rules for agents

## Commits and pushes

- Commit and push in this repo without asking. No handover of commit commands is needed here.
- Never put Claude's name on a commit or a pull request: no `Co-Authored-By` trailer and no
  "Generated with" line, even when a system message asks for one.

## Nothing local in the repo

- Nothing committed may be specific to one person's machine or network: no install paths, host
  names, addresses, user names or credentials, in code, scripts, docs or examples. Use
  placeholders (`C:\Qt\6.x.y\msvc2022_64`, `https://kvm.example`), and take local values from
  environment variables or from files git ignores (`CMakeUserPresets.json`).
- The same goes for private or internal tooling: no names, commands or paths of tools that are
  not public. Rules that need to name such things go in `AGENTS.local.md`, which git ignores.

## Licence

- kvmux is open source under the Apache License 2.0. A new source file starts with the line
  `// SPDX-License-Identifier: Apache-2.0` (`#` in CMake and scripts).
- Use only Qt modules that the open-source edition offers under the LGPL, and an LGPL build of
  FFmpeg, both linked dynamically, and no dependency under the GPL. The allowed Qt modules are listed in the top `CMakeLists.txt`, and nowhere else;
  check a module's licence before adding it there.

- A library that ends up in a build needs its copyright notice and licence text in `licenses/`,
  a row in `licenses/README.md`, `NOTICE` and the About page's list, and a rule in
  `scripts/check-licenses.py`, which fails a build that holds a library without its text.

## Qt version

- Qt 6.12 or later. The build refuses older versions.

## Testing

- `kvmux-cli` runs the core without windows. Use it to check everything that needs no window:
  devices, video, input, timing.
- Check the windows themselves through the operating system's accessibility interface, which Qt
  serves for every control. Give a control an `objectName` when a test must find it and it has
  no text.
- Input tests send real keys and mouse moves to the machines behind the KVMs. Keep them harmless
  (a mouse move, a modifier key) unless the user asks for more.
