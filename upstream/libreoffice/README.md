# Quellen für den LibreOffice-Port (QRX OS One 64)

Unveränderte Original-Archive. Die Anpassungen für AROS 64 liegen getrennt davon in
`tools/libreoffice/patches/`, die Bauskripte in `tools/libreoffice/`.

| Datei | Herkunft | geprüft gegen |
| --- | --- | --- |
| `libreoffice_26.8.3.1.orig.tar.xz.part00`–`06` | Ubuntu-Archiv (`pool/main/libr/libreoffice`), identisch mit TDFs `libreoffice-26.8.3.1.tar.xz` | `Checksums-Sha256` von `libreoffice_26.8.3.1-0ubuntu1.dsc` **und** Signatur `…orig.tar.xz.asc` mit dem Schlüssel des LibreOffice Build Team (`C283 9ECA D940 8FBE 9531 C3E9 F434 A1EF AFEE AEA3`, `libreoffice-signing-key.asc`, aus Ubuntus `debian/upstream/signing-key.asc`) |
| `externals/*` (58 Archive) | Ubuntus `libreoffice_26.8.3.1.orig-tarballs.tar.xz` (das Bündel der Fremdarchive, das LibreOffice selbst baut), nur die für diese Konfiguration nötigen | jede Datei gegen ihren SHA-256 in LibreOffices `download.lst` (im signierten Quellarchiv); 0 Abweichungen |
| `externals/icu4c-78.3-sources.tgz` | Ubuntus `icu_78.3.orig.tar.gz` | `.dsc`, und byte-gleich mit dem Archiv, das `download.lst` verlangt |
| `externals/boost1.90_1.90.0.orig.tar.xz.part*` | Ubuntus `boost1.90` (LibreOffice 26.8 will 1.91, das es in Ubuntu noch nicht gibt) | `.dsc`; `tools/libreoffice/make-boost-tarball.sh` macht daraus reproduzierbar `boost_1_90_0.tar.xz` (SHA-256 `28fbf8e9…`, so im Patch in `download.lst` eingetragen) |
| `externals/fonts-dejavu_2.37.orig.tar.bz2` | Ubuntu (`fonts-dejavu`), Quellen der DejaVu-Schriften | `.dsc`; die TTFs baut `package-appstore.sh` mit fontforge |
| `libreoffice-translations-de-26.8.3.1.tar.xz` | der deutsche Teil (`translations/source/de`) von Ubuntus `libreoffice_26.8.3.1.orig-translations.tar.xz` (240 MB, alle Sprachen), für die deutsche Oberfläche (`--with-lang=de`) | `tools/pawoffice/make-translations-de.sh` prüft das Ursprungsarchiv gegen `Checksums-Sha256` der `.dsc` und schneidet den Auszug reproduzierbar heraus (SHA-256 in `SHA256SUMS`) |

Alle Dateien (Teilstücke zusammengesetzt) stehen in `SHA256SUMS`. `tools/libreoffice/prepare.sh` setzt
zusammen, prüft Prüfsummen und Signatur und packt aus; ein Download ist dafür nicht nötig.

Teilstücke zu 45 MiB, weil GitHub Dateien über 100 MB ablehnt (wie bei `upstream/reactos`).
TDFs eigene Server (`download.documentfoundation.org`, `dev-www.libreoffice.org`) waren aus der
Bauumgebung nicht erreichbar, deshalb kommen die Archive aus dem Ubuntu-Archiv.

Lizenzen: LibreOffice MPL-2.0 (Teile LGPL-3.0+/Apache-2.0), die Fremdbibliotheken unter ihren eigenen
Lizenzen (in den Archiven), DejaVu unter der Bitstream-Vera-Lizenz.
