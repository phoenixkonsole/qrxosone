#!/bin/bash
# Runs qd3d_test (m68k64) in QRX OS One 64 on the EC64 engine without a window: AROS 64 booted from a
# host directory (hostfs), the GL 3.3 door of the engine draws (on Linux: EGL surfaceless, Mesa).
# The picture comes back as SYS:T/qd3d.ppm, copied to OUT (default ./qd3d-guest.ppm).
#   run-guest.sh QD3D_TEST [OUT] [SECONDS]
# QRX_EC64_RUN: the engine (default /opt/qrx-build/engine/qrx_ec64_run)
# QRX_AROS64:   the AROS 64 build (default /opt/qrx-os-one/native-m68k64)
set -u
PROG=${1:?usage: run-guest.sh QD3D_TEST [OUT] [SECONDS]}
OUT=${2:-qd3d-guest.ppm}
SECS=${3:-300}
RUN=${QRX_EC64_RUN:-/opt/qrx-build/engine/qrx_ec64_run}
B=${QRX_AROS64:-/opt/qrx-os-one/native-m68k64}
A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
W=$(mktemp -d); SYS=$W/sys
mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/L $SYS/QD3D
echo m68k64 > $SYS/AROS.boot
cp $A/C/* $SYS/C/
for l in crt stdlib m locale iffparse uuid z1; do
  [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/
done
cp "$PROG" $SYS/QD3D/qd3d_test
cat > $SYS/S/Startup-Sequence <<SEQ
SetClock LOAD
Assign >NIL: T: SYS:T
Stack 1000000
Echo "QD3D-TEST-START"
SYS:QD3D/qd3d_test SYS:T/qd3d.ppm
Echo "QD3D-TEST-END"
Shutdown
SEQ
set --
for m in Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource boot/native/Devs/timer.device \
  boot/native/Libs/expansion.library Devs/bootloader.resource Libs/dos.library Devs/lddemon.resource L/econsole-handler \
  Devs/FileSystem.resource L/afs-handler L/qrxsys-handler Devs/qrxdisk.device Devs/shell.resource \
  Devs/shellcommands.resource Devs/dosboot.resource; do
  set -- "$@" "$A/$m"
done
"$RUN" --cores 1 --ram 1024 --hostfs $SYS --cmdline econsole-startup --seconds $SECS "$CORE" "$@" > $W/out.txt 2>&1
sed -n '/QD3D-TEST-START/,/QD3D-TEST-END/p' $W/out.txt
grep -E "Software Failure|Alert|Guru|fault|QRX-GL" $W/out.txt | head -10
rc=1
if [ -f $SYS/T/qd3d.ppm ]; then cp $SYS/T/qd3d.ppm "$OUT" && echo "picture: $OUT"; fi
grep -q "^PASS" $W/out.txt && rc=0
[ -n "${KEEP:-}" ] && cp $W/out.txt "$KEEP"
rm -rf $W
exit $rc
