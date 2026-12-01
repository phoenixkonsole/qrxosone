# ThunderRaven for AROS (Thunderbird für QRX OS One 64)

Thunderbird ESR 153.8.0 als natives Programm für QRX OS One 64 (64-Bit-AROS auf dem 68100EC64, SMP),
umbenannt in **ThunderRaven**. Grafische Oberfläche in Intuition-Fenstern, ausgeliefert über den QRX App Store.

Die Grundlage ist der Gecko-Port von ThunderCat (`../spidermonkey`). Thunderbird 153.8.0esr bringt genau dieselbe
Gecko-Revision mit wie Firefox 153.8.0esr (`comm/.gecko_rev.yml`: `FIREFOX_153_8_0esr_BUILD1`). ThunderCats Patch
greift deshalb unverändert und ohne Versatz. Was hier liegt, betrifft nur Thunderbirds eigenen Teil (`comm/`).

![ThunderRaven auf dem QRX-Desktop: Posteingang mit geöffneter Nachricht](../../../docs/armithlon/screenshots/thunderraven-mail-qrxos64.png)

| Nachricht schreiben | Über ThunderRaven | QRX-Desktop vor dem Start |
| --- | --- | --- |
| ![Verfassen](../../../docs/armithlon/screenshots/thunderraven-compose-qrxos64.png) | ![Über-Dialog](../../../docs/armithlon/screenshots/thunderraven-about-qrxos64.png) | ![Desktop](../../../docs/armithlon/screenshots/thunderraven-desktop-start-qrxos64.png) |

QRX OS One 64 auf der EC64-Maschine (zwei Kerne, 2 GB, 1280 × 900), QRXDesktop mit Wallpaper, ThunderRaven aus
seinem App-Store-Archiv über sein Startskript gestartet, Demo-Profil mit einem POP3-Konto ohne Netz
(`tests/run-desktop.sh`, Bilder von `qrx_ec64_run --capture-at`).

## Trennung der Quellen

| Teil | Ort | Inhalt |
| --- | --- | --- |
| Gecko für AROS | `../spidermonkey/spidermonkey-153.8.0-aros.patch`, `../spidermonkey/jit-m68k64/` | Von ThunderCat (dort auch die NSS-Korrektur dieses Ports): Build-System, NSPR, NSS, SpiderMonkey mit m68k64-JIT, `widget/aros`, Grafik |
| Thunderbird für AROS | `thunderraven-153.8.0-aros.patch` | Nur Dateien unter `comm/`, siehe unten |
| Branding | `branding/` | Logo (`thunderraven-logo-source.png`), Namen (`files/`), `install-branding.sh` legt `comm/mail/branding/thunderraven` an |
| Bau | `fetch.sh`, `mozconfig-mail`, `env.sh`, `configure-mail.sh`, `make-mail.sh`, `relink-mail.sh` | Wie bei ThunderCat, Objektverzeichnis `obj-mail` |
| Paket | `package-mail.py`, `package-appstore.sh`, `appstore/` | App-Store-Archiv `thunderraven-153.8.0-qrx64-REV.tar.xz` |

Wiederverwendet statt kopiert: der Gecko-Patch, der JIT, `qorig.sh`, `fix-checksums.py`, das Logo-Werkzeug
`spidermonkey/branding/make-logo.py` (dafür um Quelle, Name, Wortmarke und Emblem-Zuschnitt erweitert; ohne
Argumente erzeugt es weiter ThunderCats Logo, byte-gleich geprüft), `appstore/make-icon-header.py`,
`appstore/add-to-catalog.sh`, die Toolchain und ThunderCats AROS-Einstellungen (ein Prozess, Schriften, JIT-Stufen).

## Bauen

