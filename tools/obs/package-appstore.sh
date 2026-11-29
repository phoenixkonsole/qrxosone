#!/usr/bin/env bash
# Packs PawCast (OBS Studio 32.2.2 for QRX OS One 64) for the QRX App Store:
#   package-appstore.sh OUTDIR [REVISION]       -> OUTDIR/pawcast-1.0-qrx64-<rev>.tar.xz
#   package-appstore.sh --tree DIR              -> only the app folder, as DIR/pawcast (for the tests)
# The folder pawcast/ (installed as APPS:pawcast; id and name in env.sh):
#   bin/pawcast                the program: libobs, the GL backend, every plugin and Qt linked in
#   share/obs/libobs           libobs' effects (shaders)
#   share/obs/obs-studio       the frontend's themes, locales, images, licence
#   share/obs/obs-plugins/<p>  the plugins' locales and data
#   share/obs/cacert.pem       CA certificates for HTTPS and RTMPS (from the host's ca-certificates)
#   share/fonts                DejaVu (Qt's fonts and the text source's, from the GIMP port)
#   Start, Start.info, logo.png, NOTICE, LICENSES/
# Reproducible: the same build gives the same bytes. Prints size, installed size and SHA-256 for
# tools/armithlon/appstore/add-to-catalog.sh.
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
if [ "${1:-}" = --tree ]; then TREE_ONLY=1; OUT=$(mkdir -p "$2" && cd "$2" && pwd); else
  TREE_ONLY=0; OUT=$(mkdir -p "${1:?usage: package-appstore.sh OUTDIR [REVISION] | --tree DIR}" && cd "$1" && pwd); fi
REV=${2:-1}
B=${OBS_BUILD:-$OBS_WORK/build/obs-studio}
[ -s "$B/pawcast.stripped" ] || { echo "no $B/pawcast.stripped: run build.sh first"; exit 1; }
W="$OBS_WORK/pkg"; rm -rf "$W"; mkdir -p "$W"
D="$W/$OBS_APP_ID"
mkdir -p "$D/bin" "$D/share/obs/obs-plugins" "$D/share/fonts" "$D/LICENSES"

# 1. program and data
cp "$B/pawcast.stripped" "$D/bin/$OBS_APP_ID"
rsync -a "$OBS_STAGE/share/obs/libobs" "$OBS_STAGE/share/obs/obs-studio" "$D/share/obs/"
# the plugins' data (static modules install it as share/obs/<plugin>; libobs looks in obs-plugins/<plugin>)
for p in "$B"/plugins/*/*.a; do
  n=$(basename "$p" .a)
  [ -d "$OBS_STAGE/share/obs/$n" ] && rsync -a "$OBS_STAGE/share/obs/$n" "$D/share/obs/obs-plugins/"
done
# names longer than the 30 characters of Amiga file systems (short-names.txt)
grep -v '^#' "$OBS_TOOLS/short-names.txt" | while read -r f short; do
  [ -n "$f" ] && [ -f "$D/$f" ] && mv "$D/$f" "$(dirname "$D/$f")/$short"
done
long=$(find "$D" -printf '%f\n' | awk 'length > 30')
[ -z "$long" ] || { echo "names longer than 30 characters: $long"; exit 1; }
# CA certificates (curl's and obs-outputs' TLS)
cp /etc/ssl/certs/ca-certificates.crt "$D/share/obs/cacert.pem"

# 2. fonts: DejaVu from the GIMP port's archive
mkdir -p "$W/dejavu" && (cd "$W/dejavu" && ar x "$QRX_REPO/upstream/gimp/fonts-dejavu-core_2.37-9_all.deb" && tar -xf data.tar.*)
cp "$W"/dejavu/usr/share/fonts/truetype/dejavu/*.ttf "$D/share/fonts/"

# 3. start script, icon, notice, licences
fill() { sed -e "s|@APP_ID@|$OBS_APP_ID|g" -e "s|@APP_NAME@|$OBS_APP_NAME|g" -e "s|@APP_VERSION@|$OBS_APP_VERSION|g" \
             -e "s|@OBS_VERSION@|$OBS_VERSION|g" "$1" > "$2"; }
fill "$OBS_TOOLS/appstore/Start" "$D/Start"; fill "$OBS_TOOLS/appstore/NOTICE" "$D/NOTICE"
python3 -I "$OBS_TOOLS/branding/make-branding.py" "$W/brand" >/dev/null
cp "$W/brand/Start.info" "$W/brand/logo.png" "$D/"
S="$OBS_WORK/src"
lic() { [ -f "$2" ] && cp "$2" "$D/LICENSES/$1" || echo "warning: no licence file $2" >&2; }
lic OBS-Studio-GPL-2.0.txt "$S/obs-studio/COPYING"
lic Qt-LGPL-3.0.txt "$S/qt6-base/LICENSES/LGPL-3.0-only.txt"; lic Qt-GPL-3.0.txt "$S/qt6-base/LICENSES/GPL-3.0-only.txt"
lic FFmpeg-LGPL-2.1.txt "$S/ffmpeg/COPYING.LGPLv2.1"; lic x264-GPL-2.0.txt "$S/x264/COPYING"
lic mbedTLS.txt "$S/mbedtls/LICENSE"; lic curl.txt "$S/curl/COPYING"; lic Jansson.txt "$S/jansson/LICENSE"
lic SpeexDSP.txt "$S/speexdsp/COPYING"; lic uthash.txt "$S/uthash/LICENSE"; lic SIMDe.txt "$S/simde/COPYING"
lic FreeType.txt "$S/freetype/LICENSE.TXT"; lic zlib.txt "$S/zlib/LICENSE"; lic libpng.txt "$S/libpng1.6/LICENSE"
lic bzip2.txt "$S/bzip2/LICENSE"; lic expat.txt "$S/expat/COPYING"; lic xz.txt "$S/xz-utils/COPYING"
lic DejaVu.txt "$W/dejavu/usr/share/doc/fonts-dejavu-core/copyright"
chmod 755 "$D/Start" "$D/bin/$OBS_APP_ID"

if [ $TREE_ONLY = 1 ]; then rm -rf "$OUT/$OBS_APP_ID"; cp -a "$D" "$OUT/"; echo "tree: $OUT/$OBS_APP_ID"; exit 0; fi
# 4. the archive: fixed dates, owners and order
NAME=$OBS_APP_ID-$OBS_APP_VERSION-qrx64-$REV
find "$D" -exec touch -h -d @1767225600 {} +
tar -C "$W" --sort=name --owner=0 --group=0 --numeric-owner --mtime=@1767225600 --format=gnu -cf - "$OBS_APP_ID" | \
  xz -9 -T1 -c > "$OUT/$NAME.tar.xz"
echo "archive:   $OUT/$NAME.tar.xz"
echo "bytes:     $(wc -c < "$OUT/$NAME.tar.xz")"
echo "installed: $(du -sb "$D" | cut -f1)"
echo "sha256:    $(sha256sum "$OUT/$NAME.tar.xz" | cut -d' ' -f1)"
