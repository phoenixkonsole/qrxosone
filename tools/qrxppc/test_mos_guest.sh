#!/bin/bash
# QRXMorphOS in QRX OS One 64: boots the 64-bit AROS on the 68100EC64 (qrx_ec64_run,
# headless, with the board's audio for ahi.device) from an FFS disk with QRXMorphOS in C: and the MorphOS test
# programs in SYS:MorphOS, and checks the console.
#   test_mos_guest.sh <QRXMorphOS for m68k64 (build64.sh)> <AROS bin dir> [work dir]
# The AROS bin dir holds native-m68k64 (prebuilt-toolchains: aros64-*.tar.xz).
# QRX_EC64_RUN: the engine's qrx_ec64_run (cmake -DQRX_ENABLE_MUSASHI=ON, ninja qrx_ec64_run).
# (qrxboot has no board audio: apitest's ahi.device test waited for ever there.)
# Checks: the test programs on two cores, then four MorphOS programs at the
# same time next to the native shell on four cores (QRX_EC64_SMP_SPREAD=1).
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
MOS="${1:?usage: $0 QRXMorphOS-m68k64 AROS-BIN-DIR [WORK]}"
B="$(cd "${2:?AROS bin dir}" && pwd)/native-m68k64"
W="${3:-$(mktemp -d)}"
RUN="${QRX_EC64_RUN:-qrx_ec64_run}"
A="$B/AROS"; CORE="$B/gen/rom/boot/core.elf"
command -v "$RUN" >/dev/null || { echo "qrx_ec64_run not found: set QRX_EC64_RUN" >&2; exit 2; }
[ -f "$CORE" ] || { echo "no $CORE" >&2; exit 2; }
mkdir -p "$W"
fail=0
check() {   # name, log, pattern...
    local name="$1" log="$2"; shift 2
    for p in "$@"; do
        if ! grep -qF -- "$p" "$log"; then echo "FAIL $name: no '$p' (see $log)" >&2; fail=$((fail + 1)); return; fi
    done
    echo "ok   $name"
}
SYS="$(mktemp -d "$W/sys.XXXXXX")"
mkdir -p "$SYS/C" "$SYS/Libs" "$SYS/S" "$SYS/T" "$SYS/MorphOS"
echo m68k64 > "$SYS/AROS.boot"
cp "$A/Libs/crt.library" "$A/Libs/stdlib.library" "$A/Libs/m.library" "$A/Libs/locale.library" \
   "$A/Libs/iffparse.library" "$A/Libs/uuid.library" "$A/Libs/keymap.library" "$SYS/Libs/"
