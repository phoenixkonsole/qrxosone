# PawCast: OBS Studio 32.2.2 für QRX OS One 64 (m68k64-unknown-aros)

**PawCast** ist OBS Studio 32.2.2 mit seiner Qt-Oberfläche als natives Programm für QRX OS One 64 (64-Bit-AROS auf
dem 68100EC64, SMP): Szenen und Quellen, Vorschau, Aufnahme (MP4, MKV, MOV, FLV, MPEG-TS) und Streaming (RTMP/RTMPS),
Bildschirmaufnahme des Workbench-Bildschirms, Filter, Übergänge, Text, Bilder, Medienquellen. Gezeichnet wird mit der
GPU des Hosts über die OpenGL-3.3-Tür des Boards. Dazu ein Paket für den QRX App Store.

Quellen und Änderungen sind sauber getrennt:

| Ort | Inhalt |
| --- | --- |
| `upstream/obs-studio/` | die unveränderten Quellarchive (OBS, x264, mbedTLS, curl, Jansson, SpeexDSP, SIMDe, uthash) mit `SHA256SUMS`, geprüft gegen die `.dsc` des Ubuntu-Archivs |
| `tools/obs/sources.list`, `fetch.sh` | welche Archive, und wie sie geholt und geprüft werden |
| `tools/obs/patches/<paket>/qrx-aros.patch` | die Änderungen an Upstream-Dateien, je Paket ein Patch (`mkpatch.sh <paket>` schreibt ihn) |
| `tools/obs/qrx/obs-studio/` | eigene Dateien, die beim Bau in den OBS-Baum kopiert werden (AROS-Plattform von libobs, GL-Backend, Mithören über das Board, Bildschirmaufnahme `qrx-capture`, Frontend-Plattform, CMake-Modul `cmake/aros`) |
| `tools/obs/qrx/mbedtls/`, `qrx/cmake-shims/` | Konfiguration und Entropie für mbedTLS; CMake-Paket für das nlohmann/json des FreeCAD-Ports |
| `tools/obs/pkgs/<paket>.sh` | die Bauschritte je Paket |
| `tools/obs/build.sh`, `env.sh`, `link-program.sh` | der Bau in Reihenfolge; das Zusammenlinken der Module ins Programm |
| `tools/obs/package-appstore.sh`, `appstore/`, `branding/`, `short-names.txt` | das App-Store-Paket: Startskript, NOTICE, Logo, kurze Dateinamen |
| `tools/obs/tests/run-gui.sh` | Test im EC64-Gast mit Fenster, Bild- und Tonmitschnitt |

## Keine doppelte Arbeit

- Compiler-Hüllen, POSIX-Ergänzungen, iconv/intl, Host-Gleitkomma und die Basisbibliotheken (zlib, bzip2, xz,
  libpng, FreeType, expat) kommen unverändert aus dem GIMP-Port (`tools/gimp`, `upstream/gimp`).
- **Qt 6.8.3** samt Plattform-Plugin `qpa-aros` (Intuition-Fenster, Raster-Engine, Tastatur, Maus), nlohmann/json und
  die GL-2.1-Bibliothek baut `tools/freecad/build.sh` unverändert in PawCasts Staging-Baum (PawCAD-Port).
- **FFmpeg 7.1.1**: das Archiv und der AROS-Patch des KittyPlay-Ports (`upstream/vlc`, `tools/vlc/patches`), hier nur
  anders konfiguriert (Encoder und Muxer für Aufnahme und Streaming, `pkgs/ffmpeg.sh`).
- **OpenGL 3.3**: die Gast-Bibliothek der GL-3.3-Tür (`tools/qrxgl68k/guest/qgl3.c`), wie sie ThunderCats WebRender nutzt.
- Module ins Programm linken: `tools/gimp/qrx/staticmod/mkstaticmod.py` und die Tabelle, die `dlopen`/`dlsym` von
  `libqrxaroscompat` durchsuchen.
- Die DejaVu-Schriften aus `upstream/gimp`, die CA-Zertifikate vom Bau-Rechner.

