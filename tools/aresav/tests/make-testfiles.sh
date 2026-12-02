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
# RAR (libarchive's readers, src/ares_unrar.c): EICAR stored in RAR4 and RAR5, a ZIP inside a RAR5, and
# compressed samples from libarchive's tests (found by ares-test-rar.hsb: hashes of files inside them)
mkdir -p "$D/rar"
H=$(cd "$(dirname "$0")" && pwd)
python3 -I "$H/make-rar.py" 4 "$D/rar/eicar4.rar" docs/readme.txt=/dev/null dir/eicar.com="$T/eicar.com"
python3 -I "$H/make-rar.py" 5 "$D/rar/eicar5.rar" eicar.com="$T/eicar.com"
python3 -I "$H/make-rar.py" 5 "$D/rar/zip-in-rar5.rar" inner/eicar.zip="$T/eicar.zip"
python3 -I "$H/rar-samples.py" "$H/../../../upstream/gimp/libarchive_3.8.11.orig.tar.xz" "$D/rar"
rm -rf "$T"
# COUNT (default 40) clean files of 4 to 40 KB; BIG=1 adds copies of the system's programs and libraries
# (real executables: what a scan meets most)
i=0; while [ $i -lt ${COUNT:-40} ]; do head -c $((4096 + (i % 40) * 997)) /dev/urandom > "$D/sub/clean$i.bin"; i=$((i + 1)); done
if [ "${BIG:-0}" = 1 ] && [ -n "${AROS_TREE:-}" ]; then mkdir -p "$D/progs"; cp "$AROS_TREE"/C/* "$AROS_TREE"/Libs/*.library "$D/progs/" 2>/dev/null || true; fi
printf 'Hello from QRX OS One 64\n' > "$D/readme.txt"
# found only by their hashes (ares-test.hdb, .hsb): MD5, SHA-1, SHA-256 (the hash door, service 15)
printf 'ARES AV hash test: md5\n' > "$D/hash-md5.txt"
printf 'ARES AV hash test: sha1\n' > "$D/hash-sha1.txt"
i=0; while [ $i -lt 2000 ]; do printf 'ARES AV hash test: sha256 %05d\n' $i; i=$((i + 1)); done > "$D/sub/hash-sha256.txt"
