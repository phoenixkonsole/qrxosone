#!/usr/bin/env bash
# Build qrx-mactriage (host triage of classic MacOS / Mac OS X applications) with the host cc.
#   test_mactriage.sh [out dir]   -> <out>/qrx-mactriage
set -Eeuo pipefail
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
MUSASHI="$REPO/upstream/armithlon/2.6/engine/third_party/Musashi"
OUT="${1:-$REPO/.build/qrxppc/hosttest}"
GEN="$OUT/m68kgen"
mkdir -p "$OUT"
[ -f "$GEN/m68kops.c" ] || bash "$REPO/tools/qrxppc/m68k_gen.sh" "$GEN" >/dev/null
Q="$REPO/tools/qrxppc"
cc -O2 -g -DM68K_ILLG_HAS_CALLBACK=1 -I"$Q" -I"$MUSASHI" -I"$GEN" \
   "$Q/qrx-mactriage.c" "$Q/qrx_m68k.c" "$Q/qrx_macapp.c" "$Q/qrx_pef.c" \
   "$Q/qrx_ppc.c" "$Q/qrx_ppc_fpu.c" "$Q/qrx_toolbox.c" "$Q/qrx_mix.c" \
   "$Q/qrx_apprun.c" "$Q/qrx_appstub.c" "$Q/qrx_macho.c" "$Q/qrx_dyld.c" \
   "$MUSASHI/m68kcpu.c" "$MUSASHI/softfloat/softfloat.c" "$GEN/m68kops.c" -lm \
   -o "$OUT/qrx-mactriage"
echo "ok: $OUT/qrx-mactriage"
