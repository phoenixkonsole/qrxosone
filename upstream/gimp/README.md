# Quellen für den GIMP-Port (QRX OS One 64)

Unveränderte Original-Archive (`*.orig.tar.*`) aus dem Ubuntu-Archiv (`archive.ubuntu.com/ubuntu/pool`),
geholt von `tools/gimp/fetch.sh` nach der Liste `tools/gimp/sources.list`.

- Jedes Archiv ist gegen die `Checksums-Sha256` der `.dsc`-Datei des Pakets geprüft und in `SHA256SUMS` festgehalten.
- Hier wird nichts verändert. Die Anpassungen für AROS 64 liegen getrennt davon als Patches in
  `tools/gimp/patches/<paket>/`, eigener Code in `tools/gimp/qrx/`.
