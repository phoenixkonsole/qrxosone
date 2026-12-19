#!/usr/bin/env bash
# QRX OS One 64 (AROS on the 68100EC64) built on Linux, the steps of README.md in one script:
# the m68k64 clang from ../ec64-llvm, compiler-rt's builtins, AROS 5b5fd4c with the qrx-m68k64
# patch, then the kickstart modules, the shell commands, the libraries and the screen.
#   build-linux.sh LLVM-BUILD LLVM-SRC AROS-SRC WORK
#     LLVM-BUILD  the build dir of ../ec64-llvm/build.sh (bin/clang, ld.lld, llvm-ar, ...)
#     LLVM-SRC    llvm-project-22.1.2.src (for compiler-rt's builtins)
#     AROS-SRC    deadwood AROS at 5b5fd4c with aros-5b5fd4c-qrx-m68k64.patch and then
#                 aros-5b5fd4c-qrx-m68k64-stacked.patch applied, autoconf run
#     WORK        tc/ (the toolchain wrappers) and build-qrx/ (the AROS build) go here
# Result: WORK/build-qrx/bin/native-m68k64 (gen/rom/boot/core.elf, AROS/...), for
# ../build-qrxos64.sh. The AROS build fetches some third-party archives (zlib and others) itself.
# QRX_BUILD_PTHREAD=1 also stages the pthread headers and library in the SDK.
set -Eeuo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
LB="$(cd "$1" && pwd)"; LS="$(cd "$2" && pwd)"; SRC="$(cd "$3" && pwd)"; mkdir -p "$4"; W="$(cd "$4" && pwd)"
TC="$W/tc"
mkdir -p "$TC/bin" "$TC/lib/generic"

# 1. the toolchain: clang wrappers for the AROS target, the LLVM tools under their plain names
for t in clang clang++; do
  printf '#!/bin/sh\nexec "%s/bin/%s" --target=m68k64-unknown-aros "$@"\n' "$LB" "$t" > "$TC/bin/$t"
  chmod +x "$TC/bin/$t"
done
for t in ld.lld llvm-ar llvm-ranlib llvm-nm llvm-objcopy llvm-objdump llvm-strip llvm-as llvm-readelf llvm-mc; do
  [ -e "$LB/bin/$t" ] || { echo "missing $LB/bin/$t (ninja -C LLVM-BUILD llvm-ar llvm-as)" >&2; exit 1; }
  ln -sf "$LB/bin/$t" "$TC/bin/$t"
done
[ -f "$TC/lib/generic/libclang_rt.builtins-m68k64.a" ] ||
  bash "$HERE/../ec64-llvm/build-builtins.sh" "$LB" "$LS" "$TC/lib/generic"

