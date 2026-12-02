# Checkliste: Mac OS 8, 9 und X Programme auf QRX OS One 64

Ziel: je mindestens 10 bekannte Spiele und Anwendungen für Mac OS 8, Mac OS 9 und Mac OS X auf QRX OS One 64
(68100EC64, 64 Bit, SMP). Nur Demos, Shareware, Freeware oder vom Hersteller freigegebene Versionen; die Programme
liegen **nicht** im Repository (Download: `tools/executor/macapps/mrdl.py`, Macintosh Repository).
Neue Titel bitte unten in die passende Tabelle eintragen (Status `offen`), sie werden nach und nach geprüft.

Stand: 2026-12-02 (Sitzung „QRX OS compatibility checklist“, Zweig `claude/funny-tesla-gg3aec` auf Basis von `claude/qrx-22.5.11`)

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
| 2 | StarCraft Demo (Blizzard) | Spiel, Demo | fat, braucht PPC | 🟡 | 68k-Teil meldet „requires PowerPC“; mit `--ppc` Abbruch in PowerCore |
| 3 | Diablo Spawn (Blizzard) | Spiel, Spawn | fat, braucht PPC | 🟡 | wie StarCraft; mit `--ppc` Absturz |
| 4 | Warcraft II Demo 1.2 | Spiel, Demo | fat | 🟡 | verlangt Thread Manager oder System 7.5; mit `--system=7.5.5 --ppc` Abbruch |
| 5 | Marathon (Bungie, Freeware) | Spiel | fat | ❌ | Absturz beim Start (Linux-Referenz, auch 68k) |
| 6 | Marathon 2 Demo | Spiel, Demo | fat | ❌ | Abbruch beim Start |
| 7 | Glider PRO 1.1.2 (Freeware) | Spiel | fat | 🟡 | Hilfsprogramme laufen (Moving Van, Foundation Mover, Glider Folding Instructions, Glider Edit); das Spiel selbst bricht ab |
| 8 | SimCity 2000 Demo | Spiel, Demo | 68k | ❌ | Absturz beim Start |
| 9 | Xmas Lemmings Demo | Spiel, Demo | 68k | ❌ | Absturz beim Start |
| 10 | Myth Demo (Bungie) | Spiel, Demo | Installer | 🟡 | Installer meldet „requires a PowerPC CPU“ |
| 11 | Netscape Navigator 3.03 | Browser, Freeware | Installer 68k | 🟢 | Installer-Startbild mit „Continue“ |
| 12 | Internet Explorer 4.01 | Browser, Freeware | Installer 68k | 🟢 | mit `--system=7.5.5`: Lizenzdialog; ohne: „requires System 7.1“ |
| 13 | Acrobat Reader 3.02 | Anwendung, Freeware | Installer 68k | 🟢 | Installer-Startbild |
| 14 | QuickTime 2.5 | Anwendung, Freeware | Installer 68k | 🟢 | mit `--system=7.5.5`: „Welcome to QuickTime“; ohne: fehlende Traps (A89F …) |
| 15 | StuffIt Expander 4.0.2 | Werkzeug, Freeware | 68k | 🟡 | startet (Linux-Referenz), Fenster noch nicht geprüft |
| 16 | Civilization II Demo | Spiel, Demo | — | ⏳ | geladen, noch nicht geprüft |

## Mac OS 9 (1999–2001)

