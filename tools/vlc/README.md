# KittyPlay: VLC media player 3.0.24 für QRX OS One 64 (m68k64-unknown-aros)

**KittyPlay** ist der Medienplayer von QRX OS One 64: VLC 3.0.24 mit FFmpeg 7.1.1 als natives Programm für QRX OS One 64 (64-Bit-AROS auf dem 68100EC64, SMP),
mit eigenem Player-Fenster, Video- und Tonausgabe und einem Paket für den QRX App Store.

Quellen und Änderungen sind getrennt:

| Ort | Inhalt |
| --- | --- |
| `upstream/vlc/` | die unveränderten Release-Archive von VLC 3.0.24 und FFmpeg 7.1.1 mit den Upstream-Signaturen (`.asc`) und `SHA256SUMS` |
| `tools/vlc/patches/` | die Änderungen an Upstream-Dateien, als zwei Patches (`make-patches.sh` schreibt sie) |
| `tools/vlc/src/core/aros/` | neue Dateien des VLC-Kerns für AROS (Threads, Verzeichnisse, Zufall, Fehlertexte, Proxy, keine ladbaren Module) |
| `tools/vlc/src/modules/qrx/` | die QRX-Module: Player-Fenster (`qrx_gui`), Videoausgabe (`qrx_vout`), Tonausgabe (`qrx_aout`) |
| `tools/vlc/src/bin/qrxvlc.c` | das Programm (Start von libVLC mit den Voreinstellungen für diese Maschine) |
| `tools/vlc/src/compat/` | POSIX-Funktionen, die AROS fehlen (`qrxvlccompat.c`, `qrx_posix.h`) |
| `tools/vlc/modules.list` | die Module, die ins Programm gelinkt werden |
| `tools/vlc/tests/` | Tests im EC64-Gast: ohne Bildschirm (`run-guest.sh`) und mit Fenster, Bild- und Tonmitschnitt (`run-gui.sh`) |

## Bauen

Voraussetzung sind die fertigen Compiler aus dem Zweig `prebuilt-toolchains`
([docs/armithlon/prebuilt-toolchains.md](../../docs/armithlon/prebuilt-toolchains.md)), ausgepackt nach `/opt/qrx-os-one`.
Auf dem Bau-Rechner: autoconf, automake, libtool, autopoint, gettext, flex, bison, pkg-config, Python 3.

```sh
export VLC_WORK=/opt/src/qrxvlc              # Arbeitsverzeichnis (Vorgabe)
tools/vlc/fetch.sh                           # Archive aus upstream/vlc prüfen, auspacken, Patches anwenden
tools/vlc/build-ffmpeg.sh                    # FFmpeg statisch nach $VLC_WORK/sysroot
tools/vlc/build-compat.sh                    # libqrxvlccompat.a
tools/vlc/build-vlc.sh                       # bootstrap, configure, Kern und Module, Programm
tools/vlc/package-appstore.sh OUT [rev]      # OUT/kittyplay-1.0-qrx-<rev>.tar.xz, Größe und SHA-256 für den Katalog
```

**Mit FPU** (KittyPlay-Paket): Der m68k64-clang muss `-mhard-float` können (ab `031f334`), und AROS 64 muss die
FPU bei jedem Taskwechsel sichern (ab `4507ebe`); beides gibt es noch nicht in `prebuilt-toolchains` (fb37e6d).
Gebaut aus diesem Branch: LLVM mit `tools/armithlon/ec64-llvm/build.sh` (dazu `ninja llvm-as`) und
`build-runtimes.sh`, AROS 64 mit `tools/armithlon/aros-qrx/build-linux.sh` (`QRX_BUILD_PTHREAD=1`). Dann:

```sh
export QRX_FPU=1 QRX_LLVM_BIN=<llvm build>/bin QRX_AROS64=<aros build>/bin/native-m68k64
tools/vlc/fetch.sh && tools/vlc/build-ffmpeg.sh && tools/vlc/build-compat.sh && tools/vlc/build-vlc.sh
tools/vlc/package-appstore.sh OUT 1
```

