#!/usr/bin/env bash
# Builds tests/salprobe.cxx against the build's sal (instdir/program/libuno_sal.a) for the guest.
#   build-salprobe.sh OUT     (then: QRX_GUEST_C=OUT QRX_GUEST_PRE="C:SalProbe URL" run-headless.sh ...)
set -Eeuo pipefail
. "$(dirname "$0")/../env.sh"
OUT=${1:?usage: build-salprobe.sh OUT}
cd "$LO_SRC"
X="$GIMP_TOOLS/cross"
"$X/m68k64-aros-c++" -O1 -std=c++23 -include solenv/gbuild/platform/aros/include/qrx-lo-prelude.h \
  -I solenv/gbuild/platform/aros/include -Iinclude -Iconfig_host -Iworkdir/UnoApiHeadersTarget/udkapi/normal \
  -DLIBO_INTERNAL_ONLY -DUNX -DUNIX -DAROS -D__BSD_VISIBLE=1 \
  "$LO_TOOLS/tests/salprobe.cxx" instdir/program/libuno_sal.a $(find workdir/LinkTarget/StaticLibrary -name 'libboost_*.a' 2>/dev/null) \
  "$LO_WORK/libqrxlocompat.a" -L"$LO_STAGE/lib" -lintl -liconv -o "$OUT"
echo "built: $OUT"
