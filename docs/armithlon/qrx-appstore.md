# QRX App Store (Raspberry-Pi-Image)

Große Programme wie Blender sind nicht mehr Teil des Images. Der Nutzer lädt sie bei Bedarf über
den **App Store** (`C:QRXAppStore`, im Home-Menü des Desktops unter „App Store“) und installiert
sie nach `APPS:<id>`, also auf dem Pi nach `/data/Apps/<id>`.

## Aufbau

| Teil | Datei | Aufgabe |
|---|---|---|
| Oberfläche (68k, AROS) | `tools/armithlon/appstore/QRXAppStore.c` | App im Stil des Apple App Store: Seitenleiste mit Suche und Rubriken (Discover, Create, Work, Play, Develop, Updates), großer Titel, Featured-Karte, Liste mit GET/OPEN/UPDATE-Knöpfen, Detailseite mit Info-Leiste, Fortschrittsring beim Laden |
| Host-Seite (BusyBox) | `tools/armithlon/pi/image/rootfs/qrx/appstore/store` | `store-catalog`, `store-get`, `store-status`, `store-remove`; Aufruf über den Host-Dienst 11 der Engine (`/qrx/netctl store-…`) |
| Katalog | `tools/armithlon/pi/image/rootfs/qrx/appstore/catalog.tsv` | eine Zeile pro App, mit fest eingetragenem SHA-256 des Archivs |
| Katalogzeile erzeugen | `tools/armithlon/appstore/add-to-catalog.sh` | misst Größe und SHA-256 eines Archivs und gibt die Zeile aus |

Der Ablauf von GET:

1. `store-get` startet einen Download im Hintergrund (BusyBox `wget`).
2. Der SHA-256 der Datei wird mit dem Katalog verglichen. Weicht er ab, wird nichts installiert („checksum wrong, not installed“).
3. Das Archiv wird mit `xz` und `tar` nach `.store/<id>.new` entpackt und danach als `APPS:<id>` an seinen Platz verschoben.
4. Die App fragt zweimal pro Sekunde `store-status` ab und zeichnet dann nur den Fortschrittsbereich neu.

Mit OPEN startet die App die im Katalog genannte Startdatei. Ein Skript mit gesetztem s-Bit (zum Beispiel Blenders Startskript, das die Python-Pfade setzt) läuft über `Execute`.

## QRX OS One 64 (EC64)

Dieselbe Quelle läuft als m68k64-Programm, gebaut mit dem m68k64-Clang. `build-qrxos64.sh` baut die App mit, wenn
`QRX_CC64` gesetzt ist. Die Tür zum Host ist im 64-Bit-System die Boardadresse `0xFFFFFFFF00000400` statt
`0xFF00088C`, der Dienst 11 und damit `/qrx/netctl store-…` sind dieselben.

Der Katalog hat eine 14. Spalte `arch`: `m68k` für QRX OS One (die Vorgabe, wenn sie fehlt) und `m68k64` für
QRX OS One 64. Jede Fassung der App zeigt nur Apps, die ihr System auch starten kann. Blender ist ein 32-Bit-Programm,
im 64-Bit-Store erscheint es deshalb nicht. Die erste 64-Bit-App im Katalog ist Firefox (siehe unten).

Geprüft (x86-64-Engine `qrx_ec64_run`, 2 Kerne, mit dem 64-Bit-Desktop): Das Fenster öffnet sich auf dem Desktop, der
Katalog kommt über den Host-Dienst. Mit einem Testkatalog aus einem 32- und einem 64-Bit-Eintrag zeigt die 64-Bit-App
nur den 64-Bit-Eintrag und die 32-Bit-App nur Blender.

Grenzen:

- Das 64-Bit-System hat keine Antialias-Schriften (keine `Fonts`, keine `freetype2.library`). Die App schreibt in `topaz`.
- Installiert wird nur, wenn das 64-Bit-System per hostfs aus einem Host-Ordner startet (auf dem Pi `/data/qrx64`
  mit `AROS.boot`, Kernelmodul `qrxsys`). Dann setzt `/qrx/session` `QRX_APPS_DIR=/data/qrx64/Apps`, und die
  Startup-Sequence weist `APPS:` auf `SYS:Apps`. Mit dem alten Image `QRXOS64.img` gibt es kein `APPS:`.

