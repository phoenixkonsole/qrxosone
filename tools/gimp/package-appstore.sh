#!/usr/bin/env bash
# Packs the built GIMP for the QRX App Store (QRX OS One 64):
#   package-appstore.sh OUTDIR [REVISION]
# writes OUTDIR/gimp-3.2.8-qrx64-<rev>.tar.xz holding gimp/ (installed as APPS:gimp):
#   bin/gimp                 GIMP, with the modules linked in (GEGL operations, babl extensions,
#                            GIMP modules, GTK's file print backend: qrx/staticmod/mkstaticmod.py)
#   lib/gimp/3.0/gimp-plugins  all plug-ins in one program (qrx/plugins/mkplugins.py)
#   lib/gimp/3.0/plug-ins/<name>/<name>  a small starter each (qrx/plugins/plugin-stub.c)
#   lib/*/<module>.so        empty files that stand for the linked-in modules (directory scans)
#   share, etc               GIMP's data, the locales, fonts, the configuration
#   Start, NOTICE, COPYING, logo.png, Start.info (Wilber from GIMP's icons)
# Reproducible: the same build gives the same bytes. Prints size, installed size and SHA-256 for
# tools/armithlon/appstore/add-to-catalog.sh.
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
OUT=$(mkdir -p "${1:?usage: package-appstore.sh OUTDIR [REVISION]}" && cd "$1" && pwd); REV=${2:-1}
B="$GIMP_WORK/build/gimp"
W="$GIMP_WORK/pkg"; rm -rf "$W"; mkdir -p "$W"
D="$W/gimp"; MOD="$W/staticmod"