Voraussetzung ist die Toolchain, mit der ThunderCat gebaut ist: m68k64-LLVM mit `libclang` (`../ec64-llvm/build.sh`),
libc++ mit Lokalisierung (`../ec64-llvm/build-runtimes-loc.sh`), AROS 64 (`../aros-qrx`), rustc 1.100.0 mit
`std` für `m68k64-unknown-aros` (`../rust`). Die Pfade stehen in `env.sh` (Vorgabe `/opt/qrx-os-one`, wie bei ThunderCat,
änderbar über `QRX_OPT`, `QRX_CLANG`, `QRX_AROS_DEV`, `QRX_RUSTC`, `QRX_CARGO`).

```sh
tools/armithlon/thunderraven/fetch.sh /opt/qrx-os-one/gecko        # Quelle (943 MB, SHA-256 geprüft), beide Patches, Branding
tools/armithlon/thunderraven/configure-mail.sh                       # mach configure mit mozconfig-mail
tools/armithlon/thunderraven/make-mail.sh                            # make -k im obj-mail
tools/armithlon/thunderraven/package-appstore.sh /opt/qrx-os-one/gecko/obj-mail OUT 1
tools/armithlon/appstore/add-to-catalog.sh OUT/thunderraven-153.8.0-qrx64-1.tar.xz thunderraven ThunderRaven ...
```

Nach Änderungen im Baum: `make-patch.py <Baum>` schreibt `thunderraven-153.8.0-aros.patch` neu (Dateien mit
`*.qrxorig` unter `comm/`). Gecko-Änderungen gehören in ThunderCats Patch (`../spidermonkey/make-patch.py`).

## Was der Thunderbird-Patch ändert

| Datei | Änderung |
| --- | --- |
| `comm/mail/moz.configure` | Auf AROS: Programm `thunderraven`, Basisname und Profil `ThunderRaven`, Hersteller `QRX`. Die Anwendungs-ID bleibt die von Thunderbird, damit Add-ons für Thunderbird 153 installierbar bleiben. Andere Ziele unverändert |
| `comm/mail/app/moz.build` | Auf AROS libxul ins Programm gelinkt (Linkart `dependent`), `-nix` für Unix-Pfade, `--force-group-allocation`, wie `browser/app` bei ThunderCat |
| `comm/mailnews/base/src/moz.build` | `nsUserInfoUnix.cpp` auch für AROS (sonst fehlt der Benutzerinfo-Dienst beim Linken) |
| `comm/mail/branding/branding-common.mozbuild` | Fenster-Icons nach `chrome/icons/default` auch für das Toolkit `aros` |
| `comm/mail/base/content/aboutDialog.xhtml` | Auf AROS der ThunderRaven-Text, Link auf qrx.rocks, keine Spenden- und Datenschutzlinks von Mozilla |
| `comm/third_party/rust/{libc,getrandom,libloading,rustix,socket2,mtu,errno,parking_lot_core,quinn-udp}` | Thunderbird hat eigene Kopien der Rust-Crates (Workspace `comm/rust`). ThunderCats AROS-Änderungen an `third_party/rust` gelten dort nicht; sie stehen hier noch einmal, dieselben Versionen, ohne Fuzz übertragen. `fetch.sh` berechnet die Cargo-Prüfsummen neu |
| `comm/mail/modules/ShortcutsManager.sys.mjs` | Plattformen ohne eigene Kürzelbelegung (AROS: `other`) nehmen die von Linux |
| `comm/mail/app/nsMailApp.cpp` | Leere Tabelle `qrx_static_symbols` für das `dlopen` der compat-Bibliothek |
| `comm/mail/extensions/openpgp/content/modules/RNP.sys.mjs` | Ohne js-ctypes meldet OpenPGP „nicht verfügbar“, statt mit `undefined` abzubrechen |

## Leistung

Gecko-seitig gelten ThunderCats Messungen: Baseline-Interpreter und Baseline-JIT von SpiderMonkey für m68k64
(im js-Shell 15-mal so schnell wie der Interpreter), Ion und WebAssembly aus, nicht der Portable Baseline
Interpreter (auf dem 68100EC64 1,7-mal langsamer). `-O2` wie ThunderCat: Das m68k64-Backend ist von `-O0` bis `-O3`
getestet, aber nur mit `-O2` lief bisher ganz Gecko. Ohne Barrierefreiheit, WebRTC, Crashreporter, Updater, Sandbox.

