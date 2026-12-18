# PawSlic3 für QRX OS One 64 (m68k64-unknown-aros)

**PawSlic3 © 2026 by Pascal Papara, based on PrusaSlicer.** Ein Fork von PrusaSlicer 2.9.7, dem Slicer
für 3D-Drucker, der auf Slic3r zurückgeht. Er läuft mit Oberfläche als natives Programm für QRX OS One 64
(64-Bit-AROS auf dem 68100EC64, SMP). Die 3D-Ansicht und die G-Code-Vorschau zeichnet die GPU des Hosts
über die GL-Tür des Boards. Dazu gibt es ein Paket für den QRX App Store.

Quellen und Änderungen sind sauber getrennt:

| Ort | Inhalt |
| --- | --- |
| `upstream/pawslic3/` | die unveränderten Quellarchive (PrusaSlicer, wxWidgets, oneTBB, CGAL, OpenVDB, Z3, …) mit `SHA256SUMS`, die Ubuntu-Archive geprüft gegen ihre `.dsc` |
| `tools/pawslic3/sources.list`, `fetch.sh` | welche Archive, woher und wie sie geprüft werden |
| `tools/pawslic3/patches/<paket>/qrx-aros.patch` | die Änderungen an den Upstream-Quellen, je Paket ein Patch (`mkpatch.sh <paket>` schreibt ihn) |
| `tools/pawslic3/qrx/` | eigener Code: Header-Korrekturen (`include`), fehlende libc-Funktionen für AROS 64 (`libc`: `swscanf`, `pause`, `cfmakeraw`, `tcsendbreak`), `std::random_device` |
| `tools/pawslic3/pkgs/<paket>.sh` | die Bauschritte je Paket |
| `tools/pawslic3/build.sh`, `env.sh` | der Bau in Reihenfolge |
| `tools/pawslic3/package-appstore.sh`, `appstore/` | das App-Store-Paket: Startskript, NOTICE, Branding (Logo, Icons, Startbild) |
| `tools/pawslic3/test/` | Tests im EC64-Gast |

## Keine doppelte Arbeit

PawSlic3 setzt auf die vorhandenen Ports auf und baut nichts davon ein zweites Mal neu auf:

- **GIMP-Port** (`tools/gimp`): Compiler-Hüllen, POSIX-Ergänzungen (`qrx_usable_cores()`), iconv/intl,
  Host-Gleitkomma, zlib, bzip2, xz, libpng, libjpeg-turbo, FreeType, expat.
- **PawCAD-Port** (`tools/freecad`): Qt 6.8.3 mit dem AROS-Plattform-Plugin `qpa-aros` (Intuition-Fenster,
  OpenGL über die GL-Tür), die GL-Tür als `libGL.a`, Eigen, Open CASCADE (STEP-Import), Boost-Archiv samt
  PawCADs Boost-Patch, nlohmann/json. `build.sh` ruft für diese Pakete `tools/freecad/build.sh` mit
  PawSlic3s Staging-Baum auf; Archive, Patches und Bauschritte bleiben die von PawCAD.
- **PawHub-Port** (`tools/pawhub`): das Mbed-TLS-Archiv (`upstream/pawhub/mbedtls-3.6.8.tar.xz`);
  `sources.list` verweist darauf (Typ `repo`), es liegt nicht doppelt im Repository.
- **libqrxaroscompat** (`tools/armithlon/rust/compat`): `qrx_program_path()` für `boost::dll::program_location()`,
  `arc4random_buf()` als Entropie für Mbed TLS und OpenVDB.

Neu sind nur die Bibliotheken, die PrusaSlicer zusätzlich braucht: wxWidgets 3.3.4 (Qt-Backend),
oneTBB, CGAL mit GMP/MPFR, OpenVDB mit Imath, NLopt, Qhull, Z3, cereal, GLEW, heatshrink, libbgcode,
NanoSVG, curl und die Wurzelzertifikate.

## Bauen

