# Globale Kompatibilitätstabelle

`qrx-kompatibilitaet.xlsx` ist die gemeinsame Tabelle aller Kompatibilitäts-Sessions. Sie enthält Amiga-artige Systeme, Windows, Linux und Mac.

**Blätter**

| Blatt | Inhalt |
|---|---|
| Kompatibilität | App Name, Kategorie, Betriebssystem, Status der Kompatibilität, Version, Runner, Notiz, Quelle, Zuständige Session, Stand |
| Übersicht | Zahl der Apps je Betriebssystem und Status |
| amiga-news … | Releases der vier aktuellsten Seiten von amiga-news.de, mit zuständiger Session |
| Legende | Bedeutung der Statuswerte |

Die Quelle der Tabelle sind die Text-Dateien `apps.tsv` und `amiganews-*.tsv` in diesem Ordner. So wird sie neu gebaut:

    python3 tools/compat/build-xlsx.py

## Meldung der Sessions

Jede Kompatibilitäts-Session meldet ihren Stand regelmäßig an die Organisator-Session "QRX OS One bootbares Image". Das geschieht spätestens vor dem täglichen Snapshot-Termin um 23:00 Uhr (Europe/Berlin) und als Tabelle in genau diesen Spalten:

| App | Version | Kategorie | Original-System | Runner | Status | Notiz | Quelle |

**Erlaubte Werte**

- **Status:**
  - läuft
  - läuft mit Einschränkungen
  - startet, nicht nutzbar
  - läuft nicht
  - ungetestet-geplant
- **Original-System:**
  - AmigaOS 3.x (68k)
  - Vampire 68080 (AmigaOS 3.x)
  - AmigaOS 4 (PPC)
  - MorphOS (PPC)
  - AROS (i386/x86_64/ARM/m68k)
  - Windows (32/64)
  - Linux (x86/x86_64)
  - Mac OS Classic
  - Mac OS X (PPC)
  - DOS
  - other

**Pflegeregeln**

- Je App und System gilt die neueste getestete Version. Wird eine neuere Version getestet, ersetzt ihre Zeile die alte. Die alte Version wird in der Notiz erwähnt.
- Eine Version, die schon im Test ist, wird nicht ein zweites Mal getestet. Dafür prüft jede Session vorher `apps.tsv`.
