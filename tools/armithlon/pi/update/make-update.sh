#!/bin/bash
# make-update.sh: a release of QRX OS One for qrx-update (the App Store's "QRX OS One" entry on the
# Pi): the slot archive, its manifest and the manifest's Ed25519 signature.
#
#   make-update.sh SLOT-DIR KEY.pem OUT-DIR [NOTES]
#
# SLOT-DIR  one complete system as qrx-update wants it (image/respin.py --slot-out makes it):
#           VERSION, USERDATA, bin/armithlon, bin/armithlon64, System/, System64/, qrx64/,
#           aros-rom.bin, aros-ext.bin, boot.adf, optional core/ (files for the Pi's root fs)
# KEY.pem   the private signing key (openssl genpkey -algorithm ed25519); its public half is
#           /etc/qrx/update.pub in the image. It never goes into the repository.
# OUT-DIR   gets qrx-system-VERSION.tar.xz, manifest.txt, manifest.sig: upload all three to the
#           release the channel names (default: the GitHub release "qrx-system-stable").
# QRX_UPDATE_URL  the channel's base URL (default the GitHub release above)
# Needs OpenSSL 3 (macOS: brew install openssl@3; the system's LibreSSL cannot sign Ed25519).
set -euo pipefail
[ $# -ge 3 ] || { sed -n '2,17p' "$0"; exit 2; }
slot=$1 key=$2 out=$3 notes=${4:-}
base=${QRX_UPDATE_URL:-https://github.com/phoenixkonsole/qrxosone/releases/download/qrx-system-stable}
OPENSSL=${OPENSSL:-openssl}
command -v brew >/dev/null 2>&1 && [ -x "$(brew --prefix openssl@3 2>/dev/null)/bin/openssl" ] && OPENSSL=$(brew --prefix openssl@3)/bin/openssl
ver=$(head -1 "$slot/VERSION" | tr -d '\r')
[[ "$ver" =~ ^[0-9A-Za-z._-]{1,40}$ ]] || { echo "bad VERSION: $ver" >&2; exit 1; }
for f in bin/armithlon aros-rom.bin aros-ext.bin System; do [ -e "$slot/$f" ] || { echo "missing $slot/$f" >&2; exit 1; }; done
mkdir -p "$out"
arc=$out/qrx-system-$ver.tar.xz
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
ln -s "$(cd "$slot" && pwd)" "$tmp/slot"
# numeric owners 0: the Pi unpacks as root
tar -C "$tmp" -chf - --owner=0 --group=0 slot | xz -T0 -6 > "$arc"
size=$(wc -c < "$arc" | tr -d ' ')
sha=$( (sha256sum "$arc" 2>/dev/null || shasum -a 256 "$arc") | cut -d' ' -f1)
unpacked=$(du -skL "$slot" | cut -f1); unpacked=$((unpacked * 1024))
{
    echo "qrx-system 1"
    echo "version=$ver"
    echo "url=$base/${arc##*/}"
    echo "size=$size"
    echo "sha256=$sha"
    echo "unpacked=$unpacked"
    [ -n "$notes" ] && echo "notes=$(echo "$notes" | tr '\t\n' '  ')"
} > "$out/manifest.txt"
"$OPENSSL" pkeyutl -sign -rawin -inkey "$key" -in "$out/manifest.txt" -out "$out/manifest.sig"
"$OPENSSL" pkey -in "$key" -pubout -out "$tmp/pub.pem"
"$OPENSSL" pkeyutl -verify -rawin -pubin -inkey "$tmp/pub.pem" -in "$out/manifest.txt" -sigfile "$out/manifest.sig" >/dev/null
echo "$arc ($size bytes), manifest.txt, manifest.sig in $out"
