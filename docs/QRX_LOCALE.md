# Eine Sprache für alle Programme

Sprache und Region werden in QRX OS One einmal eingestellt, und sie gelten für alle Programme:
für AROS selbst und für jede Kompatibilitätsebene. Wer Deutsch wählt, bekommt Deutsch in
AmigaOS-, MorphOS-, Windows-, Linux- und Mac-OS-X-Programmen, soweit die Programme selbst übersetzt sind.

![Sprache & Region in den QRX Settings](qrx-settings-language-de.png)

## Einstellen

- **Wo:** QRX Settings, Seite „Sprache & Region“ (Language & Region). Die Seite zeigt Sprache, Land,
  Zahlen, Währung, Datum und Uhrzeit, wie sie gerade gelten.
- **Ändern:** Die Zeile „Locale“ öffnet den Locale-Editor von AROS. Dort Land und bevorzugte
  Sprachen wählen und „Speichern“.
- **Datei:** Der Editor speichert `ENVARC:Sys/locale.prefs` (`SYS:Prefs/Env-Archive/Sys/locale.prefs`).
  Beim Start kopiert die Startup-Sequence sie nach `ENV:` und gibt sie mit `C:SetLocale` an die
  locale.library. `IPrefs` geht hier nicht, es braucht die `kms.library`.
- **Wann es wirkt:** Programme übernehmen eine Änderung, wenn sie starten.

![Der Locale-Editor auf Deutsch](qrx-locale-editor-de.png)

## Was jede Ebene bekommt

Alle Ebenen lesen dieselbe Datei über `tools/qrxlocale/qrx_syslocale.h`. Der Header hat keine
Abhängigkeiten und läuft unter AROS wie auf dem Host. Er übersetzt die Wahl in die Begriffe der
jeweiligen Ebene:

| Ebene | Programme bekommen |
|---|---|
| AROS | die locale.library mit `german.language`, die Kataloge unter `LOCALE:Catalogs/german` |
| AmigaOS 3/4, MorphOS (QRXOS3, QRXOS4, QRXMorphOS) | `OpenLocale`: Sprache, Zahlen, Währung, Datum; `GetLocaleStr` und `FormatDate` mit deutschen Tages- und Monatsnamen; Kataloge (siehe unten) |
| Windows (qrx-win32, qrx-win64) | LCID 0x0407 für `GetUserDefaultLCID` und die Ressourcensprache; `GetLocaleInfo(Ex)` mit Komma, Punkt, `dd.MM.yyyy`, EUR, `de`/`DE`; `GetUserDefaultLocaleName` „de-DE“ |
| Linux (QRXLinuxRun/qrx-i386, qrx-x64) | `LANG=de_DE.UTF-8`, `LANGUAGE=de_DE:de` statt `LANG=C`; `-e LANG=…` überschreibt das |
| Mac OS X (QRXDarwin) | `AppleLanguages` („de“, „en“), `AppleLocale` „de_DE“, `CFLocale` mit Trennzeichen und Währung; `.lproj`-Ressourcen in der Sprache |
| Raspberry Pi 4 (ARMithlon-Linux) | Bootmenü, RAM-Auswahl, Startbildschirme und Ersteinrichtung auf Deutsch, sonst Englisch (siehe unten) |
| QRX-Programme (IPFS-Einstellungen, IPFS in QRX Drive) | Texte auf Deutsch, sonst Englisch |

**Kataloge für AmigaOS- und MorphOS-Programme:**
- `OpenCatalogA` liest den IFF-Katalog (CTLG) aus `PROGDIR:Catalogs/<Sprache>/` oder
  `LOCALE:Catalogs/<Sprache>/`.
- Gesucht wird unter dem Amiga-Namen („deutsch“, so liefern Aminet-Programme ihre Kataloge) und
  unter dem AROS-Namen („german“).
- `OC_Language` und `OC_BuiltInLanguage` werden beachtet. Fehlt eine Nummer im Katalog, gilt der
  eingebaute Text.

## Raspberry Pi 4: Bootmenü und Startbildschirme

Die Linux-Seite des Pi-Images spricht Englisch oder Deutsch. Das gilt für Bootmenü, RAM-Auswahl,
Startbildschirme und Ersteinrichtung. `/usr/sbin/qrx-lang` entscheidet, der Reihe nach:

1. `lang=de` oder `lang=en` in `qrx.txt` auf der Boot-Partition. Das lässt sich an jedem Rechner
   ändern.
