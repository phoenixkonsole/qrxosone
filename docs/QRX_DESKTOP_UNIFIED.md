# QRX Desktop: ein Look für alles

QRXDesktop ist auf QRX OS One die Workbench – wie Wanderer oder Directory Opus Magellan.
Alle Fenster, die obere Leiste und die Menüs folgen einem gemeinsamen Look. Zur Auswahl
stehen QRX, WIN, MAC und AMI (AMI ist nacktes Intuition).

![Menüs des aktiven Programms in der oberen Leiste (QRX-Look)](qrx-desktop-topbar-menus-qrx.png)

## Fensterrahmen

- **Intuition-Decorator:**
  - Jeder Fensterrahmen kommt vom Intuition-Decorator, auch bei fremden Programmen.
  - Die Themes QRX, WIN und MAC liegen in `SYS:Themes` (`tools/armithlon/themes/make-themes.py`).
  - Bei AMI läuft der eingebaute Intuition-Rahmen (`C:Decoration BUILTIN`).
  - Ein Wechsel zeichnet alle offenen Fenster sofort neu. Dafür sorgt der Patch
    `tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-intuition-decor-switch.patch`.
- **Mac-Look:** Schließen, Tiefe und Zoom sitzen links (`GadgetsLeft = Yes` im Theme).
- **Eigene Fenster von QRXDesktop:** QRX Terminal und QRX Drive sind echte Intuition-Fenster
  (GIMMEZEROZERO). Der Inhalt wird in eine virtuelle Bitmap gezeichnet und in den Innenbereich
  geblittet (`build-desktop.py`, `frame_windows`).
- **QRX-Programme:** Writer, Spreadsheet, Presenter, Hardware, Settings und Welcome nutzen
  dieselbe Technik (`build-system-apps.py`). Jedes hat ein GadTools-Menü (Project: Open, Save,
  Quit bzw. Quit).

## Obere Leiste

`tools/armithlon/desktop/qrx_topbar.c` zeichnet eine Leiste für alle vier Looks:

- **Links die Marke:** Ein Klick öffnet das Systemmenü (About, Settings, Overview).
- **Daneben die Menüs:**
  - Gezeigt werden die Menüs des zuletzt aktiven Programmfensters, wie beim Mac.
  - Grundlage ist dessen Intuition-Menüleiste (`MenuStrip`), mit Untermenüs, Haken,
    gesperrten Einträgen und Amiga-Kürzeln.
  - Ist eines der eigenen Fenster aktiv, zeigt die Leiste die Menüs von QRXDesktop
    (File / Window / Help).
- **Rechts ein Zahnrad:** Es öffnet die Einstellungen (QRXDesktopPrefs). Ist das Fenster schon
  offen, holt es das Zahnrad nach vorne.

### So funktioniert ein Menü

- **Aufklappen:** Ein Menü liegt über einem Standbild des Bildschirms und damit über allen
  Fenstern, wie die Menüs von Intuition.
- **Auswahl:**
  - Die Auswahl erreicht das Programm als normales `IDCMP_MENUPICK` mit dem
    `FULLMENUNUM`-Code. `ItemAddress()` und `NextSelect` funktionieren wie gewohnt.
  - Haken und gegenseitiger Ausschluss werden so gesetzt, wie Intuition es tut.
- **Wechseln:** Ist ein Menü offen, genügt es, mit der Maus auf einen anderen Leisteneintrag zu
  fahren; dessen Menü klappt ohne weiteren Klick auf.
- **Ohne Flackern:** Leiste, Menüs, Startmenü, Taskleiste (mit der RAM-Anzeige), Mixer und
  Übersicht zeichnen zuerst in eine Bitmap außerhalb des Bildschirms und kopieren sie dann in einem
  Schritt ins Fenster.
- **Weiterhin nutzbar:** Rechtsklick-Menüs und Amiga-Tasten-Kürzel der Programme bleiben
  unverändert.
- **Wo der Look gewählt wird:** Die früheren Look-Knöpfe QRX/WIN/MAC/AMI sind aus der Leiste
  verschwunden. Der Look wird jetzt in den Einstellungen gewählt.

![Writer im Mac-Look, sein Menü in der Leiste](qrx-desktop-topbar-menus-mac.png)

## Schriften (QRX OS One 64)

- Die AROS-Bitmap-Schriften `arial`, `ttcourier`, `fixed`, `XEN` und `stop` liegen in `FONTS:`, jeweils mit
  ihrer `.font`-Datei (`tools/armithlon/make-font-contents.py`).
- Zune-Programme (MUI) nutzen `arial/13` als Normalschrift: `ENV:zune/global.prefs` (`make-zune-prefs.py`), statt
  topaz/8.