## Bauen

Voraussetzungen: die fertigen Compiler aus dem Zweig `prebuilt-toolchains` (ab dem Stand vom 29.11.2026: LLVM mit
`-mhard-float`, AROS 64 mit Pthreads, FPU-Sicherung und CAS-Atomics), ausgepackt nach `/opt/qrx-os-one`
([docs/armithlon/prebuilt-toolchains.md](../../docs/armithlon/prebuilt-toolchains.md)); `env.sh` findet sie dort.
Auf dem Bau-Rechner: cmake (≥ 3.28), ninja, meson, python3 mit Pillow, autoconf, automake, libtool, pkg-config,
extra-cmake-modules, rsync, zstd. collect-aros sucht den Linker unter `/opt/qrx-os-one/aros64/tc/bin`:
`ln -s /opt/qrx-os-one/ec64-llvm-22.1.2/bin /opt/qrx-os-one/aros64/tc/bin`.

```sh
tools/obs/fetch.sh                         # Archive nach upstream/obs-studio (schon im Repository)
tools/obs/build.sh                         # alles; Ergebnis $OBS_WORK/build/obs-studio/pawcast
tools/obs/package-appstore.sh OUT 1        # OUT/pawcast-1.0-qrx64-1.tar.xz, Größe, SHA-256
```

`build.sh -f PAKET` baut ein Paket neu. Name, App-ID und Version stehen an einer Stelle in `env.sh`
(`OBS_APP_NAME`, `OBS_APP_ID`, `OBS_APP_VERSION`). Änderungen an OBS: im ausgepackten Baum bearbeiten,
`OBS_EDIT=<verzeichnis> mkpatch.sh obs-studio` (oder `git diff` darin), dann `build.sh -f obs-studio`.

## Wie die Portierung aufgebaut ist

**Plattform.** OBS kennt ein eigenes Ziel `OS_AROS` (`cmake/common/osconfig.cmake`, `cmake/aros/defaults.cmake`): die
Posix-Teile des Linux-Baus (Threads, Dateien), ohne X11, Wayland, PulseAudio, D-Bus, libpci. `libobs/obs-aros.c`
ersetzt `obs-nix.c`, `libobs/util/platform-aros.c` die Linux-Teile von `platform-nix.c`: Programmpfad über
`GetProgramDir()`, Zeit von der Mikrosekundenuhr des Boards (`$300`), Kerne (`$31C`), RAM (`$360`), Host-CPU (`$380`),
CPU-Last aus den Leerlaufzählern der Kerne (`$320+8n`, AROS führt keine CPU-Zeit je Task), UUIDs aus der Entropie des
Hosts, Glob mit `opendir`/`fnmatch`.

**Module.** AROS 64 hat keine Shared Libraries. Auf der CMake-Plattform AROS werden libobs, libobs-opengl und alle
Plugins statische Archive. `link-program.sh` macht aus jedem Modul ein Objekt (`ld.lld -r --whole-archive`), gibt
seinen Symbolen ein eigenes Präfix (alle Plugins definieren `obs_module_load`) und linkt sie mit der Tabelle
`qrx_static_symbols` ins Programm. libobs lädt sie unverändert mit `os_dlopen`/`os_dlsym`; nur die Suche nach Modulen
liest die Tabelle statt des Verzeichnisses (`obs-module.c`, `qrx_obs_enum_static_modules`).

**Grafik.** `libobs-opengl/gl-aros.c` ist das Backend auf der GL-3.3-Tür: ein Kontext für das Gerät, Framebuffer 0
nimmt die Größe der Swapchain an. Die Tür hat keine gemappten Puffer und überträgt Vertex- und Indexdaten als Bytes
(Little Endian):
- Vertex-/Indexpuffer werden elementweise nach Little Endian kopiert (`gl-helpers.c`, Elementgröße 4 bzw. 2/4).
- Dynamische Texturen (asynchrone Quellen, Bildschirmaufnahme) werden in Gastspeicher geschrieben und mit
  `glTexSubImage2D` direkt von dort hochgeladen; Stage-Surfaces (Auslesen für Encoder) bleiben Pixel-Buffer-Objekte
  auf der GPU und werden beim Mappen mit einem `glGetBufferSubData` gelesen.
