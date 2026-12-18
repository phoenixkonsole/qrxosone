# GIMP 3.2.8 für QRX OS One 64

GIMP 3.2.8 mit Oberfläche als natives m68k64-Programm für QRX OS One 64 (AROS 64 auf dem 68100EC64),
als Paket für den QRX App Store. Alles liegt in diesem Repository, sauber getrennt:

| Teil | Ort |
| --- | --- |
| Unveränderte Quellarchive (GIMP und 36 Bibliotheken, Schriften) | `upstream/gimp/`, Prüfsummen in `upstream/gimp/SHA256SUMS` |
| Liste und Holen der Archive | `tools/gimp/sources.list`, `tools/gimp/fetch.sh` (prüft gegen die `.dsc` von Ubuntu) |
| Änderungen an den Paketen (je Paket ein Patch) | `tools/gimp/patches/<paket>/qrx-aros.patch` |
| Eigener Code für die Portierung | `tools/gimp/qrx/` (GDK-Backend, iconv, libintl, POSIX-Ergänzungen, Modul- und Plug-in-Werkzeuge) |
| Bau | `tools/gimp/build.sh` (alle Pakete in Reihenfolge), `tools/gimp/pkgs/<paket>.sh` (je Paket) |
| Paket für den App Store | `tools/gimp/package-appstore.sh`, `tools/gimp/appstore/` (Start-Skript, NOTICE) |
| Tests im Gast | `tools/gimp/test/run-gui.sh`, `gtkhello.c`, `pangotest.c` |

## Bauen

Voraussetzungen (alles aus diesem Branch, siehe `docs/armithlon/prebuilt-toolchains.md`):

- AROS 64, gebaut mit `tools/armithlon/aros-qrx/build-linux.sh` (HostFS, FPU-Sicherung pro Task, die
  POSIX-Header der C-Bibliothek). `QRX_AROS64` zeigt auf `…/build-qrx/bin/native-m68k64`.
- Der m68k64-clang mit Hardware-FPU (`tools/armithlon/ec64-llvm`, `-mhard-float`), `QRX_LLVM`.
- libc++ mit Lokalisierung (`tools/armithlon/ec64-llvm/build-runtimes-loc.sh`), `QRX_CXXRT`.
- `libqrxaroscompat` (`tools/armithlon/rust/compat/build-compat.sh`).
- Auf dem Bauhost: meson, cmake, ninja, gperf, xsltproc, gettext, python3-gi mit GExiv2, librsvg2-dev,
  gtk-encode-symbolic-svg (libgtk-3-bin), g-ir-compiler, opencl-c-headers, zstd.

```sh
tools/gimp/fetch.sh                 # Quellen nach upstream/gimp (schon im Repository)
tools/gimp/build.sh                 # alles nach $GIMP_DESTDIR/APPS/gimp (Vorgabe /opt/qrx-os-one/gimp-root)
tools/gimp/package-appstore.sh OUT  # OUT/gimp-3.2.8-qrx64-1.tar.xz
```

`build.sh -f PAKET` baut ein Paket neu. Zum Ändern eines Pakets: im entpackten Baum
(`$GIMP_WORK/src/<paket>`) ändern, `tools/gimp/mkpatch.sh <paket>` schreibt den Patch neu.

## Wie die Portierung aufgebaut ist

**Compiler-Wrapper** (`tools/gimp/cross/m68k64-aros-cc`):
- m68k64-clang mit dem SDK als Sysroot und `-mhard-float -fno-math-errno`: Gleitkomma in der FPU des 68100EC64,
  `sqrt` als ein Befehl.
- Programme linken `nixmain.o` (Unix-Pfade: `/APPS/gimp/...`), `libqrxaroscompat`, libunwind und die
  `$AFnn`-Routinen für die restlichen Soft-Float-Aufrufe.
- `-shared` erzeugt ein verschiebbares Objekt (`ld -r`) statt einer Bibliothek.
- `-std=c11` wird zu `gnu11`, weil die AROS-Header POSIX sonst verstecken.
- Schwach undefinierte Symbole werden 0, weil `collect-aros` sie sonst ablehnt.

