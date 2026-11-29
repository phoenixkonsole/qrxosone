#!/bin/bash
# Unpacks llama.cpp from upstream/llama.cpp (the unchanged release, checked against
# upstream/llama.cpp/SHA256SUMS) into $LLAMA_WORK/src and applies patches/*.patch.
# Keeps an unpatched copy (<tree>.orig) for make-patches.sh.
set -eu
. "$(dirname "$0")/env.sh"
U=$QRX_REPO/upstream/llama.cpp
A=llama.cpp-$LLAMA_VERSION.tar.xz
(cd "$U" && sha256sum -c --ignore-missing SHA256SUMS | grep -q "$A: OK") || { echo "$A: checksum wrong or missing"; exit 1; }
mkdir -p "$LLAMA_WORK/src"
cd "$LLAMA_WORK/src"
rm -rf "llama.cpp-$LLAMA_VERSION" "llama.cpp-$LLAMA_VERSION.orig"
tar xJf "$U/$A"
cp -a "llama.cpp-$LLAMA_VERSION" "llama.cpp-$LLAMA_VERSION.orig"
for p in "$LLAMA_TOOLS"/patches/*.patch; do
  [ -f "$p" ] && patch -s -p1 -d "llama.cpp-$LLAMA_VERSION" < "$p"
done
echo "sources ready in $LLAMA_SRC"
