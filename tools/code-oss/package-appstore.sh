#!/bin/bash
# Packs Code - OSS for the QRX App Store (QRX OS One 64): OUT/qrxcode-1.148.0-qrx64-<rev>.tar.xz
# with the folder qrxcode/ (installed as APPS:qrxcode):
#   Start, Browser        launchers (AmigaDOS scripts with the s bit): the server, then ThunderCat
#   qrxcode-server        the native server (AROS 64 ELF, build-server.sh, debug sections stripped)
#   qrxcode.json          the workbench's configuration (performance defaults, the extension)
#   web/                  the web workbench (build-web.sh) without what does not run here, with
#                         onig-js in place of vscode-oniguruma and qrx/ (the page and its start)
#   qrx-host/             the built-in extension for files, search and shells
#   profile/              ThunderCat settings for the editor (copied to SYS:Home/QRXCode)
#   logo.png, Start.info  Code - OSS's own icon (resources/linux/code.png of the source, MIT; not
#                         the Visual Studio Code logo, a Microsoft trademark), 128 and 64 pixels,
#                         Start.info as an AROS PNG icon like the other App Store packages
#   README.txt, NOTICE, LICENSE-Code-OSS.txt, ThirdPartyNotices.txt
# usage: package-appstore.sh OUT [rev]       (needs ThunderCat installed on the target, APPS:thundercat)
set -euo pipefail
. "$(dirname "$0")/env.sh"
OUT=$(mkdir -p "$1" && cd "$1" && pwd); REV=${2:-1}
WEB=${QRX_CODE_WEB:-$CODE_WORK/src/vscode-web}
SRC=$CODE_WORK/src/vscode-$CODE_VERSION
SRV=$CODE_WORK/build/qrxcode-server
ONIG=$CODE_WORK/onigjs
for f in "$WEB/out/vs/workbench/workbench.web.main.internal.js" "$SRV" "$ONIG/main.js"; do
  [ -s "$f" ] || { echo "missing $f: run build-web.sh and build-server.sh first"; exit 1; }
done
S=$(mktemp -d "$CODE_WORK/pkg.XXXXXX"); trap 'rm -rf "$S"' EXIT
D=$S/qrxcode; mkdir -p "$D"
# Not shipped (size is start-up time here: every file goes through the emulated file system):
# out/vs/sessions, the Agent Sessions window (a second 25 MB workbench), and source maps.
# Extensions that are left out are left out of the build (patches/0002-*), so that the
# workbench's list of built-in extensions matches.
tar -C "$WEB" --exclude=./out/vs/sessions --exclude='*.map' --exclude=./qrx -cf - . | tar -C "$D" --one-top-level=web -xf -
# the build writes the web view media of every extension, also of those left out: without a
# package.json such a folder is not an extension, only bytes
for e in "$D"/web/extensions/*/; do [ -f "$e/package.json" ] || rm -rf "$e"; done
cp "$ONIG/main.js" "$ONIG/onig.wasm" "$D/web/node_modules/vscode-oniguruma/release/"
mkdir -p "$D/web/qrx" "$D/qrx-host" "$D/profile/chrome"
cp "$CODE_HERE/qrx/web/workbench.html" "$CODE_HERE/qrx/web/workbench.js" "$D/web/qrx/"
cp "$CODE_HERE"/extension/qrx-host/{package.json,package.nls.json,extension.js} "$D/qrx-host/"
cp "$CODE_HERE/qrx/qrxcode.json" "$D/"
cp "$CODE_HERE/appstore/Start" "$CODE_HERE/appstore/Browser" "$CODE_HERE/appstore/NOTICE" "$D/"
cp "$CODE_HERE/appstore/profile/user.js" "$D/profile/"
cp "$CODE_HERE/appstore/profile/chrome/userChrome.css" "$D/profile/chrome/"
cp "$CODE_HERE/README-package.txt" "$D/README.txt"
cp "$SRC/LICENSE.txt" "$D/LICENSE-Code-OSS.txt"
cp "$SRC/ThirdPartyNotices.txt" "$D/ThirdPartyNotices.txt"
cp "$SRV" "$D/qrxcode-server"
python3 -I - "$SRC/resources/linux/code.png" "$D" <<'EOP'
import sys
from PIL import Image
src, d = sys.argv[1], sys.argv[2]
im = Image.open(src).convert('RGBA')
for size, name in ((128, 'logo.png'), (64, 'Start.info')):
    im.resize((size, size), Image.LANCZOS).save(f'{d}/{name}', 'PNG', optimize=True)
EOP
chmod 755 "$D/qrxcode-server" "$D/Start" "$D/Browser"
A=$OUT/qrxcode-$CODE_VERSION-qrx64-$REV.tar.xz
# reproducible: fixed order, owner and times
find "$D" -exec touch -h -d @1767225600 {} +
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime=@1767225600 --format=gnu -C "$S" -cf - qrxcode | xz -9 -T1 > "$A"
echo "archive:   $A"
echo "bytes:     $(wc -c < "$A")"
echo "installed: $(du -sb "$D" | cut -f1)"
echo "files:     $(find "$D" -type f | wc -l)"
echo "sha256:    $(sha256sum "$A" | cut -d' ' -f1)"
