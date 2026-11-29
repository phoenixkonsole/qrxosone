#!/usr/bin/env bash
# Runs PawSlic3 in QRX OS One 64 on the EC64 machine from the packaged tree ($PS_WORK/pkg, made by
# package-appstore.sh), the system booted from a host directory (tools/gimp/test/run-gui.sh), and
# keeps the screen and the log.
#   run-pawslic3.sh "ARGUMENTS" SECONDS OUT-PREFIX       -> OUT.ppm, OUT.log
# e.g. run-pawslic3.sh "" 1800 /tmp/gui                                   (the GUI)
#      slice.sh (the command line: slices a model to G-code without a window)
set -Eeuo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../env.sh"
P="$PS_WORK/pkg"; [ -d "$P/$PS_APP_ID" ] || { echo "no packaged tree in $P: run package-appstore.sh first"; exit 1; }
QRX_APPS="$P" QRX_LOG="$3.log" QRX_PRE="Stack 16000000
Set XDG_CONFIG_HOME /SYS/Home/.config
Set QT_QPA_PLATFORM aros
Set QT_QPA_FONTDIR /APPS/$PS_APP_ID/lib/fonts
Set CURL_CA_BUNDLE /APPS/$PS_APP_ID/share/ca-certificates/cacert.pem
${QRX_PRE:-}" QRX_CMD="APPS:$PS_APP_ID/bin/$PS_APP_NAME $1" \
  "$QRX_REPO/tools/gimp/test/run-gui.sh" /bin/true "$2" "$3.ppm"
grep -vE "^module |^\[Kernel" "$3.log" | tail -${TAIL:-25}
