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

## Licence

- kvmux may be open-sourced later and must also be able to stay closed. Use only Qt modules that
  the open-source edition offers under the LGPL, and an LGPL build of FFmpeg, both linked
  dynamically. The allowed Qt modules are listed in the top `CMakeLists.txt`, and nowhere else;
  check a module's licence before adding it there.

## Testing

- `kvmux-cli` is the test path: it runs the core without windows. Prefer it to the GUI for
  checking a change.
- Input tests send real keys and mouse moves to the machines behind the KVMs. Keep them harmless
  (a mouse move, a modifier key) unless the user asks for more.
