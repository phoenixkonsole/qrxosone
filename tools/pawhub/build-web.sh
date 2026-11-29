#!/bin/bash
# Builds PawHub's UI: GitHub Desktop 3.7.1's renderer as a web page (webpack target web, the shims
# of web/shims), its static files and the syntax highlighter worker. Runs on the build host;
# the result is architecture independent JavaScript.
# Output: $PAWHUB_WORK/web (renderer.js, renderer.css, chunks/, highlighter.js, highlighter/,
#         static/, emoji/, emoji.json, index.html)
set -euo pipefail
. "$(dirname "$0")/env.sh"
UP=$PAWHUB_REPO/upstream/pawhub
SRC=$PAWHUB_WORK/src/desktop-$DESKTOP_VERSION
N=node-v$NODE_VERSION-linux-x64
if [ ! -x "$PAWHUB_WORK/$N/bin/node" ]; then
  mkdir -p "$PAWHUB_WORK/dl"
  [ -f "$PAWHUB_WORK/dl/$N.tar.xz" ] || curl -fsSL -o "$PAWHUB_WORK/dl/$N.tar.xz" "https://nodejs.org/dist/v$NODE_VERSION/$N.tar.xz"
  (cd "$PAWHUB_WORK/dl" && sha256sum -c "$PAWHUB_HERE/node.sha256")
  tar -xJf "$PAWHUB_WORK/dl/$N.tar.xz" -C "$PAWHUB_WORK"
fi
export PATH="$PAWHUB_WORK/$N/bin:$PATH"
if [ "${1:-}" != "--keep" ] || [ ! -d "$SRC/node_modules" ]; then
  (cd "$UP" && sha256sum -c --quiet SHA256SUMS)
  rm -rf "$SRC"; mkdir -p "$PAWHUB_WORK/src"
  xz -dc "$UP/desktop-$DESKTOP_VERSION.tar.xz" | tar -x -C "$PAWHUB_WORK/src"
  for p in "$PAWHUB_HERE"/patches/desktop/*.patch; do echo "patch: $(basename "$p")"; patch -p1 -s -d "$SRC" < "$p"; done
  # npm packages pinned by GitHub Desktop's lockfiles; no install scripts (no native modules,
  # no Electron download: the shims take their place)
  (cd "$SRC" && npm ci --ignore-scripts --no-audit --no-fund --loglevel=error)
  (cd "$SRC/app" && npm ci --ignore-scripts --no-audit --no-fund --loglevel=error)
  # the vendored packages' JavaScript and type declarations (their tsc step without node-gyp;
  # the native parts are replaced by web/shims/stubs.js)
  for v in desktop-notifications desktop-trampoline windows-argv-parser; do
    (cd "$SRC/app/node_modules/$v" && "$SRC/node_modules/.bin/tsc" -p . >/dev/null || true)
  done
fi
cp "$PAWHUB_HERE/web/webpack.pawhub.ts" "$SRC/app/"
# app/git-info.ts reads the commit of the build from .git: the release tag's commit
mkdir -p "$SRC/.git"; echo 534cde998b8afb4f3b829e1ec6d6dbb27f360f4e > "$SRC/.git/HEAD"
OUT=$PAWHUB_WORK/web
rm -rf "$OUT"; mkdir -p "$OUT"
export PAWHUB_SHIMS="$PAWHUB_HERE/web/shims" PAWHUB_WEB_OUT="$OUT" NODE_ENV=production
(cd "$SRC" && TS_NODE_PROJECT=script/tsconfig.json NODE_OPTIONS='--max_old_space_size=6144' \
  npx webpack --config app/webpack.pawhub.ts)
cp "$PAWHUB_HERE/web/index.html" "$OUT/index.html"
# static files: app/static/common and linux, as script/build.ts copies them; the emoji
mkdir -p "$OUT/static"
cp -a "$SRC/app/static/common/." "$OUT/static/"
cp -a "$SRC/app/static/linux/." "$OUT/static/" 2>/dev/null || true
rm -rf "$OUT/static/gitignore/.git" "$OUT/static/choosealicense.com/.git"
(cd "$SRC" && node -e '
  const fs = require("fs"), path = require("path"), out = process.argv[1]
  const gemoji = JSON.parse(fs.readFileSync("gemoji/db/emoji.json", "utf8"))
  fs.mkdirSync(path.join(out, "emoji"), { recursive: true })
  const map = {}
  for (const e of gemoji) for (const a of e.aliases) map[a] = e.emoji
  fs.writeFileSync(path.join(out, "emoji.json"), JSON.stringify(gemoji))
' "$OUT")
# the licenses page (acknowledgements) reads static/licenses.json
echo '{}' > "$OUT/static/licenses.json"
# branding: PawHub's logo in place of GitHub's (GitHub's logos are GitHub's trademarks)
python3 -I - "$PAWHUB_HERE/branding/pawhub-logo.png" "$OUT/static" <<'EOP'
import sys
from PIL import Image
src, d = sys.argv[1], sys.argv[2]
im = Image.open(src).convert('RGBA')
for size, name in ((128, 'logo-64x64@2x.png'), (128, 'windows-logo-64x64@2x.png'), (64, 'logo-64.png'), (256, 'logo-256.png')):
    im.resize((size, size), Image.LANCZOS).save(f'{d}/{name}', 'PNG', optimize=True)
EOP
du -sh "$OUT"; ls -la "$OUT" | head -20
