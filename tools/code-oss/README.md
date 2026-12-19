# Code - OSS 1.148.0 für QRX OS One 64 (m68k64-unknown-aros, SMP)

Code - OSS (die Open-Source-Basis von Visual Studio Code, https://github.com/microsoft/vscode, MIT)
als App für QRX OS One 64 (64-Bit-AROS auf dem 68100EC64, mehrere Kerne), mit einem Paket für den
QRX App Store.

## Aufbau

Code - OSS ist eine Electron-Anwendung: Chromium mit V8 und Node.js. V8 hat kein m68k-Backend, also
gibt es auf QRX OS One weder Electron noch Node.js. Was es gibt, ist **ThunderCat** (Gecko 153.8 für
QRX OS One 64, `tools/armithlon/spidermonkey`) mit dem eigenen m68k64-JIT für SpiderMonkey. Der Port
nimmt daher den Weg, den Code - OSS selbst für den Browser vorsieht, und ersetzt den Node.js-Teil durch
ein natives Programm:

```
ThunderCat (Gecko, ein Prozess)                  qrxcode-server (C, AROS 64, nativ)
 ├─ Workbench (vscode-web, minifiziert) ──HTTP──► statische Dateien (RAM-Cache, immutable)
 ├─ Extension-Host (Web Worker)                   /api/<token>/…
 │   └─ qrx-host (eingebaute Web-Extension) ────► Dateisystem  (dos.library: ExAll, Open/Read/Write)
 │        FileSystemProvider "qrx:"               Überwachung  (Snapshot-Vergleich + eigene Events)
 │        FileSearchProvider2 / TextSearchProvider2  Suche     (ein Thread pro Kern, Regex-Engine)
 │        Terminal (Pseudoterminal)               Shells       (AROS-Shell über PIPE:)
 └─ TextMate-Highlighting mit onig-js (ohne WebAssembly)
```

`qrx:/Work/src/main.c` ist `Work:src/main.c`; `qrx:/` listet Volumes und Assigns. Dateinamen sind
auf AROS ISO-8859-1, in der Workbench UTF-8; der Server wandelt beides.

## Getrennt: Upstream, Patches, eigener Code

| Ort | Inhalt |
| --- | --- |
| `upstream/code-oss/` | unveränderte Quelle von Code - OSS 1.148.0 (`git archive` des Tags) und die npm-Archive für onig-js, mit `SHA256SUMS` |
| `patches/0001-product-qrx-os-one.patch` | `product.json`: Name, Open VSX als Extension-Galerie, freigeschaltete API-Vorschläge für `qrx-host`, keine Webviews vom Microsoft-CDN, kein Voice-Dienst, keine Marketplace-Extensions im Build (Debugger-Begleiter für Node.js/Chrome) |
| `patches/0002-web-build-without-unused-extensions.patch` | `build/lib/extensions.ts`: Mermaid (67 MB), GitHub-/Microsoft-Anmeldung und Simple Browser nicht im Web-Build |
| `server/` | `qrxcode-server` (C): HTTP/1.1, Datei-API, Suche, Überwachung, Terminals; `plat_aros.c` / `plat_posix.c` (Host-Tests) |
| `extension/qrx-host/` | die eingebaute Web-Extension (reines JavaScript, kein Build-Schritt) |
| `qrx/web/` | Startseite und Start-Modul der Workbench (`vscode-web` bringt keins mit) |
| `qrx/qrxcode.json` | Workbench-Konfiguration mit Leistungs-Voreinstellungen (Vorlage, der Server setzt Port/Token/Ordner ein) |
| `onigjs/` | `onig-js`: `vscode-oniguruma`-Schnittstelle über `oniguruma-to-es` und native RegExp |
| `appstore/` | `Start`, `Browser` (AmigaDOS-Skripte), ThunderCat-Profil (`user.js`, `userChrome.css`) |
| `tests/` | `api-test.py` (HTTP-API), `run-guest-server.sh` (Server im EC64-Gast), `fs-test.c` (Dateisystem/Suche im Gast ohne Netz) |

Bereits vorhandene Arbeit wird genutzt, nicht dupliziert: ThunderCat als Laufzeit, die vorgebauten
Compiler (`prebuilt-toolchains`), `libqrxaroscompat` (Sockets über die Host-Tür, Pipes; aus
`tools/armithlon/rust/compat`), die Header-Ergänzungen des VLC-Ports, das Gast-Startgerüst aus
`tools/armithlon/rust/tests/run-guest.sh` und `aros-qrx/boot`.

## Icon

Das Paket nimmt das Icon von Code - OSS selbst (`resources/linux/code.png` der Quelle, MIT):
`package-appstore.sh` erzeugt daraus `logo.png` (128 px) und `Start.info` (64 px, AROS-PNG-Icon wie
bei GIMP und ThunderCat). Das Logo von Visual Studio Code ist eine Marke von Microsoft und gehört
nur zu Microsofts eigenem Produkt; es ist nicht im Paket.

## Bauen

Voraussetzungen: die Compiler aus `prebuilt-toolchains` unter `/opt/qrx-os-one`
([docs/armithlon/prebuilt-toolchains.md](../../docs/armithlon/prebuilt-toolchains.md)), auf dem Bau-Rechner
curl, xz, patch, ein C-Compiler; Netz zu nodejs.org und zur npm-Registry (nur für den Web-Build).

```sh
export CODE_WORK=/opt/src/qrxcode              # Arbeitsverzeichnis (Vorgabe)
tools/code-oss/fetch.sh                        # Quelle prüfen, auspacken, Patches; Node.js 24.22.1 (SHA-256)
tools/code-oss/build-web.sh                    # pnpm install (ohne Electron), gulp vscode-web-min, onig-js (~3 min)
tools/code-oss/build-server.sh                 # qrxcode-server für m68k64-unknown-aros
tools/code-oss/build-server.sh host            # dasselbe für den Bau-Rechner (Tests)
tools/code-oss/package-appstore.sh OUT [rev]   # OUT/qrxcode-1.148.0-qrx64-<rev>.tar.xz, Größe und SHA-256
```

Der Web-Build ist JavaScript und damit architekturunabhängig; er läuft auf dem Bau-Rechner. Nur
`qrxcode-server` wird für m68k64 übersetzt (`-O3 -mhard-float`, ohne Frame-Pointer und Stack-Protector,
Frames unter 32 KB wie beim VLC-Port).

## Tests

```sh
# Server auf dem Bau-Rechner, alle API-Aufrufe
$CODE_WORK/build/qrxcode-server.host --token t --port 8341 --idle-exit 5 /tmp/p &
python3 tools/code-oss/tests/api-test.py 8341 t host /tmp/p

# Server im QRX-OS-One-64-Gast (qrxboot, 2 EC64-Kerne); der Host fragt über die Loopback-Tür an
QRXBOOT=<engine-build>/qrxboot tools/code-oss/tests/run-guest-server.sh $CODE_WORK/build/qrxcode-server
```

`qrxboot` entsteht aus `upstream/armithlon/2.6/engine` (`cmake -DQRX_ENABLE_MUSASHI=ON`, Ziel `qrxboot`;
unter Linux mit EGL-, GL-, Vulkan-, ALSA-, DRM- und SDL2-Headern).

## Stand (19.12.2026): die Workbench läuft in ThunderCat in QRX OS One 64

`tests/run-qrxos64.sh` startet QRXCode im kompletten Desktop-System der Distribution (`qrxos64` aus
`prebuilt-toolchains` 5684e575, `qrx_ec64_run` aus dem aktuellen Engine-Stand, 2 Kerne, 4 GB): ThunderCat
und QRXCode aus ihren App-Store-Archiven in `SYS:Apps`, ein kleines C-Projekt in `SYS:Projects/hello`,
Start über die Startup-Sequence. **Ergebnis:** die Workbench steht im ThunderCat-Fenster, mit Explorer
(`hello [QRX]`, `src`, `README.md`), Statusleiste „QRX OS One“ und laufendem Extension-Host; die
qrx-host-Extension liest das Projekt über `qrxcode-server` (stat/ls/read, Long-Poll für Ereignisse).
Erster Start: Server bereit nach < 2 min (Boot eingeschlossen), Bundle geladen, Extension-Host nach
≤ 6 min, Explorer mit Projekt nach ≤ 8 min.

Dafür behoben (Paket-Revision 3):

- **Startadresse ohne `?`/`=`:** Der Server übergab ThunderCat `http://127.0.0.1:PORT/?tkn=…`.
  AmigaDOS' Argumentauswertung (`.key` in `Execute`) nimmt so ein Argument nicht, das `Browser`-Skript
  startete ThunderCat mit dem wörtlichen Platzhalter. Jetzt `/t/<token>` (setzt das Cookie, leitet auf
  `/` um; `?tkn=` geht weiter). Im Gast geprüft mit einem Testprogramm.
- **Kein „Unresponsive script“:** Die Ausführung des 25-MB-Bundles dauert auf dem emulierten Kern
  Minuten; Geckos Watchdog hielt sie mit einem Dialog an. `user.js`: `dom.max_script_run_time = 0`.
- **Firefox-Hintergrunddienste aus** (Remote Settings, Nimbus, Top Sites, Add-on- und Blocklist-Updates,
  Captive-Portal- und Konnektivitätsprüfung): sie suchten das Netz und rechneten während des Starts.
  Mit ihnen brach in einem Lauf Geckos Thread „IPC I/O Parent“ ab; ohne sie trat das nicht wieder auf.
- **Leerlauf-Ende erst, wenn die Workbench läuft** (erster API-Aufruf), vorher 30 Minuten: der erste
  Start lässt den Server zeitweise ohne Verbindung.
- `Start ... VERBOSE`: der Server protokolliert jede Anfrage, ThunderCats Ausgabe geht nach
  `T:qrxcode-browser.log` (`--browser-log`).

## Stand (15.12.2026): App Store und Distribution

- **Paket `qrxcode-1.148.0-qrx64-2.tar.xz`** (seit 19.12. Revision 3, siehe oben) (App-Store-Name QRXCode, id `qrxcode`, Kategorie Develop,
  m68k64) in `dist/appstore/` und im Katalog (`tools/armithlon/pi/image/rootfs/qrx/appstore/catalog.tsv`);
  ab dem nächsten Snapshot vorinstalliert (x86-Bundle `SYS:Apps/qrxcode`, Pi `/data/user/Apps64/qrxcode`).
  Die Release (jetzt `appstore-qrxcode-1.148.0-3`) legt der Nutzer an.
- Gebaut gegen das aktuelle AROS 64 (`prebuilt-toolchains` 5684e575: RAM über 2 GB, Out-of-memory-Fix,
  SMP-Fixes) und getestet mit `qrxboot` aus dem aktuellen Engine-Stand (schnellerer EC64-JIT):
  `run-guest-server.sh` 3× mit 2 Kernen, 2× mit 4 Kernen und 1× mit 4 GB Gast-RAM, alle API PASS;
  das Paket selbst im Browser-Test (Workbench, Highlighting, Terminal).
- `env.sh` liest den Linker-Pfad, den `collect-aros` fest eingebaut hat, aus dem Programm (er ist je
  AROS-64-Build verschieden).
- `Start`: `Assign PIPE: EXISTS` statt `EXISTS PIPE:` (wie ThunderCats Start seit 7c7479b0; sonst ein
  „Mount Failure“-Requester). `NOTICE` mit Herkunft und Lizenzen im Paket.

## Stand (01.12.2026)

- **SMP-Gegenprobe auf dem korrigierten AROS 64** (`prebuilt-toolchains` f5fa148 mit den SMP-Fixes
  aus 87ebaa4, `qrxboot` aus dem aktuellen Engine-Stand): `run-guest-server.sh` 3× mit 2 Kernen,
  2× mit 4, 1× mit 8 Kernen – **6/6 API PASS**, keine „supervisor mode“-Meldung, kein Software Failure.
  Ein Lauf (Boot, alle Tests, Ende) dauert 22 s (2 Kerne) bis 32 s (8 Kerne).
- Suche: Worker-Threads entstehen jetzt nach Bedarf (einer pro 8 wartende Dateien, höchstens einer
  pro Kern) statt sofort einer pro Kern; kleine Suchen sparen den Thread-Start. Auf dem Host bleibt
  die Parallelität für große Bäume (Code-OSS-`src`, warm: 1 Thread 197 ms, 4 Threads 85 ms).
- Gemessene Einzelaufrufe im Gast: `stat` 13–17 ms, `grep` im Testprojekt 34–81 ms (2 Kerne). Mit 8
  emulierten Kernen auf dem 4-CPU-Bau-Rechner wird alles ~10× langsamer, auch `stat`: die Kerne
  teilen sich die Host-CPUs.
- `qrxcode-server.c` baut mit beiden SDK-Ständen (das neue deklariert die Socket-Funktionen selbst).
- **Statische Mutexe:** AROS 64s libpthread richtete statisch initialisierte Mutexe/Condvars beim
  ersten Gebrauch ohne Sperre ein (zwei Threads gleichzeitig: zerstörter Semaphor, Hänger auf 2+
  Kernen; im SDK behoben mit aros-qrx 4f568b4). Der Server initialisiert alle seine Sync-Objekte
  jetzt in `main`, bevor ein Thread startet, und ist damit mit jedem SDK sicher. Danach erneut
  7/7 API PASS (4× 2 Kerne, 3× 4 Kerne).

## Stand (29.11.2026)

- **Gast (qrxboot, AROS 64 aus `prebuilt-toolchains`, 2 Kerne): API PASS.** `qrxcode-server` läuft
  in QRX OS One 64 und beantwortet über die Host-Tür alle Aufrufe der Extension: stat, ls (auch `/`:
  Volumes und Assigns), read/write mit Umlauten im Namen, mkdir, cp, mv, rm (rekursiv), Watch-Events,
  grep (wörtlich, Regex, Wortgrenzen, Groß/klein, Include/Exclude-Globs) auf beiden Kernen, Dateisuche,
  Seite mit Token-Cookie, Ablehnung fremder Host-Header und falscher Token, eine AROS-Shell mit Prompt
  (`QRXSYS:Work/proj>`), Ende ohne Browser nach `--idle-exit`. Einzelne Aufrufe brauchen 10–60 ms.
- **Workbench (Chromium mit abgeschaltetem WebAssembly, wie ThunderCat), aus dem fertigen Paket:**
  Explorer nach ~2 s, Editor mit TextMate-Highlighting über onig-js, Textsuche über den Server,
  Terminal („QRX: New Shell“).
- Die Workbench in ThunderCat im Gast: siehe Stand 19.12.2026.

### Im Gast gefundene und behobene Punkte

- **afs-handler des AROS-64-Builds:** `ExNext` beginnt nach dem letzten Eintrag wieder vorn
  (endlose Verzeichnisliste). Der Server liest Verzeichnisse mit `ExAll` und bricht bei einem
  wiederholten Namen ab (gilt für beide Wege). Gehört eigentlich in den Handler.
- **Größe aus dem Verzeichnis:** kann hinter dem Dateiinhalt zurückliegen; Suche liest bis EOF.
- **Kein `C:Shell` in AROS 64:** Shells startet der Server wie `NewShell` (`SystemTags` mit leerem
  Befehl, `SYS_UserShell`) auf zwei `PIPE:`-Kanälen.
- **Threads beim Programmende:** AROS mag keine Threads, die `main` überleben; der Server beendet
  den Watcher und die Terminals, bevor er zurückkehrt.
- **`libqrxaroscompat` in `prebuilt-toolchains`** ist älter als die Quellen (ohne `qrx_host_random`,
  `qrx_pipe_name`); `build-server.sh` übersetzt die benötigten Teile aus `tools/armithlon/rust/compat`.

## Leistung

Was auf dem emulierten 68100EC64 Zeit kostet, ist vor allem das Parsen von JavaScript und Dateizugriffe
durch den emulierten Handler. Deshalb:

- **Bytecode-Cache von Gecko** (`user.js`: `dom.script_loader.bytecode_cache.strategy = -1`): der
  kompilierte Bytecode der Workbench wird mit dem HTTP-Cache gespeichert; der Server liefert statische
  Dateien mit `Cache-Control: immutable` unter einem Pfad, der sich mit jedem Build ändert.
- **Minifizierter, gemangelter Build** (`vscode-web-min`), ohne das zweite 25-MB-Bundle (Agent Sessions),
  ohne Source Maps, ohne Mermaid (67 MB) und weitere ungenutzte Extensions: 124 MB statt 237 MB, 1937 Dateien.
- **Native Suche** in C auf allen Kernen (ein Walker, N Worker, Horspool für wörtliche Suche,
  Backtracking-Regex mit Schrittbudget, Binärdateien übersprungen), Dateiliste für Quick Open gecacht.
- **Verzeichnisse mit `ExAll`** (Typ, Größe, Datum für viele Einträge pro Paket), Dateien über
  `dos.library` direkt, statische Dateien im RAM-Cache des Servers (`--cache`, Vorgabe 96 MB).
- **Kein WebAssembly nötig:** onig-js übersetzt jede Grammatik-Regel einmal in eine native RegExp.
- **Voreinstellungen für langsame Rechner** (`qrxcode.json`): keine Minimap, Animationen, Smooth
  Scrolling, Code Lenses, semantisches Highlighting, Klammerfärbung, Sticky Scroll; Telemetrie und
  KI-Funktionen aus; Terminal ohne GPU.
- **Weniger Arbeit im Browser:** Kein Tab-/Adressleisten-Chrome (`userChrome.css`), kein Prefetch,
  kein Safe Browsing, keine Updates.

## Offen

- Startzeit weiter senken (zweiter Start mit Bytecode-Cache, siehe Stand 19.12.2026).
- ^C in der AROS-Shell (der Prozess hinter `SystemTags` ist dem Server nicht bekannt).
- Webviews (Markdown-Vorschau) brauchen Service Worker in ThunderCat.
- Dateiüberwachung über `StartNotify` statt Snapshots, wo der Handler es kann.
