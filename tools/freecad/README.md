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

Das Paket Revision 2 vom 2026-12-19 (mit Assembly): 130 002 472 Bytes, installiert 937 955 435 Bytes, SHA-256
`7f1613f28ce5729372770b060e0b6cc05f6a4fb69f384a05b0ff53a8db79cce7`; im Katalog des App Store
(`tools/armithlon/pi/image/rootfs/qrx/appstore/catalog.tsv`, Kategorie Create) und für die Distribution in
`dist/appstore/pawcad-1.1.3-qrx64-2.tar.xz.part00`/`.part01` (zusammen per `cat`). Es muss noch an das GitHub-Release
`appstore-pawcad-1.1.3-2` gehängt werden; bis dahin schlägt der Download fehl und es wird nichts installiert.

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
ohne ctypes, decimal, fcntl, mmap. Kein `fork`: `subprocess` hat einen AROS-Zweig (`patches/python3.13`), der
Programme über `_qrxproc` (`qrx/staticpy/qrxproc.c`, `SystemTags`) synchron startet; Ausgaben per `PIPE` laufen
über temporäre Dateien. Dazu eingebaut: **PySide6 6.8.3 / Shiboken6** (QtCore, QtGui, QtWidgets, QtSvg, QtOpenGL,
QtPrintSupport, QtUiTools, QtXml, QtConcurrent; ohne QtNetwork), **NumPy 2.2.4** (ohne BLAS/SIMD), **pivy 0.6.10**
(Coin aus Python) und **packaging 24.2**. Jedes Modul aus `site-packages` wird ein einziges Objekt mit nur seinem
`PyInit_*` als globalem Symbol (`relink.sh`), damit gleichnamige Hilfsfunktionen nicht kollidieren.

**FreeCAD**: Die Module (Part, Sketcher, PartDesign, …) sind statisch eingebunden und werden vor dem Start des
Interpreters als eingebaute Python-Module registriert (`qrx/staticpy`). `FC_OS_AROS` gilt zusätzlich zu `FC_OS_LINUX`.
`/proc/self/exe` ersetzt `FREECAD_EXE` aus dem Startskript. ICU ist durch Qts Unicode-Kategorien ersetzt.

**FEM**: SMESH (in FreeCAD), VTK 9.6.2 (nur die nötigen Module), Netgen 6.2.2404 im Programm, HDF5 1.14.6 und
MED 4.1.0; Löser ist **Z88 (Z88OS 15)** als eigenes Programm `bin/z88r`. CalculiX und Elmer sind Fortran und
fehlen. Netgen 6.2.2404 statt der neueren 2606, deren API FreeCADs NETGENPlugin nicht mehr kennt; FreeCADs Plugin
baut Netgens Formobjekte jetzt selbst auf (`OCCGeometry::BuildShapes`, Patch an beiden Seiten) und gibt dem Netz
seine Geometrie mit.

**Enthalten:** Part, PartDesign, Sketcher, Surface, Mesh, MeshPart, Points, Spreadsheet, Measure, Material, TechDraw,
Draft, BIM (ohne IFC), CAM (mit libarea und Simulator), FEM (Netgen + Z88), Assembly (OndselSolver), Import/Export (STEP, IGES, STL, OBJ,
BREP, E57), Start.
**Nicht enthalten:** OpenSCAD, Plot, Addon Manager, IFC (IfcOpenShell), FEM-Löser in Fortran
(CalculiX, Elmer), VTK aus Python (Ergebnis-Filter der FEM).

## Stand und Tests

Gebaut am 29.11.2026 auf x86-64 (4 Kerne), Workbenches in Python und FEM am 1.12.2026. Die Tests ab dem 30.11.
laufen auf dem AROS 64 mit der SMP-Korrektur (Commit 87ebaa4); auf dem älteren System blieb die Oberfläche hängen. Getestet im QRX-OS-One-64-Gast auf der x86-64-Engine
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
- **BIM in der Oberfläche** (`test/run-pawcad.sh /APPS/pawcad/guitest.py 2400`): PawCAD aktiviert die
  BIM-Workbench, legt ein Dokument „Haus“ mit einer Wand (Draft-Linienzug 4×3 m, 200 mm dick, 2,6 m hoch) und
  einem Tisch an, schließt die Startseite und zeigt das Modell isometrisch in der 3D-Ansicht (Coin über die
  GL-Tür, Navigationswürfel; `docs/armithlon/screenshots/pawcad-gui-bim-2026-12-01.png`):

  ```
  GUITEST: workbench BIMWorkbench
  GUITEST: wall volume 7.28 m3, objects 3
  GUITEST-OK
  ```

  Dafür nötig waren: der pthread-Fehler unter SMP (Befund 8), Coins Abfrage des aktuellen GL-Kontexts (Befund 10)
  und BIM ohne Addon-Manager und IfcOpenShell (`ifc_openshell.py`, `ifc_observer.py`).
