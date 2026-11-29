Code - OSS 1.148.0 for QRX OS One 64
====================================

Code - OSS, the open-source code editor that Visual Studio Code is built
from (https://github.com/microsoft/vscode, MIT licence), for QRX OS One 64
(64-bit AROS on the 68100EC64, SMP). This port is not made or endorsed by
Microsoft; it contains no Microsoft branding, telemetry or Copilot.

Needs: ThunderCat (the browser) from the App Store, in APPS:thundercat.

Start: "Start" in this folder, or from a shell:
    APPS:qrxcode/Start Work:projects/hello
The folder is an AROS path; without one the editor opens an empty window
("QRX: Open Folder on QRX OS One..." in the command palette, F1).

How it works: qrxcode-server (a native program) serves the editor to
ThunderCat on 127.0.0.1 and does what a browser cannot: files on all
volumes and assigns (the editor shows Work:src/x.c as /Work/src/x.c),
watching for changes, search in files and file names (natively, on all
cores), and shells (the terminal: the AROS shell). It ends by itself
15 seconds after the editor's window was closed. The access token changes
on every start; other programs on the machine cannot use the server
without it.

Fast on the emulated core:
- The JavaScript is compiled once and kept (Gecko's bytecode cache in
  SYS:Home/QRXCode): the second start is much faster than the first.
- Defaults for slow machines: no minimap, no animations, no smooth
  scrolling, no code lenses or semantic highlighting, word suggestions
  from the current file only. Change them in the settings as you like.
- Syntax highlighting without WebAssembly (onig-js: the grammars' regular
  expressions run in the browser's own regex engine).
- Search runs in qrxcode-server, one thread per core.

Extensions: from Open VSX (open-vsx.org), web extensions only (no
Node.js on QRX OS One). The terminal is the AROS shell; the line is
edited in the editor (Up/Down: history), Ctrl+C is not passed on yet.

Settings and state are kept by ThunderCat in SYS:Home/QRXCode.
Logs: start qrxcode-server with -v from a shell.

Icon: Code - OSS's own icon (from its source, MIT), not the Visual
Studio Code logo, which is a Microsoft trademark.

Licences: LICENSE-Code-OSS.txt (MIT), ThirdPartyNotices.txt. Source,
patches and build scripts: tools/code-oss and upstream/code-oss of the
QRX OS One repository.
