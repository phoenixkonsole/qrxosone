#!/usr/bin/env bash
# First test of LibreOffice in the QRX OS One 64 guest, without a window: the App Store archive
# installed as APPS:libreoffice on an FFS disk, then
#   soffice.bin --headless --convert-to pdf --outdir /T /SYS/hello.txt
# on the EC64 reference machine (qrxboot, two cores, 2 GB: qrxboot boots with up to 2048 MB). Prints the end of the guest console;
# the test passes when "List T:" in the guest shows hello.pdf. qrxboot prints the guest console only when the
# machine stops (guest.txt); while it runs, the console grows in <work dir>/live.txt (QRXBOOT_LIVE, qrxboot of
# 2026-11-29 or later).
#   QRXBOOT=<engine build>/qrxboot [QRX_CORES=2] [QRX_RAM_MB=2048] run-headless.sh ARCHIVE.tar.xz [work dir] [seconds]
set -Eeuo pipefail
. "$(dirname "$0")/../env.sh"
ARCHIVE=${1:?usage: run-headless.sh ARCHIVE.tar.xz [work dir] [seconds]}
W="${2:-$(mktemp -d)}"; SECS=${3:-7200}; mkdir -p "$W"
B="$QRX_OPT/native-m68k64"; A="$B/AROS"; CORE="$B/gen/rom/boot/core.elf"
QRXBOOT="${QRXBOOT:?set QRXBOOT to the qrxboot of the engine build}"
SYS="$W/sys"; rm -rf "$SYS"; mkdir -p "$SYS/C" "$SYS/Libs" "$SYS/S" "$SYS/T" "$SYS/Apps" "$SYS/Prefs/Env-Archive"
echo m68k64 > "$SYS/AROS.boot"
cp "$A"/Libs/*.library "$SYS/Libs/"
cp "$A"/C/* "$SYS/C/"
tar -xJf "$ARCHIVE" -C "$SYS/Apps"
# the test disk is FFS (DOS\1): names up to 30 characters. 19 files of the package have longer ones
# (dialog .ui files, templates; up to 37 characters); without a window they are not used.
find "$SYS/Apps" -depth ! -type d | awk -F/ 'length($NF) > 30' | tee "$W/long-names.txt" | while read -r f; do rm -f "$f"; done
echo "left out (names > 30 characters): $(wc -l < "$W/long-names.txt")"
# fontconfig names its cache files "<md5>-be64.cache-9" (45 characters, its temporary files 56): on FFS the
# AROS 64 of 2026-11-24 crashed its file system handler on them (fixed on this branch, 21aa2dd: an error
# now). On the test disk fontconfig keeps no cache; the package itself is unchanged.
sed -i '/<cachedir/d' "$SYS/Apps/libreoffice/etc/fonts/fonts.conf"
printf 'Hello from LibreOffice on QRX OS One 64.\nZweite Zeile: Grüße.\n' > "$SYS/hello.txt"
cat > "$SYS/S/Startup-Sequence" <<'EOF'
SetClock LOAD
Assign APPS: SYS:Apps
Assign T: SYS:T
Assign ENVARC: SYS:Prefs/Env-Archive
Stack 16000000
Echo "Startup-Sequence done"
EOF
# SEGRUN=1: started through SegRun (tests/segrun.c), which prints the segment addresses for a crash PC
RUN=APPS:libreoffice/program/soffice.bin
if [ -n "${SEGRUN:-}" ]; then
  "$GIMP_TOOLS/cross/m68k64-aros-cc" -O1 "$(dirname "$0")/segrun.c" -o "$SYS/Apps/libreoffice/program/SegRun"
  RUN="APPS:libreoffice/program/SegRun $RUN"
fi
# QRX_GUEST_C: programs copied into C: (e.g. build-salprobe.sh's); QRX_GUEST_PRE: guest commands
# (separated by ";") before LibreOffice
for f in ${QRX_GUEST_C:-}; do cp "$f" "$SYS/C/"; done
PRE=""; [ -n "${QRX_GUEST_PRE:-}" ] && PRE="$(printf '%s' "$QRX_GUEST_PRE" | sed 's/ *; */\\n/g')\\n"
size_mb=$(( $(du -sm "$SYS" | cut -f1) + 60 ))
python3 -I "$QRX_REPO/tools/armithlon/aros-qrx/boot/mkffsimg.py" "$SYS" "$W/lo.img" "$size_mb" QRXSYS >/dev/null
echo "disk: $size_mb MB"
CMD="$PRE$RUN"' --headless --convert-to pdf --outdir /T /SYS/hello.txt\nList T:\nshutdown\n'
QRXBOOT_LIVE="${QRXBOOT_LIVE:-$W/live.txt}" \
QRXBOOT_DISK="$W/lo.img" QRXBOOT_CMDLINE="econsole-startup" QRXBOOT_INPUT="$CMD" \
  "$QRXBOOT" "$CORE" "$SECS" ${QRX_CORES:-2} ${QRX_RAM_MB:-2048} "$A/Libs/utility.library" "$A/Libs/aros.library" "$A/boot/native/Devs/battclock.resource" \
  "$A/boot/native/Devs/timer.device" "$A/boot/native/Libs/expansion.library" "$A/Devs/bootloader.resource" \
  "$A/Libs/dos.library" "$A/Devs/lddemon.resource" "$A/L/econsole-handler" "$A/Devs/FileSystem.resource" \
  "$A/L/afs-handler" "$A/Devs/qrxdisk.device" "$A/Devs/shell.resource" "$A/Devs/shellcommands.resource" \
  "$A/Devs/dosboot.resource" > "$W/guest.txt" 2>&1 || true
tail -40 "$W/guest.txt"
grep -q "hello.pdf" "$W/guest.txt"
