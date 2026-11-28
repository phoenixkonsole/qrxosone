#!/usr/bin/env bash
# Runs an m68k64 program with its window in QRX OS One 64 on the x86-64 EC64 machine
# (qrx_ec64_run, framebuffer driver, Intuition), and saves the screen at the end.
#   run-gui.sh PROGRAM SECONDS OUT.ppm [ARGS...]
# The staging root's runtime files ($GIMP_DESTDIR/APPS: fonts, data, ...) are on the disk as
# APPS:. QRX_EC64_RUN: the machine (default /opt/qrx-os-one/engine-build/qrx_ec64_run).
# QRX_CORES (2), QRX_RAM (2048 MB), QRX_LOG (the console output, default OUT.log).
# QRX_PRE: shell lines before the program (e.g. "Set FC_DEBUG 1").
set -Eeuo pipefail
. "$(dirname "$0")/../env.sh"
PROG=${1:?usage: run-gui.sh PROGRAM SECONDS OUT.ppm [ARGS...]}; SECS=${2:?}; OUT=${3:?}; shift 3
RUN=${QRX_EC64_RUN:-$QRX_OPT/engine-build/qrx_ec64_run}
A="$QRX_OPT/native-m68k64/AROS"; CORE="$QRX_OPT/native-m68k64/gen/rom/boot/core.elf"
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
SYS="$W/sys"; mkdir -p "$SYS"/{C,Libs,S,T,L,Devs/DOSDrivers}
echo m68k64 > "$SYS/AROS.boot"
cp "$A"/C/* "$SYS/C/"
for l in crt stdlib m locale iffparse uuid gadtools workbench diskfont asl z1; do
  [ -f "$A/Libs/$l.library" ] && cp "$A/Libs/$l.library" "$SYS/Libs/"
done
if [ -f "$A/L/qrxpipe-handler" ]; then
  cp "$A/L/qrxpipe-handler" "$SYS/L/"
  printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > "$SYS/Devs/DOSDrivers/PIPE"
fi
# the program's runtime: everything of the staging root but headers and static libraries
mkdir -p "$SYS/APPS"
rsync -a --exclude include --exclude '*.a' --exclude '*.la' --exclude pkgconfig --exclude cmake \
      --exclude 'share/man' --exclude 'share/doc' --exclude 'share/gtk-doc' --exclude '*.so' \
      "$GIMP_DESTDIR/APPS/" "$SYS/APPS/"
# AmigaDOS FFS keeps names of at most 30 characters: longer ones stay off the test disk
find "$SYS" -depth -name '*' | while read -r f; do n=$(basename "$f"); [ ${#n} -gt 30 ] && { echo "left out (name > 30): ${f#$SYS/}"; rm -rf "$f"; }; done | sed -n '1,5p' || true
cp "$PROG" "$SYS/C/T"
ARGS=""; for a in "$@"; do ARGS="$ARGS \"$a\""; done
cat > "$SYS/S/Startup-Sequence" <<EOS
SetClock LOAD
Assign >NIL: L: SYS:L
Assign >NIL: DEVS: SYS:Devs
Assign >NIL: T: SYS:T
Assign >NIL: APPS: SYS:APPS
Mount >NIL: DEVS:DOSDrivers/PIPE
Stack 1000000
${QRX_PRE:-}
C:T$ARGS
Echo "T ended"
EOS
MB=$(( $(du -sm "$SYS" | cut -f1) + 64 ))
python3 -I "$QRX_REPO/tools/armithlon/aros-qrx/boot/mkffsimg.py" "$SYS" "$W/disk.img" "$MB" QRXSYS >/dev/null
mods=()
for m in Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource boot/native/Devs/timer.device \
         boot/native/Libs/expansion.library Devs/bootloader.resource Libs/dos.library Devs/lddemon.resource \
         L/econsole-handler Devs/FileSystem.resource L/afs-handler Devs/qrxdisk.device Devs/shell.resource \
         Devs/shellcommands.resource Devs/dosboot.resource \
         Libs/oop.library Devs/Drivers/hiddclass.hidd Devs/Drivers/gfx.hidd Libs/graphics.library \
         Libs/layers.library Libs/keymap.library Devs/Drivers/inputclass.hidd Devs/Drivers/keyboard.hidd \
         Devs/Drivers/mouse.hidd Devs/input.device Devs/keyboard.device Devs/gameport.device \
         Libs/intuition.library Devs/console.device L/con-handler Libs/cybergraphics.library \
         Devs/Drivers/ec64gfx.hidd; do
  [ -f "$A/$m" ] && mods+=("$A/$m")
done
LOG=${QRX_LOG:-${OUT%.ppm}.log}
set +e
timeout $((SECS * 4 + 120)) "$RUN" --cores "${QRX_CORES:-2}" --ram "${QRX_RAM:-2048}" --disk "$W/disk.img" \
  --cmdline econsole-startup --seconds "$SECS" --capture "$OUT" "$CORE" "${mods[@]}" > "$LOG" 2>&1
rc=$?
set -e
echo "exit $rc, log $LOG, screen $OUT"
