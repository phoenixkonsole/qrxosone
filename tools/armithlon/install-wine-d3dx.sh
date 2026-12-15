#!/bin/bash
# Downloads Wine's 32-bit D3DX 9 and HLSL compiler DLLs (d3dx9_43, d3dcompiler_43/47 and
# wined3d.dll, which holds vkd3d-shader, plus d3dxof and ucrtbase they import) for QRX86
# programs that compile shaders at run time and expect the DirectX runtime installed (Limbo).
#
#   tools/armithlon/install-wine-d3dx.sh [--yes] [--from FILE.deb] [target-folder]
#
# Wine is LGPL-2.1: the DLLs may be passed on with Wine's source offer (winehq.org). They come
# from WineHQ's Ubuntu package wine-devel-i386 12.0~rc2 (Wine 9 and 10 cannot compile the
# effect files such programs carry). qrx-win32 finds them through QRX_WINE_DIR, on AROS in
# SYS:WINDOWS/Wine (the default target here: ./wine-d3dx).
set -euo pipefail
URL="https://dl.winehq.org/wine-builds/ubuntu/pool/main/w/wine/wine-devel-i386_12.0~rc2~noble-1_i386.deb"
DLLS="d3dx9_43.dll d3dcompiler_43.dll d3dcompiler_47.dll wined3d.dll d3dxof.dll ucrtbase.dll"
YES=0 FROM="" DEST=""
while [ $# -gt 0 ]; do
    case "$1" in
    --yes) YES=1 ;;
    --from) FROM="$2"; shift ;;
    -h|--help) sed -n '2,11p' "$0"; exit 0 ;;
    *) DEST="$1" ;;
    esac
    shift
done
[ -n "$DEST" ] || DEST="$PWD/wine-d3dx"
unzst() { if command -v zstd >/dev/null; then zstd -dc "$1"; else python3 -c 'import sys,zstandard; zstandard.ZstdDecompressor().copy_stream(open(sys.argv[1],"rb"), sys.stdout.buffer)' "$1"; fi; }
command -v zstd >/dev/null || python3 -c 'import zstandard' 2>/dev/null || { echo "zstd fehlt: apt install zstd / brew install zstd / pip install zstandard" >&2; exit 2; }
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
DEB="$FROM"
if [ -z "$DEB" ]; then
    echo "Source: $URL"
    echo "Size: about 60 MB. Target: $DEST"
    if [ "$YES" != 1 ]; then
        printf "Download and install? [y/N] "
        read -r answer
        case "$answer" in j|J|y|Y) ;; *) echo "Cancelled."; exit 1 ;; esac
    fi
    DEB="$WORK/wine.deb"
    curl -fL --progress-bar -o "$DEB" "$URL"
fi
mkdir -p "$WORK/x" "$DEST"
( cd "$WORK/x" && ar x "$DEB" data.tar.zst && unzst data.tar.zst | tar x )
SRC="$(find "$WORK/x" -type d -path '*lib/wine/i386-windows' | head -1)"
[ -n "$SRC" ] || { echo "No i386-windows folder in the package" >&2; exit 3; }
for f in $DLLS; do
    cp "$SRC/$f" "$DEST/$f"
    echo "  $f"
done
echo "Done: QRX_WINE_DIR=$DEST"