Dazu Thunderbird-eigene Vorgaben in `defaults/preferences/qrx-aros.js` (alle im Konfigurationseditor wieder einschaltbar):

| Einstellung | Wirkung |
| --- | --- |
| `mailnews.database.global.indexer.enabled = false` | Kein globaler Suchindex (Gloda). Er indiziert jede Nachricht im Hintergrund und ist Thunderbirds teuerste Daueraufgabe. Schnellfilter und Ordnersuche gehen ohne ihn |
| `mail.server.default.autosync_offline_stores = false` | IMAP-Ordner werden nicht automatisch komplett heruntergeladen |
| `ui.prefersReducedMotion`, `toolkit.cosmeticAnimations.enabled` | Keine Animationen |
| Startseite, In-App-Hinweise, Telemetrie, Updates | Aus. Sie kämen von thunderbird.net bzw. Mozilla |

SMP: Gecko verteilt seine Threads (Netz, Bilddekodierung, Stylo, GC-Helfer, DOM-Worker) selbst. Wie viele Kerne
sie bekommen, entscheidet der AROS-Scheduler. ThunderRaven braucht dafür keine eigene Einstellung.

Gemessen (1.12., x86-64-Referenzmaschine, zwei EC64-Kerne, Engine mit dem schnelleren EC64-JIT), Zeit bis zum
Mail-Fenster, ohne Bildschirm (`tests/run-thunderraven.sh`):

| Fall | Zeit |
| --- | --- |
| Erster Start, mit Thunderbird Pro (Thundermail) | 118 s |
| Erster Start, ohne Thunderbird Pro (Archiv ab 1.12.) | 105–110 s, auf dem Desktop 90 s |
| Zweiter Start, mit Startup-Cache (`QRXTEST_PROFILE`) | 97 s |

Profil des ersten Starts (`qrx_ec64_run --profile`, `tools/armithlon/ec64prof.py`; ThunderRaven nennt seine Ladeadresse
mit `QRX_PROFILE_ANCHOR`): Die Kerne stehen rund 43 % der Zeit im Leerlauf, der Start hängt am Hauptthread (Kern 1
zu 59 %, Kern 0 zu 30 % belegt). Dessen Zeit ist breit verteilt: JavaScript parsen und Bytecode erzeugen, CSS,
`omni.ja` entpacken (zlib, CRC-32), SHA-256, Speicherverwaltung über exec (TLSF, Semaphore, Spinlocks, zusammen
rund 6 %). Ein schnellerer JIT beschleunigt also nur die belegte Hälfte; mehr bringen weniger Warten im Hauptthread
und weniger Arbeit beim Start.

## Grenzen

- **OpenPGP fehlt.** Thunderbird lädt RNP zur Laufzeit als Shared Library über js-ctypes. AROS hat kein `dlopen`, und
  der Bau hat kein ctypes (es gibt kein libffi für m68k64). Deshalb wird RNP nicht mitgebaut (`--with-system-librnp`).
  Unter Konto-Einstellungen → Ende-zu-Ende-Verschlüsselung steht dann „nicht verfügbar“. **S/MIME geht** (NSS ist
  im Programm). Abhilfe wäre libffi für m68k64 und RNP statisch gelinkt mit einem eigenen Ladeweg.
- **OTR im Chat** fehlt aus demselben Grund (`chat.otr.enable = false`). DNS-SRV/MX-Abfragen über ctypes (`DNS.sys.mjs`)
  gehen nicht; die automatische Kontoeinrichtung nutzt dann Thunderbirds ISP-Datenbank und Standardnamen.
- **Ein Prozess, keine Speichertrennung.** Wie bei ThunderCat. Mail-Inhalte werden ohnehin ohne Skripte dargestellt.
- **Benachrichtigungen bei neuer Mail** kommen als Geckos eigene Hinweisfenster (kein AROS-Gegenstück zu den GTK-,
  Windows- und macOS-Diensten), **Töne** gibt es noch keine (der Sound-Dienst ist stumm).
