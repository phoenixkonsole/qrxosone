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
- **Weiterhin nutzbar:** Rechtsklick-Menüs und Amiga-Tasten-Kürzel der Programme bleiben
  unverändert.
- **Wo der Look gewählt wird:** Die früheren Look-Knöpfe QRX/WIN/MAC/AMI sind aus der Leiste
  verschwunden. Der Look wird jetzt in den Einstellungen gewählt.

![Writer im Mac-Look, sein Menü in der Leiste](qrx-desktop-topbar-menus-mac.png)

## Einstellungen

Das Zahnrad öffnet `QRXDesktopPrefs` („QRX Settings“):

- **Look:** Ein Klick wirkt sofort, auf Rahmen, Leiste, Menüs und Desktop.
- **Weitere Einstellungen:** Hintergrundbild und Mauszeiger.
- **Übertragung:** Die Wahl geht über den Port `QRXDESKTOP` an den Desktop. Die Nachricht hat
  dafür ein Feld `look` bekommen. Ältere Absender ohne dieses Feld erkennt der Desktop an
  `mn_Length`.

![Einstellungen mit der Look-Auswahl](qrx-desktop-settings-look.png)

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
  - Look-Wechsel über die Einstellungen (QRX → MAC → WIN → AMI).
  - `OpenWorkbenchObject("SYS:Apps")`, das QRX Drive öffnet.
