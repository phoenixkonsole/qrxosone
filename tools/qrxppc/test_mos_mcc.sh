#!/usr/bin/env bash
# QRXMorphOS MUI custom classes in QRX OS One 64: boots the 64-bit AROS with
# graphics (qrx_ec64_run, headless), runs the MorphOS program mos-tests/mcc
# (a subclass of Area.mui and a subclass of that, with PPC dispatchers) on
# Zune, clicks into the custom area and on the button that sends the custom
# method, closes the window and checks the console; the screen goes to
# WORK/mcc.ppm.  Needs an AROS 64 with Zune and the STACKED
# patch (tools/armithlon/aros-qrx/build-linux.sh).
#   test_mos_mcc.sh <QRXMorphOS for m68k64> <AROS bin dir> <EC64Input for m68k64> [work dir]
# EC64Input: tools/armithlon/ec64input/EC64Input.c built with the m68k64 clang.
# QRX_EC64_RUN: the engine's qrx_ec64_run (cmake -DQRX_ENABLE_MUSASHI=ON, ninja qrx_ec64_run).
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
for l in crt stdlib m locale iffparse uuid gadtools workbench diskfont asl z1 coolimages \
         muimaster rexxsyslib commodities datatypes icon; do
    [ -f "$A/Libs/$l.library" ] && cp "$A/Libs/$l.library" "$SYS/Libs/"
done
cp "$MOS" "$SYS/C/QRXMorphOS"
cp "$INPUT" "$SYS/C/EC64Input"
[ -f "$A/Libs/muimaster.library" ] || { echo "no Zune (muimaster.library) in $A/Libs" >&2; exit 2; }
cp "$HERE/mos-tests/bin/mcc" "$SYS/MorphOS/"
cat > "$SYS/S/Startup-Sequence" <<EOS
SetClock LOAD
Assign >NIL: T: SYS:T
Run >NIL: C:EC64Input
Wait 2
QRXMorphOS SYS:MorphOS/mcc
EOS
# the window opens at 100,100: the custom area, the button below it (see the
# positions in the log), the close gadget at 106,107; the first click
# activates the window
printf '14 move 200 150\n14.3 click 0\n14.8 click 0\n15.5 move 190 190\n15.8 click 0\n16.5 move 106 107\n16.8 click 0\n' > "$W/events.txt"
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
timeout 400 "$RUN" --cores 2 --ram 512 --hostfs "$SYS" --cmdline econsole-startup --seconds 28 \
    --events "$W/events.txt" --capture-at "16:$W/mcc.ppm" "$CORE" "${mods[@]}" > "$W/mcc.log" 2>&1
fail=0
for p in "PASS MUI_CreateCustomClass (Area.mui and a subclass of it)" \
         "PASS NewObject of the custom classes (OM_NEW in PPC code)" "PASS instance data" \
         "PASS GetAttr of an own attribute (OM_GET through Zune)" "PASS SetAttrs of an own attribute" \
         "PASS own method from PPC code" "PASS subclass of a custom class (DoSuperMethod in PPC code)" \
         "PASS window open" "PASS Setup and Draw in PPC code (_rp, _pens, _mleft...)" "PASS AskMinMax in PPC code" \
         "PASS own method through MUIM_Notify (Zune -> PPC dispatcher)" "PASS MUIM_HandleEvent in PPC code" \
         "PASS Cleanup in PPC code" "PASS MUI_DeleteCustomClass" "mcc: 0 failure(s)"; do
    grep -qF -- "$p" "$W/mcc.log" || { echo "FAIL no '$p' (see $W/mcc.log)" >&2; fail=$((fail + 1)); }
done
[ $fail -eq 0 ] && echo "ok   MorphOS MUI custom classes on Zune: PPC dispatchers for OM_NEW/SET/GET, AskMinMax, Draw, events, sub classes (screen: $W/mcc.ppm)"
echo "$fail failures"
exit $((fail != 0))
