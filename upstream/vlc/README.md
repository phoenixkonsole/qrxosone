# VLC 3.0.24 und FFmpeg 7.1.1, unverändert

Die Release-Archive, aus denen `tools/vlc` den Player für QRX OS One 64 baut, so wie sie veröffentlicht wurden.
Bezogen über den Ubuntu-Spiegel (`archive.ubuntu.com/ubuntu/pool/universe/{v/vlc,f/ffmpeg}`), dort als
`*.orig.tar.xz` mit der Signatur des jeweiligen Projekts (`*.asc`: VideoLAN-Schlüssel `A341FD76…835B911E`,
FFmpeg-Schlüssel `FCF986EA…D67658D8`); videolan.org war aus der Bauumgebung nicht erreichbar.

| Datei | |
| --- | --- |
| `vlc_3.0.24.orig.tar.xz`, `.asc` | VLC media player 3.0.24 (VideoLAN) |
| `ffmpeg_7.1.1.orig.tar.xz`, `.asc` | FFmpeg 7.1.1 |
| `SHA256SUMS` | Prüfsummen; `tools/vlc/fetch.sh` prüft die Archive dagegen, bevor es auspackt |

Die Signaturen sind noch nicht gegen die Schlüssel geprüft (der Schlüsselserver war nicht erreichbar):
`gpg --verify vlc_3.0.24.orig.tar.xz.asc vlc_3.0.24.orig.tar.xz` mit VideoLANs Release-Schlüssel nachholen.
