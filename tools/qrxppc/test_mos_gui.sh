#!/usr/bin/env bash
# QRXMorphOS windows in QRX OS One 64: boots the 64-bit AROS with graphics
# (qrx_ec64_run, headless, booting from a host directory), runs the MorphOS
# program mos-tests/gui, types "qrx", clicks into its window, picks About,
# Toggle and Quit from its GadTools menu, and checks the console; the screen
# goes to WORK/gui.ppm.
#   test_mos_gui.sh <QRXMorphOS for m68k64> <AROS bin dir> <EC64Input for m68k64> [work dir]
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
for l in crt stdlib m locale iffparse uuid gadtools workbench diskfont asl z1 coolimages; do
    [ -f "$A/Libs/$l.library" ] && cp "$A/Libs/$l.library" "$SYS/Libs/"
done
cp "$MOS" "$SYS/C/QRXMorphOS"
cp "$INPUT" "$SYS/C/EC64Input"
cp "$HERE/mos-tests/bin/gui" "$SYS/MorphOS/"
cat > "$SYS/S/Startup-Sequence" <<EOS
SetClock LOAD
Assign >NIL: T: SYS:T
Run >NIL: C:EC64Input
Wait 2
QRXMorphOS SYS:MorphOS/gui
EOS
# right button held over the window, menu "Project" in the screen bar, items
# About, Toggle and Quit 10 pixels apart
{
    printf '14 text qrx\n15 move 250 200\n15.3 click 0\n'
    t=16
    for y in 22 32 42; do
        printf '%s move 250 200\n%s.2 down 1\n%s.5 move 25 6\n%s.9 move 30 %s\n' $t $t $t $t $y
        printf '%s.2 move 32 %s\n%s.6 up 1\n' $((t + 1)) $((y + 1)) $((t + 1))
        t=$((t + 3))
    done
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
timeout 400 "$RUN" --cores 2 --ram 512 --hostfs "$SYS" --cmdline econsole-startup --seconds 28 \
    --events "$W/events.txt" --capture-at "13:$W/gui.ppm" "$CORE" "${mods[@]}" > "$W/gui.log" 2>&1
fail=0
for p in "PASS OpenWindowTagList" "PASS ReadRGBPixel after FillPixelArray" \
         "PASS ReadRGBPixel after WritePixelArray" "PASS RectFill with pen 1" 'typed "qrx", 1 click(s)' \
         "PASS GadTools menus" "PASS IDCMP_VANILLAKEY" "PASS IDCMP_MOUSEBUTTONS" \
         "PASS IDCMP_MENUPICK (About, Toggle checked, Quit)" "gui: 0 failure(s)"; do
    grep -qF -- "$p" "$W/gui.log" || { echo "FAIL no '$p' (see $W/gui.log)" >&2; fail=$((fail + 1)); }
done
[ $fail -eq 0 ] && echo "ok   MorphOS window on the QRX OS One 64 desktop: drawing, keys, mouse, GadTools menu (screen: $W/gui.ppm)"
echo "$fail failures"
exit $((fail != 0))
