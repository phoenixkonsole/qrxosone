#!/bin/sh
# ThunderRaven for AROS: fetches Thunderbird ESR 153.8.0's source, checks it and patches it for
# QRX OS One 64 (m68k64-unknown-aros):
#   1. Gecko (Firefox ESR 153.8.0, the same revision FIREFOX_153_8_0esr_BUILD1 that Thunderbird 153.8.0
#      pins in comm/.gecko_rev.yml) with ThunderCat's AROS patch and m68k64 JIT, unchanged, from
#      ../spidermonkey: the Gecko port is maintained there once, for both programs;
#   2. Thunderbird's own part (comm/) with thunderraven-153.8.0-aros.patch, which touches only comm/
#      (among it ThunderCat's AROS changes again for Thunderbird's own copies of the Rust crates);
#   3. the ThunderRaven branding (branding/install-branding.sh).
# Usage: fetch.sh WORKDIR
set -e
HERE=$(cd "$(dirname "$0")" && pwd); W=${1:?usage: fetch.sh WORKDIR}; V=thunderbird-153.8.0
GECKO="$HERE/../spidermonkey"
mkdir -p "$W/dl"; cd "$W"
[ -f dl/$V.esr.tar.xz ] || curl -fL -o dl/$V.esr.tar.xz \
  https://archive.mozilla.org/pub/thunderbird/releases/153.8.0esr/source/thunderbird-153.8.0esr.source.tar.xz
# from https://archive.mozilla.org/pub/thunderbird/releases/153.8.0esr/SHA256SUMS
echo "a84eabed72f4813211932377e35376c2dd999df5e09070a05b8a55f42d0d48ac  dl/$V.esr.tar.xz" | sha256sum -c
# the whole tree except the web-platform tests (with QRX_NO_TESTS=1 their manifests read as empty)
xz -dc dl/$V.esr.tar.xz | tar -x --exclude="$V/testing/web-platform/tests" \
  --exclude="$V/testing/web-platform/mozilla/tests"
grep -q "GECKO_HEAD_REF: FIREFOX_153_8_0esr_BUILD1" $V/comm/.gecko_rev.yml ||
  { echo "Gecko of $V is not FIREFOX_153_8_0esr_BUILD1: ThunderCat's patch does not fit"; exit 1; }
patch -p1 -d $V < "$GECKO/spidermonkey-153.8.0-aros.patch"
mkdir -p $V/js/src/jit/m68k64 && cp "$GECKO"/jit-m68k64/* $V/js/src/jit/m68k64/
python3 -I "$GECKO/fix-checksums.py" $(grep -o '^+++ b/third_party/rust/[^/]*' "$GECKO/spidermonkey-153.8.0-aros.patch" |
  sed 's|^+++ b/|'"$V"'/|' | sort -u)
# Thunderbird's part; the originals stay as *.qrxorig for make-patch.py
for f in $(grep '^+++ b/' "$HERE/thunderraven-153.8.0-aros.patch" | sed 's|^+++ b/||'); do
  [ -f "$V/$f" ] && sh "$GECKO/qorig.sh" "$V/$f"
done
patch -p1 -d $V < "$HERE/thunderraven-153.8.0-aros.patch"
# the files the patch creates, for make-patch.py
awk '/^--- \/dev\/null/ { getline; sub(/^\+\+\+ b\//, ""); sub(/\t.*/, ""); print }' \
  "$HERE/thunderraven-153.8.0-aros.patch" >> $V/qrx-new-files.txt
# Thunderbird vendors its own copies of the crates (comm/third_party/rust, used by comm/rust's
# workspace); the patch carries ThunderCat's AROS changes for them too, and cargo checks their checksums
python3 -I "$GECKO/fix-checksums.py" $(grep -o '^+++ b/comm/third_party/rust/[^/]*' "$HERE/thunderraven-153.8.0-aros.patch" |
  sed 's|^+++ b/|'"$V"'/|' | sort -u)
sh "$HERE/branding/install-branding.sh" $V
echo "unpacked and patched: $W/$V"
