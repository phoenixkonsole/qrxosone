#!/usr/bin/env bash
# Builds tests/salprobe.cxx against the build's sal (instdir/program/libuno_sal.a) for the guest.
#   build-salprobe.sh OUT     (then: QRX_GUEST_C=OUT QRX_GUEST_PRE="C:SalProbe URL" run-headless.sh ...)
set -Eeuo pipefail
. "$(dirname "$0")/../env.sh"
SRC=$(cd "$(dirname "${1:?usage: build-probe.sh SOURCE OUT}")" && pwd)/$(basename "$1")
OUT=${2:?usage: build-probe.sh SOURCE OUT}
cd "$LO_SRC"
X="$GIMP_TOOLS/cross"
# the flags of gbuild's C++ objects (see a "make verbose=t" line)
"$X/m68k64-aros-c++" -O2 -std=c++20 -fvisibility=hidden -fno-common -fstack-protector-strong \
  -ffunction-sections -fdata-sections -fvisibility-inlines-hidden -fPIC -pthread -fexceptions -include solenv/gbuild/platform/aros/include/qrx-lo-prelude.h \
  -I solenv/gbuild/platform/aros/include -Iinclude -Iconfig_host -Iworkdir/UnoApiHeadersTarget/udkapi/normal \
  -DLIBO_INTERNAL_ONLY -DUNX -DUNIX -DAROS -D__BSD_VISIBLE=1 \
  "$SRC" instdir/program/libuno_sal.a $(find workdir/LinkTarget/StaticLibrary -name 'libboost_*.a' 2>/dev/null) \
  "$LO_WORK/libqrxlocompat.a" -L"$LO_STAGE/lib" -lintl -liconv -o "$OUT"
echo "built: $OUT"
