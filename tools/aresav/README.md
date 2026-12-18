# ARES AV: ClamAV 1.5.4 für QRX OS One 64 (m68k64-unknown-aros)

**ARES AV** ist der Virenscanner von QRX OS One 64 (64-Bit-AROS auf dem 68100EC64, SMP): die Scan-Engine von
ClamAV 1.5.4 (libclamav, C und Rust) als natives Programm, mit eigenem schlanken Fenster, Kommandozeile,
Quarantäne, Signatur-Updates über den Host und einem Paket für den QRX App Store. ARES AV ist fester Teil der
Distribution (`SYS:ARES`, Startmenü „ARES AV“, Home-Menü, Terminal `ares`/`antivirus`) und ersetzt dort den
Platzhalter `ARESAntivirus` des 32-Bit-Systems.

| ![Übersicht](../../docs/armithlon/screenshots/aresav-overview.png) | ![Prüfung mit Funden](../../docs/armithlon/screenshots/aresav-scan.png) |
| --- | --- |
| Übersicht | Prüfung (EICAR-Testdatei, auch in ZIP und tar.gz) |
| ![Updates](../../docs/armithlon/screenshots/aresav-updates.png) | ![Einstellungen](../../docs/armithlon/screenshots/aresav-settings.png) |
| Signaturen und Updates | Einstellungen |

(QRX OS One 64 im EC64-Gast, 800 × 600, 29.11.2026, `tests/run-guest.sh` mit `QRX_GUI=1`. Im Gast gibt es nur den
Topaz-Font; mit Open Sans zeichnet ARES AV dieselben Seiten in Open Sans.)

## Name

Der Name ARES AV statt „ClamAV“ ist **rechtlich nicht zwingend, aber richtig**:

- **Lizenz (GPL-2.0):** Die GPL verlangt keine Umbenennung. Verlangt sind: Quelltext und Änderungen offen (hier:
  `upstream/clamav` + `tools/aresav`), Copyright- und Lizenzhinweise erhalten (`COPYING-*` im Paket), das
  Ergebnis wieder unter der GPL-2.0. Das ist erfüllt; ARES AVs eigener Code steht ebenfalls unter GPL-2.0.
- **Marke:** „ClamAV“ ist eine eingetragene Marke von Cisco Systems. Ein verändertes, selbst verteiltes Produkt
  darf nicht so heißen, als käme es von Cisco. Deshalb ein eigener Name (wie KittyPlay für VLC, ThunderRaven für
  Thunderbird, PawCAD für FreeCAD in diesem Repository). Erlaubt und so umgesetzt ist der sachliche Hinweis
  „mit der ClamAV-Engine“ / „based on ClamAV“ samt Markenhinweis (Fenster-Untertitel, `ARESAV INFO`,
  `README-package.txt`).
- **Signaturen:** Die offiziellen Datenbanken (main/daily/bytecode.cvd) gehören Cisco Talos. Sie werden **nicht**
  mit ARES AV verteilt, sondern vom Rechner des Benutzers geladen (Host-Skript, `ARESAV UPDATE`). Ciscos
  Nutzungsregeln für den Spiegel (nicht öfter als einmal pro Stunde prüfen) hält das Skript ein; es meldet sich
  mit eigenem User-Agent („ARES-AV/…“), nicht als freshclam.

(Keine Rechtsberatung; für einen kommerziellen Vertrieb ist eine Prüfung der Markenfrage durch einen Anwalt sinnvoll.)

## Quellen und Änderungen