- **Profil:** `SYS:Home/ThunderRaven`, außerhalb des App-Ordners. Ein Update oder Entfernen im Store lässt die Mail stehen.
- **Kein Mozilla-Update:** Sicherheitsupdates kommen als neue Store-Revision, wie bei ThunderCat.

## Stand (29.11.2026)

**Gebaut und im Gast gestartet.** Das App-Store-Archiv `thunderraven-153.8.0-qrx64-1.tar.xz` (97 MB, installiert
595 MB, 7570 Dateien in `omni.ja`) startet in QRX OS One 64 (qrxboot, zwei EC64-Kerne, 2 GB) bis ins Mail-Fenster.

| Prüfung (`tests/run-thunderraven.sh`, ohne Bildschirm, neues Profil) | Ergebnis |
| --- | --- |
| `--version` | `QRX ThunderRaven 153.8.0esr` |
| Mail-Fenster (`mail-startup-done`) | Nach rund 170 s, mit dem schnelleren EC64-JIT der Engine (1.12.) nach 118 s (mit Kalender-Start): „Home - ThunderRaven for AROS“ (3-Pane, Nachrichtenansicht, Erweiterungen, Bereichsleiste, Heute-Bereich) |
| Auf dem QRX-Desktop (`tests/run-desktop.sh`) | Fenster auf QRXDesktop mit Wallpaper: Posteingang mit geöffneter Nachricht, Verfassen-Fenster, Über-Dialog mit Logo; Screenshots in `docs/armithlon/screenshots/thunderraven-*.png` |
| Marke, Anwendung | `ThunderRaven for AROS`; `QRX ThunderRaven 153.8.0`, OS `AROS`, ABI `m68k64-gcc3` |
| NSS (Passwortablage, TLS, S/MIME) | SDR verschlüsselt, `cert9.db` und `key4.db` im Profil; 170 Zertifikate, 118 Wurzeln für TLS vertraut |
| Tastenkürzel von Thunderbird | `space-mail` = Ctrl+1 |
| Speicher | rund 1,3 GB frei nach dem Start |

Toolchain wie ThunderCat: LLVM mit `libclang` (`../ec64-llvm/build.sh`), AROS 64 (`../aros-qrx/build-linux.sh`), libc++
mit `../ec64-llvm/build-runtimes.sh`, rustc 1.100.0 neu gebaut (`../rust/build-rustc.sh`, für `proc_macro`), qrxboot mit
Musashi (`upstream/armithlon/2.6/tools/fetch-musashi.sh`). `package-appstore.sh` braucht `QRX_AROS_SRC` auf dem
AROS-Quellbaum (Schriften).

Gefunden und behoben auf dem Weg:

- **for...in auf Big Endian (Gecko-JIT, ThunderCats Patch).** `MacroAssembler::iteratorMore` erhöhte den 32-Bit-Cursor
  von `NativeIterator` mit `addPtr`. Auf m68k64 trifft das das folgende Feld; die Schleife in `Console.sys.mjs`
  (`for (let prop in this) this[prop] = this[prop].bind(this)`) lief endlos, jede Runde mit längerem Namen
  („bound bound …“), bis die 2 GB voll waren. Danach hing exec: Low-Memory-Handler → Trap in `FreeMem` → `Alert` →
  `AllocMem` auf die schon gehaltene Speichersperre. Behoben in ThunderCats Patch (`add32`, Commit `01cbc3d` der
  ThunderCat-Sitzung); ThunderRaven ist mit diesem Stand gebaut.