- Die Vorschau (`OBSQTDisplay`) ist ein gewöhnliches Qt-Widget: `present` liest das Bild der Swapchain direkt in ein
  `QImage` (A R G B = `Format_RGB32` auf Big Endian), das Widget zeichnet es. So schneiden Menüs, Docks und Popups die
  Vorschau wie jedes Widget.

**Ton.** Mithören (Audio-Monitoring) geht in den Sound-Ring des Boards (`$500`–`$514`, 48 kHz Stereo): jede Quelle wird
von libobs' Resampler auf 16 Bit gewandelt und in einen gemeinsamen Mischring addiert
(`libobs/audio-monitoring/qrx`). Lautstärke als 16.16-Festkomma.

**Aufnahme.** `obs-ffmpeg-mux` ist unter Linux ein eigener Prozess, der die Pakete über eine Pipe bekommt. Hier läuft
er als Thread im Programm (`util/pipe-aros.c`: `os_inprocess_register`), die Pipe ist ein Ring im Speicher: kein
zweites Programm zu laden, keine DOS-Pakete durch `PIPE:`, eine Kopie statt drei. Andere Prozesse startet
`os_process_pipe` mit `qrx_spawn` aus `libqrxaroscompat`.

**Bildschirmaufnahme** (`plugins/qrx-capture`): der öffentliche Bildschirm (Workbench). Die Bitmap liegt im
Gastspeicher (`ec64gfx.hidd`); `LockBitMapTags` liefert ihre Adresse, die Tür lädt die Pixel direkt in die Textur. Ein
ARGB32-Bildschirm kommt als `GS_BGRA` mit vertauschten Kanälen an, `data/argb.effect` sortiert sie auf der GPU – keine
Umwandlung auf dem 68100EC64. Andere Formate über `ReadPixelArray`. Optional ein Mauszeiger (der Zeiger ist ein
Sprite des Boards, nicht Teil der Bitmap). Daneben: Fensterliste für den automatischen Szenenwechsler aus Intuition.

**Encoder: H.264 auf dem Host** (`plugins/qrx-hostenc`, Board-Dienst 16 in
`upstream/armithlon/2.6/engine/full68k/qrx_hostenc.c`). x264 schafft im Gast ohne SIMD nur wenige Bilder pro Sekunde
(gemessen: 640×480 „ultrafast“ 2,1 Bilder/s auf einem Kern, 3,6 auf zwei). Wie das Rendern geht deshalb auch das
Encoding an den Host: OBS wandelt jedes Bild auf der GPU nach NV12 und liest es zurück; der Encoder übergibt die
Adressen der Ebenen, der Host liest sie direkt aus dem Gast-RAM (keine Kopie) und codiert mit seiner libavcodec –
mit einem Hardware-Encoder, wo es einen gibt (VideoToolbox auf dem Mac, V4L2 auf dem Raspberry Pi, VA-API), sonst
libx264 mit SIMD; ein Paket je Bild, keine B-Frames. Im einfachen Ausgabemodus heißt er „Hardware (QRX-Host, H.264)“
und ist Vorgabe, wenn die Engine ihn anbietet (Feature-Bit 64 in `$408`); ohne ihn (Engine ohne libavcodec) bleibt
x264 im Gast. Die Engine sucht libavcodec beim Bau mit pkg-config (`libavcodec-dev` bzw. `brew install ffmpeg`).

**Text** (`text-freetype2`): Schriften aus `FONTS:`, `SYS:Fonts` und `share/fonts` des Pakets (`find-font-aros.c`).

**Netz.** RTMP und RTMPS (mbedTLS 3.6 mit der Entropie des Hosts), curl mit HTTPS; Sockets über die Host-Tür von
`libqrxaroscompat`. Die CA-Zertifikate liegen im Paket.

