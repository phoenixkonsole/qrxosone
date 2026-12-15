# Mac-Programme und Demos für QRX OS One

Die Testprogramme der Checkliste [docs/MACOS_APPS_CHECKLIST.md](../../docs/MACOS_APPS_CHECKLIST.md).
Hier liegen keine Archive mehr. Jedes Archiv wurde auf eine Weitergabeerlaubnis in Readme oder
Lizenz geprüft. Das Ergebnis steht in [distfiles/manifest.tsv](../../distfiles/manifest.tsv), die
Regeln in [docs/compat/DISTFILES.md](../../docs/compat/DISTFILES.md).

## In der Distribution (Weitergabe erlaubt)

| Programm | Ablage | Lizenz |
| --- | --- | --- |
| Escape Velocity 1.0.5 | `distfiles/Executor/escape-velocity` | Shareware, nicht-kommerzielle Weitergabe erlaubt |
| StuffIt Expander 4.0.2 | `distfiles/Executor/stuffit-expander` | Freeware, nicht-kommerzielle Weitergabe erlaubt |
| Firefox 2.0.0.20 | `distfiles/qrx-darwin/firefox2` | Mozilla Public License 1.1 |

Das System installiert sie nach `SYS:Software/<Runner>/<id>`.

## Nicht im Repository

Diese Programme sind kostenlos zu bekommen. Ihre Readmes oder Lizenzen erlauben aber keine
Weitergabe, oder sie verbieten sie ausdrücklich (Pangea, Apple, Halo-Demo).
Für Tests holt man sie vom Macintosh Repository: `tools/executor/macapps/mrdl.py search NAME`,
dann `mrdl.py get SEITE ZIEL`. Die Seite steht im Manifest in der Spalte Quelle-URL.

| System | Programm |
| --- | --- |
| Mac OS 8 | Civilization II (Demo), Diablo (Spawn), Glider PRO 1.1.2, Marathon (Demo), Marathon 2 (Demo), Myth (Demo), SimCity 2000 (Demo), StarCraft (Demo), Warcraft II (Demo), Xmas Lemmings (Demo), Acrobat Reader 3.02, Internet Explorer 4.01, Netscape Navigator 3.03, QuickTime 2.5 |
| Mac OS 9 | Bugdom (Demo), Escape Velocity Nova 1.0.10, iCab 3.0.5, Nanosaur 1.3.4, Otto Matic (Demo), Quake III Arena (Demo), Unreal Tournament 3.48 (Demo), Acrobat Reader 4.05, Internet Explorer 5.1.7, Netscape 7.02, Opera 6.03, QuickTime 4.1.2 und 5.0.2, RealPlayer 8 |
| Mac OS X | iCab 3.0.5, Nanosaur 2 (Demo), Halo (Demo), Adobe Reader 7.1.0, Internet Explorer 5.2.3, Opera 9.22, QuickTime 7.6, Safari 5.0.6, iTunes 10.6.3 |

Auspacken in QRX OS One: `QRXUnSit ARCHIV ZIEL MAC` (StuffIt, auch `.sea`), `QRXMacFS` (BinHex
`.hqx`, MacBinary `.bin`, DiskCopy/`.dmg`); auf Linux: `7z x` für `.dmg`. Starten: klassisches
Mac OS mit `Executor`, Mac OS X (PowerPC) mit `qrx-darwin` ([docs/QRXDARWIN.md](../../docs/QRXDARWIN.md)).
