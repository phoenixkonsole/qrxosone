#!/bin/sh
# Builds the decoding half of the IJG libjpeg (9f) as a static library for QRXOS4's picture
# datatype (qrx_os4_jpeg.c, compiled with -DQRX_OS4_JPEG -I<jpeg dir>).
#   ./build_jpeg.sh <jpeg-9f source dir with jconfig.h> <output .a> <cc> [cflags...]
# In the AROS tree the source is build-qrx/bin/native-m68k64/Ports/jpeg/jpeg-9f.
set -eu
SRC=$1; OUT=$2; CC=$3; shift 3
TMP=$(mktemp -d)
for f in jaricom jcomapi jdapimin jdapistd jdarith jdatasrc jdcoefct jdcolor jddctmgr jdhuff jdinput \
         jdmainct jdmarker jdmaster jdmerge jdpostct jdsample jerror jidctflt jidctfst jidctint \
         jmemmgr jmemnobs jquant1 jquant2 jutils; do
    $CC -O2 "$@" -I"$SRC" -c "$SRC/$f.c" -o "$TMP/$f.o"
done
rm -f "$OUT"
${AR:-ar} rcs "$OUT" "$TMP"/*.o
rm -rf "$TMP"
echo "built $OUT"