Voraussetzungen (alles aus diesem Repository):
- die fertigen Compiler aus dem Zweig `prebuilt-toolchains`, ausgepackt nach `/opt/qrx-os-one`, und danach
  `tools/armithlon/rust/compat/build-compat.sh <ec64-llvm-22.1.2> <native-m68k64/AROS/Development>`: das
  `libqrxaroscompat.a` des Archivs ist älter (ohne die IPv6-Korrekturen und `qrx_program_path`)
  ([docs/armithlon/prebuilt-toolchains.md](../../docs/armithlon/prebuilt-toolchains.md)). `env.sh` erkennt
  diese Anordnung (`ec64-llvm-22.1.2`, `native-m68k64`) selbst. `collect-aros` sucht `ld.lld` unter
  `/opt/qrx-os-one/aros64/tc/bin`; dort reicht ein symbolischer Link auf `ec64-llvm-22.1.2/bin`.
- auf dem Bau-Rechner: cmake, ninja, meson, python3, autoconf, gperf, flex, bison, swig, zstd
  (für das `.deb` der Zertifikate), für das Branding rsvg-convert und Python mit PIL.

```sh
tools/pawslic3/fetch.sh                      # Archive nach upstream/pawslic3 (schon im Repository)
tools/pawslic3/build.sh                      # alles nach /opt/qrx-os-one/pawslic3-root/APPS/pawslic3
tools/pawslic3/package-appstore.sh OUT 2     # OUT/pawslic3-2.9.7-qrx64-2.tar.xz, Größe, SHA-256
```

`build.sh -f PAKET` baut ein Paket neu. Name und App-ID stehen in `env.sh` (`PS_APP_NAME`, `PS_APP_ID`).

## Wie die Portierung aufgebaut ist

**Leistung.** Alles mit `-O3`, ohne Frame-Pointer und Stack-Protector, mit der FPU des 68100EC64
(`-mhard-float`, `-ffp-contract=fast`, ohne `errno` für Mathefunktionen). Slicen ist durchweg Gleitkomma
(Clipper, Eigen, CGAL); mit Soft-Float wäre jede Operation ein Aufruf. PrusaSlicer verteilt Schichten,
Perimeter, Infill und Stützen mit oneTBB auf alle Kerne. TBB fragt dafür `qrx_usable_cores()` des
GIMP-Ports, nicht `sysconf`. `tbbmalloc` (der Allokator von Clipper) läuft auf `malloc`, weil AROS kein
`mmap` hat. 3D-Szene und Vorschau rendert die GPU des Hosts.

**wxWidgets 3.3.4 mit Qt-Backend (wxQt)** auf PawCADs Qt 6.8.3: Jedes wxWidgets-Fenster ist ein Qt-Widget.
Qt malt es in ein Intuition-Fenster. `wxGLCanvas` ist ein `QOpenGLWidget` auf der GL-Tür. Damit braucht es
kein eigenes wxWidgets-Backend für AROS. wxWebView ist gebaut, hat unter Qt aber kein Backend.
PrusaSlicer meldet dann selbst, dass keine Webansicht möglich ist.

**PrusaSlicer**: CMake kennt `AROS` neben Linux/GTK (kein GTK, kein WebKit, kein D-Bus, kein X11).
Gelinkt werden die CMake-Ziele von Qt, damit Qts statische Plugins (`qpa-aros`) mitkommen.
`WebViewPlatformUtilsAROS.cpp` ersetzt die WebKit-Teile. Name und App-Schlüssel setzt `pkgs/slic3r-prusa.sh`
aus `env.sh`. Das Einstellungsverzeichnis heißt deshalb `SYS:Home/.config/PawSlic3`.

### Änderungen an den Quellen (je Paket ein Patch)

