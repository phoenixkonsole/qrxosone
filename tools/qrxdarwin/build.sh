#!/bin/sh
# Builds qrx-darwin for this host (x86-64 or AArch64/Raspberry Pi 4).   build.sh [OUT]
# Needs SDL2 (libsdl2-dev); SDL2_CFLAGS/SDL2_LIBS override sdl2-config (cross builds).
# With libavformat-dev libavcodec-dev libswresample-dev movies (game music) have sound.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PPC="$HERE/../qrxppc"
OUT=${1:-$HERE/qrx-darwin}
SDL2_CFLAGS=${SDL2_CFLAGS:-$(sdl2-config --cflags)}
SDL2_LIBS=${SDL2_LIBS:-$(sdl2-config --libs)}
# optional: movie sound (AAC music) through FFmpeg's libraries; AV_CFLAGS/AV_LIBS override, AV=0 disables
if [ -z "${AV_LIBS:-}" ] && [ "${AV:-1}" != 0 ] && pkg-config --exists libavformat libavcodec libswresample libavutil 2>/dev/null; then
  AV_CFLAGS="-DQD_HAVE_AV $(pkg-config --cflags libavformat libavcodec libswresample libavutil)"
  AV_LIBS=$(pkg-config --libs libavformat libavcodec libswresample libavutil)
fi
# fonts and text (ATSUI) through FreeType; FT=0 builds without (text is measured, not drawn)
if [ -z "${FT_LIBS:-}" ] && [ "${FT:-1}" != 0 ] && pkg-config --exists freetype2 2>/dev/null; then
  FT_CFLAGS="-DQD_HAVE_FT $(pkg-config --cflags freetype2)"
  FT_LIBS=$(pkg-config --libs freetype2)
fi
# Unicode, text encodings and text boundaries for WebKit through the host's ICU; ICU=0 builds the small fallback
if [ -z "${ICU_LIBS:-}" ] && [ "${ICU:-1}" != 0 ] && pkg-config --exists icu-uc icu-i18n 2>/dev/null; then
  ICU_CFLAGS="-DQD_HAVE_ICU $(pkg-config --cflags icu-uc icu-i18n)"
  ICU_LIBS=$(pkg-config --libs icu-uc icu-i18n)
fi
# URL loading (http, https) for NSURLConnection through libcurl; CURL=0 builds without (file: and data: only)
if [ -z "${CURL_LIBS:-}" ] && [ "${CURL:-1}" != 0 ] && pkg-config --exists libcurl 2>/dev/null; then
  CURL_CFLAGS="-DQD_HAVE_CURL $(pkg-config --cflags libcurl)"
  CURL_LIBS=$(pkg-config --libs libcurl)
fi
CURL_CFLAGS=${CURL_CFLAGS:-}
CURL_LIBS=${CURL_LIBS:-}
ICU_CFLAGS=${ICU_CFLAGS:-}
ICU_LIBS=${ICU_LIBS:-}
FT_CFLAGS=${FT_CFLAGS:-}
FT_LIBS=${FT_LIBS:-}
AV_CFLAGS=${AV_CFLAGS:-}
AV_LIBS=${AV_LIBS:-}
${CC:-cc} -O2 -g -std=gnu11 -Wall -Wno-unused-function -Wno-format-truncation -I"$HERE" -I"$PPC" $SDL2_CFLAGS $AV_CFLAGS $FT_CFLAGS $ICU_CFLAGS $CURL_CFLAGS \
  "$HERE"/qd_main.c "$HERE"/qd_libsystem.c "$HERE"/qd_carbon.c "$HERE"/qd_cf.c "$HERE"/qd_cfnet.c "$HERE"/qd_toolbox.c "$HERE"/qd_menu.c \
  "$HERE"/qd_gl.c "$HERE"/qd_iokit.c "$HERE"/qd_sound.c "$HERE"/qd_coreaudio.c "$HERE"/qd_pef.c "$HERE"/qd_classic.c "$HERE"/qd_cg.c "$HERE"/qd_text.c "$HERE"/qd_coretext.c "$HERE"/qd_net.c "$HERE"/qd_objc.c "$HERE"/qd_foundation.c "$HERE"/qd_nsservices.c "$HERE"/qd_appkit.c "$HERE"/qd_cxx.c "$HERE"/qd_nscoder.c "$HERE"/qd_icu.c "$HERE"/qd_nsurl.c "$HERE"/qd_imageio.c "$PPC/qrx_pef.c" "$PPC/qrx_ppc.c" "$PPC/qrx_ppc_fpu.c" "$PPC/qrx_ppc_a64.c" $SDL2_LIBS $AV_LIBS $FT_LIBS $ICU_LIBS $CURL_LIBS -lz -lm -o "$OUT"
echo "ok: $OUT"
