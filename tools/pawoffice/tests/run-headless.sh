#!/usr/bin/env bash
# First test of PawOffice (LibreOffice) in the QRX OS One 64 guest, without a window: the App Store archive
# installed as APPS:pawoffice on an FFS disk, then
#   soffice.bin --headless --convert-to pdf --outdir /T /SYS/hello.txt
# on the EC64 reference machine (qrxboot, two cores, 2 GB: qrxboot boots with up to 2048 MB). Prints the end of the guest console;
# the test passes when "List T:" in the guest shows hello.pdf. qrxboot prints the guest console only when the
# machine stops (guest.txt); while it runs, the console grows in <work dir>/live.txt (QRXBOOT_LIVE, qrxboot of
# 2026-11-29 or later).
# QRX_HOSTFS=1: LibreOffice, T: and ENVARC: on a host directory (<work dir>/share) as HOST: (qrxhostfs-handler,
# host service 12 of this branch's qrxboot), with names of any length; the FFS disk only boots the system.
#   QRXBOOT=<engine build>/qrxboot [QRX_CORES=2] [QRX_RAM_MB=2048] run-headless.sh ARCHIVE.tar.xz [work dir] [seconds]
set -Eeuo pipefail
. "$(dirname "$0")/../env.sh"
ARCHIVE=${1:?usage: run-headless.sh ARCHIVE.tar.xz [work dir] [seconds]}
W="${2:-$(mktemp -d)}"; SECS=${3:-7200}; mkdir -p "$W"
B="${QRX_AROS64:-$QRX_OPT/native-m68k64}"; A="$B/AROS"; CORE="$B/gen/rom/boot/core.elf"   # QRX_AROS64: the AROS 64 tree
QRXBOOT="${QRXBOOT:?set QRXBOOT to the qrxboot of the engine build}"
SYS="$W/sys"; rm -rf "$SYS"; mkdir -p "$SYS/C" "$SYS/Libs" "$SYS/S" "$SYS/T" "$SYS/Apps" "$SYS/Prefs/Env-Archive"
echo m68k64 > "$SYS/AROS.boot"
cp "$A"/Libs/*.library "$SYS/Libs/"
cp "$A"/C/* "$SYS/C/"
if [ -n "${QRX_HOSTFS:-}" ]; then
  SH="$W/share"; APPDIR="$SH/Apps"; rm -rf "$SH"; mkdir -p "$SH/Apps" "$SH/T" "$SH/Prefs/Env-Archive" "$SYS/L" "$SYS/Devs/DOSDrivers"
  tar -xJf "$ARCHIVE" -C "$SH/Apps"
  # the handler from this branch's source, against the SDK this test boots
  H="$QRX_REPO/tools/armithlon/aros-qrx/qrxhostfs/qrxhostfs-handler.c"
  PATH="${QRX_HOSTTOOLS:-$QRX_OPT/linux-x86_64/tools}:$PATH" "$QRX_OPT/ec64-llvm-22.1.2/bin/clang" --target=m68k64-unknown-aros \
    --sysroot "$A/Development" -O2 -nostartfiles -nostdlib "$H" -o "$SYS/L/qrxhostfs-handler" \
    -L"$A/Development/lib" -lstdc.static -lamiga -lclang_rt.builtins-m68k64 2>/dev/null
  printf 'Handler = L:qrxhostfs-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\nStartup = "Host"\n' \
    > "$SYS/Devs/DOSDrivers/HOST"
  export QRXBOOT_HOSTFS="$SH"
  ASSIGNS='Assign L: SYS:L
Assign DEVS: SYS:Devs
Mount HOST:
Assign APPS: HOST:Apps
Assign T: HOST:T
Assign ENVARC: HOST:Prefs/Env-Archive'
else
  APPDIR="$SYS/Apps"
  tar -xJf "$ARCHIVE" -C "$SYS/Apps"
  # the test disk is FFS (DOS\1): names up to 30 characters. 19 files of the package have longer ones
  # (dialog .ui files, templates; up to 37 characters); without a window they are not used.
  find "$SYS/Apps" -depth ! -type d | awk -F/ 'length($NF) > 30' | tee "$W/long-names.txt" | while read -r f; do rm -f "$f"; done
  echo "left out (names > 30 characters): $(wc -l < "$W/long-names.txt")"
  # fontconfig names its cache files "<md5>-be64.cache-9" (45 characters, its temporary files 56): on FFS the
  # AROS 64 of 2026-11-24 crashed its file system handler on them (fixed on this branch, 21aa2dd: an error
  # now). On the test disk fontconfig writes no cache: its only cache directory, T:fontconfig, is not writable
  # (fontconfig skips it; without any <cachedir> it would add its defaults). The package itself is unchanged.
  sed -i -e '/<cachedir/d' -e 's|</fontconfig>|\t<cachedir>/T/fontconfig</cachedir>\n</fontconfig>|' "$SYS/Apps/pawoffice/etc/fonts/fonts.conf"
  ASSIGNS='Assign APPS: SYS:Apps
Assign T: SYS:T
MakeDir T:fontconfig
Protect T:fontconfig -w
Assign ENVARC: SYS:Prefs/Env-Archive'
fi
# QRX_DOC: the document to convert (default: a two-line text file); its PDF is <name>.pdf
# (QRX_TO: another target format, e.g. txt)
DOCFILE=hello.txt
if [ -n "${QRX_DOC:-}" ]; then DOCFILE=$(basename "$QRX_DOC"); cp "$QRX_DOC" "$SYS/$DOCFILE"
else printf 'Hello from LibreOffice on QRX OS One 64.\nZweite Zeile: Grüße.\n' > "$SYS/hello.txt"; fi
PDFNAME="${DOCFILE%.*}.${QRX_TO:-pdf}"
{ echo "SetClock LOAD"; echo "$ASSIGNS"; echo "Stack 16000000"; echo 'Echo "Startup-Sequence done"'; } > "$SYS/S/Startup-Sequence"
# SEGRUN=1: started through SegRun (tests/segrun.c), which prints the segment addresses for a crash PC
RUN=APPS:pawoffice/program/soffice.bin
if [ -n "${SEGRUN:-}" ]; then
  "$GIMP_TOOLS/cross/m68k64-aros-cc" -O1 "$(dirname "$0")/segrun.c" -o "$APPDIR/pawoffice/program/SegRun"
  RUN="APPS:pawoffice/program/SegRun $RUN"
fi
# QRX_GUEST_C: programs copied into C: (e.g. build-salprobe.sh's); QRX_GUEST_PRE: guest commands
# (separated by ";") before LibreOffice
for f in ${QRX_GUEST_C:-}; do cp "$f" "$SYS/C/"; done
PRE=""; [ -n "${QRX_GUEST_PRE:-}" ] && PRE="$(printf '%s' "$QRX_GUEST_PRE" | sed 's/ *; */\\n/g')\\n"
size_mb=$(( $(du -sm "$SYS" | cut -f1) + 60 ))
python3 -I "$QRX_REPO/tools/armithlon/aros-qrx/boot/mkffsimg.py" "$SYS" "$W/lo.img" "$size_mb" QRXSYS >/dev/null
echo "disk: $size_mb MB"
CMD="$PRE$RUN"' --headless --convert-to '"${QRX_TO:-pdf}"' --outdir /T /SYS/'"$DOCFILE"'\nList T:\nshutdown\n'
QRXBOOT_LIVE="${QRXBOOT_LIVE:-$W/live.txt}" \
QRXBOOT_DISK="$W/lo.img" QRXBOOT_CMDLINE="econsole-startup" QRXBOOT_INPUT="$CMD" \
  "$QRXBOOT" "$CORE" "$SECS" ${QRX_CORES:-2} ${QRX_RAM_MB:-2048} "$A/Libs/utility.library" "$A/Libs/aros.library" "$A/boot/native/Devs/battclock.resource" \
  "$A/boot/native/Devs/timer.device" "$A/boot/native/Libs/expansion.library" "$A/Devs/bootloader.resource" \
  "$A/Libs/dos.library" "$A/Devs/lddemon.resource" "$A/L/econsole-handler" "$A/Devs/FileSystem.resource" \
  "$A/L/afs-handler" "$A/Devs/qrxdisk.device" "$A/Devs/shell.resource" "$A/Devs/shellcommands.resource" \
  "$A/Devs/dosboot.resource" > "$W/guest.txt" 2>&1 || true
tail -40 "$W/guest.txt"
if [ -n "${QRX_HOSTFS:-}" ]; then ls -la "$SH/T"; [ -s "$SH/T/$PDFNAME" ]; else grep -q "$PDFNAME" "$W/guest.txt"; fi
