#!/bin/bash
# Runs a command in the QRX OS One 64 guest (qrxboot, EC64 cores, no display) with the PawCAD tree
# as SYS:APPS/pawcad (APPS: assigned, so the Unix path /APPS/pawcad works) and prints what the shell
# showed. For the programs without a window: python3.13, FreeCADCmd. After tools/vlc/tests/run-guest.sh.
#   run-guest.sh "COMMAND LINE" [seconds] [cores]
# e.g. run-guest.sh "APPS:pawcad/bin/python3.13 -c \"print(2**100)\""
# TREE: the app's tree (default: the staging root of tools/freecad/env.sh); QRX_AROS64 and QRXBOOT
# as in tools/vlc/tests/run-guest.sh; DISK_MB: the disk's size (default 512); KEEP=FILE keeps the log.
. "$(dirname "$0")/../env.sh"
TREE=${TREE:-$FC_STAGE}
B=$QRX_AROS64; A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
QRXBOOT=${QRXBOOT:-$QRX_OPT/engine-build/qrxboot}
BOOT=$QRX_REPO/tools/armithlon/aros-qrx/boot
W=$(mktemp -d); SYS=$W/sys; mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/APPS $SYS/L $SYS/Devs/DOSDrivers $SYS/Home
echo m68k64 > $SYS/AROS.boot
for l in crt stdlib m locale iffparse uuid z1; do [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/; done
cp $A/C/* $SYS/C/
[ -f $A/L/qrxpipe-handler ] && cp $A/L/qrxpipe-handler $SYS/L/ && printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > $SYS/Devs/DOSDrivers/PIPE
# the tree without what only building needs
rsync -a --exclude include --exclude '*.a' --exclude cmake --exclude pkgconfig --exclude 'lib/python3.13/test' \
  --exclude 'lib/python3.13/config-3.13*' --exclude 'mkspecs' --exclude 'share/doc' "$TREE/" "$SYS/APPS/$FC_APP_ID/"
printf 'SetClock LOAD\n' > $SYS/S/Startup-Sequence
PRE="Assign L: SYS:L\nAssign DEVS: SYS:Devs\nAssign T: SYS:T\nAssign APPS: SYS:APPS\nMount DEVS:DOSDrivers/PIPE\nStack 16000000\nSet HOME /SYS/Home\nSet PYTHONHOME /APPS/$FC_APP_ID\nSet FREECAD_EXE /APPS/$FC_APP_ID/bin/FreeCAD\n"
python3 -I $BOOT/mkffsimg.py $SYS $W/t.img ${DISK_MB:-512} QRXSYS >/dev/null
QRXBOOT_DISK=$W/t.img QRXBOOT_CMDLINE=econsole-startup QRXBOOT_INPUT="${PRE}$1\necho TEST-END\nshutdown\n" \
  $QRXBOOT $CORE ${2:-300} ${3:-2} ${RAM_MB:-2048} \
  $A/Libs/utility.library $A/Libs/aros.library $A/boot/native/Devs/battclock.resource $A/boot/native/Devs/timer.device \
  $A/boot/native/Libs/expansion.library $A/Devs/bootloader.resource $A/Libs/dos.library $A/Devs/lddemon.resource \
  $A/L/econsole-handler $A/Devs/FileSystem.resource $A/L/afs-handler $A/Devs/qrxdisk.device $A/Devs/shell.resource \
  $A/Devs/shellcommands.resource $A/Devs/dosboot.resource > $W/out.txt 2>&1
sed -n '/1> Stack 16000000/,/TEST-END/p' $W/out.txt | sed '1,/Set FREECAD_EXE/d'
grep -E "Software Failure|Alert|Guru|double fault" $W/out.txt | head -3
[ -n "${KEEP:-}" ] && cp $W/out.txt "$KEEP"
rm -rf $W
