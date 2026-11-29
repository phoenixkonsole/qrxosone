# PawCAD für QRX OS One 64 (m68k64-unknown-aros)

**PawCAD © 2026 by Pascal Papara, based on FreeCAD.** Ein Fork von FreeCAD 1.1.3 mit Oberfläche
als natives Programm für QRX OS One 64 (64-Bit-AROS auf dem 68100EC64, SMP). Die 3D-Ansicht zeichnet die
GPU des Hosts über die GL-Tür des Boards. Dazu ein Paket für den QRX App Store.

Quellen und Änderungen sind sauber getrennt:

| Ort | Inhalt |
| --- | --- |
| `upstream/freecad/` | die unveränderten Quellarchive (FreeCAD, OCCT, Coin, Qt, Python, Boost, …) mit `SHA256SUMS`, geprüft gegen die `.dsc` des Ubuntu-Archivs |
| `tools/freecad/sources.list`, `fetch.sh` | welche Archive, und wie sie geholt und geprüft werden |
| `tools/freecad/patches/<paket>/qrx-aros.patch` | die Änderungen an den Upstream-Quellen, je Paket ein Patch (`mkpatch.sh <paket>` schreibt ihn) |
| `tools/freecad/qrx/` | eigener Code: Qt-Plattform-Plugin `qpa-aros`, Qt-mkspec `aros-clang`, Python-Konfiguration und Standardbibliothek als ZIP, statische Python-Module (`staticpy`), Header-Korrekturen (`include`) |
| `tools/freecad/pkgs/<paket>.sh` | die Bauschritte je Paket |
| `tools/freecad/build.sh`, `env.sh` | der Bau in Reihenfolge |
| `tools/freecad/package-appstore.sh`, `appstore/` | das App-Store-Paket: Startskript, NOTICE, Branding (Name, Logo, Splash, Icons) |
| `tools/freecad/test/` | Tests im EC64-Gast: ohne Bildschirm (`run-guest.sh`, `pytest.py`) und mit Fenster und Bildmitschnitt (`run-gui.sh`, `qthello/`) |

## Keine doppelte Arbeit

- Compiler-Hüllen, POSIX-Ergänzungen, iconv/intl, Host-Gleitkomma und die Basisbibliotheken (zlib, bzip2, xz,
  libpng, FreeType, expat) kommen unverändert aus dem GIMP-Port (`tools/gimp`, `upstream/gimp`); `env.sh` richtet
  sie nur auf den eigenen Staging-Baum.
- OpenGL ist die vorhandene GL-2.1-Tür (`tools/qrxgl68k/guest`), als `libGL.a` gebaut, kein Mesa.
- `qrx_usable_cores()` des GIMP-Ports gibt Qt und OCCT die Kernzahl der SMP-Maschine.

## Bauen

Voraussetzungen (alles aus diesem Repository):
- m68k64-clang mit Hardware-FPU: `tools/armithlon/ec64-llvm/build.sh` (Patches mit `-mhard-float`)
- AROS 64: `tools/armithlon/aros-qrx/build-linux.sh` mit `QRX_BUILD_PTHREAD=1`
- libc++ mit Lokalisierung: `tools/armithlon/ec64-llvm/build-runtimes-loc.sh`; `libqrxaroscompat`: `tools/armithlon/rust/compat/build-compat.sh`
- auf dem Bau-Rechner: cmake, ninja, meson, python3 (3.13), autoconf, swig (nur für einen Header), gperf, flex, bison

```sh
tools/freecad/fetch.sh                      # Archive nach upstream/freecad (schon im Repository)
tools/freecad/build.sh                      # alles nach /opt/qrx-os-one/freecad-root/APPS/pawcad
tools/freecad/package-appstore.sh OUT 1     # OUT/pawcad-1.1.3-qrx64-1.tar.xz, Größe, SHA-256
```

`build.sh -f PAKET` baut ein Paket neu. Name und App-ID stehen in `env.sh` (`FC_APP_NAME`, `FC_APP_ID`).

## Wie die Portierung aufgebaut ist

**Leistung.** Alles mit `-O3`, ohne Frame-Pointer und Stack-Protector, mit der FPU des 68100EC64
(`-mhard-float`: OCCT rechnet durchweg in `double`; mit Soft-Float wäre jede Operation ein Aufruf von 50 bis
200 Befehlen). Die 3D-Ansicht rendert die GPU des Hosts. OCCT, Qt und Python verteilen ihre Arbeit auf die Kerne,
die AROS nutzt. Pythons Standardbibliothek liegt als vorkompilierter Bytecode in einer unkomprimierten ZIP.

