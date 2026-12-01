#!/usr/bin/env bash
# Builds tests/icuprobe.cxx against the build's static ICU and i18npool's break-iterator data.
#   build-icuprobe.sh OUT     (then: QRX_GUEST_C=OUT QRX_GUEST_PRE="C:ICUProbe" run-headless.sh ...)
set -Eeuo pipefail
. "$(dirname "$0")/../env.sh"
OUT=$(cd "$(dirname "${1:?usage: build-icuprobe.sh OUT}")" && pwd)/$(basename "$1")
cd "$LO_SRC"
I=workdir/UnpackedTarball/icu/source
"$GIMP_TOOLS/cross/m68k64-aros-c++" -O1 -std=c++20 -DU_STATIC_IMPLEMENTATION -I$I/common -I$I/i18n \
  "$LO_TOOLS/tests/icuprobe.cxx" workdir/GenCObject/CustomTarget/i18npool/breakiterator/*.o \
  $I/lib/libicui18n.a $I/lib/libicuuc.a $I/lib/libicudata.a -o "$OUT"
echo "built: $OUT"