| Paket | Änderung |
| --- | --- |
| PrusaSlicer | **von Debian übernommen** (`patches/slic3r-prusa/0N-debian-*.patch`, unverändert): CGAL 6, Asio-API ab Boost 1.87, Boost.Process-Include, Boost.System, OCCT 7.8 (STEP-Bibliotheken), fehlender OCCT-Include, imgui-Absturz mit wxWidgets ≥ 3.2 |
| PrusaSlicer | **eigene Änderungen** (`qrx-aros.patch`): CMake für AROS/wxQt (Qt-Ziele, kein GTK/WebKit/D-Bus/X11, statisches Qhull, kein `BOOST_LOG_DYN_LINK`, Cross-Build ohne Kodierungsprüfung und `hintsToPot`); STEP-Wrapper fest gelinkt statt `dlopen`; hidapi ohne Geräte; Plattform „AROS“; Einstellungen unter `$XDG_CONFIG_HOME`; nur „C“-Locale; SHA-256 aus Mbed TLS statt OpenSSL; kein WLAN-Scan, keine Wechseldatenträger-Suche, keine Nachbearbeitungsskripte und kein Öffnen in anderen Programmen (kein `fork`); avrdude ohne Modemleitungen; Instanzprüfung ohne D-Bus; Clang-22-/libc++-Feinheiten (Eigen-Ausdrücke in `Line.hpp`, Mehrdeutigkeiten) |
| Boost 1.88 | Boost.Filesystem: `unique_path` mit `arc4random_buf`, Verzeichnisse über `opendir`/`readdir` (AROS hat `fdopendir` nur als Stub); Asio ohne Pflicht auf Boost.Context; Asio-Ereignisse auf der Echtzeituhr (kein `pthread_condattr_setclock`); Boost.Process ohne die Statusprüfungen, die AROS' konstante `wait`-Makros nicht erfüllen; kein `posix_fadvise`, kein `O_LARGEFILE`/`mmap64` (64-Bit-`off_t`); Boost.Log nimmt `clock_gettime`; `boost::dll::program_location()` über `qrx_program_path()` |
| oneTBB | AROS als Plattform: Export-Makro, keine dynamisch geladenen Bibliotheken, keine `ucontext`-Tasks, Kernzahl von `qrx_usable_cores()` |
| Mbed TLS | AROS als Unix-artig (`clock_gettime`), Entropie vom Host über `arc4random_buf` |
| GMP | erkennt AROS' `stdio.h` (sonst fehlen die `FILE`-Funktionen) |
| GLEW | Einstiegspunkte über `qrx_gl_proc_address` (der GL-Kontext des Programms, also die GL-Tür mit OpenGL 2.1), kein GLX |
| NanoSVG | von Debian übernommen: `nsvgRasterizeXY` (nicht-quadratische Skalierung, braucht PrusaSlicer) |
| OpenVDB | Zufall für UUIDs vom Host (libc++ auf AROS hat kein `std::random_device`); Clang-22-Syntax |
| Z3 | kein `pthread_atfork` (AROS hat kein `fork`) |
| wxWidgets | wxWebView ohne Backend auf wxQt; wxQt merkt sich Farben noch nicht erzeugter Fenster, statt ein `nullptr`-QWidget zu benutzen (ein Fehler von wxQt); eigenes `vswscanf` unter anderem Namen (AROS deklariert es, hat es aber nicht); NanoSVG aus dem Staging-Baum statt der eingebauten Kopie |

Dazu eigener Code in `qrx/`:
- `include/`: `IF_NAMESIZE` (`net/if.h`), BSD-Socket-Fehler (`errno.h`), `IPPROTO_ICMPV6` (`netinet/in.h`),
  `CRTSCTS`, `cfmakeraw`, `cfsetspeed`, `tcsendbreak` (`termios.h`), `pause` (`unistd.h`) für Asio und die
  serielle Schnittstelle; `qrx_random_device.hpp`: `std::random_device` aus der Host-Entropie, vor jeder
  C++-Datei von PawSlic3 eingebunden.
- `libc/`: die Umsetzung dieser Funktionen und `swscanf`/`vswscanf`, gelinkt in jedes Programm (`libqrxlibc.a`);
  ein leeres `libdl.a` wie bei musl.

