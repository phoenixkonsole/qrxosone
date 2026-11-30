#!/usr/bin/env bash
# Runs an m68k64 program with its window in QRX OS One 64 on the x86-64 EC64 machine and saves
# the screen. The system boots from a host directory (--hostfs, the qrxsys kickstart module), as
# on the Raspberry Pi, so there is no disk image and no 30-character limit on names; APPS: is
# SYS:Apps, as the App Store installs.
#   run-gui.sh PROGRAM SECONDS OUT.ppm [ARGS...]
# PROGRAM is copied to C:T. QRX_APPS: a directory whose contents go into SYS:Apps (default: the
# staging root's APPS, i.e. APPS:gimp). QRX_PRE: shell lines before the program. QRX_CMD: run this
# instead of C:T (e.g. "Execute APPS:gimp/Start"). QRX_CAPTURES: --capture-at list (T:FILE,...).
# QRX_EVENTS: an --events file (keyboard and mouse at set times). QRX_EC64_RUN (the machine),
# QRX_CORES (2), QRX_RAM (2048), QRX_LOG (default OUT.log),
# QRX_KEEP_SYS: keep the system directory there. QRX_HOME: a directory copied into SYS:Home first
# (e.g. Home of a kept system: GIMP's settings and pluginrc from an earlier start).
set -Eeuo pipefail
. "$(dirname "$0")/../env.sh"
PROG=${1:?usage: run-gui.sh PROGRAM SECONDS OUT.ppm [ARGS...]}; SECS=${2:?}; OUT=${3:?}; shift 3
RUN=${QRX_EC64_RUN:-$QRX_OPT/engine-build/qrx_ec64_run}
A="$QRX_AROS64/AROS"; CORE="$QRX_AROS64/gen/rom/boot/core.elf"
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
SYS="$W/sys"; mkdir -p "$SYS"/{C,Libs,S,T,L,Devs/DOSDrivers,Apps,Home}
echo m68k64 > "$SYS/AROS.boot"
cp "$A"/C/* "$SYS/C/"
for l in crt stdlib m locale iffparse uuid gadtools workbench diskfont asl z1 coolimages; do
  [ -f "$A/Libs/$l.library" ] && cp "$A/Libs/$l.library" "$SYS/Libs/"
done
cp "$A/L/qrxpipe-handler" "$SYS/L/"
printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > "$SYS/Devs/DOSDrivers/PIPE"
APPSRC=${QRX_APPS:-$GIMP_DESTDIR/APPS}
cp -a "$APPSRC/." "$SYS/Apps/"
[ -n "${QRX_HOME:-}" ] && cp -a "$QRX_HOME/." "$SYS/Home/"
cp "$PROG" "$SYS/C/T"; chmod +x "$SYS/C/T"
ARGS=""; for a in "$@"; do ARGS="$ARGS \"$a\""; done
cat > "$SYS/S/Startup-Sequence" <<EOS
SetClock LOAD
Assign >NIL: L: SYS:L
Assign >NIL: DEVS: SYS:Devs
Assign >NIL: T: SYS:T
Assign >NIL: APPS: SYS:Apps
Mount >NIL: DEVS:DOSDrivers/PIPE
Set HOME /SYS/Home
Set TMPDIR /T
Stack 4000000
${QRX_PRE:-}
${QRX_CMD:-C:T$ARGS}
Echo "T ended"
EOS
mods=()
for m in Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource boot/native/Devs/timer.device \
         boot/native/Libs/expansion.library Devs/bootloader.resource Libs/dos.library Devs/lddemon.resource \
         L/econsole-handler Devs/FileSystem.resource L/afs-handler L/qrxsys-handler Devs/qrxdisk.device \
         Devs/shell.resource Devs/shellcommands.resource Devs/dosboot.resource \
         Libs/oop.library Devs/Drivers/hiddclass.hidd Devs/Drivers/gfx.hidd Libs/graphics.library \
         Libs/layers.library Libs/keymap.library Devs/Drivers/inputclass.hidd Devs/Drivers/keyboard.hidd \
         Devs/Drivers/mouse.hidd Devs/input.device Devs/keyboard.device Devs/gameport.device \
         Libs/intuition.library Devs/console.device L/con-handler Libs/cybergraphics.library \
         Devs/Drivers/ec64gfx.hidd; do
  [ -f "$A/$m" ] && mods+=("$A/$m")
done
LOG=${QRX_LOG:-${OUT%.ppm}.log}
CAP=(); [ -n "${QRX_CAPTURES:-}" ] && CAP=(--capture-at "$QRX_CAPTURES")
EV=(); [ -n "${QRX_EVENTS:-}" ] && EV=(--events "$QRX_EVENTS")   # keyboard/mouse at set times (qrx_ec64_main.c)
set +e
timeout $((SECS * 4 + 300)) "$RUN" --cores "${QRX_CORES:-2}" --ram "${QRX_RAM:-2048}" --hostfs "$SYS" \
  --cmdline econsole-startup --seconds "$SECS" --capture "$OUT" "${CAP[@]}" "${EV[@]}" "$CORE" "${mods[@]}" > "$LOG" 2>&1
rc=$?
set -e
[ -n "${QRX_KEEP_SYS:-}" ] && { rm -rf "$QRX_KEEP_SYS"; mv "$SYS" "$QRX_KEEP_SYS"; }
echo "exit $rc, log $LOG, screen $OUT"
