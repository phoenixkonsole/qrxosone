# Checkliste: Mac OS 8, 9 und X Programme auf QRX OS One 64

Ziel: je mindestens 10 bekannte Spiele und Anwendungen für Mac OS 8, Mac OS 9 und Mac OS X auf QRX OS One 64
(68100EC64, 64 Bit, SMP). Nur Demos, Shareware, Freeware oder vom Hersteller freigegebene Versionen; die Programme
liegen **nicht** im Repository (Download: `tools/executor/macapps/mrdl.py`, Macintosh Repository).
Neue Titel bitte unten in die passende Tabelle eintragen (Status `offen`), sie werden nach und nach geprüft.

Stand: 2026-12-02 abends (Sitzung „QRX OS compatibility checklist“, Zweig `claude/funny-tesla-gg3aec` auf Basis von `claude/qrx-22.5.11`)

![Escape Velocity auf QRXDesktop in QRX OS One 64](screenshots/macos-executor-escape-velocity-qrxdesktop.png)

## Wie Mac-Programme laufen

| Weg | Was | Stand |
| --- | --- | --- |
| **Executor 2000** (`tools/executor`, `C:Executor`) | Nachbau der klassischen Mac-OS-Toolbox (MIT), 68k über syn68k, PowerPC über PowerCore, ohne Apple-ROM; Fenster auf QRXDesktop | **läuft** in QRX OS One 64 (Escape Velocity, Bild oben) |
| QRXPPC-HLE (`QRX68KRun`, `QRXAppRun`) | eigene Toolbox-Nachbildung im Repo | echte Programme stoppen in den ersten Traps (falsche Aufrufkonventionen der OS-Traps, kein Trap Manager, 150–470 fehlende InterfaceLib-Importe je App); `tools/qrxppc/qrx-mactriage.c` listet sie |
| Mac OS X (Mach-O, PPC) | `QRXMach` (Mach-O-Lader, dyld-Prototyp) | **keine** Cocoa/Carbon/CoreFoundation-Implementierung: QuickTime Player 7 hat 709 unaufgelöste Importe; noch kein OS-X-Programm startbar |

Aufruf in QRX OS One 64:

```
Executor --size=640x480 --bpp=8 --system=7.5.5 "/SYS/Mac/EV/Escape Velocity"
```

Legende: ✅ läuft in QRX OS One 64 (Bildschirmfoto) · 🟢 läuft in der Linux-Referenz von Executor, im Gast noch
nicht geprüft · 🟡 startet, bleibt aber stehen (Grund in der Spalte) · ❌ startet nicht · ⏳ offen

„Linux-Referenz“: derselbe Executor-Quellstand nativ unter Linux (`tools/executor/exshot.py`), um Fehler des
Ports von Fehlern des Emulators zu trennen.

## Mac OS 8 (1996–1998)

