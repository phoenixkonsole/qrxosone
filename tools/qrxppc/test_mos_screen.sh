#!/usr/bin/env bash
# QRXMorphOS screens, bitmaps and fonts in QRX OS One 64: boots the 64-bit
# AROS with graphics (qrx_ec64_run, headless), runs the MorphOS program
# mos-tests/screen (own screen with a window, AllocBitMap and own RastPorts,
# blits, a planar bitmap of its own, palette, LockBitMapTagList, diskfont)
# and checks the console; the screen goes to WORK/screen.ppm.
#   test_mos_screen.sh <QRXMorphOS for m68k64> <AROS bin dir> <EC64Input for m68k64> [work dir]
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
cp "$HERE/mos-tests/bin/screen" "$SYS/MorphOS/"
cat > "$SYS/S/Startup-Sequence" <<EOS
SetClock LOAD
Assign >NIL: T: SYS:T
Run >NIL: C:EC64Input
Wait 2
QRXMorphOS SYS:MorphOS/screen
EOS
# no input needed
: > "$W/events.txt"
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
timeout 400 "$RUN" --cores 2 --ram 512 --hostfs "$SYS" --cmdline econsole-startup --seconds 18 \
    --events "$W/events.txt" --capture-at "9:$W/screen.ppm" "$CORE" "${mods[@]}" > "$W/screen.log" 2>&1
fail=0
for p in "PASS OpenScreenTagList" "PASS screen size" "PASS Screen.BitMap" "PASS window on the own screen" \
         "PASS SetRGB32/GetRGB32" "PASS AllocBitMap" "PASS drawing into an own RastPort" "PASS BltBitMapRastPort" \
         "PASS LockBitMapTagList reads the pixels" "PASS UnLockBitMap writes them back" \
         "PASS planar bitmap (InitBitMap, AllocRaster)" "PASS drawing into a planar bitmap" \
         "PASS OpenDiskFont topaz 8" "PASS SetFont" "PASS AvailFonts asks for more room" "PASS AvailFonts" \
         "PASS CloseScreen" "screen: 0 failure(s)"; do
    grep -qF -- "$p" "$W/screen.log" || { echo "FAIL no '$p' (see $W/screen.log)" >&2; fail=$((fail + 1)); }
done
[ $fail -eq 0 ] && echo "ok   MorphOS screen, bitmaps and fonts in QRX OS One 64: own screen, blits, planar bitmap, palette, LockBitMap, diskfont (screen: $W/screen.ppm)"
echo "$fail failures"
exit $((fail != 0))