2. Die erste bevorzugte Sprache aus den Locale-Einstellungen von QRX OS One 64
   (`/data/qrx64/Prefs/Env-Archive/Sys/locale.prefs`). „german“ oder „deutsch“ ergibt Deutsch,
   jede andere Sprache Englisch.
3. Die letzte Antwort aus `/etc/qrx/lang`. Die ersten Startbildschirme laufen, bevor `/boot` und
   `/data` eingehängt sind.
4. Englisch.

Wer in QRX OS One Deutsch einstellt, sieht beim nächsten Start auch das Bootmenü auf Deutsch.
Umlaute schreibt die Linux-Konsole als „ue“, „oe“, „ae“.

## Woher die Datei kommt, der Reihe nach

1. `QRX_LOCALE` (z. B. `de_DE`): Überschreiben für ein Programm oder einen Test.
2. `QRX_LOCALE_PREFS`: Pfad zu einer `locale.prefs`.
3. Im Gast `ENV:Sys/locale.prefs`, dann `ENVARC:Sys/locale.prefs`. Auf dem Host (QRXDarwin)
   `$QRX_SYSROOT/Prefs/Env-Archive/Sys/locale.prefs`; `QRX_SYSROOT` ist der Systembaum, den die
   Engine als `SYS:` bereitstellt, auf dem Pi `/data/qrx64`.
4. `LANG` des Host-Prozesses.
5. Englisch, USA. So startet ein frisches System, wie AROS.

Ältere Schalter gelten weiter und gehen vor: `QRX_LANG` und `-l` bei Windows, `QRX_DARWIN_LANG` bei
QRXDarwin. Bisher startete qrx-win32 ohne Einstellung immer auf Deutsch. Jetzt folgt es der
Systemeinstellung wie alle anderen Ebenen.

## Bauen

- **Sprachmodule:** `aros-qrx/build-linux.sh` baut `german.language` und die anderen 30 Sprachen
  mit dem Ziel `workbench-locale-languages-qrx`
  (Patch `aros-5b5fd4c-qrx-locale-languages.patch`). Das AROS-Ziel zieht sonst die
  Link-Bibliotheken von AROSTCP mit, die für m68k64 nicht bauen.
- **Installieren:** `build-qrxos64.sh` kopiert `Locale/Countries`, `Languages` und `Catalogs`.
  Die Startup-Sequence weist `LOCALE:` zu und ruft `SetLocale` auf.

## Geprüft

- **Im Gast (QRX OS One 64 auf der 68100EC64-Engine, deutsche `locale.prefs`):**
  - qrx-win32 mit einem MinGW-Testprogramm: `lcid=0407 dec=, grp=. date=dd.MM.yyyy cur=EUR name=Deutsch iso=de-DE`.
  - QRXOS3 mit `os3-tests/catalog`: `german.language`, „Montag“, Katalogtext „Hallo“.
  - AROS-Systemmeldungen und der Locale-Editor auf Deutsch.
- **Auf dem Host:**
  - `tools/qrxppc/test_os3.sh` prüft die Kataloge auf Deutsch und Englisch; die ganze Reihe läuft
    ohne Fehler, ebenso `test_mos.sh`.
  - qrx-x64 gibt `LANG=de_DE.UTF-8` weiter.
  - qrx-win32 antwortet auch auf Französisch (`fr_FR`: LCID 040C) richtig.

## Grenzen

- **Namen:** Tages- und Monatsnamen kennen die Windows- und die Amiga-Ebene nur auf Deutsch und
  Englisch. Andere Sprachen bekommen ihre Kennung, Zahlen- und Datumsformate, aber englische Namen.
- **Zeichensatz:** Die Windows-Codepage bleibt 1252, die Amiga-Ebene ISO-8859-1. Das reicht für
  westeuropäische Sprachen.
- **Linux:** Die Programme bekommen `LANG`. Übersetzungen und Formate brauchen aber die
  Locale-Daten und `.mo`-Dateien im Linux-Wurzelverzeichnis des Programms.
- **Mac OS Classic (Executor):** Noch nicht angebunden. Die Programme bringen ihre Sprache selbst mit.
- **QRX-eigene Programme (Writer, Spreadsheet …) und QRXDesktop:** Ihre Texte sind noch englisch.
- **Palette:** Der Editor fehlt weiterhin (Absturz auf m68k64).
