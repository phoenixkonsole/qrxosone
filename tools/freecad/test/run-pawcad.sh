#!/usr/bin/env bash
# Runs PawCAD in QRX OS One 64 on the EC64 machine from the packaged tree ($FC_WORK/pkg, made by
# package-appstore.sh), the system booted from a host directory (tools/gimp/test/run-gui.sh: no
# disk image, no 30-character names), and keeps the screen and the log.
#   run-pawcad.sh "ARGUMENTS" SECONDS OUT-PREFIX       -> OUT.ppm, OUT.log
# e.g. run-pawcad.sh "-c /APPS/pawcad/fctest.py" 900 /tmp/fct     (test/fctest.py is copied in)
#      run-pawcad.sh "" 1800 /tmp/gui                              (the GUI)
set -Eeuo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../env.sh"
P="$FC_WORK/pkg"; [ -d "$P/$FC_APP_ID" ] || { echo "no packaged tree in $P: run package-appstore.sh first"; exit 1; }
cp "$HERE"/*test.py "$P/$FC_APP_ID/"
QRX_APPS="$P" QRX_LOG="$3.log" QRX_PRE="Stack 16000000
Set PYTHONHOME /APPS/$FC_APP_ID
Set FREECAD_EXE /APPS/$FC_APP_ID/bin/FreeCAD
Set PATH /APPS/$FC_APP_ID/bin
Set QT_QPA_PLATFORM aros
Set QT_QPA_FONTDIR /APPS/$FC_APP_ID/lib/fonts
${QRX_PRE:-}" QRX_CMD="APPS:$FC_APP_ID/bin/FreeCAD $1" \
  "$QRX_REPO/tools/gimp/test/run-gui.sh" "$HERE/fctest.py" "$2" "$3.ppm"
grep -vE "^module |^\[Kernel" "$3.log" | tail -${TAIL:-25}