# QRX's own changes on top of the two patches (idempotent): fdsk.device takes the image of a unit
# from the variable QRXImage/Unit<n> (ADF/HDF mounting with QRXMount)
grep -q QRXImage "$SRC/workbench/devs/fdsk_device.c" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-fdsk-qrximage.patch"
# and SFS does not read a disk that was taken away while it was inhibited (QRXMount EJECT)
grep -q "QRX OS One 64" "$SRC/rom/filesys/SFS/FS/filesystemmain.c" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-sfs-nodisk.patch"
# PFS3 (pfs3aio) on a 64-bit CPU: compiles with clang 22, no ExecBase at address 4, objectinfo's
# volume/file test on pointer-sized fields, the disk change interrupt's calling convention
grep -q "QRX OS One 64" "$SRC/rom/filesys/pfs3/fs/struct.h" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-pfs3-64bit.patch"
# RAM: (ram-handler) without the strlen() clang 22 makes from a loop (it needed stdlib.library)
grep -q "QRX OS One 64" "$SRC/rom/filesys/ram/mmakefile.src" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-ram-handler.patch"
# posixc: 4096 descriptors a program instead of 128 (Chromium under qrx-win64 and qrx-x64 keeps hundreds open)
grep -q "512 \* 8" "$SRC/compiler/crt/posixc/__fdesc.c" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-posixc-fds.patch"
# Zune's external Scrollgroup.mui answers OM_GET (MUIA_Scrollgroup_Contents; RapaGUI's Vault asks for it)
grep -q "QRX OS One 64" "$SRC/workbench/libs/muimaster/classes/scrollgroup.conf" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-zune-scrollgroup.patch"
# Zune's Scrollgroup honours MUIA_Scrollgroup_FreeHoriz/FreeVert: no scrolling in a direction that
# is not free, the group takes the contents' size there (oybED's sideways-scrolling tab bar took
# half the window)
grep -q "QRX OS One 64" "$SRC/workbench/libs/muimaster/classes/scrollgroup.c" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-zune-scrollgroup-free.patch"
# Zune's List reads MUI 4/5's format keywords (COL, HIDDEN, px widths, SORTABLE...) and MUIA_List_SortColumn
grep -q "LIST_MAXCOLUMNS" "$SRC/workbench/libs/muimaster/classes/list.c" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-zune-list-format.patch"
# AHI for m68k64: its config.sub and configure know the target, the mode files build with clang's
# assembler, the 32-bit tags of the mode files are read right on a big-endian 64-bit CPU, and
# Drivers/QRXHost (qrxhost.audio from qrxahi/) is built with the other drivers
# Zune's Dtpic.mui reads the ARGB pixels of a picture with an alpha channel by bytes: it took them
# as ULONGs with alpha in the low byte, which on this big-endian CPU read blue as alpha (PNG
# toolbar icons drawn with their transparent pixels' colour, as pale squares)
grep -q "QRX OS One 64" "$SRC/workbench/libs/muimaster/classes/dtpic.c" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-zune-dtpic-be.patch"
# Zune's get() macro (muimaster, NList, TextEditor): the value converted to the storage's type, not
# overlaid in a union, which on a big-endian 64-bit CPU left a LONG with the IPTR's upper half (0):
# Balance always vertical, Scrollgroup without its virtual size
grep -q "QRX OS One 64" "$SRC/workbench/libs/muimaster/macros.h" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-zune-get-be64.patch"
# dos.library's LoadSeg() gives MorphOS/AmigaOS 4/68k programs the segments of their runner
# (QRXMorphOS, QRXOS4, QRXOS3), so they start by name in a shell and from the Workbench
grep -q ForeignRunner "$SRC/rom/dos/loadseg.c" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-foreign-programs.patch"
# ... except Amiga bitmap fonts: diskfont.library loads FONTS:name/size with LoadSeg() as data
# (a DiskFontHeader in the first hunk); handed to QRXOS3, no bitmap font would ever open
grep -q "Amiga bitmap font" "$SRC/rom/dos/loadseg.c" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-foreign-fonts.patch"
# One look for all windows: ChangeDecoration() rebinds open windows at once, DECORATION_DEFAULT
# returns to bare Intuition, C:Decoration BUILTIN (the desktop's look switch, themes/make-themes.py)
grep -q GadgetsOnLeft "$SRC/workbench/c/Decoration/config.h" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-intuition-decor-switch.patch"
# The language modules (german.language...) build without the link libraries of AROSTCP, which
# have no m68k64 build: a target of their own, -qrx (the Locale editor and locale.library need them)
grep -q workbench-locale-languages-qrx "$SRC/workbench/locale/languages/mmakefile.src" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-locale-languages.patch"
# console.device: the ANSI colour and cursor sequences of terminal programs (nextvi)
grep -q 'QRX: the extended colours' "$SRC/rom/devs/console/consoleclass.c" ||
  patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-console-ansi.patch"
AHI_NEW=0
grep -q m68k64 "$SRC/workbench/devs/AHI/config.sub" ||
  { patch -d "$SRC" -p1 --forward < "$HERE/aros-5b5fd4c-qrx-ahi-m68k64.patch"; AHI_NEW=1; }

# 2. configure
B="$W/build-qrx"
mkdir -p "$B"
cd "$B"
[ -f config.status ] || CC=gcc CXX=g++ "$SRC/configure" --target=qrx-m68k64 --with-toolchain=llvm \
    --with-aros-toolchain=yes --with-aros-toolchain-install="$TC" --disable-crosstools