- **Voraussetzung im AROS-Kern:** `dos.library` reicht 68k-HUNK-Dateien an QRXOS3 weiter. Bitmap-Schriften sind
  ebenfalls HUNK-Dateien, die `diskfont.library` mit `LoadSeg()` lädt. `aros-5b5fd4c-qrx-foreign-fonts.patch`
  nimmt sie aus: Der erste Hunk mit der `DiskFontHeader`-Kennung `0x0f80` wird normal geladen.

![Zune-Fenster mit arial 13 im QRXDesktop](armithlon/screenshots/zune-arial13-qrxdesktop.png)

## Einstellungen

Das Zahnrad öffnet `QRXDesktopPrefs` („QRX Settings“). Es ist wie die Systemeinstellungen
eines aktuellen macOS aufgebaut:

- **Links die Seitenleiste:**
  - Oben ein Suchfeld. Tippen filtert die Einträge (auch nach Stichwörtern wie „aros“ oder
    „clock“), Return öffnet den ersten Treffer, Esc leert das Feld.
  - Darunter die Systemkarte („QRX OS One 64“).
  - Dann die Einträge in Gruppen: WLAN & Bluetooth, Netzwerk, IPFS · Ton · Allgemein,
    Erscheinungsbild, Schreibtisch & Hintergrund, Displays · Tastatur, Maus & Zeiger, Drucker ·
    Datum & Uhrzeit, Sprache & Region · Speicher.
- **Rechts die Seite:** Karten mit Zeilen. Eine Zeile mit „>“ öffnet das zuständige Programm.
  Fehlt es, steht dort „not installed“.
- **Farben:** Das Fenster folgt dem Look (QRX dunkel, WIN und MAC hell, AMI grau). Ein Wechsel
  färbt es sofort um.
- **Wirkung:** Jede Wahl gilt sofort und wird gespeichert (`SYS:QRX/Prefs/desktop.cfg`). Wird
  das Fenster wieder aktiv, liest es die Datei neu ein.

| Seite | Inhalt |
|---|---|
| WLAN & Bluetooth, Netzwerk, IPFS | `QRXWireless`, `QRXNetwork`, `SYS:Prefs/Network`, `QRXIPFSPrefs` |
| Ton | AHI-Editor (`SYS:Prefs/AHI`) |
| Allgemein | System, Kickstart, Speicher, Bildschirm; QRXInfo, QRXHardware, App Store |
| Erscheinungsbild | Look, Fenster-Theme, Theme-Import, Schriften (Font), Fenster (IControl) |
| Schreibtisch & Hintergrund | Hintergrundbild mit Vorschau |
| Displays | ScreenMode |
| Tastatur, Maus & Zeiger | Input, Pointer, Mauszeiger des Desktops |
| Drucker | Printer |
| Datum & Uhrzeit | aktuelle Uhrzeit, Time-Editor |
| Sprache & Region | Sprache, Land und Formate für alle Ebenen ([QRX_LOCALE.md](QRX_LOCALE.md)), Locale-Editor |
| Speicher | alle Laufwerke mit Belegung |

![Erscheinungsbild im Mac-Look](qrx-desktop-settings-look.png)

### Fenster-Themes

- **Automatisch:** Das Theme folgt dem Look (QRX, WIN, MAC; bei AMI der eingebaute Rahmen).
- **Festes Theme:** Jede Schublade in `SYS:Themes` mit `System/Config` ist wählbar. Sie gilt
  dann in jedem Look. Gespeichert wird sie als `theme=<Name>` in `desktop.cfg`.
- **Übertragung:** Die Wahl geht über den Port `QRXDESKTOP` an den Desktop. Die Nachricht ist
  gewachsen: V1 Hintergrund und Zeiger, V2 `look`, V3 `theme[32]`. Ältere Absender erkennt der
  Desktop an `mn_Length`.

### AROS-Themes importieren

„Import AROS theme…“ (auch im Menü Settings, Amiga-I) fragt nach einer Schublade:

- **Was erkannt wird:** Eine Theme-Schublade (sie hat `System/Config`) oder eine Schublade mit
  mehreren Themes, bis zwei Ebenen tief. Groß- und Kleinschreibung spielt keine Rolle, AROS
  liefert `system/` und `menu/` klein.
- **Was kopiert wird:** `System` und `Menu` nach `SYS:Themes/<Name>`. `Env-Archive` und
  `images` (Zune-Vorgaben von AROS) bleiben weg, sie würden die QRX-Einstellungen überschreiben.
- **Was ergänzt wird:** Fehlen dem Theme Bilder, die der Decorator braucht (Close, Depth, Zoom,
  Size, Titlebar, STitlebar, SDepth, die Pfeile, Container, Knob) oder die Menü-Schublade,
  kommen sie aus dem QRX-Theme. So ist jedes Gadget zeichnbar.
