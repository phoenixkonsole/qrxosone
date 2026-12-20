# PawHub – GitHub Desktop 3.7.1 für QRX OS One 64 (m68k64-unknown-aros, SMP)

PawHub ist der Git-Client von GitHub Desktop (https://github.com/desktop/desktop, MIT) als App für
QRX OS One 64 (64-Bit-AROS auf dem 68100EC64, mehrere Kerne), mit einem Paket für den QRX App Store.
Änderungen und Diffs, zeilenweises Stagen, Commits, Verlauf, Branches, Merge, Rebase, Cherry-Pick,
Stash, Tags, Fetch/Pull/Push/Clone, Anmeldung bei GitHub mit Token.

![PawHub in ThunderCat auf QRX OS One 64: Änderungen und Diff](../../docs/armithlon/screenshots/pawhub-qrxos64-diff.png)

*PawHub im Desktop von QRX OS One 64 (68100EC64, 2 Kerne), aus dem Desktop-Test mit Mausklicks.*

## Aufbau

GitHub Desktop ist eine Electron-Anwendung: Chromium mit V8 und Node.js, Git als eigenes Programm
(dugite), Anmeldung über den System-Browser und ein eigenes URL-Schema. Auf QRX OS One gibt es weder
Electron noch Node.js (V8 hat kein m68k-Backend) noch ein `git`-Programm (AROS hat kein `fork`). PawHub
nimmt deshalb denselben Weg wie der Code-OSS-Port (`tools/code-oss`): die Oberfläche läuft in
**ThunderCat**, alles andere in einem nativen Programm.

```
ThunderCat (Gecko, ein Prozess)                      pawhub-server (C, AROS 64, nativ)
 ├─ PawHub-Oberfläche = GitHub Desktops Renderer       /api/<token>/git   die Git-Kommandozeilen von Desktop
 │   (React, webpack target web, minifiziert)  ─HTTP─►     auf libgit2, im Prozess (gp_*.c), Ausgabe
 ├─ web/shims: Electron-Hauptprozess, Node.js-Module       byte-gleich zu git (Desktops Parser bleiben)
 │   (fs, path, child_process, crypto, …), dugite,      /api/<token>/fs/…  Dateien (dos.library, ExAll)
 │   keytar → Server                                    /api/<token>/cred  Zugangsdaten (statt keytar)
 ├─ Menüleiste im Fenster (Desktops eigenes Menü)       /api/<token>/fetch HTTPS (mbedTLS) für github.com
 └─ Highlighter-Worker (CodeMirror)                     ASL-Requester für Ordner, statische Dateien (RAM)
```

Entscheidend: GitHub Desktop ruft Git über rund 150 Kommandozeilen auf und parst deren Ausgabe
(`status --porcelain=2 -z`, `log -z --format=…`, `diff --patch-with-raw -z`, `for-each-ref`, …). PawHub
ändert daran nichts. `pawhub-server` nimmt genau diese Kommandozeilen entgegen und erzeugt dieselben Bytes
wie git (Fehlertexte eingeschlossen, auf die Desktop per Regex reagiert). Dadurch braucht Desktops
TypeScript-Code nur vier kleine Patches.

**Speicher der Oberfläche:** GitHub Desktop hält die Repository-Liste, GitHub-Konten, Pull Requests und
Issues in IndexedDB (Dexie) und seine Einstellungen in localStorage. Gecko kann auf AROS die
`storage.sqlite` des Quota-Managers nicht anlegen (`NS_ERROR_STORAGE_IOERR`, wie bei ThunderRaven). PawHub
führt deshalb beides selbst: `web/shims/storage.js` läuft vor dem Renderer, setzt `fake-indexeddb` (im
Speicher) an die Stelle von `window.indexedDB` und eine eigene `localStorage`, lädt beide aus
`SYS:Home/PawHub/Storage/indexeddb.json` und `localstorage.json` und schreibt sie nach jeder Änderung
zurück (über den Server, erst `.new`, dann umbenannt). Die Repository-Liste übersteht so auch ein
zurückgesetztes Browser-Profil.

Pfade sind in der Oberfläche und für libgit2 Unix-Pfade (`/Work/src/repo` = `Work:src/repo`); der Server
läuft dafür im *nix-Modus der AROS-C-Bibliothek (`nixmain.o`, wie GIMP).

## Getrennt: Upstream, Patches, eigener Code

| Ort | Inhalt |
| --- | --- |
| `upstream/pawhub/` | unveränderte Quellen: GitHub Desktop 3.7.1 (mit Submodulen), libgit2 1.9.7, mbedTLS 3.6.8, `SHA256SUMS` |
| `patches/desktop/0001-pawhub-product-name.patch` | Produktname PawHub in den Texten der Oberfläche (nicht in GitHubs Nutzungsbedingungen, Copilot-Texten, Links), `__PAWHUB__` |
| `patches/desktop/0002-pawhub-menu-bar.patch` | Menüleiste und Titelleiste im Fenster (unter Linux hat Desktop nur Electrons natives Menü) |
| `patches/desktop/0003-pawhub-token-sign-in.patch` | Anmeldung mit Token statt Browser-Redirect (`pawhub-token:` als OAuth-Code) |
| `patches/desktop/0004-pawhub-no-phone-home-no-linux-programs.patch` | keine Statistik-/Fehlerbericht-Pings, keine Suche nach ~60 Linux-Editoren und -Terminals |
| `patches/libgit2/0001-aros-realpath.patch` | `realpath()` der AROS-C-Bibliothek kennt keine Unix-Pfade: lexikalisch, mit Existenzprüfung |
| `patches/libgit2/0002-aros-no-filemode.patch` | AROS-Schutzbits sind keine Unix-Modi (alles „ausführbar“): wie git mit `core.filemode = false` |
| `web/make-patches.sh` | erzeugt die Desktop-Patches aus der unveränderten Quelle (dokumentiert jede Änderung, für neue Versionen) |
| `server/` | `pawhub-server`: `http.c`, `pawhub-server.c` (API, Seite, Start), `gp_*.c` (Git), `fsapi.c`, `cred.c`, `fetch.c`, `dialog_aros.c` (ASL), `tls_platform.c` |
| `web/shims/` | Ersatz für Electron und Node.js im Browser (`electron.js` mit Menü-, Kontextmenü- und Dialog-Emulation, `dugite.js`, `fs*.js`, …), `pawhub-ui.js` (Anmeldedialog) |
| `web/webpack.pawhub.ts`, `web/index.html` | Web-Build des Renderers und des Highlighters |
| `configs/pawhub-mbedtls.h` | mbedTLS: nur TLS-Client, Entropie vom Host |
| `appstore/` | `Start`, `Browser` (AmigaDOS-Skripte), ThunderCat-Profil (`user.js`, `userChrome.css`) |
| `branding/pawhub-logo.png` | das PawHub-Logo (statt GitHubs Octocat, das nicht unter der MIT-Lizenz steht) |
| `tests/` | `difftest.py` (136 Kommandozeilen gegen git), `ui-test.js` (Oberfläche in Chromium ohne WebAssembly), `run-guest-server.sh` + `guest-client.py` (Server im EC64-Gast), `pathprobe.c` |

Wiederverwendet statt dupliziert: ThunderCat als Laufzeit, die vorgebauten Compiler (`prebuilt-toolchains`),
`util.c`, `plat_aros.c`, `plat_posix.c` und `aros_shm_stub.c` des Code-OSS-Servers (Puffer, JSON,
Dateien über dos.library, Programmstart), `libqrxaroscompat` (Sockets über die Host-Tür, `getaddrinfo`,
Host-Zufall) aus `tools/armithlon/rust/compat`, `nixmain.o` wie beim GIMP-Port, das Gast-Startgerüst von
`tools/code-oss/tests/run-guest-server.sh`, `make-icon-header.py` und `add-to-catalog.sh` des App Stores.

## Bauen

Voraussetzungen: die Compiler aus `prebuilt-toolchains` unter `/opt/qrx-os-one`
([docs/armithlon/prebuilt-toolchains.md](../../docs/armithlon/prebuilt-toolchains.md)); auf dem Bau-Rechner
cmake, ninja, curl, xz, patch, Python mit PIL; Netz zu nodejs.org und zur npm-Registry (nur für den Web-Build).

```sh
export PAWHUB_WORK=/opt/src/pawhub              # Arbeitsverzeichnis (Vorgabe)
tools/pawhub/build-deps.sh                      # mbedTLS + libgit2 für m68k64 (mit patches/libgit2)
tools/pawhub/build-deps.sh host                 # dasselbe für den Bau-Rechner (Tests)
tools/pawhub/build-server.sh                    # pawhub-server für m68k64-unknown-aros (~5 MB)
tools/pawhub/build-server.sh host               # pawhub-server.host
tools/pawhub/build-web.sh                       # Node.js 24.22.2 (SHA-256), npm ci, Patches, webpack (~2 min)
tools/pawhub/package-appstore.sh OUT [rev]      # OUT/pawhub-1.0-qrx64-<rev>.tar.xz, reproduzierbar
```

`pawhub-server` wird mit `-O3 -mhard-float`, ohne Frame-Pointer und Stack-Protector übersetzt (wie die
anderen Ports); libgit2 mit `NO_MMAP` (AROS hat keine MMU, Pack-Fenster werden gelesen), SHA-1 mit
Kollisionserkennung wie git, ohne SSH.

Optional `PAWHUB_OAUTH_CLIENT_ID` beim Web-Build und `--oauth-client-id` beim Server: Anmeldung per
Device-Flow über eine **eigene** PawHub-OAuth-App. GitHub Desktops OAuth-App wird nicht verwendet.

## Revision 2 (19.12.2026)

Neu gebaut mit `prebuilt-toolchains` 5684e57: LLVM mit den Korrekturen für Division und Tail Calls, die
libpthread mit sicher eingerichteten statischen Mutexen (`_pthread_*_lazyinit`), AROS 64 mit mehr als 2 GB
RAM. Dazu:

- **Start aus dem Desktop:** `pawhub-server` läuft jetzt in einem Thread mit 1 MB Stack. Über `Run` ohne
  `Stack` gestartet, brach er sonst mit „Stack extends out of range“ ab.
- **Browser-Start:** AROS' `Execute` gibt die `.key`-Argumente eines Skripts über den Eingabepuffer der
  Standardeingabe der Shell weiter. Bei einem Skript, das ein Programm startet (Eingabe `NIL:`), oder aus
  der Boot-Shell kommen sie nicht an: `<URL>` blieb stehen (und galt obendrein als Umleitung), ThunderCat
  endete sofort. ENV: für globale Variablen gibt es im System nicht. Der Server schreibt deshalb ein
  kleines Skript (`SYS:Home/PawHub/Launch-Browser`, `Launch-Open`), das die lokale Variable `PawHubURL`
  setzt und `APPS:pawhub/Browser` bzw. `Open` in derselben Shell ausführt. Variablennamen nur aus Buchstaben
  und Ziffern: `$name_mit_unterstrich` ersetzt die Shell nicht (nur `${…}`). Links und GitHubs
  Anmeldeseite öffnet `APPS:pawhub/Open` mit dem eigenen ThunderCat-Profil des Benutzers.
  Ein nicht ersetztes `{REPOSITORY}` von `Start` übergeht der Server.
- **Speicher der Oberfläche** in Dateien statt in Geckos IndexedDB (oben); `BroadcastChannel` ist für
  die Seite ausgeblendet (Dexie meldet Änderungen dann über DOM-Ereignisse; PawHub hat ein Fenster).
- **Server endet nicht mehr unter dem offenen Fenster:** `--idle-exit` zählt offene Verbindungen. Code - OSS
  hält immer eine offen, PawHubs Seite aber schickt nichts, solange sie auf den Benutzer wartet (etwa im
  Willkommensdialog): nach 15 s endete der Server. In diesen Läufen brach Gecko danach ab („IPC I/O
  Parent“, `MOZ_CRASH` in `ipc_channel_posix.cc`). Die Seite fragt jetzt alle 5 s `ping`, `Start` gibt
  60 s. Seitdem kein Abbruch mehr.
- **ThunderCat-Profil:** keine Hilfsprozesse (Übersetzungen, ML, RDD/Utility/GMP, Netz- und GPU-Prozess),
  keine Abfragen an Mozillas Server (Region, Experimente, Remote Settings). AROS kann keine Kindprozesse
  starten.
- Der Testmodus `--git` holt seinen 64-KB-Puffer vom Heap (vorher lagen 67 KB im Stack-Rahmen von
  `server_main`).

## Tests (Stand 19.12.2026)

- **Git-Ausgabe gegen git (Bau-Rechner, git 2.43): 136/136 PASS.** `tests/difftest.py` baut Testrepos
  (leer, sauber, mit allen Änderungsarten, Umlaute im Namen, Upstream mit ahead/behind, Konflikt,
  divergierende Branches) und vergleicht die Kommandozeilen aus Desktops Quellen (status, log in allen
  Formen, rev-list, diff/diff-index/show, for-each-ref, branch, rev-parse, config, remote, tag, show-ref,
  merge-tree, interpret-trailers, worktree, submodule) Byte für Byte. Verändernde Kommandos (reset,
  update-index, checkout-index, commit, amend, branch, checkout, add/rm bei Konflikten, tag, update-ref,
  config, remote, merge, squash, rebase, cherry-pick, revert, stash, push, fetch) laufen auf getrennten
  Kopien, danach wird zusätzlich der Zustand verglichen (Status, alle Refs, Index, Stash, Config).
  Die Commits sind SHA-gleich mit gits.
- **Server im QRX-OS-One-64-Gast (qrxboot, 2 EC64-Kerne, Repository per hostfs): API PASS.**
  `tests/run-guest-server.sh`: 15 Aufrufe wie aus der Oberfläche (rev-parse, status, for-each-ref, log,
  Commit-Dateien, Diff, Tags, Branch anlegen, Stagen, Commit, Checkout, ahead/behind) sind gleich zu git
  auf einer Kopie, der Commit im Gast hat denselben SHA. Dauer je Aufruf im emulierten Gast: 16–460 ms.
  Dazu 32 Aufrufe über 8 gleichzeitige Verbindungen (je ein Server-Thread) auf dasselbe Repository:
  alle gleich zu git, ohne Fehler auf 2 und 4 Kernen.
- **SMP und libpthread (1.12.2026):** `pawhub-server` nutzt statisch initialisierte Mutexe
  (`PTHREAD_MUTEX_INITIALIZER`: Repository-Cache, Zugangsdaten, statische Dateien). AROS 64s libpthread
  richtete solche Objekte beim ersten Gebrauch ohne Sperre ein; zwei Threads gleichzeitig konnten den
  Semaphor zerstören und beide Kerne anhalten (`tools/armithlon/aros-qrx/README.md`, „pthread: statically
  initialised mutexes on SMP“). Das Paket ist mit der behobenen libpthread gelinkt (`_pthread_*_lazyinit`).
- **Oberfläche (Chromium mit abgeschaltetem WebAssembly wie ThunderCat, gegen `pawhub-server.host`):
  10/10 Schritte PASS.** `tests/ui-test.js`: Repository öffnen (Kommandozeilen-Argument), Änderungen, Diff
  mit Syntaxfarben, Commit, Verlauf, Branch-Liste, Menüleiste, neuer Branch über `Strg+Umschalt+N`,
  Anmeldedialog; danach Neuladen: Repository-Liste und letzter Commit kommen aus `SYS:Home/PawHub/Storage`
  zurück, kein Willkommensdialog.
- **Revision 2 im Gast (qrxboot):** `tests/run-guest-server.sh` mit dem endgültigen Server PASS auf 4 Kernen
  (32 gleichzeitige Aufrufe, keiner falsch); der Rev-2-Bau davor auch auf 2 Kernen und mit 4 GB RAM.
  `difftest.py` 136/136.
- **Im Desktop-System (19.12.2026):** `tests/run-qrxos64.sh` setzt den `qrxos64`-Baum aus
  `prebuilt-toolchains` mit ThunderCat (Rev. 2) und PawHub aus ihren App-Store-Archiven zusammen, legt ein
  Repository an und startet `APPS:pawhub/Start SYS:Home/proj` aus der Startup-Sequence (4 GB, 2 Kerne).
  Ergebnis: das Fenster „PawHub – ThunderCat for AROS“ mit dem Willkommensdialog. Es blieb 21 Minuten
  ohne Abbruch offen, der Server lief weiter. Mit `QRX_SKIP_WELCOME=1` (Willkommen als erledigt in
  `Storage/localstorage.json`) öffnet PawHub den Dialog „Add local repository“ mit `/SYS/Home/proj`; dorthin
  führen git `--version`, `rev-parse`, `worktree list`.
- **Mit Maus und Tastatur im Desktop-System: PASS.** `QRX_COMMIT_TEST=1` schickt über `--events` der
  Engine (gelesen von `C:EC64Input`) zu festen Zeiten Klicks und Tasten: „Add repository“, `src/main.c`
  (Diff mit Syntaxfarben im Highlighter-Worker), die Zusammenfassung „Commit from QRX OS One 64“ getippt,
  „Commit 2 files to main“. Danach prüft git auf dem Host: der Commit ist da (Autor aus
  `SYS:Home/PawHub/.gitconfig`), `src/main.c` hat die Änderung, nichts mehr offen, `git fsck --strict`
  sauber. Das erste Fenster nimmt den ersten Klick zum Aktivieren, deshalb zwei weitere. Die Zeiten passen
  zum Bau-Rechner (Dialog nach rund 450 s, Repository-Ansicht nach rund 650 s); `QRX_EVENTS_SHIFT`
  verschiebt sie. Bilder: `docs/armithlon/screenshots/pawhub-qrxos64-diff.png`, `…-committed.png`.
  `QRX_TRACE=1` protokolliert jeden Schritt von
  `Browser`, die Server-Aufrufe und die Seite selbst (`SYS:Home/PawHub/trace-js.log`, aus
  `web/shims/storage.js`, nur wenn die Datei `trace-js` da ist).
- **Noch nicht im Gast getestet:** HTTPS-Fetch/Push gegen github.com aus dem Gast (die Bauumgebung hat
  kein Netz zu GitHubs Git-Hosts), der ASL-Ordnerdialog.

### Im Gast gefundene und behobene Punkte

- **`realpath()`** der AROS-C-Bibliothek löst Unix-Pfade nicht auf → libgit2 fand kein Repository
  (Patch `0001-aros-realpath`).
- **Ausführbar-Bits:** AROS meldet jede Datei als 0755 → jede Datei wäre „geändert“ und Commits hätten
  falsche Modi (Patch `0002-aros-no-filemode`).
- **Unix-Pfade** für libgit2 nur mit `nixmain.o`; die `dos.library`-Aufrufe des Servers behalten AROS-Pfade.
- Das FFS-Testimage kennt keine Namen über 30 Zeichen und keine Punktdateien – Git-Objekte haben 38
  Zeichen; der Test legt das Repository deshalb wie auf einem echten QRX OS One 64 in einen Host-Ordner.

## Leistung

- **Git nativ statt als Prozess:** jeder Aufruf ist ein Funktionsaufruf im Server, kein Prozessstart;
  geöffnete Repositories bleiben im Cache (4, LRU) mit libgit2s Objekt-Cache (64 MB) und Pack-Indizes;
  Aufrufe auf dasselbe Repository laufen nacheinander, auf verschiedene parallel (ein Thread je Verbindung,
  SMP).
- **status** schreibt den aufgefrischten Index zurück (wie git), der nächste Aufruf liest nur noch Stat-Daten;
  `rev-list --left-right --count A...B` rechnet mit `git_graph_ahead_behind` statt Commits zu laufen.
- **Ausgabe in Rahmen:** stdout gesammelt (64 KB je HTTP-Chunk), stderr (Fortschritt) sofort.
- **Oberfläche:** minifiziert, ohne Source Maps, CSS in einer Datei; statische Dateien `immutable` unter
  einem Build-Präfix, im RAM-Cache des Servers; ThunderCats Bytecode-Cache (`user.js`) – der zweite Start
  ist schneller. Kein Statistik-Ping, keine Editor-Suche (Patch 0004): auf dem emulierten Kern waren das
  über 60 Server-Aufrufe beim Start.
- **mbedTLS** nur als TLS-Client, ohne Server-, DTLS- und Selbsttest-Code.

## Name und Marken

„GitHub“ und „GitHub Desktop“ sind Marken von GitHub, Inc.; die MIT-Lizenz von GitHub Desktop umfasst
ausdrücklich nicht GitHubs Marken und Logos. Ein geänderter, weitergegebener Build braucht deshalb einen
eigenen Namen und ein eigenes Logo. „Git“ ist eine Marke der Software Freedom Conservancy; ihre Richtlinie
(https://git-scm.com/about/trademark, 2.3) verbietet „Git“ als Silbe oder Teil eines Kofferworts in
Produktnamen (der Arbeitsname „GitPaw“ wäre darunter gefallen; GitHub und GitLab haben ältere Lizenzen).
**PawHub** enthält keines von beiden. Die Texte nennen GitHub nur dort, wo es um GitHub geht (Konten,
github.com) und in der Herkunftsangabe („based on GitHub Desktop“).

## Offen

- Im Desktop-Test weitere Wege klicken (Verlauf, Branches, Menüleiste, Anmeldedialog); Startzeit
  mit/ohne Bytecode-Cache messen (im Test: Fenster mit Dialog rund 7 Minuten nach dem Einschalten des emulierten Rechners).
- Geckos „IPC I/O Parent“-Abbruch selbst (ThunderCat): er trat nur auf, nachdem der Server beendet war.
  Seine Ursache in Gecko ist nicht geklärt.
- HTTPS-Remotes aus dem Gast gegen github.com prüfen (Clone/Fetch/Push, Fortschritt, Fehlertexte).
- Git-Hooks, Git LFS, SSH-Remotes, signierte Commits, Copilot: nicht vorhanden; externer Editor und
  Terminal (z. B. Code - OSS, AROS-Shell) über den Server starten.
- `update-ref --stdin` (interaktiv) und die Copilot-Commit-Engine brauchen ein Gegenstück zu dugites
  Prozess-Pipes; nur für Copilot nötig.
- Live-Benachrichtigungen (alive.github.com) und Avatare privater Repositories brauchen Header, die eine
  Seite nicht setzen kann (über den Server leiten).
