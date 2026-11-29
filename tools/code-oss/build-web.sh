#!/bin/bash
# Builds Code - OSS's web workbench (gulp vscode-web-min: esbuild bundles, minified, mangled, the
# built-in extensions as web extensions) and onig-js. Runs on the build host (x86-64 Linux);
# the result is architecture independent. Electron, Playwright and the native Node.js modules
# are not needed for the web build and are not installed.
# Output: $CODE_WORK/src/vscode-web (Code - OSS's own layout) and $CODE_WORK/onigjs/main.js
set -euo pipefail
. "$(dirname "$0")/env.sh"
S=$CODE_WORK/src/vscode-$CODE_VERSION
[ -d "$S" ] || { echo "run fetch.sh first"; exit 1; }
export PATH="$CODE_WORK/node-v$NODE_VERSION-linux-x64/bin:$PATH"
export COREPACK_ENABLE_DOWNLOAD_PROMPT=0 ELECTRON_SKIP_BINARY_DOWNLOAD=1 PLAYWRIGHT_SKIP_BROWSER_DOWNLOAD=1
# the commit of the release (the archive has no .git): the build writes it into product.json
export BUILD_SOURCEVERSION=661626d0e72f97806550790a98fb87116c9db825
corepack enable
cd "$S"
# pnpm-lock.yaml pins every package with its integrity hash; the install scripts (Electron
# headers, native modules for Electron) are skipped
for d in . build remote remote/web; do
  (cd "$d" && pnpm install --ignore-scripts --frozen-lockfile)
done
pnpm run gulp vscode-web-min
ESBUILD=$(ls -d node_modules/.pnpm/@esbuild+linux-x64@*/node_modules/@esbuild/linux-x64/bin/esbuild | sort -V | tail -1)
"$CODE_HERE/onigjs/build.sh" "$S/$ESBUILD" "$CODE_WORK/onigjs"
echo "web build: $CODE_WORK/src/vscode-web ($(du -sh "$CODE_WORK/src/vscode-web" | cut -f1))"
