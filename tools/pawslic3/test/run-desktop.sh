#!/bin/bash
# PawSlic3 on the QRX desktop: QRX OS One 64 on the EC64 machine (qrx_ec64_run, no host window,
# 2 cores, 2 GB), booted from a host directory, with QRXDesktop and its wallpaper, PawSlic3 installed
# in APPS:pawslic3 from its App Store archive and started with its Start script and a model.
# A prepared settings folder (SYS:Home/.config/PawSlic3: PawSlic3.ini and one user printer) skips the
# setup wizard, so the main window comes up with the model on the bed.
#   run-desktop.sh ARCHIVE SECONDS OUT-PREFIX [MODEL]
# MODEL: an STL in the archive's resources (default resources/shapes/3DBenchy.stl), copied to SYS:Models (passed as /SYS/Models/..., a Unix path for Boost.Filesystem).
# Writes OUT-PREFIX-<T>.ppm every QRX_EVERY seconds (60), OUT-PREFIX-end.ppm and OUT-PREFIX.log.
# QRX_EXTRA_C: m68k64 programs for C: (QRXDesktop from tools/armithlon/build-desktop.py with QRX_CC64,
# EC64Input and OpenWB from tools/armithlon/ec64input), QRX_ASSETS: output of
# tools/armithlon/desktop/gen-assets.py (Wallpapers, Icons). QRX_VIEW: screen size (1280x900).
# QRX_WIN: the main window "x; y; width; height; maximized" (24; 36; 1232; 812; 0).
# QRX_PRE: Shell lines before the start (e.g. "Set QRX_PROFILE_ANCHOR 1" for qrx_ec64_run --profile and
# tools/armithlon/ec64prof.py). QRX_AROS64: the AROS 64 tree (native-m68k64; with the SMP fix of 87ebaa4 for 2 cores), QRX_EC64_RUN: the engine.
set -u
ARCHIVE=$1; SECS=$2; OUT=$3; MODEL=${4:-resources/shapes/3DBenchy.stl}
B=${QRX_AROS64:-/opt/qrx-os-one/native-m68k64}; A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
RUN=${QRX_EC64_RUN:-/opt/qrx-os-one/engine-build/qrx_ec64_run}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; trap 'exit 143' TERM INT; SYS=$W/sys
mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/L $SYS/Devs $SYS/Storage/DOSDrivers $SYS/Apps $SYS/Models
echo m68k64 > $SYS/AROS.boot
cp $A/C/* $SYS/C/
for l in crt stdlib m locale iffparse uuid z1 gadtools workbench diskfont asl coolimages; do
  [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/
done
cp $A/L/qrxpipe-handler $SYS/L/
printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > $SYS/Storage/DOSDrivers/PIPE
[ -n "${QRX_EXTRA_C:-}" ] && cp "$QRX_EXTRA_C"/* $SYS/C/
if [ -n "${QRX_ASSETS:-}" ]; then
  mkdir -p $SYS/QRX/Wallpapers $SYS/QRX/Icons
  cp "$QRX_ASSETS"/Wallpapers/*.qrxwp $SYS/QRX/Wallpapers/
  cp -R "$QRX_ASSETS"/Icons/. $SYS/QRX/Icons/ && rm -f $SYS/QRX/Icons/sheet.png
fi
tar -xJf "$ARCHIVE" -C $SYS/Apps
M=$(basename "$MODEL"); cp "$SYS/Apps/pawslic3/$MODEL" "$SYS/Models/$M"
# settings: no wizard (a config file and a printer of the user), no update checks
C=$SYS/Home/.config/PawSlic3; mkdir -p $C/printer $C/print $C/filament
cat > $C/PawSlic3.ini <<EOC
version = 2.9.7
version_check = 0
preset_update = 0
show_splash_screen = 1
show_hints = 0
restore_win_position = 1
window_mainframe = ${QRX_WIN:-24; 36; 1232; 812; 0}

[presets]
printer = QRX Drucker 250
print = - default FFF -
filament = - default FFF -
EOC
cat > $C/printer/"QRX Drucker 250.ini" <<'EOC'
# a user printer: 250 x 210 mm bed, 0.4 mm nozzle
printer_technology = FFF
bed_shape = 0x0,250x0,250x210,0x210
max_print_height = 220
nozzle_diameter = 0.4
printer_notes = QRX OS One 64 test printer
EOC
cat > $SYS/S/Startup-Sequence <<SEQ
SetClock LOAD
Assign >NIL: L: SYS:L
Assign >NIL: DEVS: SYS:Devs
Assign >NIL: T: SYS:T
Mount >NIL: SYS:Storage/DOSDrivers/PIPE
Assign >NIL: APPS: SYS:Apps
Assign >NIL: QRX: SYS:
If EXISTS C:EC64Input
  Run >NIL: C:EC64Input
EndIf
If EXISTS C:OpenWB
  C:OpenWB
EndIf
If EXISTS C:QRXDesktop
  Run >NIL: C:QRXDesktop
EndIf
Wait 5
${QRX_PRE:-}
Execute APPS:pawslic3/Start /SYS/Models/$M
SEQ
set --
for m in Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource boot/native/Devs/timer.device \
         boot/native/Libs/expansion.library Devs/bootloader.resource Libs/dos.library Devs/lddemon.resource \
         L/econsole-handler Devs/FileSystem.resource L/afs-handler L/qrxsys-handler Devs/qrxdisk.device \
         Devs/shell.resource Devs/shellcommands.resource Devs/dosboot.resource Libs/oop.library \
         Devs/Drivers/hiddclass.hidd Devs/Drivers/gfx.hidd Libs/graphics.library Libs/layers.library \
         Libs/keymap.library Devs/Drivers/inputclass.hidd Devs/Drivers/keyboard.hidd Devs/Drivers/mouse.hidd \
         Devs/input.device Devs/keyboard.device Devs/gameport.device Libs/intuition.library \
         Devs/console.device L/con-handler Libs/cybergraphics.library Devs/Drivers/ec64gfx.hidd; do
  set -- "$@" "$A/$m"
done
EVERY=${QRX_EVERY:-60}; CAPS=""
for ((t = EVERY; t < SECS; t += EVERY)); do CAPS="$CAPS${CAPS:+,}$t:$OUT-$(printf %04d $t).ppm"; done
"$RUN" --cores ${QRX_CORES:-2} --ram 2048 --hostfs $SYS --cmdline econsole-startup --seconds $SECS \
  --host-view ${QRX_VIEW:-1280x900} --capture-at "$CAPS" --capture "$OUT-end.ppm" "$CORE" "$@" > "$OUT.log" 2>&1
grep -E "Software Failure|error\]|terminate" "$OUT.log" | head -20
