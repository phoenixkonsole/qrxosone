# Fertige Compiler und Quellen (Zweig `prebuilt-toolchains`)

Damit ein neuer Rechner die Compiler nicht neu bauen muss, liegen sie fertig im Zweig `prebuilt-toolchains`.
Dieser Zweig hat keine gemeinsame Geschichte mit den Arbeitszweigen, ein normaler Checkout lädt ihn nicht mit.

```sh
git fetch origin prebuilt-toolchains
git worktree add ../qrx-prebuilt origin/prebuilt-toolchains
../qrx-prebuilt/unpack.sh /opt/qrx-os-one        # setzt zusammen, prüft SHA-256, packt aus
```

Inhalt (Stand 24.11.2026, gebaut auf x86-64-Ubuntu 24.04). LLVM und C++-Laufzeit wurden nach der Korrektur im
m68k64-Backend (Sicherungsplätze in neu ausgerichteten Frames) neu gebaut und um `libqrxaroscompat.a` ergänzt. Das
Rust-Archiv ist neu. Geprüft: Allein aus dem ausgepackten Verzeichnis baut es `tools/armithlon/rust/tests/runwind`,
der Test läuft im EC64-Gast durch.

| Archiv | Inhalt |
| --- | --- |
| `m68k-aros-gcc-10.5.0-linux-x86_64.tar.xz` | Deadwood-AROS-m68k-Crosscompiler GCC 10.5.0 (QRX OS One, 32 Bit) |
| `m68k64-llvm-22.1.2-cxxrt-linux-x86_64.tar.xz` | LLVM 22.1.2 mit m68k64-Backend (clang, lld, llc, …) und der C++-Laufzeit für m68k64-unknown-aros |
| `rust-1.100.0-m68k64-linux-x86_64.tar.xz` | rustc 1.100.0 (Stufe 1) gegen dieses LLVM, mit Host-std, cargo und den Bibliotheksquellen für `-Zbuild-std` (std mit AROS-Patch, `libc-aros`) |
| `aros64-5b5fd4c-qrx-m68k64.tar.xz` | AROS 64: Systembaum mit SDK, Kernel und Kickstart-Module, collect-aros und elf2hunk; seit 29.11.2026 (Nacht) mit dem STACKED-Patch und Zune |
| `qrxos64-desktop-5b5fd4c-m68k64.tar.xz` | QRX OS One 64 startfertig: `System64` mit QRXDesktop, Hintergrundbildern, Design-Icons, Zune, QRXMorphOS, App Store; `kickstart/`, `run.sh QRX_EC64_RUN [Optionen]` |
| Quellen | LLVM 22.1.2, rustc 1.100.0, die Fremdarchive des AROS-Baus (alle mit Prüfsummen) |

**Achtung (8.12.2026):** `rust-1.100.0-m68k64-linux-x86_64.tar.xz` enthält ein LLVM vor der Korrektur der
Aufrufkonvention `fastcc` und des Hilfsregisters beim Neuausrichten des Stapels. Damit übersetzter Rust-Code kann
Argumente verlieren (gesehen in ThunderCat, WebRender). Bis das Archiv erneuert ist, rustc mit
`tools/armithlon/rust/build-rustc.sh` gegen das gepatchte LLVM selbst bauen (Details in
[qrx-appstore.md](qrx-appstore.md#thundercat-for-aros-im-store-qrx-os-one-64)).

Die Teile sind kleiner als 100 MB (Grenze von GitHub). `unpack.sh` prüft jedes Archiv gegen `SHA256SUMS`,
bevor es etwas auspackt. Die Patches, mit denen die Compiler gebaut sind, liegen im Arbeitszweig unter
`tools/armithlon/ec64-llvm/` und `tools/armithlon/aros-qrx/`.

Die Rust-Zielbeschreibung `tools/armithlon/rust/m68k64-unknown-aros.json` nennt Linker, Sysroot und den Bibliothekspfad
(`/opt/qrx-os-one/ec64llvm/build/lib`) mit absoluten Pfaden. Nach dem Auspacken an anderer Stelle müssen diese drei
Einträge in einer Kopie angepasst werden.

Stand 29.11.2026 (Nacht): AROS 64 neu von Grund auf gebaut (`build-linux.sh`, beide Patches, pthread-SDK),
dazu das ganze Desktop-System als eigenes Archiv. Geprüft mit `boot/run-tests.sh` und den QRXMorphOS-Tests;
`run.sh` startet bis QRXDesktop mit Hintergrundbild:

![QRX OS One 64 aus dem Archiv](screenshots/qrxos64-desktop-stacked.png)
