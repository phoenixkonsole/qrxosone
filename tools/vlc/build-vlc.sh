#!/bin/bash
# Configures and builds VLC 3.0.24 for m68k64-unknown-aros against the FFmpeg in $VLC_WORK/sysroot
# (build-ffmpeg.sh) and libqrxvlccompat (build-compat.sh). Static modules only: lld has no shared
# objects for m68k64, every module is linked into the program (see src/bin/).
#   build-vlc.sh [configure|make|link]     (default: all three)
# Result: $VLC_WORK/build/vlc/qrxvlc/qrxvlc, the program (an AROS 64 ELF executable).
set -eu
. "$(dirname "$0")/env.sh"
qrx_mk_toolchain
S=$VLC_WORK/src/vlc-$VLC_VERSION; B=$VLC_WORK/build/vlc
[ -f "$S/configure.ac" ] || { echo "no $S: run fetch.sh first"; exit 1; }
# our own sources: the AROS core files and the QRX modules (not patches, copied into the tree)
mkdir -p "$S/src/aros"
cp "$VLC_HERE"/src/core/aros/*.c "$S/src/aros/"
cp -R "$VLC_HERE"/src/modules/. "$S/modules/"

# the modules to link: modules.list, with the FPU also modules-fpu.list (our qrx_* are built below)
qrx_modules() {
  { cat "$VLC_HERE/modules.list"; [ "${QRX_FPU:-0}" = 1 ] && cat "$VLC_HERE/modules-fpu.list"; } |
    grep -v '^#' | grep . | grep -v '^qrx_'
}
if [ "${1:-all}" = all ] || [ "${1:-all}" = configure ]; then
  (cd "$S" && ./bootstrap)
  # bootstrap installs the host's config.sub, which does not know the m68k64 CPU yet
  sed -i 's/| m5200 | m68000 | m680\[012346\]0 | m68360 | m683?2 | m68k \\/| m5200 | m68000 | m680[012346]0 | m68360 | m683?2 | m68k | m68k64 \\/' \
      "$S/autotools/config.sub"
  "$S/autotools/config.sub" m68k64-aros >/dev/null
  mkdir -p "$B"; cd "$B"
  # ac_cv_*: answers configure cannot find out by itself (cross build, headers that need others first)
  CC=m68k64-aros-clang CXX=m68k64-aros-clang++ AR=m68k64-aros-ar RANLIB=m68k64-aros-ranlib \
  NM=m68k64-aros-nm STRIP=m68k64-aros-strip PKG_CONFIG=m68k64-aros-pkg-config BUILDCC=gcc \
  CFLAGS="$QRX_CFLAGS $QRX_FASTMATH" CXXFLAGS="$QRX_CFLAGS $QRX_FASTMATH" \
  CPPFLAGS="-include $PREFIX/include/qrx_posix.h -I$PREFIX/include" \
  LDFLAGS="-L$PREFIX/lib -L$LLVM/../lib -Wl,-u,qrx_static_symbols $QRX_LDFLAGS" LIBS="-lqrxvlccompat -lunwind -lpthread" \
  ac_cv_type_struct_if_nameindex=yes ac_cv_func_if_nameindex=no \
  ac_cv_func_sendmsg=yes ac_cv_func_recvmsg=yes \
  "$S/configure" --host=m68k64-aros --build=x86_64-pc-linux-gnu --prefix=/qrxvlc \
    --disable-shared --enable-static --disable-vlc --disable-nls --disable-rpath \
    --disable-dbus --disable-lua --disable-qt --disable-skins2 --disable-ncurses --disable-xcb \
    --disable-wayland --disable-sout --disable-vlm --disable-addonmanagermodules --disable-libgcrypt \
    --disable-update-check --disable-mmx --disable-sse --disable-altivec --disable-neon --disable-arm64 \
    --disable-taglib --disable-alsa --disable-pulse --disable-oss --disable-v4l2 --disable-vcd \
    --disable-libcddb --disable-screen --disable-a52 --disable-mad --disable-libxml2 --disable-gnutls \
    --disable-postproc --disable-mod --disable-mpc --disable-sid --disable-gme --disable-dvdread \
    --disable-dvdnav --disable-bluray --disable-smbclient --disable-dsm --disable-sftp --disable-nfs \
    --disable-live555 --disable-freetype --disable-fribidi --disable-harfbuzz --disable-fontconfig \
    --disable-libass --disable-svg --disable-svgdec --disable-gles2 --disable-vdpau --disable-libva \
    --disable-avahi --disable-udev --disable-mtp --disable-upnp --disable-microdns --disable-chromecast \
    --disable-goom --disable-projectm --disable-vsxu --disable-secret --disable-kwallet --disable-notify \
    --disable-libplacebo --disable-matroska --disable-ogg --disable-dvbpsi --disable-archive --disable-srt \
    --disable-jack --disable-sndio \
    --enable-avcodec --enable-avformat --enable-swscale --enable-merge-ffmpeg
fi
if [ "${1:-all}" = all ] || [ "${1:-all}" = make ]; then
  cd "$B"
  K=${QRX_MAKE_K:+-k}
  # the generated sources a plain "make" would make first (BUILT_SOURCES), for the targets below
  built() { printf 'qrx-print-built:\n\t@echo $(BUILT_SOURCES)\n' | make -s -C "$1" -f Makefile -f - qrx-print-built; }
  for d in src lib modules; do b=$(built $d); [ -z "$b" ] || make -j"$(nproc)" $K -C $d $b; done
  make -j"$(nproc)" $K -C compat
  make -j"$(nproc)" $K -C src libvlccore.la
  make -j"$(nproc)" $K -C lib libvlc.la
  # only the modules in modules.list (the others are not linked, many need libraries AROS lacks)
  make -j"$(nproc)" $K -C modules $(qrx_modules | sed 's/.*/lib&_plugin.la/')
