#!/usr/bin/env bash
# QRXOS3 on the host: AmigaOS 3.x 68k programs on QRXMorphOS' HLE and the 68100EC64's 32-bit mode.
#   tools/qrxppc/test_os3.sh [VELOX]     VELOX: the Velox executable from Aminet (comm/www/velox.lha),
#                                        fetched through a local web server in its CLI mode
set -Eeuo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
EC64="$HERE/../../upstream/armithlon/2.6/engine"
W="$(mktemp -d)"
trap 'rm -rf "$W"; [ -n "${SRV:-}" ] && kill "$SRV" 2>/dev/null || true' EXIT
fail=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1" >&2; fail=$((fail + 1)); }

${CC:-cc} -O2 -std=gnu99 -Wall -Wno-unused-parameter -I"$HERE" -I"$EC64/include" -I"$EC64/full68k" \
    "$HERE"/qrx_mos.c "$HERE"/qrx_mos_exec.c "$HERE"/qrx_mos_dos.c "$HERE"/qrx_mos_libs.c "$HERE"/qrx_mos_gui.c \
    "$HERE"/qrx_mos_mui.c "$HERE"/qrx_mos_native.c "$HERE"/qrx_mos_stubs.c "$HERE"/qrx_mos_sdl.c "$HERE"/qrx_mos_socket.c "$HERE"/qrx_mos_ahi.c "$HERE"/qrx_mos_math.c "$HERE"/qrx_mos_icon.c "$HERE"/qrx_mos_iffparse.c "$HERE"/qrx_mos_rexxbridge.c "$HERE"/qrx_mos_os3libs.c "$HERE"/qrx_mos_ixemul.c "$HERE"/qrx_mos_xad.c "$HERE"/qrx_mos_datatypes.c "$HERE"/qrx_vorbis.c "$HERE"/qrx_mos_fluid.c "$HERE"/qrx_mos_reggae.c "$HERE"/qrx_mod.c "$HERE"/qrx_ttf.c "$HERE"/qrx_mos_ttengine.c "$HERE"/qrx_os3_maggie.c \
    "$HERE"/qrx_ppc_door.c "$HERE"/qrx_ppc_a64.c "$HERE"/qrx_ppc.c "$HERE"/qrx_ppc_fpu.c \
    "$HERE"/qrx_os3.c "$HERE"/qrx_os3_math.c "$HERE"/qrx_os3_audio.c "$HERE"/qrx_os3_ocs.c "$HERE"/qrx_os3_libs68.c "$HERE"/qrx_os3_dt68.c "$HERE"/qrx_os3_bridge.c "$HERE"/qrx_os3_handler.c "$HERE"/qrx_os4_boopsi.c "$HERE"/qrx_os4_reaction.c \
    "$HERE"/qrx_os4_gfx.c "$HERE"/qrx_os4_font.c "$HERE"/qrx_os4_png.c "$HERE"/qrx_os4_jpeg.c "$HERE"/qrx_os4_ilbm.c "$HERE"/qrx-os3.c "$EC64/full68k/qrx68100ec64.c" -lz -lm -o "$W/qrx-os3" 2>/dev/null
R="$W/qrx-os3"

# the IEEE math libraries as 68881 code (qrx_os3_math.c) on the EC64's 32-bit mode with the 68881
${CC:-cc} -O1 -std=gnu99 -w -DQRX_OS3_MATH_NO_MOS -I"$HERE" -I"$EC64/include" -I"$EC64/full68k" \
    "$HERE"/os3-tests/mathfast.c "$HERE"/qrx_os3_math.c "$EC64/full68k/qrx68100ec64.c" -lm -o "$W/mathfast"
if out=$("$W/mathfast" 2>&1); then ok "math libraries on the 68881 (${out##*: })"; else bad "mathfast: $out"; fi

# catalog: locale.library follows the system's language (QRX_LOCALE here, else Sys/locale.prefs): the
# Locale's language, GetLocaleStr, a string of PROGDIR:Catalogs/deutsch/test.catalog, a missing id
out=$(QRX_LOCALE=de_DE "$R" "$HERE/os3-tests/catalog" 2>&1)
if [ "$(printf '%s\n' "$out" | tail -4 | tr '\n' ' ')" = "german.language Montag Hallo missing " ]; then
    ok "locale.library in German: Locale, day names, the program's catalog"
else bad "catalog (German): $out"; fi
out=$(QRX_LOCALE=en_US "$R" "$HERE/os3-tests/catalog" 2>&1)
if [ "$(printf '%s\n' "$out" | tail -4 | tr '\n' ' ')" = "english.language Monday Hello missing " ]; then
    ok "locale.library in English: the built-in strings, no catalog"
else bad "catalog (English): $out"; fi

# hello: dos.library (PutStr, Output, Write, VPrintf) and 68020 instructions (MULU.L, DIVUL.L, BFEXTU)
out=$("$R" --stats "$HERE/os3-tests/hello" eins zwei 2>&1)
if printf '%s\n' "$out" | grep -q "Hello from AmigaOS 3.x 68k code on QRXOS3" &&
   printf '%s\n' "$out" | grep -q "^eins zwei" && printf '%s\n' "$out" | grep -q "loop result 0" &&
   printf '%s\n' "$out" | grep -q "dos.library  *4 calls, 0 unimplemented"; then
    ok "hello (68020 code, dos.library, the argument line)"
else
    bad "hello: $out"
fi
# cpu: Supervisor() to an RTE, 68020 memory indirect addressing, Alert, the DOS list
out=$("$R" "$HERE/os3-tests/cpu" 2>&1)
if printf '%s\n' "$out" | grep -q "super 7555 indirect Q 22222222 doslist -1 next 0" &&
   printf '%s\n' "$out" | grep -q "Alert(0x00010000)"; then
    ok "cpu (Supervisor/RTE, ([bd,PC]) and ([bd,PC],Xn,od), Alert, DOS list)"