# a removed gen/ (a rebuild from scratch with a kept config.status) loses the generated configs;
# config.status and features.status write them again
[ -f bin/native-m68k64/gen/config/target.cfg ] || ./config.status
[ -f bin/native-m68k64/gen/config/compiler.cfg ] || [ ! -f config/features.status ] ||
  (cd config && ./features.status)
J="-j${QRX_BUILD_JOBS:-4}"
# AROS' parallel make sometimes races copying the same header twice ("File exists"), and a -quick
# target can stop with "Error 20" while generating includes, its include/{proto,clib,defines,inline}
# directories under gen/ missing (README). A failed step runs again with one job, up to eight
# times, after making the directories its error names.
# MetaMake answers a target it does not know with "Nothing known about target" and exit code 0.
# That happens when its mmake.cache lacks part of the tree (a fresh tree's first parallel scans
# left out workbench/fs: qrxpipe-handler and qrxhostfs-handler were silently not built); it only
# scans a directory again when its time stamp changes, so the cache is dropped and the step run
# again, which scans the whole tree.
mk() {
  echo "== gmake $*"
  local try out
  out=$(mktemp)
  # (the exit code through a file: under set -e and pipefail a failing gmake | tee would end the script)
  { rc=0; gmake $J "$@" 2>&1 || rc=$?; echo "$rc" > "$out.rc"; } | tee "$out"
  if [ "$(cat "$out.rc")" = 0 ]; then
    if ! grep -q "Nothing known about target" "$out"; then rm -f "$out" "$out.rc"; return; fi
    echo "== MetaMake does not know a target: mmake.cache scanned again"
    rm -f mmake.cache
    if gmake -j1 "$@" 2>&1 | tee "$out" && [ "${PIPESTATUS[0]}" = 0 ]; then
      if grep -q "Nothing known about target" "$out"; then
        echo "MetaMake knows no target $* (in no mmakefile of the tree)" >&2; rm -f "$out" "$out.rc"; return 1
      fi
      rm -f "$out" "$out.rc"; return
    fi
  fi
  rm -f "$out" "$out.rc"
  for try in 1 2 3 4 5 6 7 8; do
    echo "== again with one job ($try): $*"
    out=$(mktemp)
    if gmake -j1 "$@" 2>&1 | tee "$out"; then
      [ "${PIPESTATUS[0]}" = 0 ] && { rm -f "$out"; return; }
    fi
    # .../gen/<module>/include/proto/<name>.h: No such file or directory, or the bare path
    # .../include/proto/<name> just before an Error 20 (path components may hold dots, as in
    # gen/workbench/c/shellcommands.kernel; the progress dots before the path do not start with /)
    { grep -oE '(/[A-Za-z0-9_.+-]+)+/include/proto/[A-Za-z0-9_]+(\.h: No such file)?' "$out" || true; } | sed 's|/proto/[^/]*$||' | sort -u |
      while read -r d; do mkdir -p "$d/proto" "$d/clib" "$d/defines" "$d/inline"; done
    rm -f "$out"
  done
  return 1
}

# 3. the kernel and the kickstart modules
# MetaMake and the first step with one job: parallel runs of MetaMake's configure, of
# config/features.status and of the include copies in the same tree race ("PACKAGE_VERSION
# undeclared" in mmake.c, "syntax error near fi" in features.status, exec/types.h not found),
# and the retries in mk cannot repair a broken config.h or features.status
[ -x bin/linux-x86_64/tools/mmake ] || gmake -j1 "$B/bin/linux-x86_64/tools/mmake"
gmake -j1 kernel-utility
mk kernel-utility kernel-qrx-m68k64
mk linklibs-romhack kernel-dos kernel-timer kernel-bootloader kernel-shell
# dosboot links hiddstubs, which README's order only builds later with the graphics (on a tree
# built step by step it was already there)
mk linklibs-hiddstubs
mk kernel-expansion-quick kernel-econsole-quick kernel-dosboot-quick kernel-shellcommands-quick
mk kernel-aros-quick kernel-lddemon-quick kernel-filesystem-quick kernel-fs-afs-quick kernel-qrxdisk-quick
# ADF/HDF images (QRXMount): fdsk.device, the SmartFileSystem and PFS3 handlers (afs-handler is above)
mk workbench-devs-fdsk-quick kernel-fs-sfs-quick kernel-fs-pfs3-quick
# RAM: in the kickstart (ram-handler makes its DOS node itself)
mk kernel-fs-ram-quick
mk compiler-m-m68k64 compiler-m-quick compiler-stdlib-m68k64 compiler-stdlib-quick \
   compiler-crt-m68k64 compiler-crt-quick