| Ort | Inhalt |
| --- | --- |
| `upstream/clamav/` | die unveränderten Archive: ClamAV 1.5.4 (Debian-„dfsg“, mit allen Rust-Crates), OpenSSL 3.5.5, libmspack 0.11, drei Rust-Crates; `SHA256SUMS`, `README.md` |
| `tools/aresav/patches/` | Änderungen an ClamAV und OpenSSL als je ein Patch (`make-patches.sh` schreibt sie) |
| `tools/aresav/crates/` | `extract-hunks.py` (holt die AROS-Änderungen an errno, getrandom, rustix, libc aus dem ThunderRaven-Patch) und kleine eigene Crate-Patches (`filetime`) |
| `tools/aresav/openssl/` | OpenSSL-Zielbeschreibung `qrx-aros-m68k64` |
| `tools/aresav/src/` | ARES AVs eigener Code: `ARESAV.c` (Fenster, DAEMON, Port „ARES“), `ares_cli.c` (Shell), `ares_engine.c` (libclamav, Threads, Quarantäne, Einstellungen, Host), `ares_unrar.c` (RAR über libarchive), `ARESAntivirus.c` (alter Name), `ares_logo.h` |
| `tools/aresav/branding/` | das ARES-AV-Logo und `make-logo-headers.py` (Emblem, Wortmarke, App-Store-Icon, `Start.info`) |
| `tools/aresav/host/ares-signatures` | Host-Seite der Updates (`/qrx/netctl ares-…`, Dienst 11) |
| `tools/aresav/tests/` | Gast-Tests (`run-guest.sh`, Testdateien, EICAR- und Hash-Testsignaturen) |
| `upstream/armithlon/2.6/engine/full68k/qrx_hash_door.c` | die Host-Tür der Engine: MD5/SHA-1/SHA-256/SHA-512 nativ (Dienst 15), Test `tests/hash_door_tests.c` |

**Wiederverwendet statt neu gemacht:** die Compiler und AROS 64 aus `prebuilt-toolchains`; die Paket-Skripte des
GIMP-Ports für zlib, bzip2, xz, pcre2, libxml2, json-c, `qrx-iconv` und libarchive (RAR) (`tools/gimp/build.sh`, Archive aus
`upstream/gimp`) samt seinen Cross-Wrappern und der CMake-Toolchain; der Rust-Port (`tools/armithlon/rust`:
Zielbeschreibung, std, `libc`-AROS-Patch, `build-target-std.sh`); die AROS-Patches für rustix, getrandom, errno,
libc aus dem ThunderRaven/Gecko-Port; der Zeichenstil von Aura/App Store; die Host-Steuerung (Dienst 11) und
der Download-Ablauf von Auras Modellen; Paketierung und Katalog des App Store.

## Bauen

Voraussetzung: die Compiler aus `prebuilt-toolchains`, ausgepackt nach `/opt/qrx-os-one`
([docs/armithlon/prebuilt-toolchains.md](../../docs/armithlon/prebuilt-toolchains.md)); auf dem Bauhost cmake, ninja,
Python 3 mit Pillow, perl.

**Toolchain-Stand:** ab `prebuilt-toolchains` 5684e57. Dessen LLVM enthält zwei Codegen-Korrekturen, die
libclamav treffen können: `10ccb6b` (eine durch `if (n)` abgesicherte Division wurde vor die Prüfung gezogen und
lief mit Divisor 0: bei einer präparierten Datei ein Absturz des Scanners) und `c806671` (ein End-Aufruf gab eine
kleine Struktur als `int` weiter). Das App-Store-Paket ist damit gebaut (18.12.2026); ein mit einer älteren
Toolchain gebautes ARES AV neu bauen. `collect-aros` sucht `ld.lld` in einem fest eingebauten `tc/bin`-Pfad, der
je nach Toolchain-Stand anders ist; `env.sh` liest ihn aus `collect-aros` und legt dort den Link an (ein
echtes Verzeichnis an dieser Stelle bleibt unberührt).

```sh
export ARES_WORK=/opt/src/qrxaresav      # Arbeitsverzeichnis (Vorgabe)
tools/aresav/fetch.sh                    # Archive prüfen, auspacken, Patches, AROS-Crates, Cargo-Konfiguration
tools/aresav/build-deps.sh               # zlib, bzip2, pcre2, libxml2, json-c, iconv (GIMP-Skripte), OpenSSL, libmspack,
                                         # Rust-std für m68k64 und proc_macro für den Host (einmalig)
tools/aresav/build-clamav.sh             # libclamav (C + Rust), statisch
tools/aresav/build-ares.sh               # ARESAV und der Systemordner in $ARES_OUT (= SYS:ARES)
tools/aresav/package-appstore.sh OUT 1   # OUT/aresav-1.0-qrx64-1.tar.xz, Größe und SHA-256 für den Katalog
```

