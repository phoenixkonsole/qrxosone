# Quellen für den OBS-Studio-Port (PawCast, QRX OS One 64)

Unveränderte Original-Archive (`*.orig.tar.*`) aus dem Ubuntu-Archiv (`archive.ubuntu.com/ubuntu/pool`),
geholt von `tools/obs/fetch.sh` nach der Liste `tools/obs/sources.list`.

- Jedes Archiv ist gegen die `Checksums-Sha256` der `.dsc`-Datei des Pakets geprüft und in `SHA256SUMS` festgehalten.
- Hier wird nichts verändert. Die Anpassungen für AROS 64 liegen getrennt davon als Patches in
  `tools/obs/patches/<paket>/`, eigener Code in `tools/obs/qrx/`.
- Was andere Ports schon mitbringen, liegt nicht doppelt hier: Qt 6.8.3 und nlohmann/json aus `upstream/freecad`
  (PawCAD), zlib, bzip2, xz, libpng, FreeType, expat und die DejaVu-Schriften aus `upstream/gimp`, FFmpeg 7.1.1 aus
  `upstream/vlc` (KittyPlay, mit dessen AROS-Patch).

| Archiv | Projekt | Lizenz |
| --- | --- | --- |
| `obs-studio_32.2.2+ds.orig.tar.xz` | OBS Studio 32.2.2 (Debian-„+ds“: ohne gebündelte Fremdbibliotheken wie uthash) | GPL-2.0-or-later |
| `simde_0.8.2.orig.tar.xz` | SIMDe 0.8.2 (SSE-Intrinsics als portables C, nur Header) | MIT |
| `uthash_2.3.0.orig.tar.gz` | uthash 2.3.0 (nur Header; Debian nimmt die Kopie aus OBS heraus) | BSD-1-Clause |
| `jansson_2.14.orig.tar.gz` | Jansson 2.14 (JSON für libobs und rtmp-services) | MIT |
| `x264_0.165.3223+git20250910.0480cb0.orig.tar.xz` | x264 (H.264-Encoder für obs-x264) | GPL-2.0-or-later |
| `speexdsp_1.2.1.orig.tar.gz` | SpeexDSP 1.2.1 (Rauschunterdrückung in obs-filters) | BSD-3-Clause |
| `mbedtls_3.6.7.orig.tar.bz2` | mbedTLS 3.6.7 (RTMPS in obs-outputs, HTTPS in curl) | Apache-2.0 OR GPL-2.0-or-later |
| `curl_8.23.0.orig.tar.gz` | curl 8.23.0 (Frontend: Dienstlisten, Netzwerk) | curl |

Die OpenGL-Bibliothek ist kein Fremdarchiv: die Gast-Seite der GL-3.3-Tür des Boards (`tools/qrxgl68k/guest/qgl3.c`).
