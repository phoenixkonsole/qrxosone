#!/bin/bash
# PawSlic3 in the QRX OS One 64 desktop system as the distribution has it: the qrxos64 tree of
# prebuilt-toolchains (System64, kickstart/, run.sh), PawSlic3 preinstalled in SYS:Apps/pawslic3 from
# its App Store archive, started after QRXDesktop by the system's own Startup-Sequence with a model.
# A prepared settings folder (SYS:Home/.config/PawSlic3) skips the setup wizard.
#   run-qrxos64.sh QRXOS64-DIR ARCHIVE SECONDS OUT-PREFIX [MODEL]
# QRXOS64-DIR: the unpacked qrxos64-5b5fd4c-m68k64 (used through a copy; the guest writes into it).
# MODEL: an STL in the archive's resources (default resources/shapes/bunny.stl).
# Writes OUT-PREFIX-<T>.ppm every QRX_EVERY seconds (30), OUT-PREFIX-end.ppm and OUT-PREFIX.log.
# QRX64_CORES (2), QRX64_RAM (MB, 4096), QRX_VIEW (1280x900), QRX_WIN (the main window,
# "x; y; width; height; maximized"), QRX_EC64_RUN (the engine), QRX_PRE (Shell lines before the start).
set -u
Q=$1; ARCHIVE=$2; SECS=$3; OUT=$4; MODEL=${5:-resources/shapes/bunny.stl}
RUN=${QRX_EC64_RUN:-/opt/qrx-os-one/engine-build/qrx_ec64_run}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; trap 'exit 143' TERM INT
cp -a "$Q" "$W/q"
SYS=$W/q/System64
tar -xJf "$ARCHIVE" -C "$SYS/Apps"
M=$(basename "$MODEL"); mkdir -p "$SYS/Models"; cp "$SYS/Apps/pawslic3/$MODEL" "$SYS/Models/$M"
C=$SYS/Home/.config/PawSlic3; mkdir -p "$C/printer"
cat > "$C/PawSlic3.ini" <<EOC
version = 2.9.7
version_check = 0
preset_update = 0
show_hints = 0
restore_win_position = 1
window_mainframe = ${QRX_WIN:-300; 150; 950; 660; 0}

[presets]
printer = QRX Drucker 250
print = - default FFF -
filament = - default FFF -
EOC
cat > "$C/printer/QRX Drucker 250.ini" <<'EOC'
# a user printer: 250 x 210 mm bed, 0.4 mm nozzle
printer_technology = FFF
bed_shape = 0x0,250x0,250x210,0x210
max_print_height = 220
nozzle_diameter = 0.4
EOC
# the Startup-Sequence is a hard link into the original tree: write a new file
S=$SYS/S/Startup-Sequence; cp "$S" "$S.new"; rm "$S"; mv "$S.new" "$S"
printf 'Wait 5\n%s\nExecute APPS:pawslic3/Start /SYS/Models/%s\n' "${QRX_PRE:-}" "$M" >> "$S"
EVERY=${QRX_EVERY:-30}; CAPS=""
for ((t = EVERY; t < SECS; t += EVERY)); do CAPS="$CAPS${CAPS:+,}$t:$OUT-$(printf %04d $t).ppm"; done
QRX64_RAM=${QRX64_RAM:-4096} "$W/q/run.sh" "$RUN" --seconds "$SECS" --host-view "${QRX_VIEW:-1280x900}" \
  --capture-at "$CAPS" --capture "$OUT-end.ppm" > "$OUT.log" 2>&1
grep -E "Software Failure|error\]|terminate|High memory" "$OUT.log" | head -20
