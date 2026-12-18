#!/usr/bin/env bash
# QRXUnSit built for the host (hostshim/: stdio in place of dos.library) to test archives quickly:
#   test-unsit-host.sh BUILD-DIR ARCHIVE [DEST] [MAC]
set -eu
H="$(cd "$(dirname "$0")" && pwd)"
B=$1; shift
mkdir -p "$B"
cc -O2 -g -Wno-format -I"$H/hostshim" -I"$H" "$H/qrx-unsit.c" "$H/qrx-arsenic.c" -o "$B/qrxunsit-host"
exec "$B/qrxunsit-host" "$@"