mkdir -p bin/native-m68k64/AROS/Development/lib
cp "$TC/lib/generic/libclang_rt.builtins-m68k64.a" bin/native-m68k64/AROS/Development/lib/
mk kernel-battclock-native-m68k64-qrx kernel-battclock-quick
mk workbench-libs-uuid-quick workbench-libs-iffparse-quick workbench-libs-locale-quick
# clipboard.device (DEVS:): Clip, iffparse's OpenClipboard(), Zune's cut and paste
mk workbench-devs-clipboard-quick
mk workbench-c-quick workbench-c-sh-quick workbench-c-private-quick
# 4. the screen: graphics, Intuition and the board's framebuffer driver
mk kernel-oop kernel-graphics kernel-intuition kernel-hidd kernel-hidd-gfx kernel-layers kernel-keymap
mk kernel-input-quick kernel-console-quick kernel-keyboard-quick kernel-gameport-quick kernel-fs-con-quick
mk kernel-hidd-input kernel-hidd-kbd kernel-hidd-mouse kernel-hidd-ec64gfx-quick workbench-libs-cgfx-quick
mk workbench-libs-gadtools-quick workbench-libs-workbench workbench-libs-diskfont-quick
# 5. zlib: the fetched port has an empty zconf.h; take zconf.h.in, with unistd.h and stdarg.h on
mk zlib-fetch
Z=bin/native-m68k64/Ports/zlib/zlib
cp "$Z/zconf.h.in" "$Z/zconf.h"
sed -i 's|^#ifdef HAVE_UNISTD_H .*|#if 1|; s|^#ifdef HAVE_STDARG_H .*|#if 1|' "$Z/zconf.h"
mk linklibs-z-static workbench-libs-z-quick
# PNG pictures for C:Decoration's window themes: png.library, the datatypes and their descriptors,
# Decoration itself and AddDataTypes (Startup-Sequence registers DEVS:DataTypes with it)
mk workbench-libs-png-linklib workbench-libs-png-quick workbench-devs-datatypes
# (picture.datatype and png.datatype by name too: Zune's Dtpic.mui loads the PNG toolbar icons of
# MUI programs through them, Amplitude and Resonance; the descriptors need their target drawers)
mkdir -p bin/native-m68k64/AROS/Devs/DataTypes bin/native-m68k64/AROS/Storage/DataTypes
mk workbench-datatypes-picture-quick workbench-datatypes-png-quick workbench-devs-datatypes-quick
# WebP pictures: AROS' webp.datatype with libwebp 1.5.0 (fetched from storage.googleapis.com);
# src/webp/config.h first, the libraries' objects include it (QRXMorphOS/QRXOS3 programs, Dtpic)
mk linklibs-webp-fetch workbench-datatypes-webp-generated
mk datatypes-webp-linklibs-sharpyuv datatypes-webp-linklibs-webputils-quick datatypes-webp-linklibs-webpdsp-quick \
   datatypes-webp-linklibs-webpdecode-quick datatypes-webp-linklibs-webpencode-quick