Ins System: `QRX_ARES=$ARES_OUT tools/armithlon/build-qrxos64.sh …` legt `SYS:ARES` an, `C:ARESAntivirus`
und die Zeile für „beim Start bereithalten“ in die Startup-Sequence. Der Desktop (`build-desktop.py`,
`desktop/qrx_shell.c`) startet ARES AV aus Startmenü, Home-Menü und Terminal; läuft es schon, holt er nur das
Fenster nach vorn (Port „ARES“), statt die 42 MB neu zu laden. Das Pi-Image (`pi/image/mkrootfs.py`) bringt das
Host-Skript nach `/qrx/ares/signatures`, `netctl ares-*` ruft es auf.

Tests im Gast (x86-64-Referenzmaschine, `qrx_ec64_run`, siehe `tests/run-guest.sh`):

```sh
QRX_GUI=1 tools/aresav/tests/run-guest.sh 400 "SYS:ARES/ARESAV SCAN SYS:Test"
QRX_GUI=1 OUT=/tmp/ares tools/aresav/tests/run-guest.sh 200 "Run >NIL: SYS:ARES/ARESAV
Wait 150"                                # Fenster, Bild am Ende in /tmp/ares.ppm (ARES_VIEW 1-5, ARES_SCAN Pfad)
```

## Programm

Ein Programm, `SYS:ARES/ARESAV`, ein geladener Signatursatz:

- **Fenster** (ohne Argumente): Übersicht (Status, Signaturen, letzte Prüfung), Prüfen (Schnell: System,
  Programme, Home; Vollständig: alle Laufwerke; Auswahl per ASL-Requester), Quarantäne, Updates, Einstellungen.
  Gezeichnet in einen ARGB-Puffer, ein `WritePixelArray` pro Bild, ohne Toolkit; nur Intuition, Graphics,
  Diskfont, ASL. Farben aus dem Logo (Navy, Stahl, Elektroblau). Tasten 1–5, Esc, Cursor hoch/runter.
