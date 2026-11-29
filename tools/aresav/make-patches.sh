#!/bin/bash
# Writes patches/clamav-<version>-aros.patch and patches/openssl-<version>-aros.patch: every upstream
# file changed in $ARES_WORK/src against the unpatched copies fetch.sh left next to them, and the new
# files listed below. Files the builds make in the source trees (OpenSSL builds in place) are left out:
# only files that exist in the unpatched copy count, apart from the list.
set -eu
. "$(dirname "$0")/env.sh"
cd "$ARES_WORK/src"
declare -A NEW=(
  [clamav-$CLAMAV_VERSION]=""
  [openssl-$OPENSSL_VERSION]="include/crypto/qrx_hashdoor.h"
)
for T in clamav-$CLAMAV_VERSION openssl-$OPENSSL_VERSION; do
  out="$ARES_TOOLS/patches/$T-aros.patch"
  : > "$out"
  # changed files of the unpatched tree (no -N: files only the build made are not compared)
  diff -ru --exclude=target --exclude=Cargo.lock --exclude='*.orig' --exclude='*.rej' "$T.orig" "$T" 2>/dev/null |
    grep -v '^Only in ' |
    sed -E -e "s|^--- $T.orig/|--- a/|" -e "s|^\+\+\+ $T/|+++ b/|" -e 's/^(---|\+\+\+) ([ab]\/[^[:space:]]*).*/\1 \2/' >> "$out" || true
  for f in ${NEW[$T]}; do
    diff -uN "/dev/null" "$T/$f" | sed -E -e "1s|^--- .*|--- /dev/null|" -e "2s|^\+\+\+ .*|+++ b/$f|" >> "$out" || true
  done
  echo "$(basename "$out"): $(grep -c '^+++ ' "$out") files, $(wc -l < "$out") lines"
done