- **NSS ohne Software-Token (Gecko, ThunderCats Patch).** NSS lädt `libsoftokn3` und `libfreebl3` mit `PR_LoadLibrary`,
  das es auf AROS nicht gibt: NSS startete nicht, also kein TLS, keine gespeicherten Passwörter. Jetzt sind beide ins
  Programm gelinkt (`toolkit/library/moz.build`), nur mit den Symbolen ihres Versionsskripts global
  (`config/aros-dso-exports.py`, `config/rules.mk`: `libssl3` und `libsoftokn3` tragen beide freebls Lader mit
  freebls Funktionsnamen) und bei NSPR mit `PR_LoadStaticLibrary` angemeldet
  (`security/manager/ssl/nsNSSComponent.cpp`). Das gilt auch für ThunderCat.
- **Tastenkürzel (comm-Patch).** `AppConstants.platform` ist auf AROS `other`; `ShortcutsManager.sys.mjs` kennt nur
  `win`, `macosx`, `linux` und warf bei jedem Kürzel. Unbekannte Plattformen nehmen jetzt die Linux-Belegung.
- **Fehlende Systemdienste (Gecko, `widget/aros/components.conf`).** Thunderbird erwartet einen Sound-Dienst und einen
  System-Benachrichtigungsdienst. Ohne Sound warf der Alarmdienst des Kalenders beim Start; damit brach der Rest des
  Fensterstarts ab (keine Bereichs- und Werkzeugleiste, keine Tab-Wiederherstellung). Ohne Benachrichtigungsdienst warf
  die Nachrichtenansicht am Ende jeder geladenen Nachricht. Jetzt antworten Geckos stiller Sound-Dienst (`HeadlessSound`)
  und seine eigenen Hinweisfenster (`nsXULAlerts`).
- **Sporadische Abstürze kamen vom alten AROS 64.** Mit einem AROS-Bau vom Morgen des 29.11. stürzte ThunderRaven
  etwa jeden zweiten Start ab (Semaphor „in an illegal state“, `ArraySortFromJit`, Sprung auf Unsinnsadressen,
  `MOZ_CRASH` außerhalb des Hauptthreads, Rust „invalid timestamp“). Ursachen im Kernel bzw. Timer, behoben im
  AROS-Patch: der Kernel sicherte D8-D15/A9-A15 nicht mit jeder Task (Korrektur einer anderen Sitzung), der Timer
  lieferte auf zwei Kernen kurz `tv_micro = 1000000` (ebenso), und die neue EC64-Fassung von `timer.device`
  (`arch/m68k64-native/timer/timer_init.c`) legte die Sperre ihrer Warteliste nicht an: `BeginIO()` auf einem Kern
  und der 1-ms-Tick auf Kern 0 veränderten dieselbe Liste (behoben hier). Mit dem aktuellen AROS: alle Läufe sauber,
  auch mit Baseline-JIT und WebRender auf der GL-Tür. **AROS 64 also aus dem aktuellen Patch bauen.**
- **pthread (1.12.):** ThunderRaven ist mit dem korrigierten `libpthread.a` gelinkt (statisch initialisierte
  Mutexe und Bedingungen werden auch bei gleichzeitigem ersten Zugriff nur einmal eingerichtet; `build-pthread.sh`).
  `libpthread` steckt im Programm: Nach einer Korrektur dort ThunderRaven neu linken (`make-mail.sh -C comm/mail/app`).
- **Thunderbird Pro (Thundermail, Send) nicht im Paket.** Sein Hintergrundskript startet auf AROS nie fertig
  („browser is not defined“), und Thunderbird wartete beim Beenden darauf. `package-mail.py` lässt das eingebaute
  Add-on weg (und `mail.accounthub.thundermail.enabled = false`). Der Start wurde dadurch rund 20 % kürzer.
- **`qrx_static_symbols`**: die compat-Bibliothek erwartet die Tabelle; `nsMailApp.cpp` legt eine leere an.
- Hilfsprogramme, die nicht ausgeliefert werden (`pingsender`, `xpcshell`, `plugin-container`, `atob`, `btoa`,
  `cmsutil`), linken nicht; `make-mail.sh` baut die Stufen danach (misc, libs, tools) trotzdem.