| # | Programm | Art | Code | Status | Befund / nächster Schritt |
| --- | --- | --- | --- | --- | --- |
| 1 | Escape Velocity 1.0.5 (Ambrosia) | Spiel, Shareware | fat 68k/PPC | ✅ | Titelbild und Menü in 640x480x8 auf QRXDesktop (68k-Code). Mit `--ppc` bricht der PPC-Teil ab |
| 2 | StarCraft Demo (Blizzard) | Spiel, Demo | fat, braucht PPC | 🟡 | mit `--ppc` und den neuen PPC-Bibliotheken (p2cstr, FPDebugLib) kein Abbruch mehr; grauer Bildschirm, rechnet (Linux) |
| 3 | Diablo Spawn (Blizzard) | Spiel, Spawn | fat, braucht PPC | 🟡 | wie StarCraft; mit `--ppc` Absturz |
| 4 | Warcraft II Demo 1.2 | Spiel, Demo | fat | 🟡 | PPC-Importe erfüllt; meldet „requires the Thread Manager“ (fehlt in Executor) |
| 5 | Marathon (Bungie, Freeware) | Spiel | fat | ❌ | Absturz beim Start (Linux-Referenz, auch 68k) |
| 6 | Marathon 2 Demo | Spiel, Demo | fat | ❌ | Abbruch beim Start |
| 7 | Glider PRO 1.1.2 (Freeware) | Spiel | fat | 🟡 | im Gast ✅: Moving Van, Foundation Mover, Folding Instructions; Hilfsprogramme laufen (Moving Van, Foundation Mover, Glider Folding Instructions, Glider Edit); das Spiel selbst bricht ab |
| 8 | SimCity 2000 Demo | Spiel, Demo | 68k | ❌ | Absturz beim Start |
| 9 | Xmas Lemmings Demo | Spiel, Demo | 68k | ❌ | Absturz beim Start |
| 10 | Myth Demo (Bungie) | Spiel, Demo | Installer | 🟡 | Installer meldet „requires a PowerPC CPU“ |
| 11 | Netscape Navigator 3.03 | Browser, Freeware | Installer 68k | ✅ | Installer-Startbild auf QRXDesktop |
| 12 | Internet Explorer 4.01 | Browser, Freeware | Installer 68k | ✅ | mit `--system=7.5.5`: Lizenzdialog; ohne: „requires System 7.1“ |
| 13 | Acrobat Reader 3.02 | Anwendung, Freeware | Installer 68k | 🟢 | Linux: Installer-Startbild; im Gast startet es noch nicht |
| 14 | QuickTime 2.5 | Anwendung, Freeware | Installer 68k | ✅ | mit `--system=7.5.5`: „Welcome to QuickTime“; ohne: fehlende Traps (A89F …) |
| 15 | StuffIt Expander 4.0.2 | Werkzeug, Freeware | 68k | ✅ | startet auf QRXDesktop; ein Archiv als Dokument auf der Befehlszeile wird nicht übergeben |
| 16 | Civilization II Demo | Spiel, Demo | — | ⏳ | geladen, noch nicht geprüft |

## Mac OS 9 (1999–2001)

| # | Programm | Art | Code | Status | Befund / nächster Schritt |
| --- | --- | --- | --- | --- | --- |
| 1 | Internet Explorer 5.1.7 | Browser, Freeware | fat/PPC | ❌ | 68k-Teil: „for Power Macintosh only“; `.smi`-Image: „System 7.0.1 or later“; mit `--ppc` Absturz |
| 2 | iCab 3.0.5 | Browser, Shareware | PPC | ✅ | läuft im Gast (PowerPC über PowerCore), Hinweis „Drag Manager is not installed“ (OK geht weiter) |
| 3 | Unreal Tournament Demo 3.48 | Spiel, Demo | PPC | 🟡 | PPC-Importe erfüllt (MathLib); verlangt 105 MB (`--applzone`) |
| 4 | Acrobat Reader 4/5 | Anwendung, Freeware | Installer | 🟡 | Installer: „requires System 7.1.2“ (mit 7.5.5 weiter) |
| 5 | QuickTime 4 | Anwendung, Freeware | Installer | 🟢 | Linux: „Welcome to QuickTime 4“; im Gast startet es noch nicht |
| 6 | QuickTime 5 | Anwendung, Freeware | Installer | ⏳ | geladen |
| 7 | RealPlayer 8 | Anwendung, Freeware | — | ⏳ | geladen |
| 8 | Opera 6 für Mac OS | Browser | — | ⏳ | geladen |
| 9 | Netscape 7 | Browser | — | ⏳ | geladen |
| 10 | Quake III Arena Demo | Spiel, Demo | PPC | ⏳ | geladen |
| 11 | Bugdom (Pangea) | Spiel, Shareware | PPC | ⏳ | geladen; nutzt dieselbe QD3D-Brücke wie Nanosaur, noch nicht getestet |
| 12 | Nanosaur (Pangea) | Spiel | PPC | ✅ | spielbar im Gast QRX OS One 64 auf QRXDesktop über die QD3D-Tür (Dienst 20, Quesa auf dem Host): 3D-Titel, 3D-Menü, Level 1 mit Gelände, Pflanzen, T-Rex-Angriff ([Gast](screenshots/macos-executor-nanosaur-ingame-qrxdesktop.png), [Linux](screenshots/macos-executor-nanosaur-ingame-linux.png)); QuickTimeLib (PICT, Filme übersprungen), Sprockets. PowerPC-Code läuft seit 2026-12-08 über die PPC-Tür (Dienst 18) mit dem QRXPPC-JIT auf dem Host: mit Tür spielt das 3D-Intro (Pangea-Logo) 10–170 s nach der Leertaste, ohne Tür (PowerCore im Gast) ist es 310 s danach noch schwarz |
| 13 | Otto Matic (Pangea) | Spiel, Demo | PPC | ⏳ | geladen |
| 14 | Escape Velocity Nova (Ambrosia) | Spiel, Shareware | PPC | ⏳ | geladen |
| 15 | Diablo II Demo | Spiel, Demo | PPC | ⏳ | noch nicht gefunden |

