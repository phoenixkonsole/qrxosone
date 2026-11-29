#!/usr/bin/env bash
# Links PawCast: the frontend that CMake linked (frontend/obs) once more, now with libobs-opengl and
# the plugins in it. AROS 64 has no shared libraries; on the AROS CMake platform every MODULE is a
# static archive. Each becomes one relocatable object (ld.lld -r --whole-archive) and goes through
# tools/gimp/qrx/staticmod/mkstaticmod.py: its global symbols get a prefix of their own (all plugins
# define obs_module_load), and table.c lists them for libqrxaroscompat's dlopen/dlsym, which libobs
# uses unchanged (libobs/obs-aros.c finds the plugins in that table instead of on disk).
#   link-program.sh [BUILD-DIR]      (default $OBS_WORK/build/obs-studio)
# Writes BUILD-DIR/pawcast (with symbols) and BUILD-DIR/pawcast.stripped.
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
B="${1:-$OBS_WORK/build/obs-studio}"
L="$QRX_LLVM/bin"
M="$B/qrx-modules"
rm -rf "$M"; mkdir -p "$M/obs-plugins" "$M/out"

for a in "$B"/plugins/*/*.a; do
  name=$(basename "$a" .a)
  "$L/ld.lld" -r --whole-archive "$a" -o "$M/obs-plugins/$name.so"
done
"$L/ld.lld" -r --whole-archive "$B/libobs-opengl/libobs-opengl.a" -o "$M/libobs-opengl.so"
# module names as dlopen computes them: "obs-plugins/<name>" and "/libobs-opengl"
objs=$(cd "$M" && python3 -I "$QRX_REPO/tools/gimp/qrx/staticmod/mkstaticmod.py" "$M/out" obs-plugins/*.so libobs-opengl.so)
objs=$(for o in $objs; do case $o in /*) echo "$o";; *) echo "$M/$o";; esac; done)

# the link CMake did for frontend/obs, without its post-build steps
cmd=$(ninja -C "$B" -t commands frontend/obs | tail -1)
cmd=${cmd#: && }
cmd=${cmd%% && cd *}
cmd=${cmd/ -o frontend\/obs / -o pawcast $(echo $objs) }
S="$OBS_STAGE/lib"
# what the plugins need beyond the frontend's libraries
extra="$S/libx264.a $S/libspeexdsp.a $S/libavfilter.a $S/libavdevice.a $S/libavformat.a $S/libavcodec.a \
  $S/libswscale.a $S/libswresample.a $S/libavutil.a $S/libmbedtls.a $S/libmbedx509.a $S/libmbedcrypto.a \
  $S/libjansson.a $S/libqgl3.a $S/libfreetype.a $S/libpng16.a $S/libbz2.a $S/liblzma.a $S/libz.a \
  $B/libobs/liblibobs.a $B/frontend/api/libobs-frontend-api.a $B/deps/libcaption/libcaption.a"
(cd "$B" && eval "$cmd $extra")
cp "$B/pawcast" "$B/pawcast.stripped"
"$L/llvm-strip" --strip-debug "$B/pawcast.stripped"
ls -l "$B/pawcast" "$B/pawcast.stripped"