## Leistung

- Alles `-O3`, ohne Frame-Pointer und Stack-Protector, mit der FPU des 68100EC64 (`-mhard-float`; OBS rechnet Audio
  und Geometrie in `float`), `-fno-math-errno -ffp-contract=fast`.
- **Keine Rundreisen zur Tür, wo es geht:** OBS ruft nach fast jedem GL-Aufruf `glGetError()` – über die Tür jedes
  Mal ein Warten auf den Host. Unter AROS fragt `gl_success` nur mit `QRX_OBS_GL_DEBUG=1`. Vertex- und Indexdaten gehen
  über eine Arena in den Befehlsstrom, ohne den Strom auszuführen (die generierten Stubs würden bei jedem
  `glBufferSubData` warten); die Arena wird erst wiederverwendet, wenn der Strom gelaufen ist.
- Farbraumwandlung (NV12/I420 für die Encoder), Skalierung und alle Effekte auf der GPU des Hosts.
- **Video-Encoding auf dem Host** (Dienst 16, siehe oben): bei 640×480 und 20 FPS überspringt der Encoder 0,3 % der
  Bilder (x264 im Gast schaffte etwa 0,3 Bilder/s); siehe „Gemessen“.
- x264 im Gast (Ersatz ohne Host-Encoder) ohne Assembler, mit einem Thread je Kern (`qrx_usable_cores()`) und einer
  verzweigungsfreien Quantisierung (`patches/x264`; vorher 30 % der Encoder-Zeit); Vorgaben „ultrafast“ und 20 FPS.
- FFmpegs Float-Dekoder und -Encoder mit FPU.
- Der Muxer als Thread statt als Prozess (siehe oben), die Zeit als ein Speicherzugriff (Board-Uhr).
- Bildschirmaufnahme ohne Umwandlung auf der CPU.

## Was drin ist

- **Quellen:** Bildschirmaufnahme (QRX), Bild, Diashow, Farbe, Text (FreeType), Medienquelle (FFmpeg), Szene, Gruppe.
- **Filter** (obs-filters): Farbkorrektur, Chroma/Color Key, Maske, Schärfen, Skalierung, Zuschneiden, LUT,
  Rauschunterdrückung (SpeexDSP und RNNoise), Kompressor, Limiter, Noise Gate, Verstärkung, EQ u. a.
- **Übergänge:** Überblenden, Schnitt, Wischen, Schieben, Fade-to-Color, Luma-Wipe, Stinger.
- **Ausgaben:** Aufnahme (FFmpeg-Muxer: MP4, fragmentiertes MP4/MOV, MKV, FLV, MPEG-TS, HLS), Replay-Puffer, Streaming
  RTMP/RTMPS (obs-outputs, Diensteliste rtmp-services), natives MP4/FLV.
- **Encoder:** x264 (H.264), FFmpeg-AAC, Opus, FLAC, ALAC, PCM.
- Frontend mit Docks, Studio-Modus, Multiview, Projektoren, Statistiken, Hotkeys (solange PawCast den Fokus hat),
  automatischer Szenenwechsler, Ausgabe-Timer, Themes.

**Nicht drin:** Browser-Quelle und -Docks (kein CEF), Skripte (Lua/Python), obs-websocket, WebRTC/WHIP,
SRT/RIST, VST, Hardware-Encoder (NVENC, VA-API, QSV, AMF), virtuelle Kamera, Audio-Aufnahmegeräte (das Board hat
keinen Toneingang), globale Hotkeys.

## Tests

```sh
tools/obs/tests/run-gui.sh "" 600 /tmp/pc        # startet PawCast, /tmp/pc.ppm (Bildschirm), .wav, .log
# Aufnahmetest: Szene mit Bildschirmaufnahme und Text (tests/home), 3 Minuten per Ausgabe-Timer, Datei nach HOST:
HOME_DIR=tools/obs/tests/home HOST_DIR=/tmp/out tools/obs/tests/run-gui.sh "--startrecording" 1200 /tmp/rec 1
```

