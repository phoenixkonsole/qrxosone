#!/bin/bash
# Builds onig-js (onig-js.js with oniguruma-to-es and its dependencies from upstream/code-oss/npm)
# into one UMD file with vscode-oniguruma's interface: <out>/main.js.
# Usage: build.sh <esbuild binary> <out dir>
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../../.." && pwd)"
ESBUILD="${1:?esbuild}"; OUT="${2:?out dir}"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir -p "$T/node_modules" "$OUT"
for p in oniguruma-to-es-4.3.6 oniguruma-parser-0.12.2 regex-6.1.0 regex-recursion-6.0.2 regex-utilities-2.3.0; do
  name=${p%-*}
  mkdir -p "$T/node_modules/$name"
  tar xzf "$REPO/upstream/code-oss/npm/$p.tgz" -C "$T/node_modules/$name" --strip-components=1
done
cp "$HERE/onig-js.js" "$T/"
# an IIFE that leaves its exports in a variable, wrapped as UMD: Code - OSS loads this file
# with its AMD loader (importAMDNodeModule), as it did vscode-oniguruma's
"$ESBUILD" "$T/onig-js.js" --bundle --minify --format=iife --global-name=__qrxOnig --target=es2022 \
  --legal-comments=eof --log-level=warning --outfile="$T/iife.js"
{
  echo '/* onig-js for Code - OSS on QRX OS One: vscode-oniguruma without WebAssembly (MIT). Contains oniguruma-to-es, oniguruma-parser, regex, regex-recursion, regex-utilities (MIT, Steven Levithan). */'
  echo '(function(root,f){if(typeof define==="function"&&define.amd){define([],f)}else if(typeof module==="object"&&module.exports){module.exports=f()}else{root.onig=f()}})(this,function(){'
  cat "$T/iife.js"
  echo 'return __qrxOnig;});'
} > "$OUT/main.js"
# the wasm file stays requested by Code - OSS (fetched, then ignored): an empty one costs nothing
: > "$OUT/onig.wasm"
echo "$OUT/main.js: $(wc -c < "$OUT/main.js") bytes"
