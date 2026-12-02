#!/bin/bash
# Writes patches/llama.cpp-<version>-aros.patch: every upstream file changed in $LLAMA_SRC against
# the unpatched copy fetch.sh left next to it. New files of the port live in tools/llama/qrx and are
# not part of the patch.
set -eu
. "$(dirname "$0")/env.sh"
cd "$LLAMA_WORK/src"
T=llama.cpp-$LLAMA_VERSION
out="$LLAMA_TOOLS/patches/$T-aros.patch"
diff -ruN --exclude=build --exclude='*.orig' --exclude='*.rej' "$T.orig" "$T" |
  sed -E -e "s|^--- $T.orig/|--- a/|" -e "s|^\+\+\+ $T/|+++ b/|" -e 's/^(---|\+\+\+) ([ab]\/[^[:space:]]*).*/\1 \2/' > "$out" || true
grep -c '^+++ ' "$out" | xargs echo "files in the patch:"
wc -l "$out"
