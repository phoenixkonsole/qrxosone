# x264 (0.165, 2025-09-10) for obs-x264: static, 8-bit, without assembly (there is none for m68k),
# with threads (one per core: obs-x264 passes threads=0, x264 asks sysconf(_SC_NPROCESSORS_ONLN),
# which the GIMP port's POSIX layer answers with the cores AROS uses). GPL-2.0-or-later.
rm -rf "$B"; mkdir -p "$B"; cd "$B"
CC="$CROSS/m68k64-aros-cc" AR="$CROSS/m68k64-aros-ar" RANLIB="$CROSS/m68k64-aros-ranlib" \
STRIP="$CROSS/m68k64-aros-strip" STRINGS=strings \
"$S/configure" --host=m68k-unknown-aros --cross-prefix="$CROSS/m68k64-aros-" --prefix="$OBS_PREFIX" \
  --enable-static --disable-cli --disable-asm --disable-opencl --disable-avs --disable-swscale \
  --disable-lavf --disable-ffms --disable-gpac --disable-lsmash --bit-depth=8 \
  --extra-cflags="$OBS_OPT_CFLAGS"
make -j"$(nproc)" lib-static
make install-lib-static DESTDIR="$OBS_DESTDIR"