# 1. the modules as parts of the programs
mods=$(ls "$GIMP_STAGE"/lib/gegl-0.4/*.so "$GIMP_STAGE"/lib/babl-0.1/*.so "$GIMP_STAGE"/lib/gimp/3.0/modules/*.so \
          "$GIMP_STAGE"/lib/gtk-3.0/3.0.0/printbackends/*.so 2>/dev/null)
python3 -I "$GIMP_TOOLS/qrx/staticmod/mkstaticmod.py" "$MOD/m" $mods > "$MOD.objs"
# what the modules use beyond GIMP's own libraries (GEGL's file and text operations, its
# helper libraries)
MODLIBS="-lgegl-sc-0.4 -lgegl-npd-0.4 $(m68k64-aros-pkg-config --libs librsvg-2.0 libwebp libwebpmux libwebpdemux \
  libtiff-4 libjpeg libpng16 lcms2 pangocairo pangoft2 gdk-pixbuf-2.0 json-glib-1.0 gegl-0.4 babl-0.1 gtk+-3.0)"
echo "$MODLIBS" >> "$MOD.objs"

# 2. GIMP itself, linked again with them (its link command from the build), and once more
#    with its own *_get_type functions in the table (GtkBuilder)
link_gimp() {   # link_gimp OUTPUT EXTRA...
  local cmd; cmd=$(ninja -C "$B" -t commands app/gimp-3.2 | tail -1)
  (cd "$B" && eval "${cmd/-o app\/gimp-3.2/-o $1}" "${@:2}")
}
link_gimp "$W/gimp-pass1" $(cat "$MOD.objs")
python3 -I "$GIMP_TOOLS/qrx/staticmod/mkstaticmod.py" "$MOD/s" --self "$W/gimp-pass1" $mods > "$MOD.self.objs"
echo "$MODLIBS" >> "$MOD.self.objs"
link_gimp "$W/gimp-linked" $(cat "$MOD.self.objs")

# 3. the plug-ins
python3 -I "$GIMP_TOOLS/qrx/plugins/mkplugins.py" "$B" "$W/plugins" $(cat "$MOD.objs")

# 4. the tree
mkdir -p "$D/bin"
rsync -a --exclude include --exclude '*.a' --exclude '*.la' --exclude pkgconfig --exclude cmake --exclude 'share/man' \
      --exclude 'share/doc' --exclude 'share/gtk-doc' --exclude 'share/gdb' --exclude 'share/aclocal' \
      --exclude 'share/vala' --exclude 'share/gettext' --exclude 'share/bash-completion' --exclude 'share/metainfo' \
      --exclude 'share/applications' --exclude 'share/installed-tests' --exclude 'bin' --exclude 'libexec' \
      --exclude 'lib/gimp/3.0/plug-ins' --exclude 'lib/girepository-1.0' --exclude 'lib/glib-2.0' \
      --exclude 'share/locale/*/LC_MESSAGES/gtk30-properties.mo' \
      "$GIMP_STAGE/" "$D/"
"$QRX_LLVM/bin/llvm-strip" --strip-debug -o "$D/bin/gimp" "$W/gimp-linked"
"$QRX_LLVM/bin/llvm-strip" --strip-debug -o "$D/lib/gimp/3.0/gimp-plugins" "$W/plugins/gimp-plugins"
# the modules: empty files in their place
for m in $mods; do : > "$D/${m#$GIMP_STAGE/}"; done
# the plug-ins: a starter each, and their data files (Script-Fu's scripts and the like); not the
# Python ones (no interpreter here)
while read -r p; do
  [ -n "$p" ] || continue
  mkdir -p "$D/lib/gimp/3.0/plug-ins/$p"
  cp "$W/plugins/stub" "$D/lib/gimp/3.0/plug-ins/$p/$p"
  (cd "$GIMP_STAGE/lib/gimp/3.0/plug-ins/$p" && find . -type f ! -name "$p" ! -name '*.py' -exec cp --parents {} "$D/lib/gimp/3.0/plug-ins/$p/" \;)
done < "$W/plugins/plugins.txt"
# the images GIMP renders with itself while building (no native GIMP here): from gimp-data
mkdir -p "$W/gimp-data" && (cd "$W/gimp-data" && ar x "$QRX_REPO/upstream/gimp/gimp-data_3.2.8-1build1_all.deb" && tar -xf data.tar.*)
cp -n "$W"/gimp-data/usr/share/gimp/3.0/images/* "$D/share/gimp/3.0/images/" 2>/dev/null || \
  { mkdir -p "$D/share/gimp/3.0/images" && cp "$W"/gimp-data/usr/share/gimp/3.0/images/* "$D/share/gimp/3.0/images/"; }
# GSettings: GTK's schemas compiled (the gvdb file is read in either byte order); the Start
# script points XDG_DATA_DIRS at share/ and uses the memory backend (no dconf here)
glib-compile-schemas --strict "$D/share/glib-2.0/schemas"
cp "$GIMP_TOOLS/appstore/Start" "$GIMP_TOOLS/appstore/NOTICE" "$D/"
# Wilber as the program's and the Start script's AROS PNG icon, and as logo.png
cp "$D/share/icons/hicolor/128x128/apps/gimp.png" "$D/logo.png"
cp "$D/share/icons/hicolor/64x64/apps/gimp.png" "$D/Start.info"
cp "$GIMP_WORK/src/gimp/COPYING" "$D/COPYING"
chmod 755 "$D/Start" "$D/bin/gimp"
# 5. the archive: fixed dates, owners and order
NAME=gimp-3.2.8-qrx64-$REV
find "$D" -exec touch -h -d @1767225600 {} +
tar -C "$W" --sort=name --owner=0 --group=0 --numeric-owner --mtime=@1767225600 --format=gnu -cf - gimp | \
  xz -9 -T1 -c > "$OUT/$NAME.tar.xz"
echo "archive:   $OUT/$NAME.tar.xz"
echo "bytes:     $(wc -c < "$OUT/$NAME.tar.xz")"
echo "installed: $(du -sb "$D" | cut -f1)"
echo "sha256:    $(sha256sum "$OUT/$NAME.tar.xz" | cut -d' ' -f1)"