**Qt 6.8.3** (statisch) mit eigenem Plattform-Plugin `qrx/qpa-aros`:
- Jedes Qt-Fenster ist ein Intuition-Fenster auf dem Workbench-Bildschirm. Menüs, Tooltips und Popups sind rahmenlos.
- Widgets malt Qts Raster-Engine. `RGB32` ist auf diesem Big-Endian-Rechner genau `RECTFMT_ARGB`; ein Flush ist ein
  `WritePixelArray` je geändertem Rechteck.
- OpenGL-Kontexte sind Kontexte der GL-Tür. `glGetString` meldet, was die Tür trägt (OpenGL 2.1, GLSL 1.20, nur
  Erweiterungen mit vorhandenen Einstiegspunkten). `QOpenGLWidget` wird über Qts RHI mit den Widgets zusammengesetzt.
- Die Ereignisschleife ist Qts Unix-Dispatcher. Sein Warten kehrt auch bei Intuition-Nachrichten zurück
  (`qt_aros_poll_hook`).
- Tasten über die Amiga-Keymap, Mausrad über `NM_WHEEL`, implizites Grab bei gedrückter Taste.

**Python 3.13** (statisch, alle Erweiterungsmodule eingebaut): Zufall vom Host (`arc4random_buf`), 32-Bit-`time_t`,
kein `fork` (kein `subprocess`), ohne ctypes, decimal, fcntl, mmap.

**FreeCAD**: Die Module (Part, Sketcher, PartDesign, …) sind statisch eingebunden und werden vor dem Start des
Interpreters als eingebaute Python-Module registriert (`qrx/staticpy`). `FC_OS_AROS` gilt zusätzlich zu `FC_OS_LINUX`.
`/proc/self/exe` ersetzt `FREECAD_EXE` aus dem Startskript. ICU ist durch Qts Unicode-Kategorien ersetzt.

**Enthalten:** Part, PartDesign, Sketcher, Surface, Mesh, Points, Spreadsheet, Measure, Material, TechDraw,
Import/Export (STEP, IGES, STL, OBJ, BREP, E57), Start.
**Nicht enthalten:** die Workbenches in Python auf PySide (Draft, BIM, CAM, FEM, Assembly, OpenSCAD, Plot,
Addon Manager), weil PySide/Shiboken noch nicht portiert ist; FEM und MeshPart (SMESH braucht VTK); alles, was
andere Programme startet (kein `fork`).

## Stand und Tests

Gebaut am 29.11.2026 auf x86-64 (4 Kerne). Getestet im QRX-OS-One-64-Gast auf der x86-64-Engine
(`qrx_ec64_run`, 2 Kerne, 2 GB, System per hostfs aus einem Host-Ordner wie auf dem Pi), mit `test/run-pawcad.sh`:

- **Ohne Oberfläche** (`FreeCAD -c test/fctest.py`):

  ```
  FreeCAD 1.1.3 Python 3.13.7 platform aros
  cut+fillet: volume 19895.989 area 5715.080 faces 11
  sphere: volume 7238.229
  STEP read back: volume 19895.989
  tessellate: 404 points 808 triangles
  time 35.3 s
  FCTEST-OK
  ```

  Booleans und Verrundung (OCCT), parametrisches Dokument mit Recompute, STEP-Export und -Import, Speichern als
  `.FCStd`, Tessellierung. Das Kugelvolumen ist exakt 4/3·π·12³.
- **Oberfläche** (`test/run-pawcad.sh "" 1800`): PawCAD startet mit Hauptfenster, Menüs, Startseite
  („Welcome to PawCAD“), Berichtsansicht und Logo in der Statusleiste; nach 10 Minuten Emulatorzeit steht
  das Fenster (`docs/armithlon/screenshots/pawcad-gui-start-2026-11-29.png`) und bleibt bis zum Ende stabil.
- **Python allein** (`test/pytest.py`): Mathematik, struct, zlib, hashlib, 4 Threads, Dateien, große Allokationen;
  Ergebnisse gleich denen des Hosts.
- **Qt** (`test/qthello`): Widgets und ein `QOpenGLWidget` auf der GL-Tür im Intuition-Fenster
  (`docs/armithlon/screenshots/pawcad-qt-gl-test-2026-11-29.png`).

Bekannt: AROS meldet beim Start mehrfach „Dos_15_UnLock() bogus FileLock!“ (aus dem Pfadauflösen der C-Bibliothek,
harmlos), OCCT ruft das nicht vorhandene `times()` auf (Meldung, ohne Folgen).

