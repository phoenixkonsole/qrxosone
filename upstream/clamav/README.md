# ClamAV 1.5.4, OpenSSL 3.5.5, libmspack 0.11, unverändert

Die Release-Archive, aus denen `tools/aresav` **ARES AV** für QRX OS One 64 baut, so wie sie
veröffentlicht wurden. Bezogen über den Ubuntu-Spiegel (`archive.ubuntu.com/ubuntu/pool/main/{c/clamav,o/openssl,libm/libmspack}`),
jeweils gegen die SHA-256-Summe in der `.dsc` des Pakets geprüft (die `.dsc`-Dateien sind von Ubuntu signiert).
github.com/Cisco-Talos und clamav.net waren aus der Bauumgebung nicht erreichbar.

| Datei | |
| --- | --- |
| `clamav_1.5.4+dfsg.orig.tar.bz2` | ClamAV 1.5.4 (Cisco Talos), mit den Rust-Crates in `.cargo/vendor`. Debians „dfsg“-Archiv lässt UnRAR (unfreie Lizenz) und die mitgelieferte libmspack weg. |
| `openssl_3.5.5.orig.tar.gz`, `.asc` | OpenSSL 3.5.5 (LTS) mit der Signatur des OpenSSL-Projekts |
| `libmspack_0.11.orig.tar.gz` | libmspack 0.11alpha (CAB, CHM, LZX …), ersetzt die bei Debian entfernte Kopie in ClamAV |
| `crates/` | drei Rust-Crates in neueren Versionen als in ClamAVs `vendor`, weil es für sie AROS-Patches gibt: `libc-0.2.189`, `getrandom-0.3.4`, `errno-0.3.14` (von crates.io, Prüfsummen gegen den crates.io-Index geprüft) |
| `SHA256SUMS` | Prüfsummen; `tools/aresav/fetch.sh` prüft alles dagegen, bevor es auspackt |

Die OpenSSL-Signatur ist noch nicht gegen den Schlüssel geprüft (kein Schlüsselserver erreichbar):
`gpg --verify openssl_3.5.5.orig.tar.gz.asc openssl_3.5.5.orig.tar.gz` nachholen.
