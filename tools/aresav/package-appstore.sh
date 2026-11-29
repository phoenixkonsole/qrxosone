#!/bin/bash
# Packs ARES AV for the QRX App Store: OUT/aresav-<version>-qrx64-<rev>.tar.xz with the folder aresav/
#   aresav/Start         launcher (AmigaDOS script with the s bit): makes SYS:ARES (signatures,
#                        certificate, quarantine) when the system has none yet, then the window
#   aresav/Start.info    its icon, aresav/logo.png the emblem (branding/make-logo-headers.py)
#   aresav/ARESAV        the program (AROS 64 ELF from build-ares.sh, debug sections stripped)
#   aresav/clamav.crt    ClamAV's certificate for the signed databases
#   aresav/README.txt    use, where the source is; aresav/COPYING*.txt the licences
# The data stay in SYS:ARES also for the App Store's copy: one set of signatures and one quarantine,
# whichever copy runs. QRX OS One 64 brings ARES AV with it (SYS:ARES/ARESAV); the package is the way
# to newer versions between system releases. Prints size and SHA-256 for the catalog
# (tools/armithlon/appstore/add-to-catalog.sh).
# usage: package-appstore.sh OUT [rev]
set -eu
. "$(dirname "$0")/env.sh"
OUT=$(mkdir -p "$1" && cd "$1" && pwd); REV=${2:-1}
[ -s "$ARES_OUT/ARESAV" ] || { echo "no $ARES_OUT/ARESAV: run build-ares.sh first"; exit 1; }
S=$(mktemp -d "$ARES_WORK/pkg.XXXXXX"); trap 'rm -rf "$S"' EXIT
D=$S/aresav; mkdir -p "$D"
cp "$ARES_OUT/ARESAV" "$D/ARESAV"
cp "$ARES_OUT/Certs/clamav.crt" "$D/clamav.crt"
cat > "$D/Start" <<'EOS'
; ARES AV for QRX OS One 64, installed by the App Store
If NOT EXISTS SYS:ARES/Certs/clamav.crt
  MakeDir >NIL: SYS:ARES SYS:ARES/Signatures SYS:ARES/Quarantine SYS:ARES/Certs
  Copy >NIL: APPS:aresav/clamav.crt SYS:ARES/Certs/
EndIf
Stack 1000000
APPS:aresav/ARESAV
EOS
python3 -I "$ARES_TOOLS/branding/make-logo-headers.py" "$ARES_TOOLS/branding/ares-av-logo.png" "$S/brand"
cp "$S/brand/Start.info" "$S/brand/logo.png" "$D/"
cp "$CLAMAV_SRC/COPYING.txt" "$D/COPYING-ClamAV-GPL-2.0.txt"
cp "$OPENSSL_SRC/LICENSE.txt" "$D/COPYING-OpenSSL-Apache-2.0.txt"
cp "$GIMP_WORK/src/libarchive/COPYING" "$D/COPYING-libarchive-BSD.txt"
[ -d "$CLAMAV_SRC/COPYING" ] && for f in "$CLAMAV_SRC"/COPYING/COPYING.*; do cp "$f" "$D/COPYING-ClamAV-$(basename "$f" | sed 's/^COPYING\.//').txt"; done
cp "$ARES_TOOLS/README-package.txt" "$D/README.txt"
chmod 755 "$D/ARESAV" "$D/Start"; chmod 644 "$D/clamav.crt"
A=$OUT/aresav-$ARES_VERSION-qrx64-$REV.tar.xz
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime='2026-11-29 00:00Z' -C "$S" -cf - aresav | xz -9e -T1 > "$A"
echo "archive:   $A"
echo "bytes:     $(wc -c < "$A")"
echo "installed: $(du -sb "$D" | cut -f1)"
echo "sha256:    $(sha256sum "$A" | cut -d' ' -f1)"
