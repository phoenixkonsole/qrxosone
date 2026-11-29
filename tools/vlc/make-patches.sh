#!/bin/bash
# Writes patches/vlc-3.0.24-aros.patch and patches/ffmpeg-7.1.1-aros.patch from the working trees
# in $VLC_WORK/src against the unpacked originals (<tree>.orig, made once with:
#   cd $VLC_WORK/src && cp -a vlc-3.0.24 vlc-3.0.24.orig && cp -a ffmpeg-7.1.1 ffmpeg-7.1.1.orig
# right after fetch.sh with no patches applied). Only the upstream files listed below are patched;
# files that bootstrap generates (configure, Makefile.in, ...) are left out, and our own files
# (src/core/aros, src/modules/qrx) are copied in by build-vlc.sh, not patched in.
set -eu
. "$(dirname "$0")/env.sh"
cd "$VLC_WORK/src"
VLC_FILES="configure.ac src/Makefile.am include/vlc_fixups.h include/vlc_threads.h src/text/url.c
modules/access/file.c modules/codec/avcodec/audio.c"
FF_FILES="configure libavcodec/aac/aacdec.c libavcodec/h264_slice.c libavcodec/aom_film_grain_template.c"
mk() {  # tree files... -> patch on stdout
  local t=$1; shift
  for f in "$@"; do
    diff -u --label "a/$f" --label "b/$f" "$t.orig/$f" "$t/$f" || true
  done
}
mk vlc-$VLC_VERSION $VLC_FILES > "$VLC_HERE/patches/vlc-$VLC_VERSION-aros.patch"
mk ffmpeg-$FFMPEG_VERSION $FF_FILES > "$VLC_HERE/patches/ffmpeg-$FFMPEG_VERSION-aros.patch"
# any other changed source file would be lost: say so
other=$(diff -rq vlc-$VLC_VERSION.orig vlc-$VLC_VERSION 2>/dev/null | grep '^Files' | awk '{print $2}' \
  | sed "s|vlc-$VLC_VERSION.orig/||" | grep -vxE 'configure|aclocal.m4|config.h.in|.*Makefile.in|autotools/.*|m4/.*|po/.*' \
  | grep -vxF -f <(echo "$VLC_FILES" | tr ' ' '\n') || true)
[ -z "$other" ] || { echo "changed but not in the patch list: $other"; exit 1; }
wc -l "$VLC_HERE"/patches/*.patch
