#!/bin/sh
# 68k libraries for AmigaOS 3.x programs (QRXOS3), from Aminet, into a drawer for build-qrxos64.sh
# (QRX_LIBS68=<drawer>): <drawer>/Libs68k goes to SYS:Libs68k, <drawer>/Charsets to LIBS:Charsets.
# Usage: fetch-libs68.sh <drawer>   (needs curl and python3 with lhafile)
set -e
D=${1:?usage: fetch-libs68.sh <drawer>}
mkdir -p "$D/Libs68k" "$D/Charsets" "$D/.dl"
get() {   # get <aminet path> -> the archive extracted under $D/.dl/<name>
    n=$(basename "$1" .lha)
    [ -f "$D/.dl/$n.lha" ] || curl -sfL -o "$D/.dl/$n.lha" "https://aminet.net/$1"
    rm -rf "$D/.dl/$n" && mkdir -p "$D/.dl/$n"
    python3 -I - "$D/.dl/$n.lha" "$D/.dl/$n" <<'PY'
import lhafile, os, sys
f = lhafile.LhaFile(sys.argv[1])
for i in f.infolist():
    n = i.filename.replace('\\', '/')
    if n.endswith('/') or '..' in n.split('/'):
        continue
    p = os.path.join(sys.argv[2], n)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, 'wb').write(f.read(i.filename))
PY
}
# codesets.library 6.22 (LGPL): AmiScord, YAM-style programs; its Charsets drawer
get util/libs/codesets-6.22.lha
cp "$D/.dl/codesets-6.22/codesets/Libs/AmigaOS3/codesets.library" "$D/Libs68k/"
cp -R "$D/.dl/codesets-6.22/codesets/Charsets/." "$D/Charsets/"
# openurl.library 7.18 (LGPL): DefBrowser, programs that open links (it replaces the HLE's placeholder)
get comm/www/OpenURL-7.18.lha
cp "$D/.dl/OpenURL-7.18/OpenURL/Libs/AmigaOS3/openurl.library" "$D/Libs68k/"
echo "68k libraries in $D:"; ls "$D/Libs68k"