`tests/home` enthält Profil und Szenensammlung `Test` (640×480, 20 FPS, Host-H.264 2500 kbit/s, MKV nach `/HOST`)
unter `config/` statt `.config/`, weil `mkffsimg.py` Punkt-Dateien auslässt (`XDG_CONFIG_HOME` zeigt dorthin).

## Gemessen (29.11.2026)

Engine dieses Branches (Long-Mode-JIT auf x86-64), AROS 64 aus `prebuilt-toolchains` (4fab819), Host-OpenGL Mesa
llvmpipe (Software-GPU auf denselben 4 Host-Kernen wie der Emulator), Bildschirm 800×600.

| | Ergebnis |
| --- | --- |
| Start bis Hauptfenster | etwa 8–10 Minuten (erste Inbetriebnahme mit Profil- und Szenenanlage; llvmpipe teilt sich die CPU mit dem Emulator) |
| Vorschau | 20,00 / 20,00 FPS (Statusleiste), Bildschirmaufnahme mit Textoverlay, Farben richtig |
| Aufnahme, Host-H.264 (libx264 des Hosts), 1 Kern | 3:00 min Aufnahme per Ausgabe-Timer, sauber beendet: 3612 Bilder, 180,6 s, H.264 640×480 + AAC 48 kHz Stereo; 0,3 % wegen Encoding übersprungen, 32,8 % Bilder wegen Render-Verzug wiederholt |
| dasselbe, 2 Kerne mit `QRX_EC64_SMP_SPREAD=0` | 3:00 min sauber beendet: 3596 Bilder; 1,9 % wegen Encoding übersprungen, 33,5 % Render-Verzug |
| dasselbe, 2 Kerne mit Task-Verteilung, AROS mit den SMP-Fixes (30.11.2026) | 4 von 4 Läufen sauber beendet: 3598–3602 Bilder, 2,2–2,3 % Render-Verzug |
| dasselbe, neu gelinkt mit libpthread mit einmal initialisierten statischen Mutexen (01.12.2026) | 2 von 2 Läufen sauber beendet: 3597–3598 Bilder, 3,1–3,7 % Render-Verzug |
| dasselbe mit dem schnelleren Long-Mode-JIT der Engine und AROS 64 aus `prebuilt-toolchains` 5684e57 (02.12.2026) | 2 von 2 Läufen sauber: 3595–3599 Bilder, 0,4–0,6 % Render-Verzug (alte Engine, gleiches AROS: 2,8 %); Start bis Aufnahmebeginn 16 s statt 32 s, Aufnahmeende 181 s statt 225 s nach dem Start der Aufnahme (vorbereitetes Profil) |
| Aufnahme, x264 im Gast, 2 Kerne | etwa 0,3 Bilder/s – nicht echtzeitfähig (x264 allein: 2,1 Bilder/s auf 1 Kern, 3,6 auf 2) |
| Profil während der Aufnahme mit x264 im Gast | 95 % x264 (davon 30 % `quant_4x4x4` vor der verzweigungsfreien Fassung); Rendern und GL-Tür unter 1 % |

![PawCast mit laufender Aufnahme](../../docs/armithlon/screenshots/pawcast-recording-qrxos64.png)

Ein Bild aus der aufgenommenen Datei (Host-H.264):
![Bild aus der Aufnahme](../../docs/armithlon/screenshots/pawcast-recorded-frame.png)

**Behoben: SMP-Hänger im AROS-64-Kernel.** Mit zwei Kernen, Task-Verteilung und Host-Encoder blieb das System mit dem
AROS aus `prebuilt-toolchains` (4fab819) in etwa 4 von 5 Läufen nach 30–40 s Aufnahme stehen: beide Kerne zu 100 % im
Kernel (`KrnSpinLock`, `Exec_Signal`, `m68k64_KickLowerCores`), oder exec meldete „ReleaseSemaphore called in supervisor
mode“. Drei Kernelfehler, behoben im AROS-Patch (`tools/armithlon/aros-qrx/README.md`, Abschnitt „SMP: per-core data in
one instruction“):
1. Per-Kern-Daten über eine veraltete Kopie von A8: Eine zwischen zwei Instruktionen auf den anderen Kern verschobene
   Task las dessen `ThisTask`/`SuperDepth` und zählte dessen `Forbid()`/`Disable()`-Ebene hoch. Jetzt ist jeder Zugriff
   eine einzige Instruktion direkt über A8.