else
    bad "cpu: $out"
fi
# movec: CPU detection with MOVEC (a 68030: SFC kept, CACR 0; PCR and TC trap as illegal instructions)
out=$(QRX_OS3_NO68080=1 "$R" "$HERE/os3-tests/movec" 2>&1)
if printf '%s\n' "$out" | grep -q "movec sfc 5 cacr 0 pcr 4 tc 4"; then
    ok "movec as a 68030 (SFC kept, CACR 0; PCR and TC through tc_TrapCode)"
else
    bad "movec 68030: $out"
fi
out=$("$R" "$HERE/os3-tests/movec" 2>&1)
if printf '%s\n' "$out" | grep -q "movec sfc 5 cacr 0 pcr 4 tc 0"; then
    ok "movec with the 68080 (TC a 68040 register, PCR through tc_TrapCode)"
else
    bad "movec 68080: $out"
fi
# doslist: LockDosList/NextDosEntry/FindDosEntry with volumes (the root's drawers) and assigns
mkdir -p "$W/root/Work" "$W/root/Games"
out=$("$R" --root "$W/root" --assign Fonts="$W/root" "$HERE/os3-tests/doslist" 2>&1)
if printf '%s\n' "$out" | grep -q "^entry 2 Work" && printf '%s\n' "$out" | grep -q "^entry 2 Games" &&
   printf '%s\n' "$out" | grep -q "^entry 1 Fonts" && printf '%s\n' "$out" | grep -q "found progdir -1"; then
    ok "doslist (volumes and assigns for file managers, FindDosEntry)"
else
    bad "doslist: $out"
fi
# nullbase: a call through the 0 base of a failed OpenLibrary names the library
out=$("$R" "$HERE/os3-tests/nullbase" 2>&1 || true)
if printf '%s\n' "$out" | grep -q 'library call LVO -60 through a 0 base.*"nosuch.library 3"'; then
    ok "nullbase (a call through a failed OpenLibrary's 0 base names the library)"
else
    bad "nullbase: $out"
fi
# contask: SetConsoleTask/GetConsoleTask keep pr_ConsoleTask
out=$("$R" "$HERE/os3-tests/contask" 2>&1)
if printf '%s\n' "$out" | grep -q "^contask 12340"; then
    ok "contask (Set/GetConsoleTask)"
else
    bad "contask: $out"
fi
# libs: rexxsyslib (argstrings, RexxMsg), commodities (brokers, NBU_UNIQUE), lowlevel (joystick, GetKey)
out=$("$R" "$HERE/os3-tests/libs" 2>&1)
if printf '%s\n' "$out" | grep -q "rexx hello len 5 isrexx 1 cx -1 dup -1 err 2 key ff joy 10000000"; then   # port 1: a game controller made of keys
    ok "libs (rexxsyslib, commodities, lowlevel)"
else
    bad "libs: $out"
fi
# asl: a file requester as AmigaOS lays it out (fr_Drawer, fr_File); QRX_MOS_ASL answers it, empty cancels
out=$(QRX_MOS_ASL="Work:dir|name.txt" "$R" "$HERE/os3-tests/asl" 2>&1; QRX_MOS_ASL= "$R" "$HERE/os3-tests/asl" 2>&1)
if [ "$out" = "Work:dir / name.txt
T: / " ]; then
    ok "asl (AllocAslRequest, AslRequest answered and cancelled, FreeAslRequest)"
else
    bad "asl: $out"
fi
# reaction: window.class, layout.gadget, button.gadget, label.image from 68k code, WM_OPEN through h_Entry
out=$(QRX_OS4_HEADLESS="$W/reaction.ppm" "$R" "$HERE/os3-tests/reaction" 2>&1)
if printf '%s\n' "$out" | grep -q "window open -1 button id 42" && [ -s "$W/reaction.ppm" ]; then
    ok "reaction (window, layout, button, label; DoMethod through h_Entry; headless picture)"
else
    bad "reaction: $out"
fi
# libload: a 68k library from PROGDIR:Libs (RomTag, auto-init with InitStruct, init, Open/Close)
out=$(cd "$HERE/os3-tests" && "$R" libload 2>&1)
if printf '%s\n' "$out" | grep -q "add 42 magic 12345678 version 7 opencnt 1"; then
    ok "libload (a 68k library from disk: RomTag, auto-init, InitStruct, its functions)"
else
    bad "libload: $out"
fi
"$R" --info "$HERE/os3-tests/hello" | grep -q "AmigaOS HUNK executable" && ok "HUNK loader" || bad "HUNK loader"
printf 'not a program' > "$W/junk"
"$R" "$W/junk" >/dev/null 2>&1 && bad "non-HUNK file accepted" || ok "non-HUNK refused"

if [ -n "${1:-}" ] && [ -f "$1" ]; then
    mkdir -p "$W/www"
    echo '<html><head><title>QRXOS3</title></head><body><h1>QRXOS3</h1></body></html>' > "$W/www/index.html"
    port=$((20000 + RANDOM % 20000))
    python3 -m http.server "$port" --bind 127.0.0.1 --directory "$W/www" >/dev/null 2>&1 &
    SRV=$!
    sleep 1
    out=$(cd "$(dirname "$1")" && timeout 60 "$R" "$1" "http://127.0.0.1:$port/" INFO 2>&1 || true)
    if printf '%s\n' "$out" | grep -q "status: 200"; then
        ok "Velox fetches a page (CLI mode: bsdsocket, its own HTTP and parser)"
    else
        bad "Velox: $out"
    fi
fi
echo "$fail failure(s)"
[ "$fail" = 0 ]