| # | Programm | Art | Code | Status | Befund / nächster Schritt |
| --- | --- | --- | --- | --- | --- |
| 1 | Internet Explorer 5.1.7 | Browser, Freeware | fat/PPC | ❌ | 68k-Teil: „for Power Macintosh only“; `.smi`-Image: „System 7.0.1 or later“; mit `--ppc` Absturz |
| 2 | iCab 3.0.5 | Browser, Shareware | PPC | 🟡 | startet, meldet „Drag Manager is not installed“ |
| 3 | Unreal Tournament Demo 3.48 | Spiel, Demo | PPC | ❌ | Abbruch beim Start (PowerCore) |
| 4 | Acrobat Reader 4/5 | Anwendung, Freeware | Installer | 🟡 | Installer: „requires System 7.1.2“ (mit 7.5.5 weiter) |
| 5 | QuickTime 4 | Anwendung, Freeware | Installer | 🟢 | mit `--system=7.5.5`: „Welcome to QuickTime 4“ |
| 6 | QuickTime 5 | Anwendung, Freeware | Installer | ⏳ | geladen |
| 7 | RealPlayer 8 | Anwendung, Freeware | — | ⏳ | geladen |
| 8 | Opera 6 für Mac OS | Browser | — | ⏳ | geladen |
| 9 | Netscape 7 | Browser | — | ⏳ | geladen |
| 10 | Quake III Arena Demo | Spiel, Demo | PPC | ⏳ | geladen |
| 11 | Bugdom (Pangea) | Spiel, Shareware | PPC | ⏳ | geladen |
| 12 | Nanosaur (Pangea) | Spiel | PPC | ⏳ | geladen |
| 13 | Otto Matic (Pangea) | Spiel, Demo | PPC | ⏳ | geladen |
| 14 | Escape Velocity Nova (Ambrosia) | Spiel, Shareware | PPC | ⏳ | geladen |
| 15 | Diablo II Demo | Spiel, Demo | PPC | ⏳ | noch nicht gefunden |

## Mac OS X (PowerPC)

Kein Weg im Moment: Executor kennt nur das klassische Mac OS; `QRXMach` lädt Mach-O, bindet aber nur eine
Handvoll Funktionen (QuickTime Player 7: 709 unaufgelöste Importe aus CoreFoundation, Carbon, AppKit, QuickTime).
Für Mac-OS-X-Programme fehlen Darwin-Systemaufrufe, dyld, die Objective-C-Laufzeit und die Frameworks.

| # | Programm | Art | Status | Befund |
| --- | --- | --- | --- | --- |
| 1 | Halo Demo (Bungie/MacSoft) | Spiel, Demo | ⏳ | noch nicht gefunden |
| 2 | VLC 0.8/0.9 PPC | Player, Freeware | ⏳ | — |
| 3 | Opera 9 PPC | Browser, Freeware | ❌ | geladen; Mach-O, kein Framework-Weg |
| 4 | Adobe Reader 7 PPC | Anwendung, Freeware | ❌ | geladen; Mach-O |
| 5 | QuickTime Player 7.7 | Player, Freeware | ❌ | geladen; 709 unaufgelöste Importe (`QRXMach`) |
| 6 | Internet Explorer 5.2 für OS X | Browser, Freeware | ❌ | geladen; Mach-O/Carbon (CFM?) prüfen |
| 7 | Firefox 2 PPC | Browser, Freeware | ❌ | geladen; Mach-O |
| 8 | iCab 3 (OS X) | Browser | ⏳ | geladen |
| 9 | Nanosaur 2 | Spiel | ⏳ | geladen |
| 10 | Unreal Tournament 2004 Demo | Spiel, Demo | ⏳ | — |

Hinweis: Carbon-Programme im **CFM/PEF-Format** (viele frühe OS-X-Programme, auch IE 5.2) wären über den
klassischen Weg erreichbar, wenn Executor CarbonLib-Importe bekommt; das ist der realistischste Weg zu
einigen „Mac OS X“-Titeln.

## Offene Punkte (Port)

- PowerPC-Programme: PowerCore bricht bei StarCraft, Diablo, UT und dem PPC-Teil von EV ab (auch unter Linux):
  Ursache je Programm ermitteln (`--logtraps`, `--debug unimp`).
- Systemversion: `--system=7.5.5` hilft Installern; Thread Manager, Drag Manager fehlen.
- Gast: die in der Linux-Referenz laufenden Titel (🟢) im Gast prüfen und fotografieren.
- Ton (Sound Manager → AHI/Board) und Maus-/Tastatur-Test mit EC64Input.