Mit `QRX_FPU=1` kommen FFmpegs Float-Decoder für AAC, AC-3 und MP1/2/3 dazu (FFmpeg wählt sie vor den
Festkomma-Varianten), außerdem `modules-fpu.list` (Zeitdehnung `scaletempo`, Equalizer, Float-Mixer). Das Programm
enthält dann keine Soft-Float-Routinen mehr.

`env.sh` legt die Cross-Compiler-Hüllen `m68k64-aros-*` an und schreibt einige POSIX-Header als Overrides in den
Staging-Sysroot (`sdk-overrides.py`); das SDK selbst bleibt unverändert. `build-vlc.sh` kann einzeln
`configure`, `make` oder `link` ausführen. Der komplette Bau aus einem leeren Arbeitsverzeichnis dauert auf
4 Kernen etwa 25 Minuten.

Statische Module: lld kann für m68k64 noch keine Shared Libraries erzeugen. Alle Module aus `modules.list` werden
ins Programm gelinkt; `gen-modules.py` schreibt die Tabelle `vlc_static_modules` aus den Einstiegspunkten, die
`llvm-nm` in den Modularchiven findet.

## Was drin ist

- **Container**: MP4/MOV, AVI, MPEG-PS, MPEG-ES, H.264/HEVC-Rohdaten, WAV, FLAC, Playlists (VLC); Matroska/WebM, Ogg,
  FLV, ASF/WMV, MPEG-TS, RealMedia, MXF, NUT und andere über libavformat.
- **Video**: H.264, HEVC, MPEG-1/2/4, H.263, VP3/Theora, VP6, VP8, VP9, VC-1/WMV, RealVideo, MJPEG, DV und weitere.
- **Audio**: AAC, MP1/2/3, AC-3 (alle in FFmpegs **Festkomma**-Dekodern), E-AC-3, DTS, TrueHD/MLP, FLAC, ALAC, Vorbis,
  Opus, WMA, Cook, APE, WavPack, TTA, AMR, PCM, ADPCM.
- **Nicht** drin (fehlende Bibliotheken für AROS 64): Untertitel-Darstellung (FreeType), Lua (Playlist-Skripte,
  Web-Interface), Streaming-Ausgabe, DVD/Blu-ray, Netzwerk-Freigaben. HTTP-Wiedergabe ist nicht gelinkt.

## Die QRX-Module

**`qrx_gui`** – das Player-Fenster auf dem Workbench-Bildschirm: Video oben, Bedienleiste unten (Öffnen, Zurück,
Abspielen/Pause, Stopp, Weiter, Positionsbalken mit Zeiten, Lautstärke, Vollbild). Gezeichnet wie der QRX App Store
(ARGB-Leinwand mit `WritePixelArray`, Text darüber, mit Open Sans, wenn installiert), ohne Gleitkomma. Dateien kommen
aus dem ASL-Requester, von der Kommandozeile oder per Drag&Drop vom Desktop (AppWindow, wenn `workbench.library` da
ist). Das Fenster nimmt die Größe des Videos an (innerhalb des Bildschirms); Vollbild ist ein randloses Fenster in
Bildschirmgröße. Tasten: Leertaste, S, N/P, O, Pfeile (±10 s, mit Shift ±1 min, Lautstärke), M, F/Doppelklick, Esc, Q.

**`qrx_vout`** – Bilder als 32-Bit-XRGB in der Byte-Reihenfolge von `RECTFMT_ARGB`, schon auf die Größe im Fenster
skaliert: Farbraumwandlung und Skalierung macht der Konverter des Kerns (swscale im schnellen bilinearen Modus) in
einem Durchgang direkt in die Bildpuffer dieses Moduls, `Display()` schreibt sie mit einem `WritePixelArray`. Keine
weitere Kopie. Ohne Player-Fenster (`qrxvlc -I dummy DATEI`) öffnet es ein eigenes Fenster.

