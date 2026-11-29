#!/bin/bash
# Unpacks Code - OSS 1.148.0 from upstream/code-oss (checked against SHA256SUMS), applies
# patches/*.patch and puts Node.js 24.22.1 (the version of Code - OSS's .nvmrc, checked against
# the SHA-256 in node.sha256) next to it. Usage: fetch.sh   (work directory: $CODE_WORK)
set -euo pipefail
. "$(dirname "$0")/env.sh"
UP=$CODE_REPO/upstream/code-oss
(cd "$UP" && sha256sum -c SHA256SUMS)
mkdir -p "$CODE_WORK/src" "$CODE_WORK/dl"
S=$CODE_WORK/src/vscode-$CODE_VERSION
rm -rf "$S"
xz -dc "$UP/vscode-$CODE_VERSION.tar.xz" | tar -x -C "$CODE_WORK/src"
for p in "$CODE_HERE"/patches/*.patch; do
  echo "patch: $(basename "$p")"
  patch -p1 -s -d "$S" < "$p"
done
# Node.js for the build host only: the web build is JavaScript and runs on the guest as it is
N=node-v$NODE_VERSION-linux-x64
if [ ! -x "$CODE_WORK/$N/bin/node" ]; then
  [ -f "$CODE_WORK/dl/$N.tar.xz" ] || curl -fsSL -o "$CODE_WORK/dl/$N.tar.xz" "https://nodejs.org/dist/v$NODE_VERSION/$N.tar.xz"
  (cd "$CODE_WORK/dl" && sha256sum -c "$CODE_HERE/node.sha256")
  tar -xJf "$CODE_WORK/dl/$N.tar.xz" -C "$CODE_WORK"
fi
echo "source: $S"
