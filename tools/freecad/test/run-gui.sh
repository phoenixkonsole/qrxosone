#!/bin/bash
# Runs a command with windows in QRX OS One 64 on the EC64 machine (qrx_ec64_run, no host window,
# the board's GL door on the host's OpenGL) with the app tree as SYS:APPS/<id>, and keeps the
# screen at the end as a PPM (--capture). After tools/vlc/tests/run-gui.sh.
#   run-gui.sh "COMMAND LINE" SECONDS OUT-PREFIX [cores]     -> OUT.ppm, OUT.log
# TREE: the app's tree (default: the staging root); QRX_EC64_RUN: the engine's qrx_ec64_run;
# QRX_GUI_PRE: shell lines before the command (e.g. starting the desktop).
. "$(dirname "$0")/../env.sh"
CMD=$1; SECS=$2; OUT=$3; CORES=${4:-2}
TREE=${TREE:-$FC_STAGE}
B=$QRX_AROS64; A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
RUN=${QRX_EC64_RUN:-$QRX_OPT/engine-build/qrx_ec64_run}
W=$(mktemp -d); SYS=$W/sys; mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/APPS $SYS/L $SYS/Devs/DOSDrivers $SYS/Home
echo m68k64 > $SYS/AROS.boot
cp $A/C/* $SYS/C/
for l in crt stdlib m locale iffparse uuid z1 gadtools workbench diskfont asl coolimages; do
  [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/
done
cp $A/L/qrxpipe-handler $SYS/L/
printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > $SYS/Devs/DOSDrivers/PIPE
rsync -a --exclude include --exclude '*.a' --exclude '*.prl' --exclude cmake --exclude pkgconfig --exclude mkspecs \
  --exclude 'lib/python3.13' --exclude 'share/doc' --exclude metatypes --exclude modules --exclude sbom \
  "$TREE/" "$SYS/APPS/$FC_APP_ID/"
cat > $SYS/S/Startup-Sequence <<SEQ
SetClock LOAD
Assign >NIL: L: SYS:L
Assign >NIL: DEVS: SYS:Devs
Assign >NIL: T: SYS:T
Assign >NIL: APPS: SYS:APPS
Mount >NIL: DEVS:DOSDrivers/PIPE
Stack 16000000
Set HOME /SYS/Home
Set PYTHONHOME /APPS/$FC_APP_ID
Set FREECAD_EXE /APPS/$FC_APP_ID/bin/FreeCAD
Set QT_QPA_PLATFORM aros
Set QT_QPA_FONTDIR /APPS/$FC_APP_ID/lib/fonts
$(printf "${QRX_GUI_PRE:-}")
$CMD
Echo "GUI-TEST-END"
SEQ
python3 -I $QRX_REPO/tools/armithlon/aros-qrx/boot/mkffsimg.py $SYS $W/t.img ${DISK_MB:-512} QRXSYS >/dev/null
set --
for m in Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource \
         boot/native/Devs/timer.device boot/native/Libs/expansion.library Devs/bootloader.resource \
         Libs/dos.library Devs/lddemon.resource L/econsole-handler Devs/FileSystem.resource \
         L/afs-handler Devs/qrxdisk.device Devs/shell.resource Devs/shellcommands.resource \
         Devs/dosboot.resource Libs/oop.library Devs/Drivers/hiddclass.hidd Devs/Drivers/gfx.hidd \
         Libs/graphics.library Libs/layers.library Libs/keymap.library Devs/Drivers/inputclass.hidd \
         Devs/Drivers/keyboard.hidd Devs/Drivers/mouse.hidd Devs/input.device Devs/keyboard.device \
         Devs/gameport.device Libs/intuition.library Devs/console.device L/con-handler \
         Libs/cybergraphics.library Devs/Drivers/ec64gfx.hidd; do
  set -- "$@" "$A/$m"
done
"$RUN" --cores $CORES --ram ${RAM_MB:-2048} --disk $W/t.img --cmdline econsole-startup --seconds $SECS \
  --capture "$OUT.ppm" "$CORE" "$@" > "$OUT.log" 2>&1
rm -rf $W
grep -vE "^module " "$OUT.log" | tail -${TAIL:-15}