## PawOffice (LibreOffice, QRX OS One 64)

`tools/pawoffice/package-appstore.sh OUT 1` packt den Bau als `pawoffice-26.8.3.1-qrx64-1.tar.xz` mit dem Ordner
`pawoffice/` (Startskript `Start`, `program/soffice.bin`, `share/`, DejaVu-Schriften); im Store als „PawOffice –
basiert auf LibreOffice“ in der Kategorie Work, mit eigenem Symbol (`icon_pawoffice.h`, aus
`tools/pawoffice/branding/pawoffice-icon.svg`). Die Katalogzeile hat `m68k64` als 14. Spalte, die App erscheint also
nur im App Store von QRX OS One 64. Das Archiv gehört an das Release `appstore-pawoffice-26.8.3.1-1` (bis dahin
schlägt der Download fehl, und nichts wird installiert). Installiert werden muss auf ein Dateisystem mit langen
Namen (HostFS oder SFS, nicht FFS). Die Oberfläche ist deutsch (`ENV:LANG` überschreibt das). Stand in
`tools/pawoffice/README.md`.

## Sicherheit

- BusyBox-`wget` prüft keine TLS-Zertifikate. Dass niemand ein manipuliertes Archiv unterschiebt, sichert allein der SHA-256-Vergleich mit dem Katalog.
- Der Katalog kommt mit dem Image. Neuere Kataloge lädt der Pi aus dem Netz, aber nur signiert (siehe unten).

## App-Updates ohne System-Update: der signierte Katalog

Neue Apps und neue App-Versionen kommen über einen eigenen Katalog-Kanal auf den Pi, ohne neues Image und ohne
System-Update.

- **Kanal:** das GitHub-Release `qrx-appstore` mit `catalog.tsv` und `catalog.sig`. Ein anderer Kanal lässt sich mit
  `catalog_url=` in `QRXBOOT/qrx-update.conf` einstellen.
- **Abruf:** Der Store fragt höchstens alle 6 Stunden im Hintergrund nach (`qrx-update catalog`), beim Öffnen des
  App Stores. Von Hand: `qrx-update catalog`.
- **Vertrauen:** `catalog.sig` ist eine Ed25519-Signatur mit demselben Schlüssel wie die System-Updates
  (`/etc/qrx/update.pub`). Die erste Zeile `# qrx-appstore-catalog 1 serial=YYYYMMDDHHMM` nummeriert die Kataloge:
  Angenommen wird nur eine höhere Nummer als die des benutzten Katalogs. Ein wiedereingespielter alter Katalog bewirkt
  also nichts. Jede Zeile braucht eine gültige ID, einen SHA-256 und eine https-Adresse.
- **Benutzung:** `qrx-update catalog-path` nennt den Katalog, den der Store nimmt: den geladenen
  (`/data/system/appstore/catalog.tsv`), wenn seine Signatur bei jeder Benutzung noch stimmt und er neuer ist als der
  des Images, sonst den des Images. Ein beschädigter Katalog oder ein neueres Image mit neuerem Katalog führt also
  zurück auf den Katalog des Images.
- **Wirkung:** Eine App mit neuer Versionsnummer zeigt „Update“; GET lädt die neue Version, prüft ihren SHA-256 und
  ersetzt die alte. Neue Apps erscheinen einfach.

Veröffentlichen (auf dem Mac mit OpenSSL 3):

```sh
# 1. das Archiv ins Release appstore-ID-VERSION-N hochladen, die Zeile mit add-to-catalog.sh in catalog.tsv eintragen
# 2. signieren: setzt die Nummer neu (in der Datei im Repository: committen) und schreibt OUT/catalog.tsv, catalog.sig
tools/armithlon/appstore/sign-catalog.sh qrx-update.key
# 3. catalog.tsv und catalog.sig ins Release qrx-appstore hochladen (die alten ersetzen)
```