## Mac OS X (PowerPC)

Kein Weg im Moment: Executor kennt nur das klassische Mac OS; `QRXMach` lädt Mach-O, bindet aber nur eine
Handvoll Funktionen (QuickTime Player 7: 709 unaufgelöste Importe aus CoreFoundation, Carbon, AppKit, QuickTime).
Für Mac-OS-X-Programme fehlen Darwin-Systemaufrufe, dyld, die Objective-C-Laufzeit und die Frameworks.

| # | Programm | Art | Status | Befund |
| --- | --- | --- | --- | --- |
| 1 | Halo Demo (Bungie/MacSoft) | Spiel, Demo | ✅ | `qrx-darwin`: spielbar - Menü, Profil, Mission „The Silent Cartographer“ mit HUD und Bewegungsmelder, Musik und Effekte lückenlos; ~7 Bilder/s mit llvmpipe; Enter auf dem Ziffernblock bestätigt. Nicht weiterverteilbar (Lizenz), daher nicht im Repo |
| 2 | VLC 0.8/0.9 PPC | Player, Freeware | ⏳ | — |
| 3 | Opera 10.00 Beta 1 / 9.62 PPC | Browser, Freeware | ⏳ | `qrx-darwin`: startet; Standardbrowser-Frage und „Willkommen bei Opera“ werden gezeichnet (Quartz-2D-Renderer, FreeType-Text, Aqua-Theme) und per Maus bedient; das Browserfenster öffnet sich mit Leisten; eine URL auf der Kommandozeile wird über das Netz (BSD-Sockets, CFSocket) geladen und die Seite dargestellt; seit 2026-12-09 mit ganzer Oberfläche (Reiter, Navigationsknöpfe, Adress- und Suchfeld, Statusleiste, Titelleiste). Tastatur und Maus in der Seite: URL tippen und laden, Links, Formularfelder, JavaScript, DOM-Mausereignisse. Eine URL auf der Kommandozeile kommt als Apple Event `'GURL'` und öffnet als Reiter im einen Browserfenster. Menüleiste mit Ausklappmenüs und Cmd-Tastenkürzeln (Cmd-T öffnet einen Reiter), Checkboxen und Radioknöpfe, `autofocus` ohne Absturz, HTTPS bis zum Zertifikatsdialog. Offen: Fensterhöhe beim allerersten Start. 10.63 (letzte PPC-Version, von afterdawn.com) ist Cocoa: braucht Objective-C-Laufzeit und AppKit (M6) |
| 4 | Adobe Reader 7 PPC | Anwendung, Freeware | ❌ | geladen; Mach-O |
| 5 | QuickTime Player 7.6.9 für Leopard (letzte frei ladbare PPC-Fassung; 7.7 für Leopard nur mit Anmeldung) | Player, Freeware | ❌ | `qrx-darwin`: geladen (Universal, ppc7400), 841 Importe (AppKit 140, QTKit 138, CoreFoundation 135, QuickTime 64); Cocoa-Anwendung, endet bei `NSApplicationMain` → braucht Objective-C-Laufzeit, AppKit und QTKit (M6). Apple-Software, nur lokal getestet, nicht im Repo |
| 6 | Internet Explorer 5.2 für OS X | Browser, Freeware | ❌ | geladen; Mach-O/Carbon (CFM?) prüfen |
| 7 | Firefox 2 PPC | Browser, Freeware | ❌ | geladen; Mach-O |
| 8 | iCab 3 (OS X) | Browser | ⏳ | geladen |
| 9 | Nanosaur 2 | Spiel | ✅ | `qrx-darwin`: spielbar - Menü (Maus), Wurmloch-Intro, Level 1 mit HUD, Saurier, Flug per HID-Tastatur, Effekte und Musik/Sprecher (AAC) ([Bilder](../benchmarks/qrxdarwin-2026-12-08/)); AArch64-Build bis Menü (qemu) |
| 10 | Unreal Tournament 2004 Demo | Spiel, Demo | ⏳ | — |
| 11 | Safari 5.0.6 für Leopard (letzte PPC-Fassung) | Browser, Freeware | ⏳ | Original-Paket von Apples Software Update (archive.org `sucatalog_031-11674`), lokal entpackt. Mit `QRX_DARWIN_ROOT` auf die Paketwurzel lädt `qrx-darwin` die mitgelieferten Frameworks WebKit, WebCore und JavaScriptCore als PowerPC-Code. Danach fehlen 1818 Systemfunktionen, vor allem AppKit/Foundation (353), CoreFoundation (298), CoreGraphics (151), libxml2, ICU, CoreAnimation und Security. Braucht M6 (Objective-C/Cocoa). Apple-Software, nicht im Repo |
| 12 | iTunes 10.6.3 (letzte PPC-Fassung) | Musik, Freeware | ⏳ | Von archive.org (`iTunes10.6.3`), lokal entpackt, `iTunesX.pkg` mit PPC-Teil. Es fehlen 1464 Systemfunktionen, vor allem CoreFoundation, C++-Laufzeit, AppKit, DiscRecording, CoreGraphics und CoreAudio. Braucht M6. Apple-Software, nicht im Repo |

