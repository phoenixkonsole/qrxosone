#!/usr/bin/env bash
# QRX OS One 64 bit - build qrx-win32, qrx-x64 and qrx-i386 for the 68100EC64 (64-bit AROS, m68k64 clang).
#   build-ec64.sh <out-dir>
# Environment: QRX_EC64_AROS = the AROS build's bin directory that holds native-m68k64 and
# darwin-aarch64 (see tools/armithlon/aros-qrx/README.md on the AROS 64 branch),
# QRX_EC64_CLANG = the m68k64 clang wrapper (tc/bin/clang of that build).
# Windows on the AROS screen through cybergraphics (with -s SCRIPT headless, as on the 32-bit system);
# without the x86 JIT, which emits 68040 code. Sound goes to the board (win32/sound_ec64.c; qrx-i386's /dev/dsp: linux/qrx_dsp.c).
# qrx-win64 (64-bit Windows programs, e.g. Spotify) needs FreeType for DirectWrite: QRX_EC64_FREETYPE =
# the source of FreeType 2.14 (freetype-2.14.1 from the AROS ports sources); without it qrx-win64 is
# not built. The AROS 64 SDK has FreeType's headers but no library, so it is built here, statically,
# with the drivers Windows programs need (TrueType, CFF, sfnt, autofit, smooth, gzip).
set -Eeuo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="${1:?usage: build-ec64.sh OUTDIR}"
B="${QRX_EC64_AROS:?QRX_EC64_AROS (AROS build bin directory) required}"
CLANG="${QRX_EC64_CLANG:?QRX_EC64_CLANG (m68k64 clang wrapper) required}"
export PATH="$B/darwin-aarch64/tools:$B/linux-x86_64/tools:$PATH"   # macOS / Linux hosts
mkdir -p "$OUT"
cat > "$OUT/cc64" <<EOF
#!/bin/sh
exec "$CLANG" --sysroot "$B/native-m68k64/AROS/Development" "\$@"
EOF
chmod +x "$OUT/cc64"
bash "$HERE/qmath/build-qmath.sh" "$OUT/cc64" "$(dirname "$CLANG")/llvm-ar" "$OUT" -O2
"$OUT/cc64" -O2 -std=gnu99 -Wall -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function \
    -o "$OUT/qrx-win32" "$HERE/core/qrx86core.c" \
    "$HERE"/win32/{hle,ne,pe,kernel,user,gdi,ansi,files,dx,extra,threads,compat,com,storage,crypt,mcifile,net,dplay,sound_ec64,backend_headless,backend_aros,qrx_win32_main,modern,wbridge}.c \
    "$OUT/libqmath.a" -lcybergraphics
echo "qrx-win32 for m68k64: $OUT/qrx-win32"
"$OUT/cc64" -O2 -std=gnu99 -Wall -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function \
    -o "$OUT/qrx-x64" "$HERE/core/qrx64core.c" "$HERE"/linux64/*.c "$OUT/libqmath.a" -lcybergraphics
echo "qrx-x64 for m68k64: $OUT/qrx-x64"
"$OUT/cc64" -O2 -std=gnu99 -Wall -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function \
    -o "$OUT/qrx-i386" "$HERE/core/qrx86core.c" "$HERE"/linux/*.c "$OUT/libqmath.a" -lcybergraphics
echo "qrx-i386 for m68k64: $OUT/qrx-i386"
FT="${QRX_EC64_FREETYPE:-}"
if [[ -n "$FT" ]]; then
  mkdir -p "$OUT/ft/cfg/freetype/config" "$OUT/ft/obj"
  printf '%s\n' "FT_USE_MODULE( FT_Driver_ClassRec, tt_driver_class )" "FT_USE_MODULE( FT_Driver_ClassRec, cff_driver_class )" \
    "FT_USE_MODULE( FT_Module_Class, autofit_module_class )" "FT_USE_MODULE( FT_Module_Class, pshinter_module_class )" \
    "FT_USE_MODULE( FT_Module_Class, psnames_module_class )" "FT_USE_MODULE( FT_Module_Class, psaux_module_class )" \
    "FT_USE_MODULE( FT_Module_Class, sfnt_module_class )" "FT_USE_MODULE( FT_Renderer_Class, ft_smooth_renderer_class )" \
    "FT_USE_MODULE( FT_Renderer_Class, ft_raster1_renderer_class )" > "$OUT/ft/cfg/freetype/config/ftmodule.h"
  for f in base/ftsystem base/ftinit base/ftdebug base/ftbase base/ftbbox base/ftglyph base/ftbitmap base/ftmm truetype/truetype \
           cff/cff autofit/autofit pshinter/pshinter psnames/psnames psaux/psaux sfnt/sfnt smooth/smooth raster/raster gzip/ftgzip; do
    "$OUT/cc64" -O2 -DFT2_BUILD_LIBRARY -DFT_CONFIG_MODULES_H='<freetype/config/ftmodule.h>' -I"$OUT/ft/cfg" -I"$FT/include" \
        -c "$FT/src/$f.c" -o "$OUT/ft/obj/$(basename "$f").o"
  done
  "$(dirname "$CLANG")/llvm-ar" rcs "$OUT/libfreetype.a" "$OUT"/ft/obj/*.o
  "$OUT/cc64" -O2 -std=gnu99 -Wall -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function -DQRX_FREETYPE \
      -I"$OUT/ft/cfg" -I"$FT/include" -o "$OUT/qrx-win64" "$HERE/core/qrx86core.c" "$HERE/core/qrx64core.c" \
      "$HERE"/win32/{hle,ne,pe,kernel,user,gdi,ansi,files,dx,extra,threads,compat,com,storage,crypt,mcifile,net,dplay,sound_ec64,backend_headless,backend_aros,modern,wbridge}.c \
      "$HERE/win64/qrx_win64.c" "$HERE/win64/authenticode.c" "$OUT/libfreetype.a" "$OUT/libqmath.a" -lcybergraphics
  echo "qrx-win64 for m68k64: $OUT/qrx-win64"
fi
