#!/bin/bash
# Runs Aura's programs in QRX OS One 64 on the EC64 machine (qrx_ec64_run, no host window), booted
# from a host directory (hostfs, kickstart module qrxsys): SYS:Aura holds the programs of
# $LLAMA_OUT and the model, SYS:T the answers. Prints what the console showed.
#   run-guest.sh MODEL.gguf SECONDS "COMMAND" [cores] [ram MB]
# e.g. run-guest.sh SmolLM2-135M-Instruct-Q8_0.gguf 1800 \
#        "SYS:Aura/aura-llm -m SYS:Aura/Models/SmolLM2-135M-Instruct-Q8_0.gguf -n 16 --temp 0 -p Hello"
# QRX_GUI=1: with the screen (graphics, Intuition, cybergraphics) and the framebuffer at the end as
# $OUT.ppm (OUT=prefix, default /tmp/aura-gui). GGML_QRX_DOOR=0 in COMMAND's environment: see README.
set -u
. "$(dirname "$0")/../env.sh"
MODEL=$1; SECS=$2; CMD=$3; CORES=${4:-2}; RAM=${5:-2048}
A=$QRX_AROS64/AROS; CORE=$QRX_AROS64/gen/rom/boot/core.elf
RUN=${QRX_EC64_RUN:-$QRX_OPT/engine-build/qrx_ec64_run}
OUT=${OUT:-/tmp/aura-gui}
W=$(mktemp -d); SYS=$W/sys
mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/L $SYS/Devs/DOSDrivers $SYS/Aura/Models
echo m68k64 > $SYS/AROS.boot
cp $A/C/* $SYS/C/
for l in crt stdlib m locale iffparse uuid z1 gadtools workbench diskfont asl coolimages; do
  [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/
done
[ -f $A/L/qrxpipe-handler ] && cp $A/L/qrxpipe-handler $SYS/L/ &&
  printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > $SYS/Devs/DOSDrivers/PIPE
cp "$LLAMA_OUT"/* $SYS/Aura/ 2>/dev/null
# EXTRA_C: a directory of more programs for C: (e.g. QRXDesktop for a test with the desktop)
[ -n "${EXTRA_C:-}" ] && cp "$EXTRA_C"/* $SYS/C/
[ -n "$MODEL" ] && ln "$MODEL" $SYS/Aura/Models/ 2>/dev/null || { [ -n "$MODEL" ] && cp "$MODEL" $SYS/Aura/Models/; }
[ -n "${AURA_PREFS:-}" ] && cp "$AURA_PREFS" $SYS/Aura/Aura.prefs
cat > $SYS/S/Startup-Sequence <<SEQ
SetClock LOAD
Assign >NIL: L: SYS:L
Assign >NIL: DEVS: SYS:Devs
Assign >NIL: T: SYS:T
If EXISTS DEVS:DOSDrivers/PIPE
  Mount >NIL: DEVS:DOSDrivers/PIPE
EndIf
Assign >NIL: QRX: SYS:
Stack 1000000
Echo "AURA-TEST-START"
$CMD
Echo "AURA-TEST-END"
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
for m in $MODS; do set -- "$@" "$A/$m"; done
# AURA_HOST=1: the host's control service (door service 11) as on the Raspberry Pi image: netctl and
# Aura's host script, the catalog of this tree, downloads into this system's SYS:Aura/Models
# (QRX_AURA_MIRROR=URL takes the files from a mirror)
if [ "${AURA_HOST:-0}" = 1 ]; then
  mkdir -p $W/host/aura
  cp "$QRX_REPO/tools/armithlon/pi/image/rootfs/qrx/netctl" $W/host/netctl
  cp "$LLAMA_TOOLS/host/aura-models" $W/host/aura/models
  chmod +x $W/host/netctl $W/host/aura/models
  export QRX_NETCTL=$W/host/netctl QRX_AURA_CATALOG=$LLAMA_TOOLS/aura/models.tsv QRX_AURA_MODELS=$SYS/Aura/Models
fi
CAP=(); [ "${QRX_GUI:-0}" = 1 ] && CAP=(--capture "$OUT.ppm")
# PROFILE=file: the engine's profile (tools/armithlon/ec64prof.py FILE LOG --program aura-llm);
# the log goes to $PROFILE.log, and aura-llm prints its load base (QRX_PROFILE_ANCHOR)
[ -n "${PROFILE:-}" ] && CAP+=(--profile "$PROFILE") && KEEP=$PROFILE.log
"$RUN" --cores $CORES --ram $RAM --hostfs $SYS --cmdline econsole-startup --seconds $SECS "${CAP[@]}" "$CORE" "$@" > $W/out.txt 2>&1
sed -n '/AURA-TEST-START/,/AURA-TEST-END/p' $W/out.txt
grep -E "Software Failure|Alert|Guru|fault" $W/out.txt | head -5
for f in $SYS/T/*; do [ -f "$f" ] && { echo "== SYS:T/$(basename "$f")"; cat "$f"; }; done
[ -n "${KEEP:-}" ] && cp $W/out.txt "$KEEP"
rm -rf $W