2. `core_DoCallIPI`: Zwei Kerne, die sich bei gesperrten Interrupts gegenseitig IPIs schickten, warteten ewig
   aufeinander. Ein wartender Sender führt jetzt die für ihn anstehenden Hooks selbst aus.
3. Die Anforderungslisten von timer.device hatten auf SMP kein Lock (b0673aa).

Mit dem neu gebauten AROS liefen 4 von 4 Aufnahmen über 3 Minuten mit 2 Kernen und Task-Verteilung sauber durch:
3598–3602 Bilder, 2,2–2,3 % Render-Verzug statt 8–33 %. `QRX_EC64_SMP_SPREAD=0` ist nicht mehr nötig. Das
AROS-Archiv in `prebuilt-toolchains` enthält die Fixes ab f5fa148.

## Fehler in Werkzeugen, System und OBS, unterwegs gefunden

1. **OBS auf Big Endian: `wchar_to_utf8` (libobs/util/utf8.c)** las die Bytes eines `wchar_t` über einen Zeiger und
   nahm Little Endian an: auf Big Endian kamen leere Zeichen heraus. Folge hier: `GetFileSafeName` lieferte für das
   erste Profil einen leeren Namen, `GetClosestUnusedFileName` suchte endlos einen freien Namen (der Start hing). Im
   Patch endian-unabhängig gemacht (Bytes per Verschiebung); gehört upstream.
2. **OBS auf AROS: `os_sem_init` (libobs/util/threading-posix.c)** legt das `sem_t` auf dem Stack an und kopiert es
   in den Heap. AROS' Pthread-Semaphoren stecken in Exec-Strukturen, die nicht verschoben werden dürfen: `sem_wait`
   schlug fehl, der Worker der Task-Queue endete, und der Haupt-Thread wartete in `os_task_queue_wait` für immer
   (kein Fenster). Unter AROS ist `os_sem` jetzt ein Zähler unter Mutex und Bedingungsvariable, an Ort und Stelle
   angelegt. Gefunden mit dem Off-CPU-Profil des Emulators (`QRX_EC64_PROF_OFFCPU=Shell`, `ec64offcpu.py`).
3. **m68k64-LLVM: MachineLICM zieht Divisionen aus ihrem Schutz.** In Qts `qGeomCalc` (Layout des
   OBS-Hauptfensters) stand `fp_space / n` im IR korrekt hinter der Prüfung, das Backend hob `divs.q` vor die
   Schleife – bei `n == 0` „Division by zero“. Gefunden mit `QRX_EC64_FAULTLOG=1` und einem Vergleich der
   Codeerzeugung mit `-mllvm -disable-machine-licm`. Parallel beim PawCAD-Port ebenso gefunden und im Backend
   behoben (`tools/armithlon/ec64-llvm`, Commit 10ccb6b: `hasSideEffects` für alle Divisionen). Solange die
   Compiler in `prebuilt-toolchains` noch ohne diesen Fix sind, übersetzt `env.sh` alles für PawCast ohne
   MachineLICM (`OBS_LICM_WORKAROUND=` schaltet das mit einer neuen Toolchain ab).
4. **Doppelt geladene Plugins:** jeder Modulpfad listet dieselbe statische Tabelle; `obs-aros.c` meldet nur einen Pfad.
5. **GL-3.3-Tür:** `GL_EXT_texture_sRGB_decode` fehlte in der Liste der weitergereichten Erweiterungen, obwohl sie nur
   einen Texturparameter mitbringt. OBS verweigert ohne sie den Start. In
   `upstream/armithlon/2.6/engine/full68k/qrx_gl3.c` ergänzt; `gl-aros.c` nimmt sie bei älteren Engines an.