mk workbench-datatypes-webp-quick workbench-devs-datatypes-quick
mk workbench-c-decoration-quick workbench-c-adddatatypes-quick
# coolimages.library links the coolimagesstatic linklib (likewise not in README's order)
mk linklibs-coolimagesstatic
mk workbench-libs-asl-catalogs workbench-libs-coolimages-quick workbench-libs-asl-quick
# PIPE: for QRX OS One 64 (aros-qrx/qrxpipe; AROS's own workbench/fs/pipe does not start here)
mkdir -p "$SRC/workbench/fs/qrxpipe"
cp "$HERE/qrxpipe/mmakefile.src" "$HERE/qrxpipe/qrxpipe-handler.c" "$SRC/workbench/fs/qrxpipe/"
mk workbench-fs-qrxpipe
# HOST: and the system on a host directory (aros-qrx/qrxhostfs; host service 12 of the board)
mkdir -p "$SRC/workbench/fs/qrxhostfs"
cp "$HERE/qrxhostfs/mmakefile.src" "$HERE/qrxhostfs/qrxhostfs-handler.c" "$SRC/workbench/fs/qrxhostfs/"
mk workbench-fs-qrxhostfs
# the same handler as the kickstart module qrxsys (DosType QHF\1): the system boots from a host
# directory when the board shares one (qrxdisk.device's boot node HFS0:)
mkdir -p "$SRC/arch/m68k64-native/qrx/qrxhostfs"
cp "$HERE/qrxhostfs/module/mmakefile.src" "$HERE/qrxhostfs/module/qrxsys.conf" "$HERE/qrxhostfs/qrxhostfs-handler.c" \
   "$SRC/arch/m68k64-native/qrx/qrxhostfs/"
mk kernel-fs-qrxhostfs
# Zune (MUI): muimaster.library and the libraries it opens (rexxsyslib, commodities, datatypes,
# icon). It works only with the STACKED patch: without it every DoMethod() message reaches the
# dispatcher with MethodID 0 on this big-endian 64-bit CPU.
mk workbench-libs-rexxsyslib-quick workbench-libs-commodities-quick workbench-libs-datatypes-quick \
   workbench-libs-icon-quick
mk workbench-libs-muimaster-catalogs-quick workbench-libs-muimaster-quick
# Zune's classes outside the library (AROS/Classes/Zune): what MUI programs of AmigaOS 4 and
# MorphOS ask for most (QRXOS4 and QRXMorphOS put their MUI calls on Zune)
mk workbench-classes-zune-balance-quick workbench-classes-zune-virtgroup-quick \
   workbench-classes-zune-scrollgroup-quick workbench-classes-zune-radio-quick \
   workbench-classes-zune-title-quick workbench-classes-zune-popasl-quick \
   workbench-classes-zune-poppen-quick workbench-classes-zune-floattext-quick
mk workbench-classes-zune-aboutmui-quick workbench-classes-zune-boopsi-quick \
   workbench-classes-zune-coloradjust-quick workbench-classes-zune-colorfield-quick \
   workbench-classes-zune-popframe-quick workbench-classes-zune-popimage-quick \
   workbench-classes-zune-settingsgroup-quick workbench-classes-zune-volumelist-quick \
   workbench-classes-zune-dirlist-quick workbench-classes-zune-poplist-quick \
   workbench-classes-zune-popscreen-quick workbench-classes-zune-crawling-quick \
   workbench-classes-zune-levelmeter-quick
# (one at a time: their makefiles race each other when run together)
for c in dtpic palette process knob; do mk workbench-classes-zune-$c-quick; done
# The AROS preferences editors (Zune) that QRX Settings opens (desktop/QRXDesktopPrefs.c), and the
# country files of the Locale editor. The -quick targets leave out their catalog headers and the
# images Locale and IControl compile in, so those come first; the full targets would pull in
# AROSTCP's link libraries, which do not build for m68k64. The languages (german.language...)
# come with the countries: one language for the system and all its compatibility layers
# (tools/qrxlocale/qrx_syslocale.h).
# (Palette is left out: its editor stops with a bus error on m68k64.)
for p in time font screenmode input pointer printer; do
    mk workbench-prefs-$p-catalogs-quick workbench-prefs-$p-quick
done
for p in locale icontrol; do
    mk workbench-prefs-$p-catalogs-quick workbench-prefs-$p-images workbench-prefs-$p-quick