Hinweis: Carbon-Programme im **CFM/PEF-Format** (viele frühe OS-X-Programme, auch IE 5.2) wären über den
klassischen Weg erreichbar, wenn Executor CarbonLib-Importe bekommt; das ist der realistischste Weg zu
einigen „Mac OS X“-Titeln.

## Mac-Archive und -Images in QRX OS One

| Was | Wie | Stand |
| --- | --- | --- |
| StuffIt (.sit, klassisch und 5) | `QRXUnSit ARCHIV ZIEL MAC` (64 Bit, nativ): Ordner, Resource-Fork als `.rsrc/NAME`, Typ/Creator als `.finf/NAME`; danach direkt mit `Executor` startbar | ✅ Escape Velocity im Gast entpackt und gestartet (Bild unten), Forks und Typ/Creator bytegleich mit `unar`; ❌ Methode 15 (Arsenic, SimCity-Demo) bricht ab |
| HFS-Images (roh) | `MacVolumes=…` vor `Executor`: das Image erscheint als Mac-Volume im Browser | ✅ Linux-Referenz (StuffIt Expander 4.0.2.img) |
| DiskCopy, NDIF, APM, HFS+, BinHex, MacBinary | `QRXMacFS` (jetzt 64-Bit-tauglich: Printf-Argumente als IPTR) | Lesen/Extrahieren einzelner Dateien; Entpacken ganzer Images ins MAC-Layout offen |

![Escape Velocity: in QRX OS One mit QRXUnSit entpackt und gestartet](screenshots/macos-qrxunsit-ev-qrxdesktop.png)

## Zwischenablage

Der Text der Mac-Zwischenablage ist die AROS-Zwischenablage (`clipboard.device` Unit 0, IFF FTXT, MacRoman ↔ ISO-8859-1).
QRX OS One 64 hatte **kein** `clipboard.device`: es wird jetzt mit gebaut (`workbench-devs-clipboard`, `build-linux.sh`,
`build-qrxos64.sh` mit `CLIPS:`). Geprüft: `Clip SET`/`Clip GET` im Gast. Der Weg Mac-Programm ↔ AROS ist eingebaut,
der Durchlauf mit SimpleText (Cmd-V/Cmd-C per Ereignisdatei) ist noch nicht belegt.

## Offene Punkte (Port)

- PowerPC-Programme: PowerCore bricht bei StarCraft, Diablo, UT und dem PPC-Teil von EV ab (auch unter Linux):
  Ursache je Programm ermitteln (`--logtraps`, `--debug unimp`).
- Systemversion: `--system=7.5.5` hilft Installern; Thread Manager, Drag Manager fehlen.
- Gast: die in der Linux-Referenz laufenden Titel (🟢) im Gast prüfen und fotografieren.
- Ton (Sound Manager → AHI/Board) und Maus-/Tastatur-Test mit EC64Input.