**GLib** (Patch):
- Prozessstart über `qrx_spawn` (AROS hat kein `fork`).
- GModule mit eingelinkten Modulen.
- Laufwerke aus der DOS-Liste.
- `GPid` als `long`.
- `g_get_num_processors()` meldet die Kerne der Platine, sofern die Maschine Tasks verteilt.

**libffi**: eigener m68k64-Port. `ffi_call` ist in C geschrieben, was die ABI zulässt (jedes Argument in einem 8-Byte-Slot).

**GTK 3 mit eigenem GDK-Backend** (`tools/gimp/qrx/gdk-aros`):
- Die GDK-Seite stammt aus GTKs Broadway-Backend.
- `gdkaros-server.c` ersetzt den Browser durch Intuition:
  - Jedes GTK-Fenster ist ein Intuition-Fenster auf dem Desktop mit AmigaOS-Rahmen. Menüs und Tooltips sind rahmenlos.
  - Gezeichnet wird nur der geänderte Bereich (`WritePixelArray`, ARGB).
  - Tasten laufen über die Amiga-Keymap, Mausrad über `NM_WHEEL`.
  - Pointer-Grabs für Menüs.
  - Die GLib-Hauptschleife wartet auf das Signal des Fenster-Ports.

**Module** (GEGL-Operationen, babl-Erweiterungen, GIMP-Module, GTKs Druck-Backend):
- AROS hat keine Shared Libraries.
- `qrx/staticmod/mkstaticmod.py` benennt die Symbole jedes Moduls eindeutig um und linkt es ins Programm.
- `dlopen`/`dlsym` in `libqrxaroscompat` und GLibs GModule finden die Module über die Tabelle
  `qrx_static_symbols`.
- An der Stelle der `.so`-Dateien liegen leere Dateien, damit die Verzeichnissuche sie findet.

**Plug-ins**:
- Alle Plug-ins sind ein Programm (`lib/gimp/3.0/gimp-plugins`), das `main` wählt der Name in `argv[0]`.
- GIMP startet dieses Programm direkt mit dem Pfad des Plug-ins als `argv[0]` (`G_SPAWN_FILE_AND_ARGV_ZERO`).
  Im Plug-in-Verzeichnis liegt je ein kleiner Starter, damit GIMP das Plug-in findet und man es von Hand
  starten kann.
- AROS wartet am Programmende auf alle Threads; die Worker von GLib und GEGL enden nie. `qrx_pthread_end_all`
  (`libqrxaroscompat`, von GLib per `atexit` angemeldet) bricht sie ab bzw. nimmt sie aus dem System, sonst
  bliebe jeder Plug-in-Prozess mit rund 80 MB stehen.
- AROS schickt kein `SIGCHLD`: GLibs Kind-Überwachung fragt auf AROS alle 50 ms mit `waitpid(WNOHANG)` nach.
- GIMP übergibt dem Plug-in die `PIPE:`-Namen seiner Pipes statt Deskriptor-Nummern, weil AROS-Deskriptoren
  zu ihrem Prozess gehören.
- Pixel gehen über POSIX-Shared-Memory (`shm_open`). Das ist im gemeinsamen Adressraum von AROS ohne Kopie.

**Ohne**:
- PDF-Import (poppler).
- Python-Plug-ins (kein Python auf QRX OS One 64).
- Erweiterungen `.gex`: `appstream-lite` meldet „nicht unterstützt“.
- Hilfe-Browser.
- GObject Introspection: Script-Fu holt seine Konstanten aus den GObject-Enum-Typen.

**Icons und Einstellungen**: GIMPs `hicolor/index.theme` nennt zusätzlich GTKs eingebaute Verzeichnisse, sonst fehlt
`image-missing` (es gibt kein Adwaita-Theme auf dem System). GTKs GSettings-Schemas liegen kompiliert in
`share/glib-2.0/schemas`, das Start-Skript setzt `XDG_DATA_DIRS` und `GSETTINGS_BACKEND=memory` (kein dconf).

