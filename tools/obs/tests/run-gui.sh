#!/bin/bash
# Runs PawCast with its window in QRX OS One 64 on the EC64 machine (qrx_ec64_run, no host window, the
# board's GL 3.3 door on the host's OpenGL) and keeps the screen at the end as a PPM (--capture) and
# the board's sound as a WAV. After tools/freecad/test/run-gui.sh and tools/vlc/tests/run-gui.sh.
#   run-gui.sh "ARGUMENTS" SECONDS OUT-PREFIX [cores]     -> OUT.ppm, OUT.wav, OUT.log
# TREE: the app folder (default: package-appstore.sh --tree into a temporary directory);
# QRX_EC64_RUN: the engine's qrx_ec64_run; QRX_GUI_PRE: shell lines before PawCast;
# HOME_DIR: a directory copied to SYS:Home (settings, scenes) before the start; HOST_DIR: see below.
. "$(dirname "$0")/../env.sh"
ARGS=$1; SECS=$2; OUT=$3; CORES=${4:-2}
B=$QRX_AROS64; A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
RUN=${QRX_EC64_RUN:-$QRX_OPT/engine-build/qrx_ec64_run}
W=$(mktemp -d); SYS=$W/sys; mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/APPS $SYS/L $SYS/Devs/DOSDrivers $SYS/Home
if [ -z "${TREE:-}" ]; then "$OBS_TOOLS/package-appstore.sh" --tree "$W/pkg" >/dev/null; TREE=$W/pkg/$OBS_APP_ID; fi
echo m68k64 > $SYS/AROS.boot
cp $A/C/* $SYS/C/
for l in crt stdlib m locale iffparse uuid z1 gadtools workbench diskfont asl coolimages; do
  [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/
done
cp $A/L/qrxpipe-handler $SYS/L/
printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > $SYS/Devs/DOSDrivers/PIPE
cp -a "$TREE" "$SYS/APPS/$OBS_APP_ID"
[ -n "${HOME_DIR:-}" ] && cp -a "$HOME_DIR/." "$SYS/Home/"
# HOST_DIR: a host directory as HOST: (qrxhostfs-handler), e.g. for recordings to check on the host
HOSTFS=()
if [ -n "${HOST_DIR:-}" ]; then
  cp $A/L/qrxhostfs-handler $SYS/L/
  printf 'Handler = L:qrxhostfs-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\nStartup = "Host"\n' > $SYS/Devs/DOSDrivers/HOST
  HOSTFS=(--hostfs "$HOST_DIR")
fi
cat > $SYS/S/Startup-Sequence <<SEQ
SetClock LOAD
Assign >NIL: L: SYS:L
Assign >NIL: DEVS: SYS:Devs
Assign >NIL: T: SYS:T
Assign >NIL: APPS: SYS:APPS
Mount >NIL: DEVS:DOSDrivers/PIPE
$( [ -n "${HOST_DIR:-}" ] && echo "Mount >NIL: DEVS:DOSDrivers/HOST" )
Stack 4000000
Set HOME /SYS/Home
; mkffsimg.py leaves out dot files: the test configuration (HOME_DIR) is in Home/config
Set XDG_CONFIG_HOME /SYS/Home/config
Set QT_QPA_PLATFORM aros
Set QT_QPA_FONTDIR /APPS/$OBS_APP_ID/share/fonts
$(printf "${QRX_GUI_PRE:-}")
APPS:$OBS_APP_ID/bin/$OBS_APP_ID $ARGS
Echo "PAWCAST-EXIT"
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
"$RUN" ${QRX_RUN_EXTRA:-} "${HOSTFS[@]}" --cores $CORES --ram ${RAM_MB:-2048} --disk $W/t.img --cmdline econsole-startup --seconds $SECS \
  --capture "$OUT.ppm" --audio-wav "$OUT.wav" "$CORE" "$@" > "$OUT.log" 2>&1
rm -rf $W
grep -vE "^module " "$OUT.log" | tail -${TAIL:-25}