- **Protokoll:** `SYS:Themes/<Name>/QRX-Import` hält Quelle und Ergänzungen fest.
- **Danach:** Das (letzte) importierte Theme ist sofort aktiv.
- **Ohne Fenster:** `QRXDesktopPrefs IMPORT <Schublade> QUIT` importiert und meldet das
  Ergebnis in der Shell. `PAGE <Name>` öffnet eine Seite direkt, z. B. `PAGE Storage`.

Getestet mit den Themes Ice und DarkEnder aus `images/Themes` von AROS.

![AMI-Look mit dem importierten Theme Ice](qrx-desktop-settings-ami-theme.png)

### AROS-Prefs-Editoren

Die verlinkten Editoren sind die Zune-Programme von AROS:

- **Bauen:** `aros-qrx/build-linux.sh` baut Time, Font, ScreenMode, Input, Pointer, Printer,
  Locale und IControl. Dazu kommen ihre Zune-Klassen (PrefsEditor, PrefsWindow,
  SystemPrefsWindow, Clock, Calendar, HotkeyString) und `codesets.library`. Es nimmt die
  `-quick`-Ziele mit `-catalogs-quick` davor (Locale und IControl auch `-images`). Die vollen
  Ziele ziehen AROSTCP mit, das für m68k64 nicht baut.
- **Installieren:** `build-qrxos64.sh` kopiert sie nach `SYS:Prefs`, die Länder nach
  `SYS:Locale/Countries`.
- **THEME:** Zune-Programme suchen ihr Theme in `THEME:`. Die Startup-Sequence weist es auf
  `SYS:Themes/QRX` zu, sonst fragt jedes Programm nach dem Laufwerk „THEME“.
- **Menüs:** Wie bei jedem Intuition-Programm stehen ihre Menüs in der oberen Leiste.
- **Offen:**
  - **Palette:** Der Editor stürzt auf m68k64 mit einem Bus-Fehler ab. Er wird darum nicht
    gebaut, „Colours“ zeigt „not installed“.
  - **Locale:** Kennt nur Englisch. Die Sprachmodule (`workbench-locale-languages`) haben kein
    `-quick`-Ziel. Die 59 Länder sind dabei.

![Der Time-Editor aus den Einstellungen geöffnet](qrx-desktop-settings-prefs-editor.png)

## Workbench

`tools/armithlon/desktop/qrx_wbhandler.c` meldet QRXDesktop mit `RegisterWorkbench()` bei der
workbench.library an:

- **`WBHM_TYPE_OPEN`:** Öffnet die Schublade in QRX Drive. Das gilt für `OpenWorkbenchObject()`
  auf ein Verzeichnis, WBOPEN und ARexx.
- **`WBHM_TYPE_UPDATE`:** Liest QRX Drive und den Desktop neu ein.
- **`SHOW` und `HIDE`:** Werden nur beantwortet.
- **Programme mit Icon:**
  - Sie starten über `OpenWorkbenchObject()`.
  - Damit bekommen sie eine WBStartup-Nachricht, ihre ToolTypes und die Stackgröße aus dem Icon.
  - Projekte mit Default Tool starten genauso.
- **Wenn schon eine andere Workbench läuft:** Ist z. B. Wanderer auf einem geliehenen
  Bildschirm schon angemeldet, bleibt QRXDesktop ein normales Programm.

## Bauen (QRX OS One 64)

```
QRX_CC64=.../cc64 python3 tools/armithlon/build-desktop.py      # QRXDesktop64, QRXDesktopPrefs64
QRX_CC64=.../cc64 python3 tools/armithlon/build-system-apps.py  # QRXWriter64, QRXSpreadsheet64, ...
```

- **Installieren:** Die `*64`-Programme kommen ohne die Endung `64` nach `C:` des
  64-Bit-Systems (`build-qrxos64.sh`, `QRX64_EXTRA_C`). `QRX:` zeigt dort auf `SYS:`, darum
  findet QRXDesktop sie unter `QRX:C/...`.
- **32-Bit-Build:** Läuft ohne `QRX_CC64` wie bisher über `.build/qrx-sdk`.
- **Geprüft:** Alles oben ist auf QRX OS One 64 (68100EC64-Engine, Aufnahmen ohne Fenster)
  getestet:
  - Menüauswahl mit Untermenü und Haken, protokolliert von einem GadTools-Testprogramm.
  - Look-Wechsel über die Einstellungen (QRX → MAC → WIN → AMI), das Fenster färbt sich mit um.
  - Theme-Import von Ice und DarkEnder, Auswahl von Ice in MAC und AMI.
  - Die Editoren Time, Font, ScreenMode, Input, Pointer, Printer, Locale und IControl öffnen
    sich, Time auch per Klick aus den Einstellungen.
  - Im AMI-Look ist die Überschrift „QRX APPS“ im rechten Panel lesbar (vorher schwarz auf
    Schwarz).
  - `OpenWorkbenchObject("SYS:Apps")`, das QRX Drive öffnet.
