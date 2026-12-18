#!/bin/bash
# sign-catalog.sh: publishes the App Store's catalog for app updates without a system update.
#
#   sign-catalog.sh KEY.pem [CATALOG] [OUT-DIR]
#
# KEY.pem   the private Ed25519 key of the update channel (make-update.sh's; its public half is
#           /etc/qrx/update.pub in the image). It never goes into the repository.
# CATALOG   default tools/armithlon/pi/image/rootfs/qrx/appstore/catalog.tsv. Its first line gets a
#           new serial (the time in UTC, YYYYMMDDHHMM, at least one more than the old one), in
#           place, so that the next image carries the same catalog: commit the change.
# OUT-DIR   default ./appstore-catalog: catalog.tsv and catalog.sig. Upload both to the GitHub
#           release "qrx-appstore" (replacing the old ones); the Pi fetches them at most every 6
#           hours (qrx-update catalog) and takes them only with a valid signature and a higher serial.
# Before: every archive the catalog names must be attached to its release (appstore-ID-VERSION-N),
# with exactly the SHA-256 of its line (add-to-catalog.sh writes the line).
# Needs OpenSSL 3 (macOS: brew install openssl@3; the system's LibreSSL cannot sign Ed25519).
set -euo pipefail
[ $# -ge 1 ] || { sed -n '2,17p' "$0"; exit 2; }
HERE="$(cd "$(dirname "$0")" && pwd)"
key=$1; cat=${2:-$HERE/../pi/image/rootfs/qrx/appstore/catalog.tsv}; out=${3:-appstore-catalog}
OPENSSL=${OPENSSL:-openssl}
command -v brew >/dev/null 2>&1 && [ -x "$(brew --prefix openssl@3 2>/dev/null)/bin/openssl" ] && OPENSSL=$(brew --prefix openssl@3)/bin/openssl
old=$(head -1 "$cat" | sed -n 's/^# qrx-appstore-catalog 1 serial=\([0-9]\{12\}\)[[:space:]]*$/\1/p')
new=$(date -u +%Y%m%d%H%M)
if [ -n "$old" ] && [ "$new" -le "$old" ]; then new=$((old + 1)); fi
# the lines the Pi checks: id, SHA-256, https address
awk -F'\t' '!/^#/ && NF { if ($1 !~ /^[a-z0-9][a-z0-9._-]*$/ || $8 !~ /^[0-9a-f]+$/ || length($8) != 64 || $9 !~ /^https:\/\//) { print FILENAME ": line " NR " malformed"; bad = 1 } } END { exit bad }' "$cat"
tmp=$(mktemp); trap 'rm -f "$tmp"' EXIT
{ echo "# qrx-appstore-catalog 1 serial=$new"; if [ -n "$old" ]; then tail -n +2 "$cat"; else cat "$cat"; fi; } > "$tmp"
cat "$tmp" > "$cat"
mkdir -p "$out"
cp "$cat" "$out/catalog.tsv"
"$OPENSSL" pkeyutl -sign -rawin -inkey "$key" -in "$out/catalog.tsv" -out "$out/catalog.sig"
"$OPENSSL" pkey -in "$key" -pubout -out "$tmp"
"$OPENSSL" pkeyutl -verify -rawin -pubin -inkey "$tmp" -in "$out/catalog.tsv" -sigfile "$out/catalog.sig" >/dev/null
echo "serial $new: $out/catalog.tsv and $out/catalog.sig, for the release qrx-appstore"
