# PawOffice 26.8.3.1 für QRX OS One 64 (m68k64-unknown-aros) – basiert auf LibreOffice

PawOffice ist LibreOffice 26.8.3.1 (Writer, Calc, Impress, Draw, Math), nativ portiert auf das 64-Bit-AROS des
68100EC64, mit eigener Oberfläche im Intuition-Fenster und Paket für den QRX App Store. Es trägt einen eigenen Namen,
weil „LibreOffice“ eine Marke der The Document Foundation ist (siehe [Name](#name)); Quelltext und Lizenz (MPL-2.0)
sind die von LibreOffice.

Installiert als `APPS:pawoffice`, App-Store-Archiv `pawoffice-26.8.3.1-qrx64-<rev>.tar.xz`. Die Dateien innerhalb
behalten die Namen von LibreOffice (`program/soffice.bin`, `share/…`). Stand und Fahrplan: [Stand](#stand-2026-12-01) unten.

![PawOffice Writer auf QRXDesktop](../../docs/screenshots/pawoffice-writer-qrxdesktop.png)

*PawOffice Writer auf QRXDesktop (QRX OS One 64, EC64-Referenzmaschine, 2 Kerne, 2 GB): ein Brief als Flat-ODT
(`tests/Willkommen.fodt`) mit deutscher Oberfläche, aufgenommen mit `tests/run-desktop.sh` am 2026-12-01.*

## Aufbau

Quellen und Anpassungen sind getrennt:

| Ort | Inhalt |
| --- | --- |
| `upstream/libreoffice/` | unveränderte Original-Archive (LibreOffice, 58 Fremdarchive, ICU, Boost, DejaVu) und der deutsche Teil der Übersetzungen, geprüft gegen Ubuntus `.dsc`, TDFs Signatur und LibreOffices `download.lst`, siehe dortiges README |
| `tools/pawoffice/patches/libreoffice-26.8.3.1-aros64.patch` | **alle** Änderungen an LibreOffice als ein Patch (erzeugt mit `mkpatch.sh`) |
| `tools/pawoffice/runtimes/` | Patch für libc++: `std::random_device` auf AROS |
| `tools/pawoffice/*.sh` | Bauskripte |
| `tools/pawoffice/branding/` | eigene Bilder: Logo, Info-Dialog, Startbild (SVG, PNG daraus), App-Store-Symbol |
| `tools/pawoffice/tests/` | Tests im Gast (`run-headless.sh`, `run-desktop.sh`, `Willkommen.fodt`) und Proben |

Wiederverwendet, nicht kopiert:

- **GIMP-Port** (`tools/gimp`, Zweig `claude/lucid-meitner-pnt4at`): die Cross-Wrapper `m68k64-aros-cc/-c++`
  (Sysroot, POSIX-Overlay, `-shared` → `ld -r`, `nixmain.o`), die POSIX-Schicht `qrx-posix` (u. a. `dlopen`/`dlsym`
  über die Tabelle `qrx_static_symbols`, `mmap`-Ersatz), iconv/intl und die Rezepte für zlib, bzip2, xz, libpng,
  libjpeg-turbo, libtiff, libwebp, lcms2, expat, freetype, fontconfig, pixman, cairo, glib, libxml2, harfbuzz.
  `build-deps.sh` ruft `tools/gimp/build.sh` mit dem Präfix `/APPS/pawoffice` auf.
- **libc++ mit Lokalisierung** aus demselben Zweig (`build-runtimes-loc.sh`); `build-cxxrt.sh` schaltet in dessen
  CMake-Baum nur `random_device` dazu.
- **Toolchain** aus dem Zweig `prebuilt-toolchains` (m68k64-clang 22.1.2, AROS-64-SDK, collect-aros),
  `libqrxaroscompat` aus `tools/armithlon/rust/compat` (Prozesse, Pipes, poll, Sockets, Entropie).
- Vorbilder im LibreOffice-Quelltext: der statische Bau von iOS/Android/Emscripten, das Android-VCL-Plugin
  (svp-Backend), die aarch64-UNO-Brücke (libc++abi-Behandlung), der Damage-Handler des GTK3-Plugins.

## Bauen

```sh
# einmal: Toolchain (docs/armithlon/prebuilt-toolchains.md), dann
export GIMP_TOOLS=<Checkout mit tools/gimp>/tools/gimp
tools/armithlon/rust/compat/build-compat.sh /opt/qrx-os-one/ec64-llvm-22.1.2 /opt/qrx-os-one/native-m68k64/AROS/Development
tools/pawoffice/build-cxxrt.sh /opt/qrx-os-one/src/llvm-project-22.1.2.src   # mit llvm-22.1.2-core.patch
tools/pawoffice/build-deps.sh        # die mit GIMP geteilten Bibliotheken
tools/pawoffice/prepare.sh           # prüfen, auspacken, patchen
tools/pawoffice/configure.sh         # autogen.input.aros64
tools/pawoffice/build.sh             # Linux-Werkzeuge, dann alles für m68k64, RTTI-Tabelle, soffice.bin
tools/pawoffice/package-appstore.sh OUT 1
```

Deutsche Oberfläche: `autogen.input.aros64` baut `--with-lang=de` (dazu immer en-US). Die Übersetzungen liegen als
Auszug in `upstream/libreoffice/libreoffice-translations-de-26.8.3.1.tar.xz`; `make-translations-de.sh` macht ihn
reproduzierbar aus Ubuntus vollem Übersetzungsarchiv (geprüft gegen die `.dsc`), `prepare.sh` legt ihn dorthin, wo
`make` das Übersetzungsarchiv erwartet (`src/libreoffice-translations-26.8.3.1`, Link `translations`). Das Start-Skript
setzt `LANG=de_DE.UTF-8`, wenn `ENV:LANG` fehlt (`SetEnv LANG en_US.UTF-8` gibt die englische Oberfläche).
Eigene Bilder (Logo, Info-Dialog, Startbild, App-Store-Symbol) in `branding/`, über `--with-branding` (`configure.sh`).

Hostpakete (Ubuntu 24.04): `meson` ≥ 1.4 (pip), `gperf flex bison xsltproc gawk nasm zip unzip libxml2-utils
gettext libglib2.0-dev-bin libcairo2-dev fontforge python3-fontforge`.

**Umgebung seit 2026-12-01:** AROS 64 aus `prebuilt-toolchains` f5fa148 (SMP-Korrekturen, lange Namen,
HostFS), die GIMP-Werkzeuge dieses Zweigs (`tools/gimp`, ihre POSIX-Schicht liegt jetzt in `libqrxaroscompat`) mit
der Hardware-FPU (`-mhard-float`), der Compiler dieses Zweigs; darauf neu gebaut: `libqrxaroscompat`, Builtins,
libc++, die 21 Bibliotheken (Präfix `/APPS/pawoffice`) und PawOffice. Gegenüber dem Bau davor brauchte es nur
`-lunwind` beim Linken, schwache Stack-Schutz-Symbole und eine `syslog.h`-Überlagerung (das SDK deklariert `syslog`
ohne `extern "C"`).

**Umgebung des Baus vom 2026-11-29** (abgelöst): der Compiler aus `tools/armithlon/ec64-llvm` dieses Zweigs
(`llvm-22.1.2-core.patch` und `llvm-22.1.2-m68k64.patch`, Stand `10ccb6b`, inkrementell im vorhandenen LLVM-Baum
gebaut und nach `ec64-llvm-22.1.2/bin` kopiert), damit neu gebaut: compiler-rt-Builtins, libc++, die 21 Bibliotheken
und LibreOffice selbst. Noch ohne den Rest der Umgebung dieses Zweigs: AROS 64 und sein SDK vom 2026-11-24
(`native-m68k64`), Gleitkomma in Software (kein `-mhard-float`), die GIMP-Werkzeuge im Stand vor GLib 2.88. Die libc++
kommt deshalb aus dem älteren Quellbaum (`/opt/qrx-os-one/src/…`): die libc++-Header dieses Zweigs passen erst zum
AROS 64 dieses Zweigs (`using ::FILE` in `cstdio` und `cwchar`). Nächster Schritt ist der Umstieg auf die ganze Umgebung
(`tools/gimp/env.sh`: `QRX_AROS64`, `QRX_LLVM` mit FPU, `QRX_FPU_FLAGS`).

Die Symlinks im Archiv `m68k64-llvm-22.1.2-cxxrt` zeigen auf `ec64-llvm-22.1.2/…` (Packfehler); nach dem Auspacken
`ln -sfn clang-22 bin/clang` usw. `collect-aros` ruft `/opt/qrx-os-one/aros64/tc/bin/ld.lld`, dieser Pfad muss auf
`ec64-llvm-22.1.2/bin` zeigen.

## Was der Patch ändert

**Bausystem**
- `configure.ac`, `config.sub`: Betriebssystem `aros*` (`OS=AROS`), CPU `m68k64` (`CPUNAME=M68K64`), statisch wie
  iOS/Emscripten (`--disable-dynamic-loading`), VCL-Plugin `aros`, xmlsec nur mit NSS/OpenSSL.
- `solenv/gbuild/platform/AROS_M68K64_GCC.mk`: `-O2`, `__BSD_VISIBLE`, Boost-Threads, die Fremdbibliotheken
  bekommen `--host=m68k-unknown-aros` (ihre `config.sub` kennen `m68k64` nicht, die Größen kommen aus Compile-Tests).
- Bibliotheken, die es ohne Datenbank/Kryptographie/curl nicht gibt, werden nicht verlangt (`Repository.mk`,
  `uui`, `xmlsecurity`); `oosplash` und `osl_process_child` entfallen.
- Boost 1.90 statt 1.91 (`download.lst`), ICU-Daten ohne das Windows-Zip.

**Fremdbibliotheken** (je ein Patch in `external/<lib>/…aros…`): Boost (keine `pthread_condattr_setclock`, kein
`posix_fadvise`, keine `*at`-Funktionen), ICU (Make-Fragment, double-conversion, `tzname`/`timezone`, Daten als
C-Code statt ELF-Objekt, weil `genccode` keine Big-Endian-Objekte vom x86-Host schreibt), epoxy (kein GLX/EGL),
liborcus (Datei lesen statt `mmap`), argon2 (nur statisch).

**Big Endian im Cross-Bau** (der Host ist x86-64, das Ziel m68k64): Werkzeuge, die auf dem Host Binärdaten für
das Ziel schreiben, schreiben die Byte-Reihenfolge des Hosts. ICU lehnte die Umbruchdaten deshalb ab
(`U_INVALID_FORMAT_ERROR`), jeder Wort- und Zeilenumbruch scheiterte, und Writer lud kein Dokument mit Text in einer
Sprache: der Import lief, das Dokument blieb leer, die PDF-Ausgabe scheiterte mit `0xc10`, im Fenster schloss sich das
Dokument wieder. Behoben: `i18npool/CustomTarget_breakiterator.mk` dreht die Regeln von `genbrk` mit `icupkg -tb` um,
und `pkg_gencmn` (ICU-Patch) schreibt in die Inhaltstabelle der gemeinsamen Daten (ICUs eigene und die von
LibreOffice) `U_IS_BIG_ENDIAN` usw. statt der Zahlen des Hosts. Noch offen ist dasselbe für die Sortierregeln von
`gencoll_rule` (Katalanisch, Ungarisch, CJK u. a.; Deutsch braucht sie nicht).

**Ohne `pclose()`** (die C-Bibliothek von AROS hat es nicht, der Aufruf bricht ab): keine Druckerwarteschlangen über
`lpstat`/`lpq` (`printerinfomanager.cxx`), kein `paperconf` (`paper.cxx`, das Papierformat kommt aus dem Gebietsschema).

**sal** (die Systemschicht): `osl/endian.h`, `sal/config.h`, `sal/alloca.h`, `sal/osl/unx/system.hxx`,
`time.cxx` (`tm_gmtoff`), `signal.cxx`.

**UNO-Brücke `bridges/source/cpp_uno/gcc3_aros_m68k64`** (neu). Die ABI wurde am Code des m68k64-clang gemessen:
- jedes Argument in einem 8-Byte-Stackslot, kleinere Werte am hohen Ende (Big Endian), `float` in der unteren Hälfte,
  `double` als 64-Bit-Muster (Soft-Float);
- Ergebnisse in D0 (Zeiger auch in A0); **jede** Struktur, auch 8 Byte große, über einen versteckten Zeiger im ersten
  Slot vor `this`; der Aufgerufene gibt ihn in D0/A0 zurück und entfernt 4 Byte davon vom Stack;
- `call.s`: `qrxM68k64CallVirtual` (Aufruf in C++, `%sp` wird aus A4 wiederhergestellt) und
  `qrxM68k64VtableSlotCall` (Ziel der Vtable-Schnipsel), beide mit CFI für den Unwinder;
- Schnipsel: `move.q #packed,%d0; move.q #ziel,%a1; jmp (%a1)` (Kodierung per `llvm-mc --show-encoding`), das Bit 31
  im gepackten Wert sagt „Struktur-Ergebnis“; danach `CacheClearE`, weil der JIT des EC64 Code einmal übersetzt;
- Ausnahmen über libc++abi wie auf aarch64; die RTTI der UNO-Ausnahmetypen findet `dlsym` in der Tabelle, die
  `mkrttitable.sh` beim Linken erzeugt (schwache Referenzen, ziehen nichts zusätzlich in das Programm).

**VCL-Plugin `vcl/aros`** (neu, Oberfläche):
- das svp-Backend (Cairo zeichnet in ein ARGB32-Bild je Fenster) mit Intuition-Fenstern auf dem Public Screen;
- **nur geänderte Bereiche** gehen auf den Bildschirm: ein Damage-Handler an der Cairo-Fläche sammelt sie, vor dem
  Warten der Hauptschleife geht das umschließende Rechteck mit einem `WritePixelArray` (`RECTFMT_ARGB`, auf
  m68k64 ohne Umrechnung) ins Fenster; Smart-Refresh-Fenster, also kein Neuzeichnen beim Aufdecken;
- ein Eingabe-Task wartet am gemeinsamen IDCMP-Port aller Fenster, fasst Mausbewegungen zusammen und weckt die
  Hauptschleife über die svp-Weckpipe; Tasten über `MapRawKey`, Amiga-Taste = Strg (Amiga+C kopiert), Mausrad;
- Hauptfenster mit Rahmen, Menüs/Popups/Tooltips als randlose Fenster;
- die AROS-Header sind in `qrxaroswin.c` gekapselt (Intuition-Makros wie `SetPointer` kollidieren mit VCL-Namen).

**Geschwindigkeit** (Ziel „maximal performance-optimiert“): `-O2`, Release ohne Assertions und `SAL_LOG`, kein Java,
kein Python, keine Erweiterungen, keine Datenbank, kein Skia/OpenGL, keine Hilfe; alles statisch in einem Programm
(keine Relokation von Bibliotheken beim Start); nur geänderte Pixel werden kopiert; Mausbewegungen werden zusammengefasst.
`--enable-mergelibs` ist bewusst aus: es spart nur dynamische Relokationen, die es hier nicht gibt.

## Stand (2026-12-01)

| Schritt | Stand |
| --- | --- |
| Quellen beschaffen, prüfen (SHA-256, GPG), im Repository | fertig, mit deutschen Übersetzungen |
| Toolchain, libc++ mit Lokalisierung und `random_device`, geteilte Bibliotheken (21) | gebaut, mit Hardware-FPU |
| `configure` für `m68k64-unknown-aros` | läuft durch (`--with-lang=de`, `--with-branding`) |
| Bau für m68k64, `soffice.bin` | **gebaut**: 19 statt 449.066 Abschnitte (`merge-except.ld`, `--force-group-allocation`) |
| UNO-Brücke | ABI-Test im Gast: PASS |
| Umwandeln ohne Fenster (`tests/run-headless.sh`, HostFS) | **läuft**: Text, RTF und Flat-ODT nach PDF und Text, sauberes Beenden |
| **Writer im Fenster auf QRXDesktop** (`tests/run-desktop.sh`) | **läuft**: Dokument geladen und dargestellt, deutsche Oberfläche, nach etwa 90 s ab Systemstart (Bild oben) |
| App-Store-Archiv | `pawoffice-26.8.3.1-qrx64-1.tar.xz` (81,0 MB, installiert 575 MB, SHA-256 `1c6bd6b1…`), im Katalog (`arch m68k64`) mit eigenem Symbol; das Archiv muss noch am Release `appstore-pawoffice-26.8.3.1-1` hängen |

Im Gast gefunden und behoben (2026-11-29 bis 2026-12-01), jeweils mit `tests/segrun.c` (Rückverfolgung bei einem
Absturz), den Debug-Ausgaben in der Ladekette und den Proben in `tests/`:

- Programmpfad von dos.library (`sal/osl/unx/arosexe.c`); `realpath()` von AROS liefert für jeden Unix-Pfad NULL mit
  errno 0: `solenv/gbuild/platform/aros/include/stdlib.h` leitet alle Aufrufe auf `qrx_lo_realpath` um (sonst war jede
  absolute URL ungültig und die Installation galt als kaputt).
- `sysconf(_SC_PAGESIZE)` ist 0 unter AROS: `osl_readLine` teilte durch null (`unistd.h`-Überlagerung, 4096).
- Benutzerprofil in `ENVARC:libreoffice/4` (`XDG_CONFIG_HOME` oder ENVARC:, Heimat `HOME` oder SYS:); keine
  IPC-Pipe (keine Unix-Sockets; der Fehler kam als `BE_PATHINFO_MISSING`); keine Signal-Handler (kein `sigaction`).
- Kein `/dev/urandom` (ein Datenträger DEV: unter AROS): Zufall über `getentropy()`; Temporärverzeichnis `T:` statt
  `/tmp`; `createPath` lief bei einem fehlenden Datenträger in eine Endlosrekursion (Stapelüberlauf).
- Drei Fehler im m68k64-Compiler, behoben in `llvm-22.1.2-m68k64.patch` dieses Zweigs: `subx` nach `cmp` las ein
  veraltetes X-Flag (Test `setcs-carry`), mit Stack-Schutz ging die Zweitkopie des Ergebnisses nach A0 verloren (Test
  `ssp-return`), und ein Tail-Call gab ein kleines Struct-Argument als `int` aus der falschen Slot-Hälfte weiter (Test
  `sibcall-struct`; `SwNodes::InsertNode` reichte so `SysBase` als Index an `BigPtrArray::Insert`).
- FFS kann LibreOffice nicht tragen: Namen bis 64 Zeichen im Benutzerprofil, das AROS 64 vom 2026-11-24 stürzte bei
  Namen über 40 Zeichen im Dateisystem ab (behoben in 21aa2dd). Die Tests laufen auf HostFS.
- `pclose()` fehlt (Abbruch beim Anlegen eines Dokuments): Druckerwarteschlangen und `paperconf` aus.
- Byte-Reihenfolge der ICU-Daten (siehe [Was der Patch ändert](#was-der-patch-ändert)): der Grund, warum kein
  Dokument mit Text lud.
- „Semaphore in an illegal state“ (Alert `0x81000008`) beim Beenden: das statische Initialisieren von Mutex und
  Bedingungsvariable in AROS' `pthread` war nicht atomar (zwei Threads bauten dieselbe Semaphore). Behoben im
  AROS-Patch (`tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-m68k64.patch`, `_pthread_mutex_lazyinit` usw., zugleich in der
  PawCAD-Arbeit gefunden; `libpthread.a` mit `build-pthread.sh`, PawOffice braucht nur einen Relink); der
  frühere „Absturz in `DeInitVCL()`“ war eine Folge von SegRun (die statischen Destruktoren liefen nach `UnLoadSeg`).

Offen:

1. **Lange Dateinamen**: Paket (19 Dateien über 30 Zeichen) und Benutzerprofil (bis 64 Zeichen) brauchen ein
   Dateisystem mit langen Namen (HostFS, SFS oder FFS mit 21aa2dd); der App Store muss PawOffice dorthin installieren.
2. **Speicher**: PawOffice braucht etwa 600 MB; getestet mit 2048 MB Gast-RAM. Seit cb8ca7a nutzt AROS 64 auch RAM
   über 2 GB (zweiter Bereich „High Memory“); mit PawOffice noch nicht geprüft (braucht den neuen Kernel). Offen in
   exec: bei ganz vollem Speicher steht die Maschine statt einer Fehlermeldung (`tools/armithlon/aros-qrx/README.md`,
   „More than 2 GB of RAM“).
3. Sortierregeln aus `gencoll_rule` in Big Endian (siehe oben), Kryptographie (OpenSSL), Druck (kein CUPS: über
   PDF-Export), `shellexec`/`cmdmail` (brauchen `pclose`), die deutsche Rechtschreibprüfung (Wörterbücher).
4. Geschwindigkeit messen; Stack-Schutz aus (`-fno-stack-protector`, kostet Zeit).

## Test der UNO-Brücke im Gast

`tests/run-bridgeabi.sh` baut `tests/bridgeabi.cpp` mit `call.s` und `flush.c` der Brücke und startet es auf der
EC64-Referenzmaschine (`qrxboot`, 2 Kerne, QRX OS One 64 von einer FFS-Platte):

```sh
QRXBOOT=<engine build>/qrxboot tools/pawoffice/tests/run-bridgeabi.sh /tmp/bridgeabi
```

Geprüft wird gegen Code, den der m68k64-clang selbst erzeugt:
- UNO → C++: `qrxM68k64CallVirtual` ruft echte virtuelle Methoden mit Slots, wie `uno2cpp.cxx` sie baut: `long`,
  `double`, `int`, `float`, `signed char`, `short`, `bool` gemischt, eine Struktur als Ergebnis (versteckter Zeiger,
  D0 = dieser Zeiger), `double`/`float`/`int` als Ergebnis, eine C++-Ausnahme aus der Methode durch `call.s`;
- C++ → UNO: übersetzter Code ruft über eine Vtable aus Code-Schnipseln (dieselben Bytes wie `cpp2uno.cxx`, danach
  `CacheClearE`) in `qrxM68k64VtableSlotCall`; die Slots kommen richtig an, Struktur-Ergebnis mit dem 4-Byte-Pop
  (auch mit lokalen Variablen um den Aufruf), Vorzeichenerweiterung, eine C++-Ausnahme aus der Brücke zum Aufrufer.

Ergebnis (2026-11-29): `uno->C++ done, 0 failures`, `C++->uno done, 0 failures`, `PASS: m68k64 bridge ABI`.

Den Emulator dafür baut man aus `upstream/armithlon/2.6/engine` (`-DQRX_ENABLE_MUSASHI=ON`, Musashi über
`tools/fetch-musashi.sh`; auf Linux braucht CMake die Pakete für EGL/OpenGL, SDL2, ALSA, DRM und Vulkan-Header).

## Name

Entschieden (2026-12-01): **PawOffice**, mit dem Hinweis „basiert auf LibreOffice“. Der Name kommt aus `configure`
(`--with-product-name=PawOffice` in `autogen.input.aros64`); Ordner und Archiv aus `PO_NAME`/`PO_PRODUCT` in `env.sh`.

Hintergrund: Das ist eine Markenfrage, keine Lizenzfrage. Die Lizenz (MPL-2.0) erlaubt den Port und die Verbreitung,
solange der Quelltext der geänderten Dateien verfügbar ist; das ist mit `upstream/libreoffice` und dem Patch hier
erfüllt. Den Namen „LibreOffice“ und das Logo hält The Document Foundation (TDF) als Marke. Dieser Port geht weiter als
eine Distribution (neue Plattform, neue UNO-Brücke, neue Oberfläche, fehlende Teile wie Datenbank, Signaturen, Java,
Python); Abwandlungen wie Collabora tragen eigene Namen. Mit einem eigenen Namen und der Herkunftsangabe ist man auf
der sicheren Seite. (Die Markenrichtlinie der TDF war aus der Bauumgebung nicht abrufbar.)

Die Bilder der Marke LibreOffice (Logo, Startbild, Info-Dialog) sind durch eigene ersetzt (`branding/`, Pfote statt
LibreOffice-Logo, mit „basiert auf LibreOffice“), über `--with-branding` in `configure.sh`; das App-Store-Symbol
(`branding/pawoffice-icon.svg`) liegt als `icon_pawoffice.h` in `tools/armithlon/appstore`.