done
mk workbench-locale-countries-quick workbench-locale-languages-qrx
# The Zune classes the editors are built on (PrefsEditor, SystemPrefsWindow for Locale and
# IControl, Clock and Calendar for Time, HotkeyString for IControl) and codesets.library (Locale)
mk workbench-classes-zune-prefseditor-quick workbench-classes-zune-calendar-quick \
   workbench-classes-zune-clock-quick workbench-classes-zune-hotkeystring-class-quick
for c in prefswindow systemprefswindow; do
    mk workbench-classes-zune-$c-catalogs-quick workbench-classes-zune-$c-quick
done
mk workbench-libs-codesets-library-quick
mk classes-zune-nlist-class-quick classes-zune-nlistview-class-quick \
   classes-zune-nfloattext-class-quick classes-zune-nbalance-class-quick \
   classes-zune-nlisttree-class-quick classes-zune-nbitmap-class-quick
# Listtree.mcc and Busy.mcc (RapaGUI, Hollywood's MUI plugins: Vault, Video Vortex)
for c in listtree busy; do mk workbench-classes-zune-$c; done
# Lamp.mcc (LumiSMB's status lamps)
mk workbench-classes-zune-lamp-quick
# Calltips, Aboutbox, Lamp, TextEditor and BetterString.mcc: Odyssey and Vault (OS4) ask for them
for c in calltips aboutbox lamp; do mk workbench-classes-zune-$c-quick; done
mk workbench-classes-zune-texteditor-class-quick workbench-classes-zune-betterstring-class-quick
# HotkeyString.mcc, NBitmap.mcc: AmiScord (MUI Discord client) asks for them
mk workbench-classes-zune-hotkeystring-class-quick
# Calendar.mcc, Clock.mcc and Rawimage.mcc (MUI 4's raw images): the rest of AROS' Zune classes
# that MorphOS programs ask for
mk workbench-classes-zune-calendar
mk workbench-classes-zune-clock-quick workbench-classes-zune-rawimage-quick
# TheBar.mcc, TheBarVirt.mcc, TheButton.mcc, TheBar.mcp (LGPL, github.com/amiga-mui/thebar):
# MUI toolbars, LumiSnap asks for them. Fetched once into contrib/zune/classes/thebar of the tree;
# its own mccinit.c predates AROS' three-argument AROS_SLIB_ENTRY, so the one of TextEditor.mcc
# goes in its place and the classes build with AROS_ABI_V1 (as TextEditor's). The result goes to
# AROS/Classes/Zune, where ../build-qrxos64.sh takes Zune's classes from.
TB="$SRC/contrib/zune/classes/thebar"
TB_REV=7bddc421b40a3aa6e118cf3c453901a2c8492965
if [ ! -f "$TB/mmakefile.src" ]; then
  rm -rf "$TB.fetch"
  if git clone -q https://github.com/amiga-mui/thebar.git "$TB.fetch" &&
     git -C "$TB.fetch" checkout -q "$TB_REV"; then
    rm -rf "$TB.fetch/.git"; mkdir -p "$(dirname "$TB")"; mv "$TB.fetch" "$TB"
  else
    rm -rf "$TB.fetch"; echo "WARNING: TheBar could not be fetched; TheBar.mcc is left out" >&2
  fi
