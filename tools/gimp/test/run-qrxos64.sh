#!/bin/bash
# GIMP in the QRX OS One 64 desktop system as the distribution has it (after
# tools/pawslic3/test/run-qrxos64.sh): the qrxos64 tree of prebuilt-toolchains (System64,
# kickstart/, run.sh), GIMP preinstalled in SYS:Apps/gimp from its App Store archive, started after
# QRXDesktop by the system's own Startup-Sequence through its Start script.
#   run-qrxos64.sh QRXOS64-DIR ARCHIVE SECONDS OUT-PREFIX [FILE]
# QRXOS64-DIR: the unpacked qrxos64-desktop-5b5fd4c-m68k64 (used through a copy; the guest writes into it).
# FILE: an image to open, a path inside the guest (e.g. /APPS/gimp/share/gimp/3.0/images/wilber.png).
# Writes OUT-PREFIX-<T>.ppm every QRX_EVERY seconds (60), OUT-PREFIX-end.ppm and OUT-PREFIX.log
# (the console, GIMP's messages with QRX_VERBOSE=1: gimp --verbose).
# QRX64_CORES (2), QRX64_RAM (MB, 4096), QRX_VIEW (1280x900), QRX_EC64_RUN (the engine),
# QRX_PRE (Shell lines before the start), QRX_HOME (a directory copied into SYS:Home first, e.g. a
# Home with GIMP's settings and pluginrc from an earlier start).
set -u
Q=$1; ARCHIVE=$2; SECS=$3; OUT=$4; FILE=${5:-}
RUN=${QRX_EC64_RUN:-/opt/qrx-os-one/engine-build/qrx_ec64_run}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; trap 'exit 143' TERM INT
cp -a "$Q" "$W/q"
SYS=$W/q/System64
tar -xJf "$ARCHIVE" -C "$SYS/Apps"
[ "${QRX_VERBOSE:-0}" = 1 ] && sed -i 's|APPS:gimp/bin/gimp |APPS:gimp/bin/gimp --verbose |' "$SYS/Apps/gimp/Start"
[ -n "${QRX_HOME:-}" ] && mkdir -p "$SYS/Home" && cp -a "$QRX_HOME/." "$SYS/Home/"
# the Startup-Sequence is a hard link into the original tree: write a new file
S=$SYS/S/Startup-Sequence; cp "$S" "$S.new"; rm "$S"; mv "$S.new" "$S"
printf 'Wait 5\n%s\nExecute APPS:gimp/Start %s\n' "${QRX_PRE:-}" "$FILE" >> "$S"
EVERY=${QRX_EVERY:-60}; CAPS=""
for ((t = EVERY; t < SECS; t += EVERY)); do CAPS="$CAPS${CAPS:+,}$t:$OUT-$(printf %04d $t).ppm"; done
QRX64_RAM=${QRX64_RAM:-4096} "$W/q/run.sh" "$RUN" --seconds "$SECS" --host-view "${QRX_VIEW:-1280x900}" \
  --capture-at "$CAPS" --capture "$OUT-end.ppm" > "$OUT.log" 2>&1
grep -E "Software Failure|error\]|terminate|High memory|supervisor|SemCorrupt|Bail out|ERROR" "$OUT.log" | head -20
