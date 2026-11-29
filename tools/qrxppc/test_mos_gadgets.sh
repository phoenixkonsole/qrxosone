#!/usr/bin/env bash
# QRXMorphOS GadTools gadgets in QRX OS One 64: boots the 64-bit AROS with
# graphics (qrx_ec64_run, headless), runs the MorphOS program
# mos-tests/gadgets (button, checkbox, cycle, string, slider, listview),
# clicks the button, the checkbox and the cycle gadget, types into the string
# gadget and closes the window; checks the console, the screen goes to
# WORK/gadgets.ppm.
#   test_mos_gadgets.sh <QRXMorphOS for m68k64> <AROS bin dir> <EC64Input for m68k64> [work dir]
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
MOS="${1:?usage: $0 QRXMorphOS-m68k64 AROS-BIN-DIR EC64Input [WORK]}"
B="$(cd "${2:?AROS bin dir}" && pwd)/native-m68k64"
INPUT="${3:?EC64Input for m68k64}"
W="${4:-$(mktemp -d)}"
RUN="${QRX_EC64_RUN:-qrx_ec64_run}"
A="$B/AROS"; CORE="$B/gen/rom/boot/core.elf"
command -v "$RUN" >/dev/null || { echo "qrx_ec64_run not found: set QRX_EC64_RUN" >&2; exit 2; }
mkdir -p "$W"
SYS="$(mktemp -d "$W/sys.XXXXXX")"
mkdir -p "$SYS"/{C,Libs,S,T,L,MorphOS}
echo m68k64 > "$SYS/AROS.boot"
cp "$A"/C/* "$SYS/C/"
for l in crt stdlib m locale iffparse uuid gadtools workbench diskfont asl z1 coolimages; do
    [ -f "$A/Libs/$l.library" ] && cp "$A/Libs/$l.library" "$SYS/Libs/"
done
cp "$MOS" "$SYS/C/QRXMorphOS"
cp "$INPUT" "$SYS/C/EC64Input"
cp "$HERE/mos-tests/bin/gadgets" "$SYS/MorphOS/"
cat > "$SYS/S/Startup-Sequence" <<EOS
SetClock LOAD
Assign >NIL: T: SYS:T
Run >NIL: C:EC64Input
Wait 2
QRXMorphOS SYS:MorphOS/gadgets
EOS
# the window opens at 60,60 (gadget positions: see the log); the first click
# only activates the window
{
    printf '14 move 150 100\n14.3 click 0\n14.8 click 0\n'
    printf '15.5 move 90 142\n15.8 click 0\n'
    printf '16.5 move 150 182\n16.8 click 0\n'
    printf '17.5 move 150 217\n17.8 click 0\n18.6 text qrx\n19.5 key 0x24\n'
    printf '20.5 move 67 67\n20.8 click 0\n'
} > "$W/events.txt"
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
timeout 400 "$RUN" --cores 2 --ram 512 --hostfs "$SYS" --cmdline econsole-startup --seconds 30 \
    --events "$W/events.txt" --capture-at "19:$W/gadgets.ppm" "$CORE" "${mods[@]}" > "$W/gadgets.log" 2>&1
fail=0
for p in "PASS CreateGadgetA (6 kinds)" "PASS gadget mirrors" "PASS GT_GetGadgetAttrs GTST_String" \
         "PASS StringInfo mirror" "PASS GT_SetGadgetAttrs/GT_GetGadgetAttrs GTSL_Level" \
         "PASS GTLV_Labels reads back the guest list" "PASS button: IDCMP_GADGETUP with the mirror in IAddress" \
         "PASS checkbox toggled" "PASS cycle: next label" "PASS string: typed text" "gadgets: 0 failure(s)"; do
    grep -qF -- "$p" "$W/gadgets.log" || { echo "FAIL no '$p' (see $W/gadgets.log)" >&2; fail=$((fail + 1)); }
done
[ $fail -eq 0 ] && echo "ok   MorphOS GadTools gadgets on the QRX OS One 64 desktop: button, checkbox, cycle, string, slider, listview (screen: $W/gadgets.ppm)"
echo "$fail failures"
exit $((fail != 0))
