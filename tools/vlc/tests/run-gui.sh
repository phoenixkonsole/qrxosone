#!/bin/bash
# Runs qrxvlc with its window in QRX OS One 64 on the EC64 machine (qrx_ec64_run, no host window)
# and keeps the screen and the sound: the framebuffer at the end as a PPM (--capture), the
# board's sound as a WAV (--audio-wav). Checks the GUI, qrx_vout and qrx_aout without a display.
#   run-gui.sh QRXVLC MEDIA-DIR "ARGUMENTS" SECONDS OUT-PREFIX [cores]
# e.g. run-gui.sh qrxvlc media "SYS:Media/t264.mp4" 120 /tmp/gui   -> /tmp/gui.ppm, /tmp/gui.wav
# QRX_AROS64: the AROS 64 tree (native-m68k64), QRX_EC64_RUN: qrx_ec64_run of the engine build.
SECS=$4; OUT=$5; CORES=${6:-2}
B=${QRX_AROS64:-/opt/qrx-os-one/native-m68k64}; A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
RUN=${QRX_EC64_RUN:-/opt/qrx-os-one/engine-build/qrx_ec64_run}
REPO=$(cd "$(dirname "$0")/../../.." && pwd)
W=$(mktemp -d); SYS=$W/sys; mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/VLC $SYS/Media $SYS/L $SYS/Devs/DOSDrivers
echo m68k64 > $SYS/AROS.boot
cp $A/C/* $SYS/C/
for l in crt stdlib m locale iffparse uuid z1 gadtools workbench diskfont asl coolimages; do
  [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/
done
cp $A/L/qrxpipe-handler $SYS/L/
printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > $SYS/Devs/DOSDrivers/PIPE
# QRX_GUI_EXTRA_C: a directory of more programs for C: (e.g. QRXDesktop), QRX_GUI_PRE: commands
# before the player (e.g. "Run >NIL: C:QRXDesktop\nWait 20")
[ -n "${QRX_GUI_EXTRA_C:-}" ] && cp "$QRX_GUI_EXTRA_C"/* $SYS/C/
# QRX_GUI_EXTRA_QRX: a directory copied to SYS:QRX (the desktop's Wallpapers and Icons, gen-assets.py)
[ -n "${QRX_GUI_EXTRA_QRX:-}" ] && mkdir -p $SYS/QRX && cp -R "$QRX_GUI_EXTRA_QRX"/. $SYS/QRX/
cp "$1" $SYS/VLC/qrxvlc; chmod +x $SYS/VLC/qrxvlc
cp "$2"/* $SYS/Media/
cat > $SYS/S/Startup-Sequence <<SEQ
SetClock LOAD
Assign >NIL: L: SYS:L
Assign >NIL: DEVS: SYS:Devs
Assign >NIL: T: SYS:T
Mount >NIL: DEVS:DOSDrivers/PIPE
Stack 1000000
$(printf "${QRX_GUI_PRE:-}")
SYS:VLC/qrxvlc --no-color $3
Echo "QRXVLC-EXIT"
SEQ
python3 -I $REPO/tools/armithlon/aros-qrx/boot/mkffsimg.py $SYS $W/t.img ${QRX_GUI_DISK_MB:-128} QRXSYS >/dev/null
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
"$RUN" --cores $CORES --ram 1024 --disk $W/t.img --cmdline econsole-startup --seconds $SECS \
  --capture "$OUT.ppm" --audio-wav "$OUT.wav" "$CORE" "$@" > "$OUT.log" 2>&1
rm -rf $W
grep -vE "^module |equalizer|keystore" "$OUT.log" | tail -${TAIL:-15}