- **Port „ARES“**: Wer das Fenster hat oder als `ARESAV DAEMON` läuft, beantwortet Scans anderer Programme
  mit der schon geladenen Engine (Shell, `C:ARESAntivirus`, QRX Web's Download-Prüfung) und bringt sein Fenster
  nach vorn, statt ein zweites ARES AV zu laden.
- **Shell:** `ARESAV SCAN [QUARANTINE] [THREADS n] PFAD…`, `ARESAV DATEI` (Rückgabe 0 sauber, 10 Fund,
  20 Fehler, wie das alte ARESAntivirus), `ARESAV UPDATE`, `ARESAV INFO`.
- **Beim Systemstart bereithalten**: legt `SYS:ARES/Autostart` an; die Startup-Sequence startet dann
  `ARESAV DAEMON`, die Signaturen laden im Hintergrund. Schließen des Fensters lässt die Engine dann geladen.
- **Quarantäne:** Funde werden nach `SYS:ARES/Quarantine` verschoben und mit XOR verwürfelt (laufen nicht,
  werden nicht erneut gemeldet), mit Herkunft, Name und Zeit; Wiederherstellen und Löschen im Fenster.
- **Updates:** `ARESAV UPDATE`/„Jetzt aktualisieren“ → Host-Steuerung (Dienst 11) → `ares-signatures`: prüft die
  Versionen im DNS-Eintrag `current.cvd.clamav.net` wie freshclam und lädt nur Neueres (main, daily, bytecode
  und ab ClamAV 1.5 die `.sign`-Dateien) nach `SYS:ARES/Signatures`. libclamav prüft beim Laden die Signatur
  jeder Datenbank (`SYS:ARES/Certs/clamav.crt`). Ohne Host: `.cvd`-Dateien von Hand dorthin kopieren.
  `QRX_ARES_MIRROR=URL` auf dem Host nimmt einen eigenen Spiegel (z. B. cvdupdate).

## Leistung

- **Alle Kerne:** Ein Verzeichnis-Thread listet die Dateien, *n* Scanner-Threads (`qrx_usable_cores`-Logik:
  Board-Register `$31C`/`$3C0`, Einstellung „Kerne“) prüfen sie parallel gegen **einen** kompilierten
  Signatursatz (libclamav scannt thread-sicher auf einer Engine). 8 MB Stack je Scanner (verschachtelte Archive).
- **Code:** `-O3`, ohne Frame-Pointer und Stack-Protector, `-mhard-float` (die FPU des EC64 für die wenigen
  Gleitkommastellen), Rust mit `opt-level=3`, einer Codegen-Unit; OpenSSL ohne Assembler (es gibt keinen für m68k),
  statisch gelinkt.
- **Zeit:** aus der Mikrosekunden-Uhr des Boards (`$300`), ein Speicherzugriff.
- **Engine einmal laden:** Das Laden der vollen Signaturen ist das Teure (Millionen Signaturen, Aho-Corasick-
  Bäume). ARES AV lädt sie einmal pro Sitzung (oder beim Start im Hintergrund) und bedient alle Scans des
  Systems damit über den Port „ARES“; libclamavs Cache sauberer Dateien (SHA-256) gilt dann auch über
  Prüfungen hinweg.
- **Hashes auf dem Host (Dienst 15, neu):** libclamav bildet von jeder Datei und jeder entpackten Ebene
  SHA-256 (Cache sauberer Dateien, FP-Prüfung), dazu MD5/SHA-1 für Hash-Signaturen. Auf dem emulierten EC64
  war das der größte Einzelposten. OpenSSLs Blockfunktionen (`md5/sha1/sha256/sha512_block_data_order`)
  geben die Blöcke jetzt an die Engine (`upstream/armithlon/2.6/engine/full68k/qrx_hash_door.c`), die sie
  nativ rechnet; der Zustand bleibt im Gast-RAM (Patch `crypto/qrx_hashdoor.h` in OpenSSL). Ohne den Dienst
  (ältere Engine, `QRX_HASH_DOOR_OFF=1` auf dem Host, `OPENSSL_QRX_HASH_DOOR=0` im Gast) rechnet der Gast wie
  vorher. `tests/hash_door_tests.c` der Engine prüft alle vier Verfahren gegen die Testvektoren; im Gast:
  8 MB SHA-256 in 139 ms statt 3784 ms (27×), Ergebnis bitgleich mit dem Host.
- **OpenSSL 3 richtig benutzt:** libclamavs Hash-Funktionen legten bei *jedem* Aufruf einen neuen
  OpenSSL-Bibliothekskontext an und holten den Digest per Namenssuche (Provider laden, Strings formatieren,
  Sperren: auf zwei Kernen gegeneinander). Jetzt ein gemeinsamer Kontext und ein geholter Digest je
  Verfahren (`crypto.c`), und Updates in 1-MB-Stücken statt in 64-Byte-Blöcken.
- **Bytecode-Signaturen** laufen im Interpreter (ClamAVs LLVM-JIT ist für m68k64 nicht gebaut); abschaltbar.

Gemessen am 29.11.2026 auf der x86-64-Referenzmaschine (`qrx_ec64_run`, 2 EC64-Kerne, 2048 MB), Testsignaturen
(EICAR), 332 Dateien / 9,2 MB (200 Zufallsdateien, die Programme und Bibliotheken von AROS 64, EICAR einzeln, in
ZIP, in tar.gz):

| Stand | 1 Thread | 2 Threads (`QRX_EC64_SMP_SPREAD=1`) |
| --- | --- | --- |
| libclamav wie geliefert | 25,2 s | 31,0 s (langsamer: Sperren in OpenSSL und im Speicher) |
| + ein OpenSSL-Kontext, Digests einmal geholt, große Hash-Stücke | 13,5 s | 4,9 s |
| + Hashes auf dem Host (Dienst 15) | **6,9 s** | **3,1 s** (107 Dateien/s) |

Profil danach (`run-guest.sh` mit `PROFILE`, `tools/armithlon/ec64prof.py`): keine einzelne Funktion über 3 %;
Mustersuche (`cli_bm_scanbuff`, `cli_ac_scanbuff`), Typerkennung, AROS' Speicherverwaltung und Spinlocks,
das Lesen über hostfs. Ein Fehler in AROS' pthread (siehe unten) ließ vorher den ersten Scanner-Thread nie enden.

## RAR (frei, mit libarchive)

ClamAV entpackt RAR mit der UnRAR-Bibliothek von RARLAB. Deren Lizenz verbietet, den Code zum Nachbau eines
RAR-Packers zu nutzen, und gilt deshalb als unfrei; Debians Archiv lässt sie weg. ARES AV nimmt stattdessen die
RAR-Leser von **libarchive** (BSD-Lizenz, aus der Formatbeschreibung geschrieben, nicht aus RARLABs Code),
schon im Repository für den GIMP-Port (`upstream/gimp/libarchive_3.8.11`, gebaut mit `tools/gimp/pkgs`):
`src/ares_unrar.c` setzt ClamAVs UnRAR-Schnittstelle (`libclamunrar_iface`: öffnen, Kopf lesen, entpacken,
überspringen, schließen) darauf um; libclamav ruft sie statisch gelinkt auf (`UNRAR_LINKED`), ohne Änderung an
ClamAV selbst. CRC32 und Kompressionsmethode jedes Eintrags, die libclamav mit Container-Signaturen (`.cdb`)
vergleicht, liest ein kleiner eigener Parser aus den RAR4- und RAR5-Dateiköpfen, weil libarchive sie nicht
herausgibt.

Geht: RAR 1.5 bis 4.x (auch RAR 2.9/3.x komprimiert, solid) und RAR5 (komprimiert, solid, mit Filtern),
Verzeichnisse, verschachtelte Archive (ZIP im RAR …), CRC/Methode für `.cdb`. Verschlüsselte Einträge und
Archive mit verschlüsselten Köpfen werden wie bei UnRAR als verschlüsselt gemeldet (für die Heuristik
„verschlüsselte Archive“), aber nicht entpackt – UnRAR könnte das ohne Passwort auch nicht. Nicht: mehrteilige
Archive über den ersten Teil hinaus, RAR-Kommentare.

Geprüft im Gast (`tests/make-testfiles.sh`): EICAR in RAR4 und RAR5 (`tests/make-rar.py`, ein eigener kleiner
Schreiber für gespeicherte Einträge nach der Formatbeschreibung, `bsdtar` liest sie), EICAR in einem ZIP in einem
RAR5, und komprimierte Archive aus libarchives Testsuite (`tests/rar-samples.py`: RAR 3, RAR5, RAR5 solid),
gefunden über Hash-Signaturen der Dateien *in* den Archiven (`tests/ares-test-rar.hsb`): das geht nur, wenn
richtig entpackt wurde. CRC32 im Gast bitgleich mit dem Host.

## AROS-Fehler und Anpassungen

1. **Deadlock beim Thread-Ende in AROS' pthread, in AROS behoben** (`compiler/pthread/pthread_create.c`,
   `StarterFunc`): AROS rief die TLS-Destruktoren auf, während es `tls_sem` geteilt hielt. Ein Destruktor, der
   einen Key anlegt (`pthread_key_create` will `tls_sem` exklusiv), wartete auf sich selbst. Rusts std tut genau
   das auf Zielen ohne natives TLS: `thread_local::os::destroy_value` ruft `guard::enable()`, das beim ersten Mal
   seinen `CLEANUP`-Key anlegt. Der erste Thread, der ein Rust-Thread-Local benutzt hatte, endete nie, und weil
   `tls_sem` gehalten blieb, hingen danach alle Threads beim nächsten `pthread_key_create`. Betraf jedes
   Rust-Programm mit Threads auf QRX OS One 64. **Korrektur** im AROS-Patch
   (`tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-m68k64.patch`): die Sperre nur zum Lesen von Destruktor und Wert,
   der Aufruf ohne sie. `libpthread.a` ist statisch: `tools/armithlon/aros-qrx/build-pthread.sh` baut nur sie
   neu und setzt sie in ein vorhandenes AROS 64 ein; `build-deps.sh` tut das, wenn das SDK die Korrektur noch
   nicht hat (Marke `lib/libpthread.qrx`: ein Hash des pthread-Teils des Patches, so kommt auch jede spätere
   pthread-Korrektur an, etwa die für statisch initialisierte Mutexe auf SMP vom 1.12.2026, die ARES AV über
   libclamav, OpenSSL und seine eigenen Sperren betrifft). ARES AV braucht dafür keine eigene Umgehung mehr (vorher ein Vorrat
   an Keys mit `--wrap`). Geprüft: ARES AV ohne Umgehung, drei Prüfungen mit Scanner-Threads nacheinander in
   einem Systemstart, jeder Thread endet.
