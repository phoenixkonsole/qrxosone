#!/usr/bin/env bash
# Put QRX OS One 64 (64-bit AROS on the 68100EC64) into the ARMithlon bundle, next to the 32-bit
# system. Nothing of the 32-bit system changes.
#   build-qrxos64.sh <AROS build bin dir> <qrx_ec64_run> <qrx-win32 for m68k64 | -> [bundle] [image MB]
# ("-" for qrx-win32: a system without the Windows runtime)
# The AROS build bin dir holds native-m68k64 (see tools/armithlon/aros-qrx/README.md).
# QRX_CC64, if set, is the m68k64 clang (cc64): the App Store is built with it.
# QRX_AURA, if set, is the output of tools/llama/build.sh: Aura goes into SYS:Aura.
# QRX_ARES, if set, is the output of tools/aresav/build-ares.sh: ARES AV goes into SYS:ARES.
# QRX64_EXTRA_C, if set, is a directory of more m68k64 programs for C: (QRXDesktop, QRXHostSocket,
# EC64Input, EC64GLDemo, and the Mac and MorphOS tools from tools/qrxppc/build64.sh).
# Result in the bundle:
#   ARMithlon.app/Contents/MacOS/qrx64-engine   the EC64 machine (qrx_ec64_run)
#   ARMithlon.app/Contents/MacOS/launch64       starts it in a Mac window
#   ARMithlon.app/Contents/Resources/qrx64/     kernel and kickstart modules, modules.txt
#   System64/                                   the system tree, QRXOS64.img made from it
set -Eeuo pipefail
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${1:?usage: build-qrxos64.sh AROS-BIN EC64-ENGINE QRX-WIN32 [BUNDLE] [MB]}"
ENGINE="${2:?qrx_ec64_run required}"
QW="${3:?qrx-win32 for m68k64 required (build-ec64.sh)}"
BU="${4:-$REPO/.build/bundle}"
MB="${5:-128}"
A="$BIN/native-m68k64/AROS"
APP="$BU/ARMithlon.app/Contents"
K="$APP/Resources/qrx64"
mkdir -p "$K" "$APP/MacOS"
cp "$BIN/native-m68k64/gen/rom/boot/core.elf" "$K/"
: > "$K/modules.txt"
for m in Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource \
         boot/native/Devs/timer.device boot/native/Libs/expansion.library Devs/bootloader.resource \
         Libs/dos.library Devs/lddemon.resource L/econsole-handler Devs/FileSystem.resource \
         L/afs-handler L/ram-handler L/qrxsys-handler Devs/qrxdisk.device Devs/shell.resource Devs/shellcommands.resource \
         Devs/dosboot.resource; do
    # qrxsys: the file system on a host directory (aros-qrx/qrxhostfs, host service 12); with it the
    # system boots from System64 itself (--hostfs) instead of QRXOS64.img
    [ "$m" = L/qrxsys-handler ] && [ ! -f "$A/$m" ] && { echo "not built, left out: $m"; continue; }
    cp "$A/$m" "$K/"
    basename "$m" >> "$K/modules.txt"
done
# Graphics, when built: the board's framebuffer driver and what Intuition needs, from the kickstart
for m in Libs/oop.library Devs/Drivers/hiddclass.hidd Devs/Drivers/gfx.hidd Libs/graphics.library \
         Libs/layers.library Libs/keymap.library Devs/Drivers/inputclass.hidd Devs/Drivers/keyboard.hidd \
         Devs/Drivers/mouse.hidd Devs/input.device Devs/keyboard.device Devs/gameport.device \
         Libs/intuition.library Devs/console.device L/con-handler Libs/cybergraphics.library \
         Devs/Drivers/ec64gfx.hidd; do
    [ -f "$A/$m" ] || { echo "not built, left out: $m"; continue; }
    cp "$A/$m" "$K/"
    basename "$m" >> "$K/modules.txt"