fi

if [ "${1:-all}" = all ] || [ "${1:-all}" = link ]; then
  # our modules and the program, outside VLC's automake (they are not in its tree's Makefiles)
  O=$B/qrxvlc; mkdir -p "$O"
  # QRXVLC_APP_NAME: the name in window titles (default "VLC media player", see README: Name und Marke)
  CF="$QRX_CFLAGS ${QRXVLC_APP_NAME:+-DQRXVLC_APP_NAME=\"$QRXVLC_APP_NAME\"} -DHAVE_CONFIG_H -I$B -I$S/include -I$S/src -include $PREFIX/include/qrx_posix.h -I$PREFIX/include -Wall -Wno-pointer-sign"
  for m in qrx_gui qrx_vout qrx_aout; do
    m68k64-aros-clang $CF -DMODULE_NAME=$m -DMODULE_STRING=\"$m\" -c "$S/modules/qrx/$m.c" -o "$O/$m.o"
  done
  MODS=$(qrx_modules | sed "s|.*|$B/modules/.libs/lib&_plugin.a|")
  m68k64-aros-nm "$O"/qrx_*.o $MODS 2>/dev/null | grep ' T vlc_entry__' | grep -v '_copyright__\|_license__' > "$O/entries.txt"
  python3 -I "$VLC_HERE/gen-modules.py" "$O/modules.h" "$O/entries.txt"
  m68k64-aros-clang $QRX_CFLAGS ${QRX_FPU:+-DQRX_FPU=$QRX_FPU} -I$S/include -I"$O" -Wall -Wno-deprecated-declarations -c "$VLC_HERE/src/bin/qrxvlc.c" -o "$O/qrxvlc.o"
  # -u: the empty dlopen table of libqrxvlccompat (a weak reference alone pulls in no archive member)
  m68k64-aros-clang $QRX_LDFLAGS -Wl,-u,qrx_static_symbols -o "$O/qrxvlc" "$O/qrxvlc.o" "$O"/qrx_*.o $MODS \
    "$B/lib/.libs/libvlc.a" "$B/src/.libs/libvlccore.a" "$B/compat/.libs/libcompat.a" \
    -L"$PREFIX/lib" -lavformat -lavcodec -lswscale -lswresample -lavutil -L"$LLVM/../lib" -lqrxvlccompat -lunwind -lz -lpthread -lm
  ls -la "$O/qrxvlc"
fi