fi
if [ -f "$TB/mmakefile.src" ]; then
  cmp -s "$SRC/workbench/classes/zune/texteditor/include/mccinit.c" "$TB/include/mccinit.c" ||
    cp "$SRC/workbench/classes/zune/texteditor/include/mccinit.c" "$TB/include/mccinit.c"
  for f in mcc/mmakefile.src mcp/mmakefile.src mcc/button/mmakefile.src; do
    grep -q AROS_ABI_V1 "$TB/$f" || sed -i 's/-DNO_INLINE_STDARG/-DNO_INLINE_STDARG -DAROS_ABI_V1/' "$TB/$f"
  done
  # its method structures use "STACKED ULONG", which on the big-endian 64-bit CPU is the upper half
  # of the slot DoMethod() fills: every TheBar method read ID 0 (MUIM_TheBar_GetObject gave the
  # same button for every ID, LumiSnap's toolbar did nothing). STACKED_ULONG/STACKED_LONG put the
  # field in the half that holds the value (aros/cpu.h); idempotent.
  grep -rlE 'STACKED +(ULONG|LONG|Tag) [^*]' "$TB" --include=*.h --include=*.c | while read -r f; do
    sed -i -E 's/STACKED +(ULONG|LONG) ([^*])/STACKED_\1 \2/g; s/STACKED +Tag ([^*])/STACKED_ULONG \1/g' "$f"
  done
  # TheButton's notification forwarder took the method's parameters from the slot after
  # FollowParams' own address, which STACKED_ULONG puts in the second half of its slot (every
  # parameter 4 bytes off: no toolbar button reached the program), and cloned them into an array
  # of ULONGs; the parameters follow the struct MUIP_Notify, in IPTRs
  sed -i 's/SharedAlloc(sizeof(ULONG)\*(notify->msg.FollowParams))/SharedAlloc(sizeof(IPTR)*(notify->msg.FollowParams))/;
          s/(IPTR \*)(((IPTR)&notify->msg.FollowParams)+sizeof(IPTR))/(IPTR *)((IPTR)\&notify->msg + sizeof(struct MUIP_Notify))/' \
      "$TB/mcc/button/class.c"
  for c in thebar-mcc thebar-mccv thebar-mcp thebutton-mcc; do mk contrib-zune-classes-$c-quick; done
  mkdir -p bin/native-m68k64/AROS/Classes/Zune
  cp bin/native-m68k64/AROS/Extras/Zune/MCC_TheBar/Classes/Zune/* bin/native-m68k64/AROS/Classes/Zune/
fi
# AHI: ahi.device, AddAudioModes, the AHI prefs (Zune), the AUDIO: handler and qrxhost.audio, the
# driver for the board's sound ring (qrxahi/, see README.md "AHI"). The driver goes into AHI's
# tree as Drivers/QRXHost; AHI builds with its own configure and make, which run again when the
# patch was new or a driver file changed (its .configured and .installed stamps go).
QH="$SRC/workbench/devs/AHI/Drivers/QRXHost"
AG=bin/native-m68k64/gen/workbench/devs/AHI
mkdir -p "$QH"
for f in Makefile.in QRXHOST.s DriverData.h qrxhost-main.c version.ver version.rev version.date; do
  cmp -s "$HERE/qrxahi/$f" "$QH/$f" || { cp "$HERE/qrxahi/$f" "$QH/$f"; rm -f "$AG/.installed"; }
done
{ [ "$AHI_NEW" = 1 ] || [ ! -f "$AG/Drivers/QRXHost/Makefile" ]; } && rm -f "$AG/.configured" "$AG/.installed"
mk workbench-devs-AHI-subsystem-quick
# QRXAHITest (AROS/C): 440 Hz through the device, 660 Hz through AHI_AllocAudio (README.md "AHI")
PATH="$B/bin/linux-x86_64/tools:$PATH" "$TC/bin/clang" --sysroot bin/native-m68k64/AROS/Development \
  -L"$TC/lib/generic" -O2 -w -o bin/native-m68k64/AROS/C/QRXAHITest "$HERE/qrxahi/QRXAHITest.c"
# Classes/Gadgets (colorwheel, gradientslider: palette prefs, MUI programs) and Commodities Exchange
mk workbench-gadgets-colorwheel-quick workbench-gadgets-gradientslider-quick
mk workbench-tools-commodities-catalogs-quick workbench-tools-commodities-quick
if [[ "${QRX_BUILD_PTHREAD:-0}" == 1 ]]; then
  mk pthread-includes-copy linklibs-pthread
  # the builtins again, now with the SDK: emutls.c (thread_local) needs the pthread headers
  bash "$HERE/../ec64-llvm/build-builtins.sh" "$LB" "$LS" "$TC/lib/generic" "$B/bin/native-m68k64/AROS/Development"
  cp "$TC/lib/generic/libclang_rt.builtins-m68k64.a" bin/native-m68k64/AROS/Development/lib/
fi
echo "QRX OS One 64 built: $B/bin/native-m68k64"