done
cp "$ENGINE" "$APP/MacOS/qrx64-engine"
# Tor and WireGuard for the guests (tools/armithlon/qrxnetd, cargo build --release); the engine
# starts it from its own directory. Without it the Tor and VPN modes have no network at all.
NETD="${QRX_NETD_BIN:-$REPO/tools/armithlon/qrxnetd/target/release/qrxnetd}"
if [ -x "$NETD" ]; then cp "$NETD" "$APP/MacOS/qrxnetd"; else echo "qrxnetd not built: Tor and VPN modes stay offline"; fi

T="$BU/System64"
rm -rf "$T"
mkdir -p "$T/C" "$T/Libs" "$T/S" "$T/X86" "$T/Apps" "$T/Home" "$T/T"
echo m68k64 > "$T/AROS.boot"
cp "$A"/C/* "$T/C/"
for l in crt stdlib m locale iffparse uuid gadtools workbench diskfont asl z1 coolimages \
         muimaster rexxsyslib commodities datatypes icon png codesets; do
    [ -f "$A/Libs/$l.library" ] && cp "$A/Libs/$l.library" "$T/Libs/"
done
# Zune's classes outside muimaster.library (Balance, Virtgroup, Scrollgroup, Title, NList.mcc...):
# found as LIBS:Zune/<class>, so the Startup-Sequence adds SYS:Classes to LIBS:
if [ -d "$A/Classes/Zune" ]; then
    mkdir -p "$T/Classes/Zune"
    cp "$A"/Classes/Zune/* "$T/Classes/Zune/"
fi
# TheBar.mcc and its companions (aros-qrx/build-linux.sh fetches and builds them): LumiSnap
for c in TheBar.mcc TheBarVirt.mcc TheButton.mcc TheBar.mcp; do
    [ -f "$A/Classes/Zune/$c" ] || echo "Classes/Zune/$c missing in $A: MUI toolbars of TheBar (LumiSnap) will not open"
done
# colorwheel.gadget and gradientslider.gadget (LIBS:Gadgets/...): Coloradjust.mui calls
# colorwheel.gadget's ConvertRGBToHSB without checking it opened, so without them every
# colour picker (Poppen, Papio's Pixelios and Graphos) crashes. They are not in the default
# AROS build: make workbench-gadgets-colorwheel-quick workbench-gadgets-gradientslider-quick
if [ -d "$A/Classes/Gadgets" ]; then
    mkdir -p "$T/Classes/Gadgets"
    cp "$A"/Classes/Gadgets/* "$T/Classes/Gadgets/"
else
    echo "Classes/Gadgets missing in $A: build the colorwheel and gradientslider gadgets"
fi
# One look for all windows: the PNG datatypes (picture, png and the DEVS:DataTypes descriptors,
# registered by AddDataTypes in the Startup-Sequence) for C:Decoration, and the window themes QRX,
# WIN and MAC (themes/make-themes.py, same border sizes as bare Intuition, the AMI look); QRXDesktop
# switches them with its look (aros-qrx/aros-5b5fd4c-qrx-intuition-decor-switch.patch)
if [ -f "$A/Classes/DataTypes/png.datatype" ] && [ -f "$A/C/Decoration" ]; then
    mkdir -p "$T/Classes/DataTypes" "$T/Devs/DataTypes"
    cp "$A"/Classes/DataTypes/* "$T/Classes/DataTypes/"
    cp -R "$A/Devs/DataTypes/." "$T/Devs/DataTypes/"
    python3 "$REPO/tools/armithlon/themes/make-themes.py" "$T/Themes"
else
    echo "no PNG datatype or C:Decoration in $A: windows keep the built-in look"
fi
# Dtpic.mui (the PNG toolbars of Amplitude, Resonance...) needs picture.datatype, png.datatype,
# the PNG descriptor and AddDataTypes in the Startup-Sequence
for f in Classes/DataTypes/picture.datatype Classes/DataTypes/png.datatype Devs/DataTypes/PNG C/AddDataTypes; do
    [ -e "$A/$f" ] || echo "$f missing in $A: MUI programs show no PNG pictures"
done
# AmiSSL for AmigaOS 4 programs (QRXOS4): QRX_AMISSL, if set, is an unpacked AmiSSL drawer
# (Libs, Certs from the AmiSSL archive); the libraries go to LIBS:, the certificates to AmiSSL:Certs
if [ -n "${QRX_AMISSL:-}" ] && [ -d "$QRX_AMISSL/Certs" ]; then
    mkdir -p "$T/AmiSSL/Certs"
    cp -R "$QRX_AMISSL/Certs/." "$T/AmiSSL/Certs/"
    [ -d "$QRX_AMISSL/Libs" ] && cp -R "$QRX_AMISSL/Libs/." "$T/Libs/"
fi
# AmiSSL for AmigaOS 3.x programs (QRXOS3): QRX_AMISSL68, if set, is a drawer with the 68k
# libraries as AmiSSL's OS3 archives have them (amisslmaster.library, AmiSSL/amissl_v*.library) and
# Certs; the libraries go to SYS:Libs68k (QRXOS3 looks there before LIBS:, where QRXOS4's PowerPC
# AmiSSL has the same names), the certificates to AmiSSL:Certs
if [ -n "${QRX_AMISSL68:-}" ] && [ -f "$QRX_AMISSL68/amisslmaster.library" ]; then
    mkdir -p "$T/Libs68k/AmiSSL" "$T/AmiSSL/Certs"
    cp "$QRX_AMISSL68/amisslmaster.library" "$T/Libs68k/"
    cp "$QRX_AMISSL68"/AmiSSL/*.library "$T/Libs68k/AmiSSL/"
    [ -d "$QRX_AMISSL68/Certs" ] && cp -R "$QRX_AMISSL68/Certs/." "$T/AmiSSL/Certs/"
fi
# other 68k libraries for QRXOS3 programs (codesets.library...): QRX_LIBS68, if set, is the drawer
# fetch-libs68.sh fills from Aminet; Libs68k/ goes to SYS:Libs68k, Charsets/ to LIBS:Charsets
if [ -n "${QRX_LIBS68:-}" ] && [ -d "$QRX_LIBS68/Libs68k" ]; then
    mkdir -p "$T/Libs68k" "$T/Libs/Charsets"
    cp -R "$QRX_LIBS68/Libs68k/." "$T/Libs68k/"
    if [ -d "$QRX_LIBS68/Classes68k" ]; then        # 68k BOOPSI classes (html.gadget)
        mkdir -p "$T/Classes68k"
        cp -R "$QRX_LIBS68/Classes68k/." "$T/Classes68k/"
    fi
    if [ -d "$QRX_LIBS68/DataTypes68k" ]; then      # descriptors of the 68k datatypes (LumiGIF...)
        mkdir -p "$T/Devs/DataTypes68k"
        cp -R "$QRX_LIBS68/DataTypes68k/." "$T/Devs/DataTypes68k/"
    fi
    if [ -d "$QRX_LIBS68/LibsMOS" ]; then           # MorphOS PPC libraries QRXMorphOS loads
        mkdir -p "$T/LibsMOS"                       # natively (codesets.library)
        cp -R "$QRX_LIBS68/LibsMOS/." "$T/LibsMOS/"
    fi
    [ -d "$QRX_LIBS68/Charsets" ] && cp -R "$QRX_LIBS68/Charsets/." "$T/Libs/Charsets/"
    if [ -d "$QRX_LIBS68/Certs" ]; then
        mkdir -p "$T/AmiSSL/Certs"
        cp -R "$QRX_LIBS68/Certs/." "$T/AmiSSL/Certs/"
    fi
fi
[ "$QW" != - ] && cp "$QW" "$T/C/qrx-win32"
# tested third-party software (apps, games, demos, libraries) the compatibility sessions keep in
# the repository's distfiles/ drawer: every manifest entry with weitergabe=ja goes to its Ziel under
# SYS: (docs/compat/DISTFILES.md); QRX_DISTFILES=- leaves them out
QRX_DISTFILES=${QRX_DISTFILES:-$(cd "$(dirname "$0")/../.." && pwd)/distfiles}
[ "$QRX_DISTFILES" != - ] && [ -f "$QRX_DISTFILES/manifest.tsv" ] && \
    sh "$(cd "$(dirname "$0")/.." && pwd)/compat/install-distfiles.sh" "$QRX_DISTFILES" "$T"
# our own ports (App Store packages: ThunderCat, GIMP, PawOffice, ...) installed in advance to
# SYS:Apps/<id> as the App Store would, each only with its catalog checksum and listed in the start
# menu's All Apps under "QRX OS One"; QRX_PORTS (default the repository's dist/appstore, parts of
# packages over 95 MB joined) or - to leave them out
QRX_PORTS=${QRX_PORTS:-$(cd "$(dirname "$0")/../.." && pwd)/dist/appstore}
[ "$QRX_PORTS" != - ] && [ -d "$QRX_PORTS" ] && \
    python3 -I "$(cd "$(dirname "$0")" && pwd)/appstore/preinstall.py" "$QRX_PORTS" \
        "$(cd "$(dirname "$0")" && pwd)/pi/image/rootfs/qrx/appstore/catalog.tsv" "$T/Apps" \
        --list "$T/S/QRXApps.tsv"
# TrueType fonts for ttengine.library (QRXMorphOS: Diapos finds them as SYS:Fonts/_ttf/#?.ttf):
# the DejaVu fonts (free licence, copied with it) from QRX_TTF_DIR, default the build host's
QRX_TTF_DIR=${QRX_TTF_DIR:-/usr/share/fonts/truetype/dejavu}
if ls "$QRX_TTF_DIR"/DejaVu*.ttf >/dev/null 2>&1; then
    mkdir -p "$T/Fonts/_ttf"
    cp "$QRX_TTF_DIR"/DejaVu*.ttf "$T/Fonts/_ttf/"
    for d in /usr/share/doc/fonts-dejavu-core "$QRX_TTF_DIR"; do
        [ -f "$d/copyright" ] && { cp "$d/copyright" "$T/Fonts/_ttf/DejaVu-LICENSE"; break; }
        [ -f "$d/LICENSE" ] && { cp "$d/LICENSE" "$T/Fonts/_ttf/DejaVu-LICENSE"; break; }
    done
fi
# FONTS:TrueType (QRXOS4 maps FONTS:_TrueType and FONTS:_ttf there; Odyssey needs a serif face):
# AROS' own Open Sans and Bitstream Vera from its source tree (QRX_AROS_SRC), plus the DejaVu files
QRX_AROS_SRC=${QRX_AROS_SRC:-/opt/qrx-os-one/src/aros-5b5fd4c}
for f in opensans bitstream; do
    d="$QRX_AROS_SRC/workbench/fonts/truetype/$f"
    [ -d "$d" ] || continue
    mkdir -p "$T/Fonts/TrueType"
    cp "$d"/*.ttf "$T/Fonts/TrueType/"
    for l in LICENSE.txt COPYRIGHT; do [ -f "$d/$l" ] && cp "$d/$l" "$T/Fonts/TrueType/$f-$l"; done
done
if [ -d "$T/Fonts/_ttf" ]; then
    mkdir -p "$T/Fonts/TrueType"
    cp "$T/Fonts/_ttf/"* "$T/Fonts/TrueType/"
fi
# AROS' bitmap fonts (arial, ttcourier, fixed, XEN, stop) as FONTS:<name>/<size>: diskfont.library finds
# them through FONTS:<name>.font, written here (AROS' source tree has none). arial 13 becomes Zune's normal
# font (ENVARC:zune/global.prefs), so Zune/MUI windows use a proportional font instead of the 8-pixel
# ROM font (MorphOS programs such as Arrangio were 12 px wider than a 1024-pixel screen with it)
for f in arial ttcourier fixed XEN stop; do
    d="$QRX_AROS_SRC/workbench/fonts/$f"
    [ -d "$d" ] || continue
    mkdir -p "$T/Fonts/$f"
    cp "$d"/* "$T/Fonts/$f/"
done
[ -d "$T/Fonts/arial" ] && python3 -I "$REPO/tools/armithlon/make-font-contents.py" "$T/Fonts" arial ttcourier fixed XEN stop
if [ -f "$T/Fonts/arial.font" ] && [ ! -f "$T/Prefs/Env-Archive/zune/global.prefs" ]; then
    mkdir -p "$T/Prefs/Env-Archive/zune"
    python3 -I "$REPO/tools/armithlon/make-zune-prefs.py" "$T/Prefs/Env-Archive/zune/global.prefs" arial/13
fi
[ -f "$T/Fonts/arial.font" ] || echo "AROS bitmap fonts missing in $QRX_AROS_SRC/workbench/fonts: Zune windows keep the ROM font"
# PIPE: (pipe(), std::process of Rust, shell redirections): qrxpipe-handler from build-linux.sh
if [ -f "$A/L/qrxpipe-handler" ]; then
    mkdir -p "$T/L" "$T/Devs/DOSDrivers"
    cp "$A/L/qrxpipe-handler" "$T/L/"
    printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > "$T/Devs/DOSDrivers/PIPE"
fi
# ADF and HDF images (QRXMount, QRXDesktop): fdsk.device and the file system handlers in L:
# (Mount loads FileSystem = afs-handler from L:), QRXMount built with QRX_CC64
mkdir -p "$T/L" "$T/Devs"
for m in Devs/fdsk.device L/afs-handler L/sfs-handler L/pfs3-handler; do
    [ -f "$A/$m" ] && cp "$A/$m" "$T/$m"
done
# the clipboard: clipboard.device keeps its units as files in CLIPS: (Startup-Sequence)
[ -f "$A/Devs/clipboard.device" ] && cp "$A/Devs/clipboard.device" "$T/Devs/"
# Exchange (make workbench-tools-commodities-catalogs-quick workbench-tools-commodities-quick):
# lists the commodities, the native ones and those of AROS x86/ARM programs under QRXAROS86
if [ -f "$A/Tools/Commodities/Exchange" ]; then
    mkdir -p "$T/Tools/Commodities"
    cp "$A/Tools/Commodities/Exchange" "$T/Tools/Commodities/"
fi
# The AROS preferences editors QRX Settings opens (its sidebar: Displays, Keyboard, Mouse, Date &
# Time, Language & Region, Fonts, Printers, Windows), and the country files for Locale; THEME: is
# assigned in the Startup-Sequence, the editors' Zune classes come with Classes/Zune
mkdir -p "$T/Prefs"
for p in Time Locale Font ScreenMode Input Pointer Printer IControl; do
    [ -f "$A/Prefs/$p" ] && cp "$A/Prefs/$p" "$T/Prefs/"
done
# with the languages and the catalogs of the AROS programs: the language chosen there is the one
# of every layer (Windows, Linux, AmigaOS/MorphOS, Mac OS X read Sys/locale.prefs, tools/qrxlocale)
for d in Countries Languages Catalogs; do
    if [ -d "$A/Locale/$d" ]; then
        mkdir -p "$T/Locale"
        cp -R "$A/Locale/$d" "$T/Locale/"
    fi
done
# AHI (aros-qrx/README.md "AHI"): ahi.device with qrxhost.audio, the driver for the board's sound
# ring, its mode file, and ahi.prefs that makes its mode the default of unit 0 and of the low-level
# API (the Startup-Sequence copies it to ENV:Sys). AHI's PCI drivers stay out: the board has no PCI.
# AddAudioModes and QRXAHITest are in C: already, AUDIO: is AHI-Handler.
if [ -f "$A/Devs/ahi.device" ] && [ -f "$A/Devs/AHI/qrxhost.audio" ]; then
    mkdir -p "$T/Devs/AHI" "$T/Devs/AudioModes" "$T/Devs/DOSDrivers" "$T/L" "$T/Prefs/Env-Archive/Sys"
    cp "$A/Devs/ahi.device" "$T/Devs/"
    cp "$A/Devs/AHI/qrxhost.audio" "$T/Devs/AHI/"
    cp "$A/Devs/AudioModes/QRXHOST" "$T/Devs/AudioModes/"
    python3 -I "$REPO/tools/armithlon/aros-qrx/qrxahi/make-ahiprefs.py" "$T/Prefs/Env-Archive/Sys/ahi.prefs"
    [ -f "$A/Prefs/AHI" ] && cp "$A/Prefs/AHI" "$T/Prefs/"
    if [ -f "$A/L/AHI-Handler" ]; then
        cp "$A/L/AHI-Handler" "$T/L/"
        printf 'Handler = L:AHI-Handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > "$T/Devs/DOSDrivers/AUDIO"
    fi
else
    echo "AHI not built: no sound for AHI programs (build-linux.sh, workbench-devs-AHI-subsystem-quick)"
fi
if [ -n "${QRX_CC64:-}" ] && [ -f "$T/Devs/fdsk.device" ]; then
    "$QRX_CC64" -O2 -w "$REPO/tools/armithlon/aros-qrx/qrxmount/qrxmount.c" -o "$T/C/QRXMount"
fi
[ -n "${QRX64_EXTRA_C:-}" ] && cp "$QRX64_EXTRA_C"/* "$T/C/"
# Aura, the AI assistant with llama.cpp (tools/llama/build.sh): QRX_AURA is its output folder
# ($LLAMA_OUT: Aura, aura-llm, models.tsv); models go into SYS:Aura/Models (downloads: netctl aura-...)
if [ -n "${QRX_AURA:-}" ] && [ -x "$QRX_AURA/Aura" ]; then
    mkdir -p "$T/Aura/Models"
    cp "$QRX_AURA/Aura" "$QRX_AURA/aura-llm" "$QRX_AURA/models.tsv" "$QRX_AURA/knowledge.tsv" "$T/Aura/"
fi
# ARES AV, the antivirus with the ClamAV engine (tools/aresav): QRX_ARES is its output folder ($ARES_OUT:
# ARESAV, Certs, Signatures, Quarantine). Signatures come later through the host (ARESAV UPDATE) or by hand.
if [ -n "${QRX_ARES:-}" ] && [ -x "$QRX_ARES/ARESAV" ]; then
    mkdir -p "$T/ARES"
    cp -R "$QRX_ARES/." "$T/ARES/"
    # the old name C:ARESAntivirus (QRX Web's download check, QRX:C/ARESAntivirus) hands on to ARES AV
    [ -f "$T/ARES/C/ARESAntivirus" ] && mv "$T/ARES/C/ARESAntivirus" "$T/C/" && rmdir "$T/ARES/C" 2>/dev/null
fi
# The App Store (m68k64 build: shows only apps for QRX OS One 64), with QRX_CC64 = the m68k64 clang (cc64)
if [ -n "${QRX_CC64:-}" ]; then
    "$QRX_CC64" -O2 -w "$REPO/tools/armithlon/appstore/QRXAppStore.c" -o "$T/C/QRXAppStore"
fi
GUI=0; grep -q '^ec64gfx.hidd$' "$K/modules.txt" && GUI=1
# The desktop's wallpapers in all sizes (the screen follows the Mac window), from the 32-bit system
if [ -d "$BU/SystemFull/QRX/Wallpapers" ]; then
    mkdir -p "$T/QRX/Wallpapers"
    cp "$BU/SystemFull/QRX/Wallpapers/"*.qrxwp "$T/QRX/Wallpapers/" 2>/dev/null || true
fi
# and the design icons of the four looks (gen-assets.swift / gen-assets.py)
if [ -d "$BU/SystemFull/QRX/Icons" ]; then
    mkdir -p "$T/QRX/Icons"
    cp -R "$BU/SystemFull/QRX/Icons/." "$T/QRX/Icons/"
    rm -f "$T/QRX/Icons/sheet.png"
fi
cat > "$T/S/Startup-Sequence" <<'EOF'
SetClock LOAD
Assign >NIL: L: SYS:L
Assign >NIL: DEVS: SYS:Devs
Assign >NIL: T: SYS:T
; ENV: in RAM: as on AmigaOS (ram-handler in the kickstart), else on the system disk
If NOT EXISTS ENV:
  If EXISTS RAM:
    MakeDir >NIL: RAM:Env
    Assign >NIL: ENV: RAM:Env
  Else
    If NOT EXISTS SYS:T/Env
      MakeDir >NIL: SYS:T/Env
    EndIf
    Assign >NIL: ENV: SYS:T/Env
  EndIf
EndIf
; LOCALE: the languages, countries and catalogs (locale.library loads the language of locale.prefs)
If EXISTS SYS:Locale
  Assign >NIL: LOCALE: SYS:Locale
EndIf
; ENVARC: the saved settings, copied to ENV: at boot as on AmigaOS
If NOT EXISTS ENVARC:
  If NOT EXISTS SYS:Prefs/Env-Archive
    MakeDir >NIL: SYS:Prefs SYS:Prefs/Env-Archive
  EndIf
  Assign >NIL: ENVARC: SYS:Prefs/Env-Archive
  Copy >NIL: ENVARC: ENV: ALL QUIET
EndIf
; the language and region of QRX Settings for AROS itself (IPrefs needs kms.library, not here);
; the compatibility layers read the same Sys/locale.prefs (tools/qrxlocale)
If EXISTS ENV:Sys/locale.prefs
  C:SetLocale ENV:Sys/locale.prefs
EndIf
; CLIPS: for clipboard.device and Clip (the clipboard units 0-255 are files there)
If NOT EXISTS CLIPS:
  If EXISTS RAM:
    MakeDir >NIL: RAM:Clipboards
    Assign >NIL: CLIPS: RAM:Clipboards
  Else
    If NOT EXISTS SYS:T/Clipboards
      MakeDir >NIL: SYS:T/Clipboards
    EndIf
    Assign >NIL: CLIPS: SYS:T/Clipboards
  EndIf
EndIf
; AHI: the default unit and the low-level API play through qrxhost.audio (the board's sound ring)
If EXISTS SYS:Prefs/Env-Archive/Sys/ahi.prefs
  If NOT EXISTS ENV:Sys
    MakeDir >NIL: ENV:Sys
  EndIf
  If NOT EXISTS ENV:Sys/ahi.prefs
    Copy >NIL: SYS:Prefs/Env-Archive/Sys/ahi.prefs ENV:Sys/
  EndIf
EndIf
; QRXMount's units from the last boot are gone
Delete >NIL: ENV:QRXImage ALL QUIET
; drive C: of installed Windows programs (qrx-win32 --lnk and installers; the start menu's "All Apps", heading Windows)
If EXISTS SYS:Home
  If NOT EXISTS SYS:Home/Windows
    MakeDir >NIL: SYS:Home/Windows
  EndIf
EndIf
If EXISTS SYS:Classes
  Assign >NIL: LIBS: SYS:Classes ADD
EndIf
If EXISTS SYS:AmiSSL
  Assign >NIL: AmiSSL: SYS:AmiSSL
EndIf
If EXISTS DEVS:DOSDrivers/PIPE
  Mount >NIL: DEVS:DOSDrivers/PIPE
EndIf
; AUDIO: (AHI-Handler), e.g. Copy FILE.raw AUDIO:BITS=16/CHANNELS=1/FREQUENCY=48000
If EXISTS DEVS:DOSDrivers/AUDIO
  Mount >NIL: DEVS:DOSDrivers/AUDIO
EndIf
; the App Store installs into SYS:Apps (on the Pi /data/qrx64/Apps, the system's host directory)
If EXISTS SYS:Apps
  Assign >NIL: APPS: SYS:Apps
EndIf
Echo "QRX OS One 64 - 64-bit SMP AROS on the 68100EC64"
If EXISTS C:QRXHostSocket
  Run >NIL: C:QRXHostSocket
EndIf
If EXISTS C:qrx-win32
  Echo "Windows programs: qrx-win32 PROGRAM.EXE (sound through the board)"
EndIf
Echo "Mac Classic: QRX68KRun, PowerPC: QRXAppRun, Mach-O: QRXMach"
Echo "MorphOS programs: QRXMorphOS PROGRAM [arguments]"
If EXISTS C:QRXOS3
  Echo "AmigaOS 3.x 68k programs: QRXOS3 PROGRAM [arguments]"
EndIf
If EXISTS C:QRXAROS86
  Echo "AROS i386/x86_64/AArch64 programs: QRXAROS86 PROGRAM [arguments]"
EndIf
If EXISTS C:QRXMount
  Echo "ADF/HDF images: QRXMount FILE [NAME n] [READONLY] [EJECT] [LIST]"
EndIf
Echo "OpenGL: EC64GLDemo   Power off: Shutdown"
EOF
if [ $GUI = 1 ]; then cat >> "$T/S/Startup-Sequence" <<'EOF'
Assign >NIL: QRX: SYS:
; Zune programs (the Prefs editors) look for their theme in THEME:
If EXISTS SYS:Themes/QRX
  Assign >NIL: THEME: SYS:Themes/QRX
EndIf
If EXISTS C:EC64Input
  Run >NIL: C:EC64Input
EndIf
If EXISTS C:AddDataTypes
  C:AddDataTypes REFRESH QUIET
EndIf
If EXISTS C:OpenWB
  C:OpenWB
EndIf
If EXISTS C:QRXDesktop
  Run >NIL: C:QRXDesktop
EndIf
; ARES AV keeps its engine loaded from boot when "Keep ready from boot" is on (SYS:ARES/Autostart):
; scans from the window, the shell and QRX Web's download check then start at once
If EXISTS SYS:ARES/Autostart
  Run >NIL: SYS:ARES/ARESAV DAEMON
EndIf
; the desktop is up: the Pi's update guard (qrx-update good) takes this version as working
Echo >SYS:T/qrx-booted "ok"
EOF
fi
# QRXOS64.img is the fallback for a kernel without the hostfs system disk: without the shipped
# programs of SYS:Apps (gigabytes, and names over FFS's 30 characters); with hostfs they are there
APPS_ASIDE="$BU/.apps-aside.$$"
[ -d "$T/Apps" ] && mv "$T/Apps" "$APPS_ASIDE" && mkdir "$T/Apps"
python3 -I "$REPO/tools/armithlon/aros-qrx/boot/mkffsimg.py" "$T" "$BU/QRXOS64.img" "$MB" QRXOS64
FFS_RC=$?
[ -d "$APPS_ASIDE" ] && rmdir "$T/Apps" && mv "$APPS_ASIDE" "$T/Apps"
[ $FFS_RC = 0 ] || exit $FFS_RC

cat > "$APP/MacOS/launch64" <<'EOF'
#!/bin/sh
# QRX OS One 64: 64-bit AROS on the dual 68100EC64, in a Mac window. The system disk is
# the directory System64 next to the app, through hostfs (qrxsys in modules.txt), when it has
# AROS.boot and the kernel has qrxsys; else QRXOS64.img (made from System64 with mkffsimg.py),
# changes are written back.
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
K="$HERE/../Resources/qrx64"
ROOT="$HERE/../../.."
if [ -e "$ROOT/System64/AROS.boot" ] && grep -q '^qrxsys-handler$' "$K/modules.txt"; then
    SYSDISK="--hostfs $ROOT/System64"
else
    SYSDISK="--disk $ROOT/QRXOS64.img --disk-write"
fi
set --
while read -r m; do set -- "$@" "$K/$m"; done < "$K/modules.txt"
exec "$HERE/qrx64-engine" --window --cores "${QRX64_CORES:-2}" --ram "${QRX64_RAM:-2048}" \
    $SYSDISK --cmdline econsole-startup \
    "$K/core.elf" "$@" >>"$ROOT/qrxos64.log" 2>&1
EOF
chmod +x "$APP/MacOS/launch64"
echo "QRX OS One 64 in $BU: start with ARMithlon.app/Contents/MacOS/launch64"
