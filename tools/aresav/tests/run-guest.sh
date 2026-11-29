#!/bin/bash
# Runs ARES AV in QRX OS One 64 on the EC64 machine (qrx_ec64_run, no host window unless QRX_GUI=1),
# booted from a host directory (hostfs): SYS:ARES holds $ARES_OUT, SYS:Test the test files of
# make-testfiles.sh, SYS:ARES/Signatures the test signatures of this folder (EICAR) or, with
# SIGS=dir, the .cvd files from there. Prints what the console showed between the markers.
#   run-guest.sh SECONDS "COMMAND" [cores] [ram MB]
# e.g. run-guest.sh 600 "SYS:ARES/ARESAV SCAN SYS:Test"
# QRX_GUI=1: with the screen; the framebuffer at the end goes to $OUT.ppm (OUT, default /tmp/ares-gui).
# PROFILE=file: see below. QRX_EC64_SMP_SPREAD=1 (environment of the engine): AROS spreads the scanner threads over the cores.
set -u
. "$(dirname "$0")/../env.sh"
SECS=$1; CMD=$2; CORES=${3:-2}; RAM=${4:-2048}
A=$QRX_AROS64/AROS; CORE=$QRX_AROS64/gen/rom/boot/core.elf
RUN=${QRX_EC64_RUN:-$QRX_OPT/engine-build/qrx_ec64_run}
OUT=${OUT:-/tmp/ares-gui}
W=$(mktemp -d); SYS=$W/sys
mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/L $SYS/Devs/DOSDrivers $SYS/ARES $SYS/Test $SYS/Fonts
echo m68k64 > $SYS/AROS.boot
cp $A/C/* $SYS/C/
for l in crt stdlib m locale iffparse uuid z1 gadtools workbench diskfont asl coolimages; do
  [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/
done
[ -d $A/Fonts ] && cp -r $A/Fonts/. $SYS/Fonts/
[ -f $A/L/qrxpipe-handler ] && cp $A/L/qrxpipe-handler $SYS/L/ &&
  printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > $SYS/Devs/DOSDrivers/PIPE
cp -r "$ARES_OUT"/. $SYS/ARES/
if [ -n "${SIGS:-}" ]; then cp "$SIGS"/*.c[vl]d $SYS/ARES/Signatures/
else cp "$ARES_TOOLS"/tests/ares-test.* "$ARES_TOOLS"/tests/ares-test-rar.* $SYS/ARES/Signatures/; fi
AROS_TREE=$A "$ARES_TOOLS"/tests/make-testfiles.sh $SYS/Test
[ -n "${EXTRA_C:-}" ] && cp "$EXTRA_C"/* $SYS/C/
cat > $SYS/S/Startup-Sequence <<SEQ
SetClock LOAD
Assign >NIL: L: SYS:L
Assign >NIL: DEVS: SYS:Devs
Assign >NIL: T: SYS:T
Assign >NIL: FONTS: SYS:Fonts
If EXISTS DEVS:DOSDrivers/PIPE
  Mount >NIL: DEVS:DOSDrivers/PIPE
EndIf
Assign >NIL: QRX: SYS:
Stack 1000000
; ARESAV returns 10 for a find: the script must go on
FailAt 21
Echo "ARES-TEST-START"
$CMD
Echo "ARES-TEST-END"
Shutdown
SEQ
set --
MODS="Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource boot/native/Devs/timer.device
  boot/native/Libs/expansion.library Devs/bootloader.resource Libs/dos.library Devs/lddemon.resource L/econsole-handler
  Devs/FileSystem.resource L/afs-handler L/qrxsys-handler Devs/qrxdisk.device Devs/shell.resource Devs/shellcommands.resource
  Devs/dosboot.resource"
[ "${QRX_GUI:-0}" = 1 ] && MODS="$MODS Libs/oop.library Devs/Drivers/hiddclass.hidd Devs/Drivers/gfx.hidd Libs/graphics.library
  Libs/layers.library Libs/keymap.library Devs/Drivers/inputclass.hidd Devs/Drivers/keyboard.hidd Devs/Drivers/mouse.hidd
  Devs/input.device Devs/keyboard.device Devs/gameport.device Libs/intuition.library Devs/console.device L/con-handler
  Libs/cybergraphics.library Devs/Drivers/ec64gfx.hidd"
for m in $MODS; do [ -f "$A/$m" ] && set -- "$@" "$A/$m"; done
CAP=(); [ "${QRX_GUI:-0}" = 1 ] && CAP=(--capture "$OUT.ppm")
# PROFILE=file: the engine's profile (tools/armithlon/ec64prof.py FILE FILE.log --program ARESAV with
# debug info: $ARES_WORK/build/ares/ARESAV); set QRX_PROFILE_ANCHOR in COMMAND for the load base
[ -n "${PROFILE:-}" ] && CAP+=(--profile "$PROFILE") && KEEP=$PROFILE.log
"$RUN" --cores $CORES --ram $RAM --hostfs $SYS --cmdline econsole-startup --seconds $SECS "${CAP[@]}" "$CORE" "$@" > $W/out.txt 2>&1
sed -n '/ARES-TEST-START/,/ARES-TEST-END/p' $W/out.txt
grep -E "Software Failure|Alert|Guru|fault" $W/out.txt | head -5
[ -f $SYS/ARES/ARES.log ] && { echo "== SYS:ARES/ARES.log"; cat $SYS/ARES/ARES.log; }
ls $SYS/ARES/Quarantine 2>/dev/null | sed 's/^/quarantine: /'
[ -n "${KEEP:-}" ] && cp $W/out.txt "$KEEP"
rm -rf $W