6. **`mkstaticmod.py`** (GIMP-Port): AROS' Markersymbole wie `__aros_libreq_SysBase.0` sind keine C-Bezeichner und
   brachen `table.c`. Sie bleiben jetzt aus der Tabelle (für GIMP ohne Wirkung).
7. **AROS:** `sigprocmask()`/`pthread_sigmask()` und `times()` sind nicht implementiert; `timespec_get` fehlt; die
   Datei-Systeme erlauben 30 Zeichen je Name (vier OBS-Dateien sind länger, `short-names.txt`). Alles im Port umgangen.
8. **AROS-SDK:** kein `AI_ADDRCONFIG` in `netdb.h`, kein `getifaddrs`.

## Name und Marke: PawCast

![PawCast-Logo](branding/pawcast-logo.png)

**Ist die Umbenennung rechtlich nötig?** Die GPL-2.0 erlaubt Portierung und Verbreitung, regelt aber keine
Markenrechte. „OBS“, „OBS Studio“ und das OBS-Logo sind Marken des OBS Project; dessen Richtlinien verbieten Dritten,
Name und Logo in ihrem Branding zu verwenden oder eine Verbindung zum OBS Project nahezulegen, und es setzt das durch
(Streamlabs musste „OBS“ aus dem Namen nehmen; Fedora wurde 2025 aufgefordert, das Branding seiner abweichenden
Flatpak-Fassung zu entfernen). Für einen stark veränderten, nicht vom OBS Project geprüften Port in einem eigenen App
Store ist ein eigener Name deshalb der sichere Weg – wie bei KittyPlay (VLC) und PawCAD (FreeCAD). Keine Rechtsberatung;
vor einer Veröffentlichung TMview und die WIPO Global Brand Database auf „PawCast“ prüfen.

| Wo | PawCast |
| --- | --- |
| Fenstertitel | „PawCast 1.0 (OBS Studio 32.2.2) – Profil … – Szenen …“ (`QRX_APP_NAME`, `QRX_APP_VERSION`) |
| Über-Dialog | Name „PawCast“, „basiert auf OBS Studio 32.2.2, kein Produkt des OBS Project“ |
| Icon (Fenster, Über-Dialog) | das PawCast-Logo statt `obs.png` (beim Bau ersetzt) |
| Paket | `pawcast-1.0-qrx64-<rev>.tar.xz`, Ordner `pawcast/` (`APPS:pawcast`), Programm `bin/pawcast`, `Start`, `Start.info`, `logo.png`, `NOTICE` |
| App Store | Katalog-ID `pawcast`, Icon `tools/armithlon/appstore/icon_pawcast.h` |

OBS Studio wird nur beschreibend genannt („basiert auf OBS Studio“). Das Logo – eine Pfote mit Sendewellen – ist hier
gezeichnet (`branding/make-branding.py`), ohne Elemente des OBS-Logos.

## Lizenzen

OBS Studio: GPL-2.0-or-later, damit auch PawCast als Ganzes. Qt: LGPL-3.0 (statisch gelinkt: der vollständige
Quellcode und alles zum Neulinken liegen hier); FFmpeg: LGPL-2.1-or-later; x264: GPL-2.0-or-later; mbedTLS:
Apache-2.0 OR GPL-2.0-or-later; curl: curl-Lizenz; Jansson: MIT; SpeexDSP: BSD-3-Clause; SIMDe: MIT; uthash:
BSD-1-Clause; FreeType, zlib, libpng, bzip2, xz, expat: ihre freien Lizenzen; DejaVu: Bitstream-Vera-Lizenz. Der eigene
Code steht unter der Lizenz des Teils, zu dem er gehört (libobs, Plugins, Frontend: GPL-2.0-or-later;
`util/pipe-aros.c` und `util/platform-aros.c`: ISC wie `util/`). Das Paket enthält die Lizenztexte (`LICENSES/`).
