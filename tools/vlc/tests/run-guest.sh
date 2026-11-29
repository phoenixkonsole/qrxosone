#!/bin/bash
# Runs qrxvlc in the QRX OS One 64 guest on the x86-64 reference machine (qrxboot, EC64 cores)
# from an FFS disk that holds the program in SYS:VLC and the test media in SYS:Media, and prints
# what the shell showed. The guest has no display here: tests use --vout=vdummy --aout=adummy.
#   run-guest.sh QRXVLC MEDIA-DIR "COMMAND LINE" [seconds] [cores]
# e.g. run-guest.sh qrxvlc media "SYS:VLC/qrxvlc -I dummy --vout=vdummy --aout=adummy --play-and-exit SYS:Media/t264.mp4"
# QRX_AROS64: the AROS 64 tree (native-m68k64, default /opt/qrx-os-one/native-m68k64),
# QRXBOOT: qrxboot (engine build, default /opt/qrx-os-one/engine-build/qrxboot).
B=${QRX_AROS64:-/opt/qrx-os-one/native-m68k64}; A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
QRXBOOT=${QRXBOOT:-/opt/qrx-os-one/engine-build/qrxboot}
REPO=$(cd "$(dirname "$0")/../../.." && pwd)
BOOT=$REPO/tools/armithlon/aros-qrx/boot
export PATH="${QRX_AROS64_TOOLS:-$B/../linux-x86_64/tools}:$PATH"
W=$(mktemp -d); SYS=$W/sys; mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/VLC $SYS/Media; echo m68k64 > $SYS/AROS.boot
for l in crt stdlib m locale iffparse uuid z1; do [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/; done
cp $A/C/* $SYS/C/
mkdir -p $SYS/L $SYS/Devs/DOSDrivers
[ -f $A/L/qrxpipe-handler ] && cp $A/L/qrxpipe-handler $SYS/L/ && printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > $SYS/Devs/DOSDrivers/PIPE
cp "$1" $SYS/VLC/qrxvlc; chmod +x $SYS/VLC/qrxvlc
cp "$2"/* $SYS/Media/
printf 'SetClock LOAD\n' > $SYS/S/Startup-Sequence
PRE='Assign L: SYS:L\nAssign DEVS: SYS:Devs\nAssign T: SYS:T\nMount DEVS:DOSDrivers/PIPE\nStack 1000000\n'
python3 -I $BOOT/mkffsimg.py $SYS $W/t.img 128 QRXSYS >/dev/null
QRXBOOT_DISK=$W/t.img QRXBOOT_CMDLINE=econsole-startup QRXBOOT_INPUT="${PRE}$3\nshutdown\n" \
  $QRXBOOT $CORE ${4:-120} ${5:-2} 1024 \
  $A/Libs/utility.library $A/Libs/aros.library $A/boot/native/Devs/battclock.resource $A/boot/native/Devs/timer.device \
  $A/boot/native/Libs/expansion.library $A/Devs/bootloader.resource $A/Libs/dos.library $A/Devs/lddemon.resource \
  $A/L/econsole-handler $A/Devs/FileSystem.resource $A/L/afs-handler $A/Devs/qrxdisk.device $A/Devs/shell.resource \
  $A/Devs/shellcommands.resource $A/Devs/dosboot.resource > $W/out.txt 2>&1
sed -n '/1> Stack 1000000/,/shutdown/p' $W/out.txt | sed '1d'
grep -E "Software Failure|Alert|Guru" $W/out.txt | head -3
[ -n "${KEEP:-}" ] && cp $W/out.txt "$KEEP"
rm -rf $W