**`qrx_aout`** – Ton direkt in den Sound-Ring des Boards (`$500`–`$514`, 48 kHz Stereo). Ein Board-Frame ist ein
Big-Endian-Wort `links << 16 | rechts`, also genau VLCs S16N-Stereo auf dieser CPU: Die Blöcke gehen ohne Kopie und
ohne Umwandlung an den Host. Höchstens `--qrx-aout-latency` ms (Vorgabe 200) liegen beim Host, damit Pause, Spulen
und Lautstärke sofort wirken. Lautstärke über VLCs Ganzzahl-Mixer.

## Leistung

Der 68100EC64 hat keine FPU: Jede Gleitkommaoperation ist ein Aufruf in die Soft-Float-Routinen. Deshalb:

- FFmpegs Festkomma-Dekoder für AAC, MP3 und AC-3; Ganzzahl-Mixer, „ugly“-Resampler, swscale im schnellen
  bilinearen Modus; keine Zeitdehnung (`scaletempo`), kein Equalizer.
- `-O3`, ohne Frame-Pointer, ohne Stack-Protector (der kostet jede Funktion; im Kern per `configure.ac` für AROS aus).
- Zeit (`mdate`) ist die monotone Mikrosekunden-Uhr des Boards (`$300`): ein Speicherzugriff statt eines Systemaufrufs,
  und genauer als AROS' eigene Zeit (50-Hz-VBlank).
- Dateien werden direkt gelesen: VLCs unterbrechbares Lesen legt sonst für jeden Lesevorgang eine Pipe an.
- FFmpeg dekodiert mit einem Thread pro Kern (`vlc_GetCPUCount` liest die Kernzahl aus Board-Register `$31C`).
  Auf mehrere Kerne verteilt AROS 64 neue Tasks nur mit `QRX_EC64_SMP_SPREAD=1` (siehe
  [docs/armithlon/68100ec64.md](../../docs/armithlon/68100ec64.md), „Global Forbid“, braucht den JIT); sonst laufen
  alle Threads auf dem Kern, der sie erzeugt.
- Voreinstellungen in `qrxvlc.c`: `--avcodec-fast`, `--avcodec-hurry-up`, `--avcodec-skiploopfilter=1` (kein
  H.264-Deblocking auf Nicht-Referenzbildern), `--swscale-mode=0`. Mehr Tempo auf Kosten der Bildqualität:
  `--avcodec-skiploopfilter=4`, `--avcodec-skip-frame=1`.

**Gemessen am 29.11.2026** mit der Engine aus diesem Branch (Long-Mode-JIT, auf x86-64 aus dem AArch64-Code
übersetzt), AROS 64 aus diesem Branch, zwei EC64-Kerne, FPU-Build (das heutige KittyPlay-Paket):

| Test (H.264 320×180 + AAC 48 kHz, 60 s, im Fenster) | ohne SMP-Verteilung | `QRX_EC64_SMP_SPREAD=1` |
| --- | --- | --- |
| VLC allein | 59,3 s Ton lückenlos, keine verspäteten Bilder | 59,4 s, keine verspäteten Bilder |
| VLC neben QRXDesktop mit Wallpaper | 59,4 s, keine verspäteten Bilder | 59,3 s, keine verspäteten Bilder, Last auf beiden Kernen |

Mit dem AROS 64 aus `prebuilt-toolchains` (fb37e6d) war VLC unter `QRX_EC64_SMP_SPREAD=1` instabil (Ton brach ab,
Blockfehler, Hänger). Behoben durch `69cdfb1` (m68k64-Atomics mit CAS statt `Disable()`, vorher lief auf SMP jedes
`Signal()`/`Wait()` über das globale Forbid). Zeitbegrenzte Wartezeiten und `nanosleep` hatten 20 ms Auflösung (timer.device am 50-Hz-VBlank); seit dem
1-ms-timer.device (`tools/armithlon/aros-qrx/README.md`) ist es 1 ms (`tests/smp-timing.c`: 5 ms dauern 6,0 ms).