Werkzeuge zur Fehlersuche: `tests/run-thunderraven.sh` mit `QRXTEST_TRACE` (Zwischenmeldungen in `T:trace.txt`),
`QRXTEST_USER_PREFS` (z. B. JIT-Stufen aus); `qrxboot` mit `QRXBOOT_TASKS=<SysBase>` listet jede Minute exec's
Tasks (bereit, wartend, laufend, an Spinlocks) mit Stack und den freien Speicher.

Offen: **Beenden hängt.** Nach `quit` wartet ThunderRaven auf etwas, das nicht kommt (Kerne im Leerlauf, Geckos
„Shutdown Hang Terminator“ wartet wegen `toolkit.asyncshutdown.crash_timeout`); wie bei ThunderCat. `isBuiltInRoot` ist für keine der eingebauten Wurzeln gesetzt (`PK11_HasRootCerts`/`CKA_NSS_MOZILLA_CA_POLICY`
im Trust-Anchors-Modul, wohl Big Endian). TLS-Prüfung geht über die Trust-Objekte; ohne die Markierung entfallen nur
Key Pinning und „distrust after“ für eingebaute Wurzeln. IndexedDB (Quota-Manager meldet `NS_ERROR_STORAGE_IOERR` beim Anlegen von `storage.sqlite`; betrifft Remote
Settings, nicht Mail), Kalender-Erinnerungen ohne System-Benachrichtigung und Klang, ein Test mit echtem Mailkonto
über das Netz.

## Name und Marke

**Kurz: Ja, umbenennen.** Unter dem Namen „Thunderbird“ und mit Thunderbirds Logo darf dieser Port nicht erscheinen.

- Der Code steht unter der MPL 2.0. Sie erlaubt Ändern und Weitergeben, gibt aber ausdrücklich **keine Markenrechte**
  (MPL 2.0, Abschnitt 2.3).
- „Thunderbird“ und das Logo sind Marken der Mozilla Foundation (genutzt von MZLA Technologies). Mozillas Markenrichtlinie
  erlaubt den Namen für unveränderte offizielle Builds. Wer den Code ändert und selbst baut, braucht eine Genehmigung,
  sonst muss er umbenennen. Ein AROS-Port mit eigenen Patches ist ein geänderter Build.
- Vorbilder: Debian lieferte Thunderbird von 2007 bis 2017 als „Icedove“ aus, Firefox als „Iceweasel“. Erst eine
  Vereinbarung mit Mozilla machte die Rückkehr zu den Originalnamen möglich. Thunderbirds Build-System ist dafür
  vorbereitet: Ohne `--enable-official-branding` heißt das Programm „Daily“ und trägt nicht das Thunderbird-Logo.
- **Erlaubt** ist der sachliche Hinweis auf die Herkunft, wie bei ThunderCat: „Based on Thunderbird“, „built from
  Thunderbird's source“, mit dem Satz, dass Thunderbird eine Marke der Mozilla Foundation ist und dies kein Produkt
  von Mozilla oder MZLA ist. So steht es in `NOTICE`, im About-Dialog und im Katalog.

Zum Namen „ThunderRaven“:

- Er ist nicht „Thunderbird“, und das Logo (Rabe mit Brief vor Gewitterwolken) ist eigene Grafik. Das ist der übliche Weg.
- **Restrisiko:** Ein Mail-Programm namens „Thunder“ + Vogel mit einem Vogel-und-Brief-Logo liegt nah an der Marke
  Thunderbird. Mozilla könnte Verwechslungsgefahr geltend machen. Das wäre zu prüfen, bevor der Name in größerem Rahmen
  benutzt wird (der Projektname ThunderCat hat dieselbe Frage).
- Vor einer Veröffentlichung lohnt eine Markenrecherche (DPMA, EUIPO, USPTO), ob „ThunderRaven“ schon für Software
  eingetragen ist. Das habe ich nicht geprüft.
- Das ist eine Einschätzung, keine Rechtsberatung. Wer den Namen dauerhaft und kommerziell nutzen will, sollte eine
  Markenanwältin oder einen Markenanwalt fragen oder Mozilla direkt anschreiben (trademarks@mozilla.com).
