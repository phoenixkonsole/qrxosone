#!/usr/bin/env bash
# QRXMorphOS with MUI in QRX OS One 64: boots the 64-bit AROS with graphics
# (qrx_ec64_run, headless, booting from a host directory), runs the MorphOS
# MUI program mos-tests/mui on Zune, clicks its button (the first click
# activates the window) and its close gadget, and checks the console; the
# screen goes to WORK/mui.ppm.  Needs an AROS 64 with Zune and the STACKED
# patch (tools/armithlon/aros-qrx/build-linux.sh).
#   test_mos_mui.sh <QRXMorphOS for m68k64> <AROS bin dir> <EC64Input for m68k64> [work dir]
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
cp "$HERE/mos-tests/bin/mui" "$HERE/mos-tests/bin/proc" "$HERE/mos-tests/bin/lt" "$SYS/MorphOS/"
# Listtree.mcc (and the NListtree/NList it is built on), when the AROS build has them
lt=0
if [ -f "$A/Classes/Zune/Listtree.mcc" ]; then
    lt=1
    mkdir -p "$SYS/Classes/Zune"
    cp "$A"/Classes/Zune/*.mcc "$SYS/Classes/Zune/"
fi
# QRX_ZUNE_CLASSES: a directory of further Zune classes (Scrollgroup.mui, Virtgroup.mui, ...),
# e.g. Classes/Zune of the desktop prebuilt; Zune opens them as LIBS:Zune/<name>
if [ -n "${QRX_ZUNE_CLASSES:-}" ] && [ -d "$QRX_ZUNE_CLASSES" ]; then
    mkdir -p "$SYS/Classes/Zune"
    cp "$QRX_ZUNE_CLASSES"/* "$SYS/Classes/Zune/"
fi
cat > "$SYS/S/Startup-Sequence" <<EOS
SetClock LOAD
Assign >NIL: T: SYS:T
Assign >NIL: LIBS: SYS:Classes ADD
Run >NIL: C:EC64Input
Wait 2
QRXMorphOS SYS:MorphOS/mui
QRXMorphOS SYS:MorphOS/proc
QRXMorphOS SYS:MorphOS/lt
EOS
# the window opens at 100,100: its button at 192,135, the title "Nm" of its list (SORTABLE) at
# 115,165 (clicked twice: ascending, the screenshot, then descending), its close gadget at 106,107
printf '14 move 192 135\n14.3 click 0\n15 click 0\n15.2 move 115 165\n15.4 click 0\n15.8 click 0\n16 move 106 107\n16.3 click 0\n' > "$W/events.txt"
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
timeout 400 "$RUN" --cores 2 --ram 512 --hostfs "$SYS" --cmdline econsole-startup --seconds 60 \
    --events "$W/events.txt" --capture-at "15.6:$W/mui.ppm" "$CORE" "${mods[@]}" > "$W/mui.log" 2>&1
fail=0
for p in "PASS MUI objects" "PASS OCLASS dispatcher" "PASS GetAttr String_Contents" "PASS Group_ChildList walked with NextObject" "PASS List ConstructHook: entries from the program's pool" "PASS List CompareHook: sorted" "PASS List DestructHook" "PASS window open" \
         "PASS button: ReturnID notification" "PASS button: MUIM_Set with a guest string" \
         "PASS button: MUIM_CallHook into PPC code" "PASS close request: ReturnID_Quit" "mui: 0 failure(s)"; do
    grep -qF -- "$p" "$W/mui.log" || { echo "FAIL no '$p' (see $W/mui.log)" >&2; fail=$((fail + 1)); }
done
[ $fail -eq 0 ] && echo "ok   MorphOS MUI program on Zune: objects, notifications, hook into PPC code, window (screen: $W/mui.ppm)"
pfail=0
for p in "PASS AutoLaunch: MUIM_Process_Process runs on a task of its own" "PASS MUIM_Process_Signal reaches it" \
         "PASS MUIM_Process_Kill: the loop ended, no task left" "PASS MUIM_Process_Launch: its own MUIM_Process_Process runs" \
         "PASS MUIM_Process_Kill on the sub class" "PASS DisposeObject of a running Process object ends its loop" \
         "proc: 0 failure(s)"; do
    grep -qF -- "$p" "$W/mui.log" || { echo "FAIL no '$p' (see $W/mui.log)" >&2; pfail=$((pfail + 1)); }
done
[ $pfail -eq 0 ] && echo "ok   Process.mui: MUIM_Process_Process on an emulated task (Launch, Signal, Kill, sub class)"
fail=$((fail + pfail))
if [ $lt -eq 1 ]; then
    lfail=0
    for p in "PASS node: tn_Name, tn_Flags, tn_User" "PASS GetEntry: a list's head" "PASS MUIA_Listtree_Active: set and got back" \
             "PASS Remove" "PASS ... the methods went through its dispatcher" "PASS construct hook: tn_User is the hook's data" "PASS destruct hook set with SetAttrs, on DisposeObject" "lt: 0 failure(s)"; do
        grep -qF -- "$p" "$W/mui.log" || { echo "FAIL no '$p' (see $W/mui.log)" >&2; lfail=$((lfail + 1)); }
    done
    [ $lfail -eq 0 ] && echo "ok   Listtree.mcc: tree nodes mirrored for the program (methods, Active, a sub class)"
    fail=$((fail + lfail))
else
    echo "skip Listtree.mcc: not in this AROS build"
fi
echo "$fail failures"
exit $((fail != 0))
