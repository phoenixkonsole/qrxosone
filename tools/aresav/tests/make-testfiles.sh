#!/bin/sh
# Test files for ARES AV in DIR: the EICAR test file (harmless, the standard test string of
# antivirus programs), the same in a ZIP and in a gzip'd tar, and clean files.
# The EICAR string is put together here so this repository holds no detectable file.
set -e
D=$1; mkdir -p "$D/sub/deeper"
P1='X5O!P%@AP[4\PZX54(P^)7CC)7}$'; P2='EICAR-STANDARD-ANTIVIRUS-TEST-FILE!$H+H*'
printf '%s%s' "$P1" "$P2" > "$D/eicar.com"
T=$(mktemp -d)
cp "$D/eicar.com" "$T/eicar.com"
(cd "$T" && python3 -I -c "import zipfile; z=zipfile.ZipFile('eicar.zip','w',zipfile.ZIP_DEFLATED); z.write('eicar.com'); z.close()")
cp "$T/eicar.zip" "$D/sub/eicar.zip"
tar czf "$D/sub/deeper/eicar.tgz" -C "$T" eicar.com
rm -rf "$T"
i=0; while [ $i -lt 40 ]; do head -c $((4096 + i * 997)) /dev/urandom > "$D/sub/clean$i.bin"; i=$((i + 1)); done
printf 'Hello from QRX OS One 64\n' > "$D/readme.txt"