2. **`readdir` liefert `d_ino` 0**: libclamav übersprang solche Einträge (keine Datenbank gefunden, Archive
   nicht entpackt). Makro `CLI_DENT_INO` in `others.h`.
3. `stat64`/`O_LARGEFILE`: auf LP64 unnötig, abgeschaltet; `net/if.h` zieht unter AROS `exec/types.h` (Namens-
   konflikt `TEXT` in `mbox.c`); OpenSSL nimmt auf AROS das XSI-`strerror_r`.
4. Rust: `bindgen` war eine normale statt einer Build-Abhängigkeit (zog clang-sys, libloading und rustix 0.38 ins
   Ziel); dem Prebuilt-Rust fehlte `proc_macro` für den Host (`build-target-std.sh` mit `QRX_STD_HOST=1`).
5. Die Standardpfade in OpenSSL und libclamav zeigen auf `/SYS/ARES` (ein Präfix auf einem nicht vorhandenen
   Laufwerk ließ AROS nach dem Laufwerk fragen); ARES AV schaltet Volume-Requester ab (`pr_WindowPtr = -1`),
   eine Vollprüfung bleibt so nie an einem entfernten Datenträger stehen.

## Grenzen und offen

- **Speicher:** ARES AV schätzt vor dem Laden, wie viel RAM die Signaturen brauchen (etwa 6× die Größe der
  `.cvd`/`.cld`-Dateien, 3× bei einfachen Datenbanken, dazu 64 MB), und lädt nur, wenn so viel frei ist; sonst
  eine Meldung mit beiden Zahlen (Fenster, `ARESAV INFO`, Log), statt nach Minuten Laden zu scheitern. Bis
  d1bbe65 hielt AROS 64 bei vollem Speicher sogar ganz an (genmodule, `tools/armithlon/aros-qrx/README.md`);
  mit einem AROS 64 davor schützt die Prüfung auch davor. Seit cb8ca7a nutzt AROS 64 RAM über 2 GB: für die
  vollen Signaturen `QRX64_RAM=4096` (oder mehr) für den Gast. `ARES_MEM_CHECK=0` schaltet die Prüfung ab,
  `ARES_NEED_MB` setzt die Schätzung (Tests).
- **Volle Signaturen im Gast noch nicht gemessen:** database.clamav.net war aus der Bauumgebung nicht erreichbar.
  Erwartet: rund 1 GB RAM nach dem Laden (2048 MB Vorgabe des Gasts reichen), Ladezeit im Minutenbereich auf dem
  emulierten EC64; dafür ist „beim Start bereithalten“ da.
- **RAR ohne verschlüsselte Archive und ohne mehrteilige Sätze** (siehe „RAR“). Sonst entpackt libclamav alles
  wie gewohnt: ZIP, 7z, gzip, bzip2, xz, tar, CAB/CHM (libmspack), OLE2, PDF, HTML, Mail, PE/ELF/Mach-O,
  OneNote, Bilder (Fuzzy-Hash).
- **Kein Echtzeitschutz beim Dateizugriff:** AROS hat keine Datei-Ereignisse wie fanotify; stattdessen die
  Download-Prüfung über `C:ARESAntivirus`/Port und die geplante Prüfung über den DAEMON.
- Der Mac-Start (`launch64`) setzt noch kein `QRX_NETCTL`: dort Updates über `QRX_NETCTL=…/netctl` beim Start
  oder von Hand.