## Stand und Tests

Getestet im Gast (`tools/gimp/test/run-gui.sh`, QRX OS One 64 von einem Host-Ordner über HostFS, 2 EC64-Kerne,
2 GB) auf dem x86-64-Referenzrechner — dort ohne JIT, also deutlich langsamer als auf dem Board:

- GLib-Testprogramme, libffi, Gleitkomma in der FPU, GTK-Fenster (`gtkhello`), Pango.
- GIMP startet vollständig: Splash, Abfrage aller Plug-ins (98 von 102, siehe unten), Laden aller Daten
  (Pinsel, Muster, Paletten, Verläufe, Schriften, Werkzeug-Voreinstellungen), dann Hauptfenster mit
  Werkzeugkasten, Docks und Willkommensdialog:

![GIMP 3.2 auf QRX OS One 64](gimp-main-qrxos64.png)

- Stand des Tests: AROS 64 mit dem SMP-Fix (87ebaa4: Per-Kern-Daten in einem Befehl, IPIs ohne
  Verklemmung), clang mit den Fixes c806671 und 10ccb6b, alles von Grund auf neu gebaut; gelinkt mit dem
  `libpthread.a`, das statisch initialisierte Mutexe nur einmal einrichtet (4f568b4, `build-pthread.sh`). Erster Start auf
  frischem System bis zum Hauptfenster ohne Absturz und ohne „supervisor mode“-Meldung; das Fenster blieb danach
  stehen.
- Erster Start auf dem Referenzrechner: etwa 25 Minuten Gastzeit bis zum Hauptfenster, davon rund 15 Minuten
  für die einmalige Abfrage der Plug-ins (jedes lädt das 66-MB-Programm `gimp-plugins`). Danach steht alles in
  `SYS:Home/.config/GIMP/3.2/pluginrc`; GIMP fragt erst nach einem Update wieder ab.

Im fertigen System (`tools/gimp/test/run-qrxos64.sh`): QRX OS One 64 aus `prebuilt-toolchains` 5684e57
(QRXDesktop, AROS 64 mit RAM über 2 GB, 4 GB Gast-RAM, 2 Kerne), die Engine mit dem neuen JIT, GIMP aus dem
App-Store-Archiv vorinstalliert in `SYS:Apps/gimp` und von der Startup-Sequence mit einer Bilddatei gestartet.
Erster Start: alle 102 Plug-ins abgefragt nach rund 12 Minuten Gastzeit; nach 15 Minuten ist
`gimp-logo.png` über das PNG-Plug-in geöffnet:

![GIMP mit geöffnetem Bild auf dem QRX-Desktop](gimp-qrxos64-desktop.png)

Dabei fiel auf: GIMP und seine Plug-ins sind getrennte Programme, und die Tabelle der Shared-Memory-Objekte in
`libqrxaroscompat` war pro Programm (`shm_open` im Plug-in: „No such file“). Sie liegt jetzt einmal im System
(öffentliche Semaphore `qrx-shm-v1`), der Speicher kommt aus `AllocVec`.

Bekannte Einschränkungen:
- `file-rawtherapee`, `file-darktable`, `file-another-rawtherapee` und `mail` melden sich nicht an (sie brauchen
  externe Programme, die es auf QRX OS One 64 nicht gibt).
- Kein Fenster-Icon (das SVG-Icon braucht einen SVG-Lader für gdk-pixbuf), `gimp-wilber-eek` fehlt als Ressource.
- Warnungen zu D-Bus (`machine-id`) und `sigprocmask` sind harmlos.

## Name

Der Port darf „GIMP“ heißen. GIMP ist freie Software (GPL-3.0-or-later); der Name ist keine eingetragene Marke des
Projekts, die einem unveränderten Bau aus den Originalquellen mit Patches entgegenstünde. Damit niemand ihn für
eine offizielle Ausgabe hält, steht im Store „GIMP“ mit dem Hinweis „Unofficial port, not supported by the GIMP
project“, und `NOTICE` nennt Quellen, Patches und Lizenzen.