Früher gemessen auf der x86-64-Referenzmaschine (`qrxboot`/`qrx_ec64_run`, **Interpreter ohne JIT**, etwa 80 Millionen
Befehle pro Sekunde): Ton allein (AAC 48 kHz Stereo, 60 s) läuft in Echtzeit und lückenlos (59,3 s Ton im Mitschnitt,
440-Hz-Testton als 444 Hz gezählt). H.264 320×180 mit Ton schafft der Interpreter nicht in Echtzeit: VLC verwirft
Bilder, nach einigen Sekunden auch Ton. Mit dem Long-Mode-JIT des Hosts (AArch64) ist nicht gemessen worden.

## Tests

```sh
# ohne Bildschirm: Wiedergabe mit zählenden Ausgaben
tools/vlc/tests/run-guest.sh QRXVLC MEDIA "SYS:VLC/qrxvlc -I dummy --vout=vdummy --aout=adummy --play-and-exit SYS:Media/x.mp4"
# mit Fenster: Framebuffer als PPM und Board-Ton als WAV am Ende
tools/vlc/tests/run-gui.sh QRXVLC MEDIA "SYS:Media/x.mp4" 45 /tmp/gui      # /tmp/gui.ppm, /tmp/gui.wav, /tmp/gui.log
```

Geprüft (28.11.2026, Interpreter; 29.11.2026 FPU-Build mit JIT, mit und ohne SMP-Verteilung, zwei EC64-Kerne): MP3, H.264/AAC (MP4), MPEG-4/AC-3 (AVI) und VP8/Opus (WebM) spielen bis zum Ende
und beenden sauber; das Fenster zeigt Video mit richtigen Farben und Seitenverhältnis, Titel, Zeiten und Balken.
Nicht im Gast geprüft: ASL-Requester, Drag&Drop, Vollbild, Tastatur und Maus (der Test hat keine Eingaben).

## Fehler in Werkzeugen und System, unterwegs gefunden

1. **m68k64-LLVM: Stack-Rahmen über 32 KB werden falsch übersetzt.** Zugriffe auf den Rahmen benutzen `(d16,%sp)`;
   Offsets über 32767 werden ohne Warnung als negative 16-Bit-Werte kodiert (`move.l (41956,%sp)` → Displacement
   `$A3E4` = −23580). Betroffen waren `ff_h264_queue_decode_slice` (36 KB, H.264-Absturz) und die AV1-Filmkörnung
   (49 KB). Beide sind im FFmpeg-Patch umgangen; `-Wframe-larger-than=32000 -Werror=frame-larger-than` in `env.sh`
   lässt jeden weiteren solchen Fall den Bau abbrechen. Richtig behoben gehört es im Backend (32-Bit-Displacement
   `(bd,An)` oder ein Hilfsregister).
2. **AROS-pthreads:** `pthread_cancel()` schickt das Signal auch an Threads, die schon beendet sind (deren Task weg
   ist), und ein beendeter, noch nicht gejointer Thread signalisiert seinen *Erzeuger*, auch wenn der schon beendet
   ist. Beides führte zu Abstürzen in `exec.library/Signal()`. Daher hat VLC hier eine eigene Thread-Schicht
   (`src/core/aros/thread.c`, nach VLCs Android-Port): Abbruch ohne `pthread_cancel`, alle Threads auf AROS-Ebene
   detached, Join über VLC-Semaphoren.
   Außerdem initialisierte `libpthread.a` statische Mutexe und Bedingungen (`PTHREAD_MUTEX_INITIALIZER`) beim
   ersten Zugriff ohne Sperre: greifen zwei Kerne gleichzeitig zu, entstanden zwei Semaphoren (sporadische
   SMP-Hänger). Im AROS-Patch behoben (`_pthread_mutex_lazyinit`, `tools/armithlon/aros-qrx/build-pthread.sh`);
   KittyPlay ab Paket-Revision 2 ist dagegen gelinkt.
3. **AROS-64-SDK:** `aros/posixc/unistd.h` versteckte `sysconf`, `getcwd` und andere unter `__STRICT_ANSI__`,
   auch mit `_GNU_SOURCE`/`_POSIX_C_SOURCE` (FFmpeg baut mit `-std=c17`); im AROS-Patch behoben, die Deklarationen
   folgen jetzt den Feature-Makros. Mit `_FILE_OFFSET_BITS=64` deklariert `stdc/stdio.h` `fopen` und `posixc/stdio.h` definiert es
   danach statisch (clang lehnt das ab); `netdb.h` zieht die Makros der bsdsocket.library herein, die jeden Bezeichner
   `send`, `recv`, … zerlegen. Umgangen mit Header-Overrides im Staging-Sysroot (`sdk-overrides.py`).