cp "$A"/C/* "$SYS/C/"
cp "$MOS" "$SYS/C/QRXMorphOS"
WBOPEN="$(dirname "$MOS")/WBOpen"   # build64.sh: a Workbench start without Wanderer
[ -f "$WBOPEN" ] && cp "$WBOPEN" "$SYS/C/WBOpen" && \
    cp "$A/Libs/workbench.library" "$A/Libs/icon.library" "$A/Libs/gadtools.library" "$SYS/Libs/" 2>/dev/null
# (gadtools: con-handler builds the menu of its window with it and calls it without checking)
# a tool icon (WBTOOL, classic DiskObject with one 16x8 image): without one the Workbench
# starts a program as a CLI program, as on AmigaOS
python3 -I - "$SYS/MorphOS/wbstart.info" <<'PYEOF'
import struct, sys
gadget = struct.pack(">IhhhhHHHIIIIIHI", 0, 0, 0, 16, 8, 4, 3, 1, 1, 0, 0, 0, 0, 0, 0)
head = struct.pack(">HH", 0xE310, 1) + gadget + struct.pack(">BBIIiiIII", 3, 0, 0, 0,
                   -0x80000000, -0x80000000, 0, 0, 65536)
image = struct.pack(">hhhhhIBBI", 0, 0, 16, 8, 1, 1, 1, 0, 0) + bytes([0xFF, 0xFF] * 8)
open(sys.argv[1], "wb").write(head + image)
PYEOF
cp "$HERE"/mos-tests/bin/* "$SYS/MorphOS/"
printf 'SetClock LOAD\nAssign >NIL: T: SYS:T\nEcho "Startup-Sequence done"\n' > "$SYS/S/Startup-Sequence"
python3 -I "$REPO/tools/armithlon/aros-qrx/boot/mkffsimg.py" "$SYS" "$W/disk.img" 32 QRXSYS > /dev/null || exit 2
boot() {   # cores, input
    timeout 400 "$RUN" --cores "$1" --ram 512 --disk "$W/disk.img" --cmdline econsole-startup \
        --input "$2" --seconds 300 "$CORE" "$A/Libs/utility.library" "$A/Libs/aros.library" \
        "$A/boot/native/Devs/battclock.resource" "$A/boot/native/Devs/timer.device" \
        "$A/boot/native/Libs/expansion.library" "$A/Devs/bootloader.resource" "$A/Libs/dos.library" \
        "$A/Devs/lddemon.resource" "$A/L/econsole-handler" "$A/Devs/FileSystem.resource" \
        "$A/L/afs-handler" "$A/Devs/qrxdisk.device" "$A/Devs/shell.resource" \
        "$A/Devs/shellcommands.resource" "$A/Devs/dosboot.resource" ${GUI_MODULES:-}
}
# for workbench.library: graphics, Intuition and the board's framebuffer
GUI=""
for m in Libs/oop.library Devs/Drivers/hiddclass.hidd Devs/Drivers/gfx.hidd Libs/graphics.library \
         Libs/layers.library Libs/keymap.library Devs/Drivers/inputclass.hidd Devs/Drivers/keyboard.hidd \
         Devs/Drivers/mouse.hidd Devs/input.device Devs/keyboard.device Devs/gameport.device \
         Libs/intuition.library Devs/console.device L/con-handler Libs/cybergraphics.library \
         Devs/Drivers/ec64gfx.hidd; do
    [ -f "$A/$m" ] && GUI="$GUI $A/$m"
done
mapfile -t expect < "$HERE/mos-tests/compute.expected"
boot 2 'cd SYS:MorphOS\nQRXMorphOS hello eins "zwei drei"\nQRXMorphOS apitest\nQRXMorphOS args report.txt COUNT=5 VERBOSE a b\nQRXMorphOS args\nQRXMorphOS compute\nQRXMorphOS threads\nQRXMorphOS libtest\nshutdown\n' \
    > "$W/guest.txt" 2>&1
check "hello, two EC64 cores" "$W/guest.txt" "Hello from MorphOS PPC code on QRX!" 'eins "zwei drei"'
check "apitest in the guest" "$W/guest.txt" "apitest: 0 failure(s)"
check "native MorphOS PPC library in the guest" "$W/guest.txt" "libtest: 0 failure(s)"
check "ReadArgs in the guest" "$W/guest.txt" "FILE=report.txt" "COUNT=5" "VERBOSE=yes" "REST=b" \
    "args: required argument missing"
check "CPU differential in the guest" "$W/guest.txt" "${expect[@]}"
check "multitasking in the guest" "$W/guest.txt" "counter 800 (expected 800), most holders at once 1, overlap yes" \
    "threads: 0 failure(s)"
check "power off" "$W/guest.txt" "power off"
QRX_EC64_SMP_SPREAD=1 boot 4 'cd SYS:MorphOS\nRun QRXMorphOS compute\nRun QRXMorphOS apitest\nRun QRXMorphOS args parallel.txt VERBOSE\nRun QRXMorphOS threads\nEcho "native shell keeps working"\nWait 8\nshutdown\n' \
    > "$W/smp.txt" 2>&1
check "four MorphOS programs side by side, four cores" "$W/smp.txt" "native shell keeps working" \
    "apitest: 0 failure(s)" "FILE=parallel.txt" "threads: 0 failure(s)" "${expect[@]}" "power off"
# without the QRXMorphOS prefix: dos.library's LoadSeg() gives a MorphOS ELF as C:QRXMorphOS
# (aros-qrx foreign-program patch), which finds the program from its command name and PROGDIR:
boot 1 'cd SYS:MorphOS\nhello direct "ohne Praefix"\ncd SYS:\nMorphOS/args direct.txt COUNT=7\nPath SYS:MorphOS ADD\ncd RAM:\nlibtest\nshutdown\n' \
    > "$W/direct.txt" 2>&1
check "MorphOS programs started by name (no QRXMorphOS prefix)" "$W/direct.txt" \
    "Hello from MorphOS PPC code on QRX!" 'direct "ohne Praefix"' "FILE=direct.txt" "COUNT=7" \
    "libtest: 0 failure(s)" "power off"
if [ -f "$SYS/C/WBOpen" ]; then
    GUI_MODULES="$GUI" boot 1 'WBOpen SYS:MorphOS/wbstart\nWait 30\nType T:wbstart.log\nType T:wbstart.done\nshutdown\n' \
        > "$W/wb.txt" 2>&1
    # wbstart.done: its console output (a CON: window, as the Workbench gives) came back
    check "MorphOS program started from the Workbench (WBStartup, no prefix)" "$W/wb.txt" \
        "WBOpen SYS:MorphOS/wbstart: started" "wbstart: from the Workbench, wbstart in " \
        "wbstart: console output done" "power off"
fi
echo "$fail failures"
exit $((fail != 0))
