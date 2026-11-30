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
# QRX_USE_HOST_PROXY=1: the guest goes out through the build machine's HTTPS proxy (https_proxy, e.g. a
# sandbox that allows only some hosts), and trusts the proxy's CA (QRX_PROXY_CA, default the sandbox's)
# besides the package's root certificates. For tests only; the package does not change.
# libcurl reads its CA file from the path built in (share/ca-certificates/cacert.pem), not from the
# environment: the proxy's CA goes into that file of a hard-linked copy of the packaged tree.
PROXY_PRE=""
APPS_DIR="$P"
if [ "${QRX_USE_HOST_PROXY:-0}" = 1 ] && [ -n "${https_proxy:-}" ]; then
  H=$(mktemp -d); trap 'rm -rf "$H"' EXIT
  cp -al "$P/$PS_APP_ID" "$H/$PS_APP_ID"
  C="$H/$PS_APP_ID/share/ca-certificates/cacert.pem"
  rm "$C"; cat "$P/$PS_APP_ID/share/ca-certificates/cacert.pem" "${QRX_PROXY_CA:-/root/.ccr/ca-bundle.crt}" > "$C"
  APPS_DIR="$H"
  PROXY_PRE="Set https_proxy $https_proxy"
fi
QRX_APPS="$APPS_DIR" QRX_LOG="$3.log" QRX_PRE="Stack 16000000
Set XDG_CONFIG_HOME /SYS/Home/.config
Set QT_QPA_PLATFORM aros
Set QT_QPA_FONTDIR /APPS/$PS_APP_ID/lib/fonts
${PROXY_PRE}
${QRX_PRE:-}" QRX_CMD="APPS:$PS_APP_ID/bin/$PS_APP_NAME $1" \
  "$QRX_REPO/tools/gimp/test/run-gui.sh" /bin/true "$2" "$3.ppm"
grep -vE "^module |^\[Kernel" "$3.log" | tail -${TAIL:-25}