Weitere Änderungen außerhalb der Bibliotheken: Qts JPEG-Plugin wird nicht gelinkt (sein libjpeg stößt sich
statisch mit libjpeg-turbo, wxQt liest JPEGs dann mit wxWidgets' Handler); GLEW holt seine Funktionen über den
aktuellen Qt-GL-Kontext (`GLProcAddressAROS.cpp`), damit es die OpenGL-2.1-Sicht der Tür bekommt; gelinkt wird
wie `soffice.bin` mit zusammengeführten Abschnitten (8 statt 42.505 Segmente).

## Stand und Tests (Rev 1: 30.11.2026, 2 Kerne, 2048 MB; Rev 2: 16.12.2026, 2 Kerne, 4096 MB)

**Revision 2 (16.12.2026)**, gebaut mit `prebuilt-toolchains` 5684e57: LLVM mit den m68k64-Korrekturen 10ccb6b
(Divisionen bleiben hinter ihrer Prüfung) und c806671 (Tail-Calls mit kleinen Structs), AROS 64 mit SMP-Fix,
`libpthread.a` mit einmal initialisierten statischen Mutexen, RAM über 2 GB. Kompletter Neubau aller Pakete in
rund einer Stunde (4 Kerne). Getestet mit der Engine dieses Stands (schnellerer x86-64-JIT):
- `test/run-qrxos64.sh` im vorgebauten Gesamtsystem `qrxos64` (System64 mit QRXDesktop und eigener
  Startup-Sequence, 2 Kerne, **4 GB**, „High memory“ erkannt): Hauptfenster nach 30 s, Hase auf dem Bett nach 60 s.
- `test/slice.sh` (3DBenchy, 2 Kerne): **11 min 54 s** Gast-Zeit statt 17 min 23 s, G-Code gleich wie mit Rev 1
  (1 h 29 min 33 s Druckzeit, 4.142,61 mm Filament, 122.791 Zeilen).
- collect-aros dieser Toolchain ruft `ld.lld` und die LLVM-Werkzeuge aus `/opt/qrx-build/work/tc/bin` auf; `env.sh`
  liest den Pfad aus collect-aros und legt dort bei Bedarf einen Link auf `ec64-llvm-22.1.2/bin` an.


| Test | Ergebnis |
| --- | --- |
| `test/slice.sh`: 3DBenchy über die Kommandozeile zu G-Code | **läuft**: 3 MB G-Code, 122.791 Zeilen, geschätzte Druckzeit 1 h 29 min, 4,14 m Filament; **17 min 23 s** im Gast auf 2 Kernen |
| `PawSlic3 --help` | vollständige Hilfe, Name PawSlic3 |
| Oberfläche (`test/run-pawslic3.sh`) | Startbild mit PawSlic3-Logo, Hauptfenster, Einstellungsdialog, OpenGL über die GL-Tür (2.1), Konfigurationsassistent öffnet sich |
| Konfigurationsassistent ohne Download (`PAWSLIC3_SETUP_DOWNLOAD 0`) | **läuft**: mitgelieferte Profile geladen, Willkommensseite mit PawSlic3-Logo nach gut 3 min, nach 15 min weiter bedienbereit, kein Hänger, kein Absturz (AROS 64 mit SMP-Fix, siehe unten) |
| Konfigurationsassistent mit Download (`PAWSLIC3_SETUP_DOWNLOAD 1`, HTTPS über den Proxy der Sandbox) | **läuft**: Liste der Profilquellen (`ArchiveRepositoryManifest.json`) und 35 Herstellerindizes von `preset-repo-api.prusa3d.com` geladen, Assistent nach gut 2 min, nach 20 min weiter bedienbereit. Ein erster Lauf blieb vor dem Assistenten stehen (15 min ohne Fenster, Gast fast untätig, vermutlich eine hängende Verbindung); noch nicht nachgestellt |
| Rückfrage „Profile herunterladen?“ | Dialog erscheint und zeichnet richtig; Antworten über Tasten in der Testumgebung nicht möglich (`--events` bringt input.device der Engine zu Fall), daher die Umgebungsvariable |
| Auf dem QRXDesktop mit Modell (`test/run-desktop.sh`, vorbereitetes Profil ohne Assistent, `bunny.stl` aus den Ressourcen) | **läuft**: Startbild nach 30 s, Hauptfenster mit dem Modell auf dem Druckbett nach **60 s** (Gast-Zeit ab Systemstart), 3D-Ansicht mit Werkzeugen und Gizmos; Screenshot `docs/armithlon/screenshots/pawslic3-desktop-stl.png` |
| Bedienung per Maus und Tastatur, Slicen aus der Oberfläche | **noch nicht getestet** (Eingaben lassen sich in der Testumgebung nicht einspielen) |

Gefunden und behoben auf dem Weg (je mit Rückverfolgung im Gast, `test/symbolize.py`):
statischer Initialisierer mit IPv6-Adresse (Parserfehler in `libqrxaroscompat`, jetzt behoben, siehe
`tools/armithlon/rust/README.md`, IPv6), Qts JPEG-Plugin gegen libjpeg-turbo (kaputter `longjmp`),
`unique_path` und `directory_iterator` von Boost.Filesystem, Farben noch nicht erzeugter wxQt-Fenster,
GLEW mit der Host-GL-Version statt der der Tür.

![PawSlic3 auf dem QRXDesktop](../../docs/armithlon/screenshots/pawslic3-desktop-stl.png)

Gefunden und behoben beim Test auf dem QRXDesktop:
- `Start` gab `{FILES}` wörtlich weiter (`.bra {`/`.ket }` fehlten; `Execute` ersetzt sonst nur `<…>`), PawSlic3
  bekam die „Datei“ `{FILES}` und beendete sich. Dieselbe Vorlage steckt in den `Start`-Skripten von PawCAD
  (`tools/freecad`) und PawCast (`tools/obs`).
- Kein Dialog „Send system info“: PawSlic3 schickt keine Systemdaten an Prusa Research.
- wxQt: `Maximize()` eines versteckten Fensters zeigte es an (das leere Fenster „Settings“ lag über dem
  Hauptfenster); jetzt wird nur der Zustand gemerkt, wie bei wxGTK. Beschriftungen mit `wxBG_STYLE_PAINT` waren
  schwarz (`WA_OpaquePaintEvent` auf einem `QLabel`).
- wxQt: Die 3D-Ansicht blieb weiß. PrusaSlicer zeichnet außerhalb des Paint-Ereignisses und ruft dann
  `SwapBuffers()` auf, das in wxQt nichts tat; ein `QOpenGLWidget` zeigt seinen (Multisample-)Framebuffer aber erst
  nach einem eigenen Paint. `SwapBuffers()` fordert jetzt einen Paint an, der nur zusammensetzt.
- Langsam war vor allem das: Mit diesen Fehlern dauerte es 10 bis 25 min bis zu einem (falschen) Bild, ohne sie
  steht das Modell nach einer Minute. Diagnose mit `qrx_ec64_run --profile` und `tools/armithlon/ec64prof.py`
  (`Set QRX_PROFILE_ANCHOR 1` gibt dafür die Ladeadresse aus) und `QRX_QPA_DEBUG=1`.
- 3DBenchy (11 MB STL, 225.000 Dreiecke) lud in einem Lauf vor diesen Korrekturen nach 25 min noch; mit ihnen
  nicht erneut gemessen.

**SMP-Kernelfehler von AROS 64.** Mit dem AROS aus `prebuilt-toolchains` (4fab819) und 2 Kernen hing der Gast im
Assistenten („ObtainSemaphore/ReleaseSemaphore called in supervisor mode!!!“ für `slic3r_main`), oder die Engine
stürzte nach etwa 3 min ab (Sprung auf Adresse 0 aus JIT-Code eines Kern-Threads, Core-Dump ausgewertet). Ursache
ist der Kernelfehler, den die PawCast-Session behoben hat (87ebaa4, `tools/armithlon/aros-qrx/README.md`, „SMP:
per-core data in one instruction“): veraltete Kopie von A8 für die Daten pro Kern. Mit `core.elf` und
`timer.device` aus dem gepatchten AROS (nur diese beiden Module neu gebaut, `build-linux.sh` bis `kernel-timer`)
liefen alle vier Läufe (2× ohne Download, je mit und ohne JIT-Verkettung, 2× mit Download) 15 bis 20 min ohne
Absturz; nur der erste Lauf mit Download kam nicht bis zum Assistenten (siehe Tabelle). Für QRX OS One 64 heißt das: Das AROS-Archiv in `prebuilt-toolchains` muss neu gebaut
werden, sonst ist PawSlic3 (wie jedes Programm mit vielen Threads) auf 2 und mehr Kernen instabil.

Offen: Die Meldung „Bundled workflows file is missing“ (`resources/workflows/workflows.json`, nur für
SLA-Harzdrucker). Datei, JSON-Parser, Versionsprüfung und Ressourcenpfad funktionieren im Gast einzeln
(Testprogramme), der Grund im Programm ist noch nicht gefunden.

Grenzen der Testumgebung: Bis Rev 1 startete das System mit mehr als 2048 MB Gast-RAM nicht; das AROS 64 von Rev 2 nutzt RAM über 2 GB (cb8ca7a). Das Programm
ist 345 MB groß (`.text` 158 MB, `-O3` mit CGAL, Boost, Qt, wxWidgets) und lädt über den Host-Ordner in
wenigen Minuten. Kleiner würde es mit `-Os` für die Oberfläche (Qt, wxWidgets, GUI) bei `-O3` für den Slicer.

### Einrichtung ohne und mit Internet

Beim ersten Start öffnet sich der Konfigurationsassistent. PawSlic3 fragt vorher, ob es die aktuellen Profile
und Profilquellen herunterladen soll (Patch, `PresetUpdaterWrapper.cpp`). **Nein** nimmt PrusaSlicers eigenen
Offline-Weg: Der Assistent arbeitet mit den mitgelieferten Profilen (`resources/profiles`, 104 Hersteller),
sofort und ohne Fehlermeldung (vorher fünf Versuche ins Leere, dann eine Fehlermeldung). Herunterladen lässt sich
später über den Assistenten. Ohne Rückfrage: `Set PAWSLIC3_SETUP_DOWNLOAD 1` (herunterladen) oder `0`
(mitgelieferte Profile), z. B. für vorbereitete Systeme oder Tests.

Dazu Debians Voreinstellungen (`09-debian-…`): keine automatische Profilaktualisierung und keine
Versionsprüfung beim Start; die würde neue PrusaSlicer-Versionen melden, die für PawSlic3 nicht gelten.

TLS: libcurl liest die Wurzelzertifikate aus dem Pfad, mit dem es gebaut ist
(`APPS:pawslic3/share/ca-certificates/cacert.pem`), nicht aus `CURL_CA_BUNDLE`. Im Gast geprüft: HTTPS zu
`preset-repo-api.prusa3d.com` mit Mbed TLS, HTTP 200. Tests hinter einem HTTPS-Proxy (z. B. der Bau-Sandbox):
`QRX_USE_HOST_PROXY=1 test/run-pawslic3.sh …` setzt `https_proxy` im Gast und nimmt die CA des Proxys in eine
Kopie des Zertifikatsbündels.

### Diagnose im Gast

- `test/symbolize.py LOG SECTIONS SYMBOLS`: ordnet Adressen aus SegRuns Bericht (`tools/pawoffice/tests/segrun.c`)
  und `bt N: 0x…`-Zeilen Funktionen zu (`llvm-readelf -S -W` / `-s -W` des ungestrippten Programms).
- Uncaught exceptions: ein Objekt mit `std::set_terminate`, das per `_Unwind_Backtrace` die Rücksprungadressen
  ausgibt, nur dazugelinkt (nicht im Paket).

## Name und Marke

**Ist die Umbenennung rechtlich notwendig? Für PrusaSlicer: ja, praktisch schon.** Die Lizenz (AGPL-3.0)
erlaubt Fork und Weitergabe, gibt aber kein Recht an Namen und Logos. „Prusa“, „Original Prusa“ und das
PrusaSlicer-Logo sind Marken von Prusa Research a.s. Ein inoffizieller Port mit dem Originalnamen würde den
Eindruck eines Produkts von Prusa erwecken. Ein eigener Name ist deshalb der sichere Weg, so wie bei PawCAD
(FreeCAD), KittyPlay (VLC) oder ThunderCat (Firefox).

- PawSlic3 benutzt weder den Namen PrusaSlicer als Programmnamen noch das Prusa-Logo: `appstore/branding`
  hat ein eigenes Logo und Startbild. `package-appstore.sh` legt sie unter Prusas Dateinamen über die
  Originale, damit der Code unverändert bleibt.
- Erlaubt und nötig bleibt die Herkunftsangabe („based on PrusaSlicer“, NOTICE). Die AGPL verlangt sie
  zusammen mit dem Hinweis auf die Änderungen und dem vollständigen Quelltext. Beides liegt in diesem
  Repository.
- Druckernamen in den mitgelieferten Profilen (z. B. „Original Prusa MK4“) beschreiben nur, wofür ein
  Profil gilt. Das ist eine zulässige beschreibende Nennung.
- „Slic3r“ (Alessandro Ranellucci) ist nach meinem Wissen keine eingetragene Marke. Das ist aber keine
  Rechtsberatung. Vor der Veröffentlichung „PawSlic3“ in TMview und der WIPO Global Brand Database prüfen.

## USB: muss ARMithlon USB-Geräte 1:1 an den Gast durchreichen?

**Für PawSlic3 nicht.** Das Board des 68100EC64 hat heute keinen USB-Dienst (Dienste: Netz, OpenGL 2.1/3.3,
Host-Ordner, Nutzer; `docs/armithlon/68100ec64.md`). PrusaSlicer braucht USB nur für Randfunktionen:

| Funktion | Weg ohne USB im Gast |
| --- | --- |
| Drucken über das Netz (OctoPrint, PrusaLink, Prusa Connect, Duet, Repetier, MKS, FlashAir) | Netzwerkdienst des Boards: geht schon |
| G-Code auf SD-Karte/USB-Stick | den Stick am Host einhängen und als Host-Ordner (hostfs) in den Gast geben |
| Firmware flashen (avrdude, serielle Schnittstelle) | nicht im Port; besser am Host |
| 3Dconnexion-Maus (hidapi) | nicht im Port |

Eine echte 1:1-Durchreichung hieße: einen USB-Host-Controller (xHCI) im Board nachbilden und einen
USB-Stack in AROS 64 bringen (vom AROS-Stack Poseidon hat das SDK von QRX OS One 64 nur die Header, keine Bibliothek und keine Treiber). Das wäre viel Aufwand für wenig
Nutzen. Kleiner und gezielter wäre ein Board-Dienst „serielle Schnittstelle“: ein Gerät wie
`/dev/ttyACM0` am Host, im Gast als `serial.device`-Einheit. Damit gingen auch Drucken über USB mit
Pronterface-artigen Programmen und das Flashen von Firmware. Das ist eine eigene Aufgabe für ARMithlon.

## Lizenzen

PrusaSlicer/Slic3r: AGPL-3.0-or-later; damit steht auch PawSlic3 unter der AGPL-3.0. wxWidgets: wxWindows
Library Licence 3.1; Qt: LGPL-3.0 (statisch gelinkt; Quelltext und alles zum Neulinken liegen hier);
Open CASCADE: LGPL-2.1 mit OCCT-Exception; Boost: BSL-1.0; oneTBB, Mbed TLS: Apache-2.0; CGAL: GPL-3.0/LGPL-3.0;
GMP, MPFR: LGPL-3.0; OpenVDB, Eigen: MPL-2.0; Imath, cereal, GLEW: BSD; NLopt: MIT/LGPL; Z3: MIT; Qhull:
eigene Lizenz; curl: curl-Lizenz; heatshrink: ISC; libbgcode: AGPL-3.0. Das Paket enthält die Lizenztexte
(`LICENSES/`).