- **Assembly** (`FreeCAD -c test/asmtest.py`): FreeCADs eigene Kerntests der Workbench (6 von 6, darunter das Lösen
  einer Baugruppe) und ein Fest-Gelenk zwischen zwei Quadern, gelöst von OndselSolver:

  ```
  ASMTEST: core tests 6 run, 0 failures, 0 errors
  ASMTEST: solved in 0.4 s, corner distance 0.000000 mm, rotations equal True
  ASMTEST: time 74.7 s
  ASMTEST-OK
  ```

  OndselSolver kommt aus Ubuntus eigenem Quellpaket (`ondselsolver_0~2024.11.27`, Debians FreeCAD-Archiv enthält
  das Git-Submodul nicht) und wird statisch gebaut (`pkgs/ondselsolver.sh`). `Preferences.py` der Workbench lädt
  `FreeCADGui` erst für die Einstellungsseite, sonst ließe sich die Workbench im Konsolenmodus nicht laden.
- **Workbenches in Python** (`FreeCAD -c test/wbtest.py`): PySide6, Draft, BIM, CAM und MeshPart laden und
  rechnen; `WBTEST-OK`.
- **NumPy** (`test/nptest.py`): Summe, Skalarprodukt, `linalg.det`, FFT und Zufallszahlen wie auf dem Host;
  `NPTEST-OK` nach 25 s.
- **FEM** (`FreeCAD -c test/pawfemtest.py`): Kragbalken aus Stahl 200×20×20 mm, eingespannt, 1000 N am Ende:

  ```
  mesh: 865 nodes, 361 volumes (Netgen 107.4 s)
  subprocess z88r: return code 0, 23 bytes of output
  results: 1 (Z88 31.1 s)
  max displacement 0.9514 mm (beam theory 0.952 mm)
  time 138.6 s
  FEMTEST-OK
  ```

  Netgen vernetzt im Programm (Tetraeder 2. Ordnung), Z88 läuft als eigener Prozess, die Durchbiegung trifft
  die Balkentheorie F·L³/(3·E·I) auf 0,1 %.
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
8. **AROS-pthread: statisch initialisierte Mutexe auf SMP.** Die Oberfläche hing beim Start in etwa 4 von 5 Läufen,
   beide Kerne in `KrnSpinLock`. Zwei Threads initialisierten denselben `std::mutex` (in Qts `QSemaphore`) gleichzeitig;
   das spätere Freigeben fand ein kaputtes Semaphor, und `ReleaseSemaphore` löste sein Alert aus, während es selbst
   den Spinlock der Semaphore hielt. Behoben in `tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-m68k64.patch` (einmalige
   Initialisierung unter Sperre; `build-pthread.sh`, Programme nur neu linken). Gefunden über einen RAM-Abzug am Ende
   (`QRX_EC64_DUMP`) und die Task-Listen von AROS. Dass `ReleaseSemaphore` sein Alert unter dem gehaltenen Spinlock
   auslöste, ist seit dem 1.12.2026 in exec behoben (das Alert kommt jetzt nach dem Freigeben).
9. **Netgen 6.2.2404 und FreeCADs NETGENPlugin** passen nicht mehr zusammen: Netgen vernetzt über eigene
   Kanten-/Flächenobjekte, die das Plugin nie anlegte (Absturz in `OCCSetLocalMeshSize`), und erwartet die Geometrie
   am Netz (`bad_cast` in `OCCFace::GetBoundary`). Behoben in `patches/netgen` und `patches/freecad`. Gilt auch für
   FreeCAD auf anderen Systemen mit diesem Netgen.
10. **Coin kennt den aktuellen GL-Kontext nur über GLX, WGL, EGL und CGL**: `coin_gl_current_context()` lieferte
    auf AROS immer NULL, die erste 3D-Ansicht brach mit der Assertion „Must have a current GL context“ ab. Das
    AROS-Plattform-Plugin von Qt merkt sich jetzt den Kontext, den es aktuell macht (`qrx_qgl_current`), Coin liest
    ihn über eine schwache Referenz (`patches/coin3`, `qrx/qpa-aros/qarosglcontext.cpp`).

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