4. **collect-aros:** Mit `-Wl,--gc-sections` sieht es undefinierte Symbole nicht mehr – configure hält dann jede
   Funktion für vorhanden. Der Port linkt ohne.
5. **prebuilt-toolchains:** Im LLVM-Archiv zeigen die Links `clang`, `clang++`, `ld.lld`, `llvm-ranlib`, `llvm-strip`,
   `llvm-readelf` ins Leere (relativer Pfad mit doppeltem Verzeichnis); `collect-aros` sucht `ld.lld`, `llvm-nm`,
   `llvm-strip` und `llvm-objdump` unter einem fest eingebauten Pfad, der je nach Bau anders ist
   (`/opt/qrx-os-one/aros64/tc/bin`, im Archiv ab 5684e57 `/opt/qrx-build/work/tc/bin`). `env.sh` repariert die
   Links und liest den Pfad aus `collect-aros` selbst, um dort einen Link auf das LLVM anzulegen.

## Name und Marke: KittyPlay

![KittyPlay auf dem QRXDesktop](../../docs/armithlon/screenshots/kittyplay-playing-qrxos64.png)

Der Port heißt **KittyPlay**. „VLC“, „VideoLAN“ und das Kegel-Logo sind Marken von VideoLAN; die GPL erlaubt die
Portierung und Verbreitung, regelt aber keine Markenrechte. KittyPlay trägt deshalb einen eigenen Namen und ein
eigenes Logo, nennt VLC nur beschreibend („basiert auf VLC media player“) und sagt in README und Katalog, dass es
nicht von VideoLAN stammt. `--version` zeigt weiter die Version von libVLC.

| Wo | KittyPlay |
| --- | --- |
| Fenstertitel, Leerlauf-Bild | `QRXVLC_APP_NAME` (`src/modules/qrx/qrx_ui.h`, Vorgabe „KittyPlay“), Emblem `kittyplay_logo.h` |
| Paket | `kittyplay-1.0-qrx-<rev>.tar.xz`, Ordner `kittyplay/` (`APPS:kittyplay`), Programm `KittyPlay`, `Start` mit `Start.info`, `logo.png` |
| App Store | Katalog-ID `kittyplay`, Icon `tools/armithlon/appstore/icon_kittyplay.h` |
| User-Agent, App-ID | `KittyPlay/1.0 LibVLC/3.0.24`, `org.qrxosone.kittyplay` |

Das Logo liegt unverändert in `branding/kittyplay-logo.png` (Katze mit Player über dem Schriftzug, auf Weiß).
`branding/make-branding.py OUT` macht daraus das freigestellte Emblem (ohne Schriftzug; weißer Hintergrund per
Flood-Fill von den Rändern transparent, die schwarzen Konturen schützen das weiße Fell), `logo.png` (128 px),
`Start.info` (64 px, AROS-PNG-Icon) und `kittyplay_logo.h` (112 px auf Schwarz für das Leerlauf-Bild);
`package-appstore.sh` ruft es auf. Das App-Store-Icon: `tools/armithlon/appstore/make-icon-header.py
OUT/emblem-512.png kittyplay > icon_kittyplay.h`.

## Lizenzen

VLC: GPL-2.0-or-later (libVLC LGPL-2.1-or-later). FFmpeg: LGPL-2.1-or-later (ohne `--enable-gpl`). Die neuen Dateien
in `src/` stehen unter derselben Lizenz wie der Teil von VLC, zu dem sie gehören (Kern und Ausgaben LGPL-2.1-or-later,
Fenster und Programm GPL-2.0-or-later). Das Paket enthält die Lizenztexte; der vollständige Quellcode ist dieses
Verzeichnis zusammen mit `upstream/vlc`.