Getestet mit `tools/armithlon/pi/update/test-catalog.sh` (als root, auf Linux, ohne Pi; 13 Prüfungen bestanden):
- signierter Katalog angenommen, neue App angeboten und installiert;
- neuere Version als „Update“ angezeigt und installiert;
- älterer Katalog (niedrigere Nummer) abgelehnt;
- nachträglich veränderter Katalog und Katalog mit fremdem Schlüssel abgelehnt;
- beschädigte gespeicherte Kopie: Store nimmt den Katalog des Images;
- neueres Image mit neuerem Katalog hat Vorrang;
- der Store stößt die Prüfung selbst an.
- Nur `https://`-Adressen sind erlaubt. App-IDs müssen `[a-z0-9][a-z0-9._-]*` entsprechen, damit kein Pfad aus `APPS:` hinausführt.
- `QRX_STORE_MIRROR=URL` holt die Archive unter demselben Dateinamen von einem Spiegel, für Tests oder eine Offline-Kopie. Die Prüfung des Hashs bleibt dabei dieselbe.

## Blender im Store

Das Archiv liegt als Asset an einem GitHub-Release dieses (öffentlichen) Repositories. Der Pi braucht deshalb keinen Token.
Der Katalog im Image enthält die Zeile schon:

| | |
|---|---|
| Datei | `blender-2.79b-qrx-1.tar.xz`, 10.972.976 Bytes, installiert 40,8 MB |
| SHA-256 | `2b3748cb948e82c727d2b36aeff2fd9ca3e7733dd24a63597dd635ba82f6e1c5` |
| Adresse | `https://github.com/phoenixkonsole/qrxosone/releases/download/appstore-blender-2.79b-1/blender-2.79b-qrx-1.tar.xz` |
| Inhalt | `blender/`: Programm `blender` (Hunk), Startskript `Start`, `lib/python3.5`, `2.79/scripts` mit den Standard-Add-ons, Lizenzen |

**Noch zu tun (von Hand, ich habe kein Werkzeug für Releases):** Auf GitHub ein Release mit dem Tag
`appstore-blender-2.79b-1` anlegen und genau diese Datei als Asset anhängen. Bis dahin meldet der Store
„download failed“ und installiert nichts.

Neu bauen und packen, auf Linux oder dem Mac (`tools/blender/qrxenv.py` findet die Werkzeuge):

```
tools/blender/build.sh                       # Blender, Python 3.5, libstdc++ der eigenen GCC-Version
tools/blender/build_python.sh
tools/blender/package-appstore.sh OUT 1      # reproduzierbar: gleicher Inhalt, gleicher SHA-256
tools/armithlon/appstore/add-to-catalog.sh OUT/blender-2.79b-qrx-1.tar.xz blender Blender ...
```

Eine neue Version bekommt eine neue Revision (`-2`), ein neues Release und eine neue Katalogzeile. Wird ein Asset
ersetzt, ändert sich sein Hash, und der Store verweigert die Installation, bis der Katalog angepasst ist. Das ist so gewollt.

Das Startskript heißt `Start` und nicht `Blender`, weil AROS bei Namen nicht zwischen Groß- und Kleinschreibung
unterscheidet: Es wäre dieselbe Datei wie das Programm `blender`. Es holt den Speicher über 2 GB (`QRXMoreMemory`),
setzt 8 MB Stack und wechselt nach `APPS:blender`, wo Blender seine Skripte sucht. Die App erkennt ein Skript am
fehlenden Hunk-Kopf (`0x3F3`) und startet es mit `Execute`. Das s-Bit übersteht das Entpacken auf dem Dateisystem des
Pi nicht.

## ThunderCat for AROS im Store (QRX OS One 64)

ThunderCat for AROS © 2026 by Pascal Papara, based on Firefox: der Browser für QRX OS One 64, gebaut aus
dem Quelltext von Firefox 153.8.0 mit den QRX-Patches (`tools/armithlon/spidermonkey`). `arch` = `m68k64`,
nur im 64-Bit-Store sichtbar.

| | |
|---|---|
| Datei | `thundercat-153.8.0-qrx64-2.tar.xz` (in `dist/appstore/`), 93.106.792 Bytes, installiert 554,4 MB |
| SHA-256 | `58010230138237e5284555786714a4da499aaa494248037f8a885300274e22b0` |
| Adresse | `https://github.com/phoenixkonsole/qrxosone/releases/download/appstore-thundercat-153.8.0-2/thundercat-153.8.0-qrx64-2.tar.xz` |
| Inhalt | `thundercat/`: Programm `ThunderCat`, `omni.ja`, `browser/omni.ja`, `Fonts/TrueType`, Startskript `Start` (optional eine Adresse: `Execute APPS:thundercat/Start URL`), `start.html`, `logo.png`, AROS-PNG-Icons, `NOTICE` |

