#!/bin/bash
# Writes patches/clamav-<version>-aros.patch and patches/openssl-<version>-aros.patch: every upstream
# file changed in $ARES_WORK/src against the unpatched copies fetch.sh left next to them. New files of
# the port live in tools/aresav (src/, openssl/) and are not part of the patches.
set -eu
. "$(dirname "$0")/env.sh"
cd "$ARES_WORK/src"
for T in clamav-$CLAMAV_VERSION openssl-$OPENSSL_VERSION; do
  out="$ARES_TOOLS/patches/$T-aros.patch"
  diff -ruN --exclude=build --exclude=target --exclude='*.orig' --exclude='*.rej' --exclude=Cargo.lock \
       --exclude=configdata.pm --exclude=Makefile --exclude='*.o' --exclude='*.a' --exclude='*.d' "$T.orig" "$T" |
    sed -E -e "s|^--- $T.orig/|--- a/|" -e "s|^\+\+\+ $T/|+++ b/|" -e 's/^(---|\+\+\+) ([ab]\/[^[:space:]]*).*/\1 \2/' > "$out" || true
  echo "$(basename "$out"): $(grep -c '^+++ ' "$out") files, $(wc -l < "$out") lines"
done
