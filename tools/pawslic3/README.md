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
- die fertigen Compiler aus dem Zweig `prebuilt-toolchains`, ausgepackt nach `/opt/qrx-os-one`
  ([docs/armithlon/prebuilt-toolchains.md](../../docs/armithlon/prebuilt-toolchains.md)). `env.sh` erkennt
  diese Anordnung (`ec64-llvm-22.1.2`, `native-m68k64`) selbst. `collect-aros` sucht `ld.lld` unter
  `/opt/qrx-os-one/aros64/tc/bin`; dort reicht ein symbolischer Link auf `ec64-llvm-22.1.2/bin`.
- auf dem Bau-Rechner: cmake, ninja, meson, python3, autoconf, gperf, flex, bison, swig, zstd
  (für das `.deb` der Zertifikate), für das Branding rsvg-convert und Python mit PIL.

```sh
tools/pawslic3/fetch.sh                      # Archive nach upstream/pawslic3 (schon im Repository)
tools/pawslic3/build.sh                      # alles nach /opt/qrx-os-one/pawslic3-root/APPS/pawslic3
tools/pawslic3/package-appstore.sh OUT 1     # OUT/pawslic3-2.9.7-qrx64-1.tar.xz, Größe, SHA-256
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
| Boost 1.88 | Asio ohne Pflicht auf Boost.Context; Asio-Ereignisse auf der Echtzeituhr (kein `pthread_condattr_setclock`); Boost.Process ohne die Statusprüfungen, die AROS' konstante `wait`-Makros nicht erfüllen; kein `posix_fadvise`, kein `O_LARGEFILE`/`mmap64` (64-Bit-`off_t`); Boost.Log nimmt `clock_gettime`; `boost::dll::program_location()` über `qrx_program_path()` |
| oneTBB | AROS als Plattform: Export-Makro, keine dynamisch geladenen Bibliotheken, keine `ucontext`-Tasks, Kernzahl von `qrx_usable_cores()` |
| Mbed TLS | AROS als Unix-artig (`clock_gettime`), Entropie vom Host über `arc4random_buf` |
| GMP | erkennt AROS' `stdio.h` (sonst fehlen die `FILE`-Funktionen) |
| GLEW | Einstiegspunkte über `qgl_GetProcAddress` der GL-Tür, kein GLX |
| NanoSVG | von Debian übernommen: `nsvgRasterizeXY` (nicht-quadratische Skalierung, braucht PrusaSlicer) |
| OpenVDB | Zufall für UUIDs vom Host (libc++ auf AROS hat kein `std::random_device`); Clang-22-Syntax |
| Z3 | kein `pthread_atfork` (AROS hat kein `fork`) |
| wxWidgets | wxWebView ohne Backend auf wxQt; eigenes `vswscanf` unter anderem Namen (AROS deklariert es, hat es aber nicht) |

Dazu eigener Code in `qrx/`:
- `include/`: `IF_NAMESIZE` (`net/if.h`), BSD-Socket-Fehler (`errno.h`), `IPPROTO_ICMPV6` (`netinet/in.h`),
  `CRTSCTS`, `cfmakeraw`, `cfsetspeed`, `tcsendbreak` (`termios.h`), `pause` (`unistd.h`) für Asio und die
  serielle Schnittstelle; `qrx_random_device.hpp`: `std::random_device` aus der Host-Entropie, vor jeder
  C++-Datei von PawSlic3 eingebunden.
- `libc/`: die Umsetzung dieser Funktionen und `swscanf`/`vswscanf`, gelinkt in jedes Programm (`libqrxlibc.a`);
  ein leeres `libdl.a` wie bei musl.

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
