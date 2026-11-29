# ThunderRaven for AROS (Thunderbird für QRX OS One 64)

Thunderbird ESR 153.8.0 als natives Programm für QRX OS One 64 (64-Bit-AROS auf dem 68100EC64, SMP),
umbenannt in **ThunderRaven**. Grafische Oberfläche in Intuition-Fenstern, ausgeliefert über den QRX App Store.

Die Grundlage ist der Gecko-Port von ThunderCat (`../spidermonkey`). Thunderbird 153.8.0esr bringt genau dieselbe
Gecko-Revision mit wie Firefox 153.8.0esr (`comm/.gecko_rev.yml`: `FIREFOX_153_8_0esr_BUILD1`). ThunderCats Patch
greift deshalb unverändert und ohne Versatz. Was hier liegt, betrifft nur Thunderbirds eigenen Teil (`comm/`).

## Trennung der Quellen

| Teil | Ort | Inhalt |
| --- | --- | --- |
| Gecko für AROS | `../spidermonkey/spidermonkey-153.8.0-aros.patch`, `../spidermonkey/jit-m68k64/` | Unverändert von ThunderCat: Build-System, NSPR, NSS, SpiderMonkey mit m68k64-JIT, `widget/aros`, Grafik |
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

Gemessen ist davon noch nichts, siehe „Stand“.

## Grenzen

- **OpenPGP fehlt.** Thunderbird lädt RNP zur Laufzeit als Shared Library über js-ctypes. AROS hat kein `dlopen`, und
  der Bau hat kein ctypes (es gibt kein libffi für m68k64). Deshalb wird RNP nicht mitgebaut (`--with-system-librnp`).
  Unter Konto-Einstellungen → Ende-zu-Ende-Verschlüsselung steht dann „nicht verfügbar“. **S/MIME geht** (NSS ist
  im Programm). Abhilfe wäre libffi für m68k64 und RNP statisch gelinkt mit einem eigenen Ladeweg.
- **OTR im Chat** fehlt aus demselben Grund (`chat.otr.enable = false`). DNS-SRV/MX-Abfragen über ctypes (`DNS.sys.mjs`)
  gehen nicht; die automatische Kontoeinrichtung nutzt dann Thunderbirds ISP-Datenbank und Standardnamen.
- **Ein Prozess, keine Speichertrennung.** Wie bei ThunderCat. Mail-Inhalte werden ohnehin ohne Skripte dargestellt.
- **Benachrichtigungen bei neuer Mail** über das System gibt es noch nicht (kein AROS-Gegenstück zu den GTK-, Windows- und
  macOS-Diensten). Thunderbird zeigt seine eigenen Hinweise.
- **Profil:** `SYS:Home/ThunderRaven`, außerhalb des App-Ordners. Ein Update oder Entfernen im Store lässt die Mail stehen.
- **Kein Mozilla-Update:** Sicherheitsupdates kommen als neue Store-Revision, wie bei ThunderCat.

## Stand (28.11.2026)

| Prüfung | Ergebnis |
| --- | --- |
| Quelle `thunderbird-153.8.0esr.source.tar.xz` | Geladen, SHA-256 gleich wie in Mozillas `SHA256SUMS` |
| Gecko-Revision von Thunderbird 153.8.0 | `FIREFOX_153_8_0esr_BUILD1`, dieselbe wie ThunderCat |
| ThunderCats Gecko-Patch auf dem Thunderbird-Baum | Greift vollständig, ohne Versatz und ohne Fuzz |
| Thunderbird-Patch und Branding | Greifen (`fetch.sh`) |
| Logo-Werkzeug | ThunderCats Ausgabe byte-gleich, ThunderRaven-Logo in allen Größen |
| App Store mit ThunderRaven-Icon | Kompiliert mit dem m68k64-clang |
| `configure-mail.sh` (vorgebaute Toolchain vom 24.11., Rust-`std` für AROS neu gebaut) | **Läuft durch**, Build-Backend für alle Verzeichnisse inklusive `comm/` erzeugt. `MOZ_APP_NAME` = `thunderraven`, Basisname und Profil `ThunderRaven`, Hersteller `QRX`, Branding `comm/mail/branding/thunderraven`, Toolkit `aros`, Ziel `m68k64`/`AROS`; `thunderraven` linkt `libxul` direkt (`-nix`, `--force-group-allocation`), `nsUserInfoUnix.cpp` ist im Bau, RNP nicht |

Beim Einrichten gefunden: `collect-aros` sucht `ld.lld` im Verzeichnis des Compiler-Wrappers
(`aros64/tc/bin`); dort muss also neben `clang` und `clang++` auch `ld.lld` liegen, sonst scheitert jeder Link-Test von configure.
Das vorgebaute LLVM hat kein `libclang` („libclang for bindgen... not found“): bindgen braucht das LLVM von `../ec64-llvm/build.sh`.

Für den eigentlichen Bau fehlen noch, in dieser Reihenfolge: LLVM mit `libclang` auf dem Stand des Branches, AROS 64 mit dem
aktuellen `aros-5b5fd4c-qrx-m68k64.patch` (die Header des vorgebauten SDK sind älter als ThunderCat), libc++ mit Lokalisierung
(`build-runtimes-loc.sh`), dann `make-mail.sh`.

Erster Bauversuch (29.11., AROS 64 und libc++ neu gebaut): Die Proc-Macro-Crates scheiterten, weil dem vorgebauten
rustc `proc_macro` für den Host fehlt (rustc wird mit `../rust/build-rustc.sh` neu gebaut), und Thunderbirds eigene
Crate-Kopien hatten die AROS-Änderungen nicht (jetzt im Patch). Linkfehler gab es nur bei Hilfsprogrammen, die nicht
ausgeliefert werden (`pingsender`, NSS-Werkzeuge wie `atob`).

libc++: Der Gecko-Weg (ThunderCat) baut sie mit `../ec64-llvm/build-runtimes.sh` (Lokalisierung seit Commit `d98ddd5`),
gegen ein AROS-64-SDK mit den Header-Änderungen desselben Commits. `build-runtimes-loc.sh` mit
`runtimes/libcxx-22.1.2-aros-locale.patch` (aus der GIMP-Arbeit) überschneidet sich mit dem Core-Patch und greift auf
einem frisch gepatchten Baum nicht; die beiden Fassungen von `aros.h` sind verschieden.

**Noch nicht erreicht:** ein vollständiger Bau, ein Lauf im Gast und damit ein Archiv mit SHA-256 für den Katalog.
Der Katalog enthält ThunderRaven deshalb erst als Kommentar.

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
