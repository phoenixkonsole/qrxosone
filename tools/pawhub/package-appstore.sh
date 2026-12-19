#!/bin/bash
# Packs PawHub for the QRX App Store: OUT/pawhub-1.0-qrx64-<rev>.tar.xz with the folder pawhub/
# (pawhub-server for m68k64, the UI, the start scripts, the browser profile, the CA certificates,
# icons, licences). Reproducible: fixed order, owner and times.
#   package-appstore.sh OUT [rev]     (after build-deps.sh, build-server.sh, build-web.sh)
set -euo pipefail
. "$(dirname "$0")/env.sh"
OUT=${1:?output directory}; REV=${2:-1}
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
SRV=$PAWHUB_WORK/build/pawhub-server
WEB=$PAWHUB_WORK/web
for f in "$SRV" "$WEB/renderer.js" "$WEB/index.html"; do
  [ -e "$f" ] || { echo "missing $f: run build-server.sh and build-web.sh first"; exit 1; }
done
S=$(mktemp -d "$PAWHUB_WORK/pkg.XXXXXX"); trap 'rm -rf "$S"' EXIT
D=$S/pawhub; mkdir -p "$D/profile/chrome"
cp -a "$WEB" "$D/web"
cp "$SRV" "$D/pawhub-server"
cp "$PAWHUB_HERE/appstore/Start" "$PAWHUB_HERE/appstore/Browser" "$PAWHUB_HERE/appstore/Open" "$D/"
cp "$PAWHUB_HERE/appstore/profile/user.js" "$D/profile/"
cp "$PAWHUB_HERE/appstore/profile/chrome/userChrome.css" "$D/profile/chrome/"
cp "$PAWHUB_HERE/README-package.txt" "$D/README.txt"
# Mozilla's CA certificates, as the build host's ca-certificates package has them (only the
# Mozilla set of /usr/share/ca-certificates/mozilla, nothing a local administrator added)
cat /usr/share/ca-certificates/mozilla/*.crt > "$D/cacert.pem"
SRC=$PAWHUB_WORK/src
cp "$SRC/desktop-$DESKTOP_VERSION/LICENSE" "$D/LICENSE-GitHub-Desktop.txt"
cp "$SRC/libgit2-$LIBGIT2_VERSION/COPYING" "$D/COPYING-libgit2.txt"
cp "$SRC/mbedtls-$MBEDTLS_VERSION/LICENSE" "$D/LICENSE-mbedTLS.txt"
python3 -I - "$PAWHUB_HERE/branding/pawhub-logo.png" "$D" <<'EOP'
import sys
from PIL import Image
src, d = sys.argv[1], sys.argv[2]
im = Image.open(src).convert('RGBA')
for size, name in ((128, 'logo.png'), (64, 'Start.info')):
    im.resize((size, size), Image.LANCZOS).save(f'{d}/{name}', 'PNG', optimize=True)
EOP
chmod 755 "$D/pawhub-server" "$D/Start" "$D/Browser" "$D/Open"
A=$OUT/pawhub-$PAWHUB_VERSION-qrx64-$REV.tar.xz
find "$D" -exec touch -h -d @1767225600 {} +
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime=@1767225600 --format=gnu -C "$S" -cf - pawhub | xz -9 -T1 > "$A"
echo "archive:   $A"
echo "bytes:     $(wc -c < "$A")"
echo "installed: $(du -sb "$D" | cut -f1)"
echo "files:     $(find "$D" -type f | wc -l)"
echo "sha256:    $(sha256sum "$A" | cut -d' ' -f1)"
