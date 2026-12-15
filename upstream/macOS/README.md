# Mac-Programme und Demos für QRX OS One

Die Testprogramme der Checkliste [docs/MACOS_APPS_CHECKLIST.md](../../docs/MACOS_APPS_CHECKLIST.md), unverändert so,
wie sie heruntergeladen wurden (Quelle: [Macintosh Repository](https://www.macintoshrepository.org), mit
`tools/executor/macapps/mrdl.py`). Hier liegen nur Programme, die weitergegeben werden dürfen: Demos, Shareware und
Freeware, deren Hersteller die freie Verbreitung erlaubt haben (Freeware-Lizenz, Shareware-Bedingungen,
Demo-/Spawn-Versionen, Mozilla-Lizenz bei Firefox). Die Rechte bleiben bei den Herstellern.

Auspacken in QRX OS One: `QRXUnSit ARCHIV ZIEL MAC` (StuffIt, auch `.sea`), `QRXMacFS` (BinHex `.hqx`, MacBinary
`.bin`, DiskCopy/`.dmg`); auf Linux: `7z x` für `.dmg`. Starten: klassisches Mac OS mit `Executor`,
Mac OS X (PowerPC) mit `qrx-darwin` ([docs/QRXDARWIN.md](../../docs/QRXDARWIN.md)).

Drei Archive liegen jetzt in `distfiles/` und gehören zur Distribution, weil ihre Lizenz die Weitergabe
ausdrücklich erlaubt: Escape Velocity, StuffIt Expander und Firefox 2. Lizenztext und Manifest-Zeile liegen
daneben (`distfiles/manifest.tsv`, `docs/compat/DISTFILES.md`). Für alle anderen Archive hier fand sich in
Readme und Lizenz keine Weitergabeklausel. Sie stehen im Manifest mit `weitergabe=nein` und werden nicht
ausgeliefert.

## Mac OS 8 (klassisch, 68k/PowerPC)

| Ordner | Datei | Art |
| --- | --- | --- |
| os8/civ2 | Civ_II_PPC_Demo.sit_.hqx | Civilization II, Demo |
| os8/diablo | DiabloDemoMac1.08.sit__0.hqx | Diablo, Demo/Spawn (Blizzard) |
| ../../distfiles/Executor/escape-velocity | Escape_Velocity_1.0.5.sit | Escape Velocity 1.0.5, Shareware (Ambrosia) |
| os8/glider-pro | glider_pro_1_1_2.zip | Glider PRO 1.1.2, Freeware |
| os8/marathon | Marathon_Demo.sit_.hqx | Marathon, Demo (Bungie) |
| os8/marathon2 | Marathon_2_Demo.sit_.hqx | Marathon 2, Demo (Bungie) |
| os8/myth | Myth_Demo.sit_.hqx | Myth, Demo (Bungie) |
| os8/simcity2000 | SimCity2000-Demo.sit | SimCity 2000, Demo |
| os8/starcraft | StarCraft_Demo.sit_.hqx | StarCraft, Demo (Blizzard) |
| ../../distfiles/Executor/stuffit-expander | stuffit_expander_4.0.2.sea_.bin | StuffIt Expander 4.0.2, Freeware |
| os8/warcraft2 | Mac_Warcraft_II_Demo.sit_.hqx | Warcraft II, Demo (Blizzard) |
| os8/xmas-lemmings | XmasLemmingsDemo1.4.sit | Xmas Lemmings, Demo |

## Mac OS 9 (klassisch, PowerPC)

| Ordner | Datei | Art |
| --- | --- | --- |
| os9/bugdom | bugdom114_demo.sea_.sit | Bugdom 1.1.4, Demo (Pangea) |
| os9/ev-nova | EV_Nova_1.0.10.sit | Escape Velocity Nova 1.0.10, Shareware (Ambrosia) |
| os9/icab | iCab305_PPC_E.sit | iCab 3.0.5, Shareware |
| os9/nanosaur | nanosaur134_0.bin | Nanosaur 1.3.4 (Pangea) |
| os9/otto-matic | Otto_Matic_Demo_201.sit | Otto Matic 2.0.1, Demo (Pangea) |
| os9/quake3 | MacQuake3Demo.bin | Quake III Arena, Demo (id Software) |
| os9/unreal-tournament | UTMac348m2Demo_sit.bin | Unreal Tournament 3.48, Demo |

## Mac OS X (PowerPC)

| Ordner | Datei | Art |
| --- | --- | --- |
| ../../distfiles/qrx-darwin/firefox2 | Firefox_2.0.0.20.dmg | Firefox 2.0.0.20 (Mozilla-Lizenz) |
| osx/icab3 | iCab305_OSX.sit | iCab 3.0.5 für Mac OS X, Shareware |
| osx/nanosaur2 | nano2demo.dmg | Nanosaur 2, Demo (Pangea) |

## Nicht im Repository (Weitergabe nicht erlaubt)

Diese Programme sind kostenlos, ihre Lizenzen erlauben aber keine Weitergabe in einem öffentlichen Repository. Sie werden
für Tests mit `tools/executor/macapps/mrdl.py search NAME` / `mrdl.py get SEITE ZIEL` vom Macintosh Repository geholt:

| System | Programm |
| --- | --- |
| Mac OS 8 | Acrobat Reader 3.02, Internet Explorer 4.01, Netscape Navigator 3.03, QuickTime 2.5 |
| Mac OS 9 | Acrobat Reader 4.05, Internet Explorer 5.1.7, Netscape 7.02, Opera 6.03, QuickTime 4.1.2 und 5.0.2, RealPlayer 8 |
| Mac OS X | Adobe Reader 7.1.0, Internet Explorer 5.2.3, Opera 9.22, QuickTime 7.6 für Tiger |

Noch gesucht: Halo-Demo für Mac OS X (nur aus einer Quelle, die sie frei verteilt), Cro-Mag Rally, Bugdom 2,
Doom 3 Demo, UT2004 Demo, Warcraft III Demo, Diablo II Demo.
