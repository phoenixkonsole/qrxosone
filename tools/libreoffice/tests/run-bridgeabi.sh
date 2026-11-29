#!/usr/bin/env bash
# Builds tests/bridgeabi.cpp with the bridge's call.s and flush.c (from the patched tree $LO_SRC)
# and runs it in the QRX OS One 64 guest on the EC64 reference machine (qrxboot, two cores), the
# same way tools/armithlon/aros-qrx/boot/run-tests.sh runs its C++ probe.
#   QRXBOOT=<engine build>/qrxboot run-bridgeabi.sh [work dir]
set -Eeuo pipefail
. "$(dirname "$0")/../env.sh"
HERE="$(cd "$(dirname "$0")" && pwd)"
W="${1:-$(mktemp -d)}"; mkdir -p "$W"
B="$QRX_OPT/native-m68k64"; A="$B/AROS"; CORE="$B/gen/rom/boot/core.elf"
QRXBOOT="${QRXBOOT:?set QRXBOOT to the qrxboot of the engine build}"
BR="$LO_SRC/bridges/source/cpp_uno/gcc3_aros_m68k64"
export PATH="$GIMP_TOOLS/cross:$QRX_OPT/linux-x86_64/tools:$PATH"
m68k64-aros-cc -c -x assembler-with-cpp "$BR/call.s" -o "$W/call.o"
m68k64-aros-cc -O2 -c "$BR/flush.c" -o "$W/flush.o"
m68k64-aros-c++ -std=c++20 -O2 -c "$HERE/bridgeabi.cpp" -o "$W/bridgeabi.o"
SYS="$W/sys"; rm -rf "$SYS"; mkdir -p "$SYS/C" "$SYS/Libs" "$SYS/S" "$SYS/T"
m68k64-aros-c++ "$W/bridgeabi.o" "$W/call.o" "$W/flush.o" -o "$SYS/C/BridgeABI"
echo m68k64 > "$SYS/AROS.boot"
cp "$A/Libs/crt.library" "$A/Libs/stdlib.library" "$A/Libs/m.library" "$A/Libs/locale.library" \
   "$A/Libs/iffparse.library" "$A/Libs/uuid.library" "$SYS/Libs/"
cp "$A"/C/* "$SYS/C/"
printf 'SetClock LOAD\nEcho "Startup-Sequence done"\n' > "$SYS/S/Startup-Sequence"
python3 -I "$QRX_REPO/tools/armithlon/aros-qrx/boot/mkffsimg.py" "$SYS" "$W/bridgeabi.img" 32 QRXSYS >/dev/null
QRXBOOT_DISK="$W/bridgeabi.img" QRXBOOT_CMDLINE="econsole-startup" QRXBOOT_INPUT='C:BridgeABI\nshutdown\n' \
  "$QRXBOOT" "$CORE" 120 2 512 "$A/Libs/utility.library" "$A/Libs/aros.library" "$A/boot/native/Devs/battclock.resource" \
  "$A/boot/native/Devs/timer.device" "$A/boot/native/Libs/expansion.library" "$A/Devs/bootloader.resource" \
  "$A/Libs/dos.library" "$A/Devs/lddemon.resource" "$A/L/econsole-handler" "$A/Devs/FileSystem.resource" \
  "$A/L/afs-handler" "$A/Devs/qrxdisk.device" "$A/Devs/shell.resource" "$A/Devs/shellcommands.resource" \
  "$A/Devs/dosboot.resource" > "$W/guest.txt" 2>&1 || true
grep -E "FAIL|done|PASS" "$W/guest.txt" || tail -20 "$W/guest.txt"
grep -q "PASS: m68k64 bridge ABI" "$W/guest.txt"
