#!/bin/sh
# ThunderRaven for AROS: its own branding directory comm/mail/branding/thunderraven, made from
# Thunderbird's unofficial "nightly" branding (the one without Thunderbird's logo and trademarks in
# use) with ThunderRaven's names (files/) and logo (thunderraven-logo-source.png, through ThunderCat's
# make-logo.py). mozconfig-mail builds with --with-branding=comm/mail/branding/thunderraven.
# The images are made here, not kept in the text patch.
#   install-branding.sh <thunderbird-153.8.0 tree>
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$1/comm/mail/branding/nightly"
T="$1/comm/mail/branding/thunderraven"
[ -d "$SRC/content" ] || { echo "usage: $0 <thunderbird-153.8.0 tree>"; exit 2; }
rm -rf "$T"
cp -r "$SRC" "$T"
# Thunderbird's own artwork must not ship: what Gecko on AROS does not use is removed, the rest is
# replaced below (Windows/macOS installer images and icons are not built for AROS)
rm -rf "$T/msix" "$T"/*.ico "$T"/*.icns "$T"/*.bmp "$T/dsstore" "$T/background.png" \
       "$T"/VisualElements_*.png "$T/branding.nsi" "$T/thunderbird.VisualElementsManifest.xml"
cp -r "$HERE/files/." "$T/"
W=$(mktemp -d)
python3 "$HERE/../../spidermonkey/branding/make-logo.py" "$W" "$HERE/thunderraven-logo-source.png" \
    thunderraven ThunderRaven 0.69 >/dev/null
# window and taskbar icons: the emblem alone up to 64 px, the whole logo above
for s in 16 22 24 32 48 64 128 256; do cp "$W/thunderraven-$s.png" "$T/default$s.png"; done
cp "$W/thunderraven-full-192.png" "$T/content/about-logo.png"
cp "$W/thunderraven-full-384.png" "$T/content/about-logo@2x.png"
cp "$W/thunderraven-full-256.png" "$T/content/about.png"
cp "$W/thunderraven.svg" "$T/content/about-logo.svg"
cp "$W/thunderraven.svg" "$T/content/logo-gradient.svg"
cp "$W/thunderraven.svg" "$T/TB-symbolic.svg"
cp "$W/wordmark.svg" "$T/content/about-wordmark.svg"
# the About dialog's background: a plain dark field instead of Thunderbird's artwork
python3 - "$T/content/about-background.png" <<'PY'
import sys
from PIL import Image
Image.new("RGB", (333, 220), (24, 22, 40)).save(sys.argv[1], optimize=True)
PY
# no "what's new" notifications from thunderbird.net
echo '[]' > "$T/content/inAppNotificationData.json"
rm -rf "$W"
echo "ThunderRaven branding in $T"