`Start` setzt 2 MB Stack, mountet `PIPE:`, weist `FONTS:` auf die mitgelieferten Schriften, legt das Profil in
`SYS:Home/ThunderCat` an und startet ThunderCat. Das erste Fenster ist 1000×700 groß und lässt den Desktop
frei; eine selbst gewählte Größe merkt sich ThunderCat. Maus, Rad, Tastatur, Popups (Menüs, Vorschläge der
Adressleiste), Fenstergröße und Schließen gehen über Intuition.

Voraussetzungen: QRX OS One 64 startet per hostfs aus einem Host-Ordner, 2 GB Gast-RAM, und die
68100EC64-Engine mit dem Gleitkommabefehl `$AFnn` (siehe [68100ec64.md](68100ec64.md#host-floating-point-afnn)).
ThunderCat rechnet damit Gleitkomma auf dem Host; auf einer älteren Engine bricht es beim ersten Gleitkommabefehl
ab. Der AROS-Kern braucht den Stand mit der Port-Sperre und dem pthread-Fix (`aros-5b5fd4c-qrx-m68k64.patch`).

Gemessen (Host x86-64, 2 Kerne, Engine mit JIT): qrx.rocks ist nach dem Start von ThunderCat in weniger als
600 s vollständig dargestellt. Vorher hing die Seite: Soft-Float kostete etwa 30 % der Zeit, und zwei
AROS-Fehler (Signale an beendete Threads, Port-Sperre in uninitialisiertem Speicher) brachten das System zum
Stehen.

![ThunderCat for AROS mit der Startseite, gezeichnet von WebRender in Software](screenshots/thundercat-qrx64.png)

**Wichtig beim Bauen: rustc mit dem aktuellen LLVM-Patch.** Das rustc-Archiv vom 24.11.2026 im Zweig
`prebuilt-toolchains` enthält ein älteres m68k64-Backend (rustc hat sein LLVM fest eingebaut). Dort bekommen interne
Funktionen (`fastcc`) ihre Argumente in Registern, und der Prolog, der den Stapel auf 16 Bytes ausrichtet,
benutzt `d0` als Hilfsregister und überschreibt damit ein Argument. In ThunderCat traf das
`create_webrender_instance`: Die Vtable von `gl` ging verloren, der Renderer sprang ins Leere (Privilegverletzung
bzw. Busfehler beim Start). `llvm-22.1.2-m68k64.patch` behebt beides (fastcc über den Stapel, freies Hilfsregister),
das Archiv ist aber nie damit neu gebaut worden. Abhilfe: LLVM mit X86 und `llvm-config` aus den Patches bauen
(`ninja llvm-config llvm-libraries`), dann `tools/armithlon/rust/build-rustc.sh <LLVM-Build> <Arbeitsordner>`.
Weil das neue rustc dieselbe Versionskennung trägt, erkennt cargo den Wechsel nicht: `obj-browser/release` und
`obj-browser/m68k64-unknown-aros` vor dem Bau löschen.

Neu bauen: `tools/armithlon/spidermonkey/branding/install-branding.sh <Quellbaum>`, Gecko bauen, dann
`tools/armithlon/spidermonkey/package-appstore.sh OBJ-BROWSER OUT 2` und
`tools/armithlon/appstore/add-to-catalog.sh` (dazu die Spalte `m68k64`).

Revision 2 (15.12.2026): derselbe Gecko-Stand wie Revision 1, neu gelinkt gegen das aktuelle AROS-64-SDK. Geprüft auf der
x86-Engine mit dem aktuellen System, 2 Kerne, 2 GB und 4 GB Gast-RAM, gestartet aus der Shell und wie vom App Store
(asynchron, Eingabe `NIL:`): Startseite vollständig, kein Guru. Auf der Pi-Engine noch nicht geprüft.

**Noch zu tun (von Hand):** Release mit dem Tag `appstore-thundercat-153.8.0-2` anlegen und genau diese Datei
anhängen. Das frühere Firefox-Archiv (`appstore-firefox-153.8.0-1`) ist durch ThunderCat ersetzt.

Kein Mozilla-Produkt; „Firefox“ ist eine Marke der Mozilla Foundation.

## GIMP im Store (QRX OS One 64)

GIMP 3.2.8 mit Oberfläche als natives m68k64-Programm (`tools/gimp`, Beschreibung in
[gimp-qrx64.md](gimp-qrx64.md)). ID `gimp`, Rubrik Create, `arch` = `m68k64`; das Icon (Wilber aus GIMPs
eigenen Icons) ist in `QRXAppStore.c` (`icon_gimp.h`).

| | |
|---|---|
| Datei | `gimp-3.2.8-qrx64-1.tar.xz`, 48.831.164 Bytes, installiert 328,2 MB |
| SHA-256 | `d82cb982db14043ab76054cdc5e324a667e5c59740538f3ce7da25d81d3b7b83` |
| Adresse | `https://github.com/phoenixkonsole/qrxosone/releases/download/appstore-gimp-3.2.8-1/gimp-3.2.8-qrx64-1.tar.xz` |
| Inhalt | `gimp/`: `bin/gimp`, `lib/gimp/3.0/gimp-plugins` (alle Plug-ins) mit den Starter-Dateien, `share/` (Daten, Icons, Schemas), Startskript `Start` (optional Dateien: `Execute APPS:gimp/Start Bild.png`), `logo.png`, `Start.info`, `NOTICE`, `COPYING` |

`Start` setzt 4 MB Stack, legt Einstellungen und Caches nach `SYS:Home` (bleiben bei Update oder Entfernen
erhalten) und startet GIMP. Neu bauen: `tools/gimp/build.sh`, `tools/gimp/package-appstore.sh OUT 1`
(reproduzierbar), Katalogzeile mit `tools/armithlon/appstore/add-to-catalog.sh` (dazu die Spalte `m68k64`).

**Noch zu tun (von Hand):** Release mit dem Tag `appstore-gimp-3.2.8-1` anlegen und genau diese Datei anhängen.
Inoffizieller Port, nicht vom GIMP-Projekt unterstützt.

## ThunderRaven for AROS im Store (QRX OS One 64)

ThunderRaven for AROS © 2026 by Pascal Papara, based on Thunderbird: der Mail-Client für QRX OS One 64, aus dem
Quelltext von Thunderbird 153.8.0esr mit ThunderCats Gecko-Patch und einem eigenen Patch nur für `comm/`
(`tools/armithlon/thunderraven`). ID `thunderraven`, Rubrik Work, `arch` = `m68k64`. Das Icon ist in
`QRXAppStore.c` (`icon_thunderraven.h`, das Rabenemblem auf nachtblauem Grund).

Das Archiv `thunderraven-153.8.0-qrx64-1.tar.xz` (`tools/armithlon/thunderraven/package-appstore.sh`) enthält
`thunderraven/`: Programm `ThunderRaven`, `omni.ja`, `Fonts/TrueType`, Startskript `Start` (optional eine
mailto-Adresse), `logo.png`, AROS-PNG-Icons, `NOTICE`. Das Profil mit Konten und Mail liegt in `SYS:Home/ThunderRaven`
und bleibt bei Update oder Entfernen erhalten.

| Feld | Wert |
| --- | --- |
| Größe | 94897116 Bytes, installiert 592847514 Bytes |
| SHA-256 | `c8afd33c708fa0215cc0f7e9220649f72215ac3bcb70915a911718b4423395d4` |
| Adresse | `https://github.com/phoenixkonsole/qrxosone/releases/download/appstore-thunderraven-153.8.0-1/thunderraven-153.8.0-qrx64-1.tar.xz` |

Im Gast geprüft (`tools/armithlon/thunderraven/tests/run-thunderraven.sh`): Das Mail-Fenster kommt nach rund
170 s, NSS läuft (Passwortablage, 118 Wurzeln für TLS), OpenPGP meldet „nicht verfügbar“. Die Katalogzeile ist
eingetragen; das Release `appstore-thunderraven-153.8.0-1` mit genau dieser Datei muss noch angelegt werden, sonst
schlägt die Installation fehl. Kein Produkt von Mozilla oder MZLA; „Thunderbird“ ist eine Marke der Mozilla Foundation.

## Tests (Stand 2026-11-24)

Getestet auf der nativen x86-Engine (`qrx68100_full_run`) mit dem QRX-Systembaum, ein Testarchiv von 3 MB über einen gedrosselten lokalen Spiegel:

- Detailseite, GET: Fortschrittsring und „downloading 1.9 MB of 3.0 MB“ sind sichtbar, danach installiert und OPEN.
- Die Dateien liegen in `APPS:blender`, `.qrx-store` enthält die Version.
- Falscher Hash: „checksum wrong, not installed“, `APPS:` bleibt unverändert.
- Ungültige ID: wird abgewiesen. `store-remove`: entfernt die App.
- Leerer Katalog: „Nothing here yet.“

Blender aus dem Archiv (Linux-Bau, 24. November):

- Store-Skript mit dem echten Archiv über einen lokalen Spiegel: Hash geprüft, nach `apps/blender` installiert, `.qrx-store` = `2.79b`.
- Im Gast mit der **Pi-Engine** (aarch64-Build, JIT, Kern 1) unter qemu-aarch64: `APPS:blender/blender -b` aus dem
  installierten Ordner lädt seine Skripte aus `APPS:blender/2.79/scripts`. `bpy` arbeitet, die Startszene wird gerendert
  (4 von 6 Kacheln auf Kern 1) und als PNG gespeichert.

Noch nicht getestet:

- Blender mit Oberfläche auf dem Pi: Die GL-Tür der Pi-Engine nutzt EGL (Mesa V3D). Hier gibt es keine GPU, auf dem Gerät ist das offen.
- Der Lauf auf echter Pi-Hardware mit echtem Netz und dem GitHub-Release (das Release ist noch nicht angelegt).

Bekannt:

- `RPTAG_FgColor` wird von der Textausgabe dieser AROS-Version ignoriert. Der Text bekam die Farbe eines einzigen Stifts (orange). Die App nimmt deshalb `ObtainBestPen`.
- Einzelne Glyphenspalten der Antialias-Schriften fehlen stellenweise („NSTALLED“). Das ist ein Darstellungsfehler der Schriftausgabe, nicht der App.

## PawHub im Store (QRX OS One 64)

PawHub 1.0: der Git-Client von GitHub Desktop 3.7.1 für QRX OS One 64, die Oberfläche in ThunderCat, Git selbst
nativ in `pawhub-server` (libgit2 1.9.7, mbedTLS 3.6.8) – Port, Patches und Tests in [tools/pawhub](../../tools/pawhub/README.md).
ID `pawhub`, Rubrik Develop, `arch` = `m68k64`; das Icon (die PawHub-Katze aus `tools/pawhub/branding`) ist in
`QRXAppStore.c` (`icon_pawhub.h`). Braucht ThunderCat.

| Feld | Wert |
| --- | --- |
| Datei | `pawhub-1.0-qrx64-2.tar.xz` (Revision 2), 2.867.124 Bytes, installiert 12.370.019 Bytes (auch in `dist/appstore/`) |
| SHA-256 | `8f181c51012614a7562500a786524fd86132f88398e39288d3f056d61dadc6fb` |
| Adresse | `https://github.com/phoenixkonsole/qrxosone/releases/download/appstore-pawhub-1.0-2/pawhub-1.0-qrx64-2.tar.xz` |
| Inhalt | `pawhub/`: `pawhub-server`, `web/` (die Oberfläche), Startskript `Start` (optional ein Repository: `Execute APPS:pawhub/Start Work:projekt`), `Browser`, `Open`, ThunderCat-Profil, `cacert.pem` (Mozillas CA-Zertifikate), `logo.png`, `Start.info`, `README.txt`, Lizenzen |

Einstellungen, Zugangsdaten, die globale Git-Konfiguration (`.gitconfig`) und das Browser-Profil liegen in
`SYS:Home/PawHub` und bleiben bei Update oder Entfernen erhalten. Neu bauen: `tools/pawhub/build-deps.sh`,
`build-server.sh`, `build-web.sh`, `package-appstore.sh OUT 2` (reproduzierbar).

Revision 2 (19.12.2026): gebaut mit `prebuilt-toolchains` 5684e57; Start aus dem Desktop behoben (Stack,
Adresse an das Browser-Skript, Server endet nicht mehr unter dem offenen Fenster); Repository-Liste und
Einstellungen in `SYS:Home/PawHub/Storage` statt in Geckos IndexedDB. Im Desktop-System (4 GB, 2 Kerne)
öffnet `Start` das PawHub-Fenster in ThunderCat und läuft ohne Abbruch; ein Test mit Mausklicks und Tastatur
fügt das Repository hinzu, zeigt den Diff und macht einen Commit, den git auf dem Host prüft (Einzelheiten in
[tools/pawhub](../../tools/pawhub/README.md)).

**Noch zu tun (von Hand):** Release mit dem Tag `appstore-pawhub-1.0-2` anlegen und genau diese Datei anhängen.
Kein Produkt von GitHub; „GitHub“ ist eine Marke von GitHub, Inc., „Git“ eine Marke der Software Freedom Conservancy.

## PawSlic3 im Store (QRX OS One 64)

PawSlic3 © 2026 by Pascal Papara, based on PrusaSlicer: der Slicer für 3D-Drucker, PrusaSlicer 2.9.7 mit
Oberfläche (wxWidgets auf Qt 6) als natives m68k64-Programm (`tools/pawslic3`, Beschreibung, Patches, Tests und
Name/Marke dort im README). ID `pawslic3`, Rubrik Create, `arch` = `m68k64`; das Icon (der gedruckte Katzenkopf
unter der Düse) ist in `QRXAppStore.c` (`icon_pawslic3.h`).

| | |
|---|---|
| Datei | `pawslic3-2.9.7-qrx64-2.tar.xz`, 79.965.976 Bytes, installiert 468.793.025 Bytes |
| SHA-256 | `d8583684ecd2bcc8511d11a8d47529e9a5641ea5ae43d3e81d13e6b7b8c2ae50` |
| Adresse | `https://github.com/phoenixkonsole/qrxosone/releases/download/appstore-pawslic3-2.9.7-2/pawslic3-2.9.7-qrx64-2.tar.xz` |
| Inhalt | `pawslic3/`: `bin/PawSlic3`, `resources/` (Profile, Shader, Icons, Übersetzungen; Logo und Startbild von PawSlic3), `lib/fonts` (DejaVu), `share/ca-certificates`, Startskript `Start` (optional Modelle: `Execute APPS:pawslic3/Start Modell.stl`), `logo.png`, `NOTICE`, `LICENSES/` |

`Start` setzt 16 MB Stack, legt Einstellungen und Profile nach `SYS:Home/.config/PawSlic3` (bleiben bei Update
oder Entfernen erhalten) und startet PawSlic3. Neu bauen: `tools/pawslic3/build.sh`,
`tools/pawslic3/package-appstore.sh OUT 1` (reproduzierbar), Katalogzeile mit `add-to-catalog.sh` (Spalte `m68k64`).

Erster Start: Der Einrichtungsassistent fragt, ob die aktuellen Profile aus dem Netz geladen werden sollen; ohne
Internet „Nein“, dann gelten die mitgelieferten Profile (104 Hersteller). `PAWSLIC3_SETUP_DOWNLOAD` (1/0) beantwortet
die Frage vorab. Mit 2 Kernen braucht PawSlic3 den SMP-Kernelfix von AROS 64 (87ebaa4, `tools/armithlon/aros-qrx`,
Abschnitt „SMP: per-core data in one instruction“): Mit dem AROS aus `prebuilt-toolchains` (4fab819) hing der Gast im
Assistenten („ObtainSemaphore called in supervisor mode“) oder die Engine stürzte ab.

**Noch zu tun (von Hand):** Release mit dem Tag `appstore-pawslic3-2.9.7-2` anlegen und genau diese Datei anhängen.
Kein Produkt von Prusa Research; „PrusaSlicer“ und „Prusa“ sind Marken von Prusa Research a.s.
