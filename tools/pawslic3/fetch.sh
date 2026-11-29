#!/usr/bin/env bash
# Fetches the source archives of sources.list into upstream/pawslic3 (or $1) and checks them:
# Ubuntu archives against the Checksums-Sha256 of the package's .dsc, every archive against
# upstream/pawslic3/SHA256SUMS. A missing entry in SHA256SUMS is added (first fetch); a different
# hash stops the script. (After tools/freecad/fetch.sh, with direct URLs for what Ubuntu lacks.)
set -Eeuo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; REPO="$(cd "$HERE/../.." && pwd)"
OUT="${1:-$REPO/upstream/pawslic3}"; SUMS="$REPO/upstream/pawslic3/SHA256SUMS"
MIRROR="${UBUNTU_MIRROR:-http://archive.ubuntu.com/ubuntu}"
mkdir -p "$OUT"; touch "$SUMS"
grep -v '^#' "$HERE/sources.list" | while read -r pkg comp file pool; do
  [ -n "$pkg" ] || continue
  if [ "$comp" = repo ]; then   # kept by another port: check it there, fetch nothing
    (cd "$REPO/upstream/$pool" && grep "  $file\$" SHA256SUMS | sha256sum -c --quiet) || { echo "MISMATCH: upstream/$pool/$file" >&2; exit 1; }
    echo "ok $file (upstream/$pool)"; continue
  fi
  dsc=
  if [ "$comp" = url ]; then url=$pool
  else
    pool=${pool:-$pkg}
    case $pool in lib*) pre=${pool:0:4};; *) pre=${pool:0:1};; esac
    base="$MIRROR/pool/$comp/$pre/$pool"; url="$base/$file"
  fi
  if [ ! -f "$OUT/$file" ]; then
    echo "fetch $file"; curl -sfL -o "$OUT/$file.part" "$url"; mv "$OUT/$file.part" "$OUT/$file"
  fi
  got=$(sha256sum "$OUT/$file" | cut -d' ' -f1)
  if [ "$comp" != url ]; then
    ver=${file#${pkg}_}; ver=${ver%.orig.tar.*}
    dsc=$(curl -sf "$base/" | grep -o "href=\"${pkg}_${ver}-[^\"]*\.dsc\"" | sed 's/href="//;s/"//' | sort -V | tail -1 || true)
  fi
  if [ -n "$dsc" ]; then
    want=$(curl -sf "$base/$dsc" | awk '/^Checksums-Sha256:/{f=1;next} /^[A-Z]/{f=0} f' | grep " $file\$" | awk '{print $1}')
    [ "$want" = "$got" ] || { echo "MISMATCH against $dsc: $file" >&2; exit 1; }
  else echo "note: no .dsc for $file, only SHA256SUMS checks it" >&2; fi
  pinned=$(grep "  $file\$" "$SUMS" | cut -d' ' -f1 || true)
  if [ -z "$pinned" ]; then echo "$got  $file" >> "$SUMS"
  elif [ "$pinned" != "$got" ]; then echo "MISMATCH against SHA256SUMS: $file" >&2; exit 1; fi
  echo "ok $file"
done