## Fehler in Werkzeugen und System, unterwegs gefunden

1. **AROS-64-SDK: `SSIZE_MAX` ist 32767** (`_POSIX_SSIZE_MAX`), nicht der Wertebereich von `ssize_t`. Python
   verweigerte deshalb jede Allokation über 32 KB (`MemoryError` beim Start). Für diesen Port korrigiert in
   `qrx/include/limits.h`. Gehört in `aros/posixc/limits.h`; GIMP und VLC sollten geprüft werden.
2. **Engine: die GL-2.1-Tür gab es nur auf dem Mac.** Auf Linux (also auch auf dem Raspberry Pi) meldet der 68100EC64
   sie jetzt, wenn ein EGL-Kontext mit Desktop-OpenGL möglich ist. `eglBindAPI` gilt pro Thread, und jeder Kern ist
   ein Host-Thread: Andere Kerne bekamen `EGL_BAD_MATCH`. Nach jedem Auftrag wird der Kontext freigegeben, weil ein
   EGL-Kontext nur auf einem Thread aktuell sein kann (`upstream/armithlon/2.6/engine/full68k/qrx_gl68k.c`, `qrx_ec64_board.c`).
3. **AROS-ELF-Loader:** Ein schwach undefiniertes Symbol, das der Compiler-Wrapper als absolut 0 definiert
   (`qrx_static_symbols`), wird beim Laden reloziert (0x100000). `dlsym` von `libqrxaroscompat` läuft dann durch das ROM.
4. **Statische Initialisierer**: Mit eingebauten Modulen laufen deren statische Objekte vor `main()`. Drei lasen
   Einstellungen, die es dann noch nicht gibt (PartDesign, Sketcher, TechDraw); jetzt erst bei Bedarf.
   `qrx/staticpy/qrxearly.cpp` druckt bei einer unbehandelten Exception Text, Ort und Backtrace.
5. **libc++ 22** vergleicht Map-Schlüssel beim `emplace` über `std::less<void>`; `std::abs<float>()` ist dort ungültig;
   `std::char_traits` gibt es nur für Zeichentypen (PyCXX).
6. **LLVM m68k64: Division aus der Schleife gezogen.** Die Divisionsbefehle (`divs`/`divu`, `.l` und `.q`)
   hatten im Backend keine Seiteneffekte. MachineLICM durfte sie deshalb vor die Abfrage ziehen, die den
   Teiler schützt. In Qts `qGeomCalc` lief so beim ersten Fensterlayout `fp_over / n` mit `n == 0`, und der
   EC64 stoppte mit Division durch null (Status 4, Vektor 5). Behoben in
   `tools/armithlon/ec64-llvm/llvm-22.1.2-m68k64.patch` (`hasSideEffects = 1`). Alles, was mit dem alten
   Compiler gebaut wurde (GIMP, VLC, libc++), kann denselben Fehler enthalten und sollte neu gebaut werden.
7. Der Wächter `-Wframe-larger-than` des VLC-Ports ist überholt: Das m68k64-Backend beherrscht Rahmen über 32 KB seit `LEA64far`.

## Name und Marke

PawCAD ist ein Fork von FreeCAD und kein Produkt des FreeCAD-Projekts oder der FreeCAD project association (FPA).
Das FreeCAD-Logo, eine eingetragene Benelux-Marke der FPA, wird nicht verwendet. PawCAD hat ein eigenes Logo
(`appstore/branding/pawcad-logo.png`). Für „PawCAD“ wurde keine kollidierende Marke gefunden; vor der
Veröffentlichung trotzdem TMview und die WIPO Global Brand Database prüfen.

## Lizenzen

FreeCAD: LGPL-2.1-or-later; OCCT: LGPL-2.1 mit OCCT-Exception 1.0; Qt: LGPL-3.0 (statisch gelinkt: der vollständige
Quellcode und alles zum Neulinken liegen hier, `build.sh`); Coin3D: BSD-3-Clause; CPython: PSF-2.0; PyCXX: BSD;
Boost: BSL-1.0; Xerces-C: Apache-2.0; Eigen: MPL-2.0; fmt, yaml-cpp: MIT; Microsoft GSL: MIT; libE57Format: BSL-1.0;
zipios++: LGPL-2.1-or-later. Der eigene Code steht unter der Lizenz des Teils, zu dem er gehört (Plattform-Plugin wie
Qt: LGPL-3.0/GPL; der Rest LGPL-2.1-or-later). Das Paket enthält die Lizenztexte (`LICENSES/`).
