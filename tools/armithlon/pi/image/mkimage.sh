#!/usr/bin/env bash
# The SD card image of the QRX ARMithlon Pi 4 appliance: one file to write to a card.
#   p1 FAT32 "QRXBOOT" 512 MiB: Pi firmware (start4.elf, fixup4.dat), kernel8.img, device tree,
#                              overlays, config.txt, cmdline.txt, qrx.txt; room for QRX OS One 64
#                              (qrx64/ and QRXOS64.img, copied from the Mac bundle)
#   p2 ext4  "qrxroot":        the root file system of mkrootfs.py (grows to the card on first start)
# mkimage.sh ROOTFS KERNELDIR FIRMWAREDIR OUT.img [QRX64-KICKSTART-DIR QRXOS64.img|- [EXTRA-BOOT-FILE...]]
#   KERNELDIR   output of kernel/build-kernel.sh;  FIRMWAREDIR  .../usr/lib/linux-firmware-raspi
#   QRXOS64.img "-" when QRX OS One 64's system is in ROOTFS/data/qrx64 (booted through hostfs)
set -Eeuo pipefail
ROOT="$1"; K="$2"; FW="$3"; IMG="$4"
Q64="${5:-}"; Q64IMG="${6:-}"   # optional: QRX OS One 64's kickstart dir (core.elf, modules.txt) and QRXOS64.img
EXTRA=("${@:7}")
HERE="$(cd "$(dirname "$0")" && pwd)"
W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT
MiB=$((1024 * 1024)); BOOT_MB=512

# boot partition
mkdir -p "$W/boot/overlays"
cp "$FW/start4.elf" "$FW/fixup4.dat" "$W/boot/"
cp "$K/kernel8.img" "$K/bcm2711-rpi-4-b.dtb" "$W/boot/"
cp "$K"/overlays/* "$W/boot/overlays/"
cp "$HERE/boot/config.txt" "$HERE/boot/cmdline.txt" "$HERE/boot/qrx.txt" "$W/boot/"
# QRX_HDMI2=1 selects the socket farther from USB-C for adapters without reliable EDID.
if [[ ${QRX_HDMI2:-0} == 1 ]]; then
  sed -i 's/HDMI-A-1:1920x1080@60D/HDMI-A-2:1280x720@60D/' "$W/boot/cmdline.txt"
  sed -i '/^# HDMI:/,/^hdmi_force_hotplug=1/d' "$W/boot/config.txt"
  printf '\n# Second micro-HDMI port, 720p60\nhdmi_force_hotplug:1=1\nhdmi_group:1=1\nhdmi_mode:1=4\n' >> "$W/boot/config.txt"
fi
truncate -s $((BOOT_MB * MiB)) "$W/boot.img"
mkfs.vfat -F 32 -n QRXBOOT "$W/boot.img" >/dev/null
if [ -n "$Q64" ]; then
  mkdir -p "$W/boot/qrx64"
  cp "$Q64"/* "$W/boot/qrx64/"
  [ -n "$Q64IMG" ] && [ "$Q64IMG" != - ] && cp "$Q64IMG" "$W/boot/QRXOS64.img"
fi
[ ${#EXTRA[@]} -eq 0 ] || cp "${EXTRA[@]}" "$W/boot/"
mcopy -s -i "$W/boot.img" "$W"/boot/* ::/

# root partition: the files plus a quarter, at least 256 MiB free, whole MiB
used=$(du -s --block-size=1M "$ROOT" | cut -f1)
size=$(( used + used / 4 + 256 ))
truncate -s $((size * MiB)) "$W/root.img"
mkfs.ext4 -q -F -L qrxroot -m 1 -d "$ROOT" "$W/root.img"
# QRX_MKIMAGE_FREE_ROOT=1: the root tree is not needed any more (respin.py's own copy), which
# keeps the peak disk use at two copies of the system when it ships many programs
[ "${QRX_MKIMAGE_FREE_ROOT:-0}" = 1 ] && rm -rf "$ROOT"

# the card: MBR, p1 at 4 MiB, p2 right after it
start1=$((4 * MiB / 512)); n1=$((BOOT_MB * MiB / 512)); start2=$((start1 + n1)); n2=$((size * MiB / 512))
rm -f "$IMG"
truncate -s $(( (start2 + n2) * 512 )) "$IMG"
printf 'label: dos\n%s,%s,c,*\n%s,%s,83\n' "$start1" "$n1" "$start2" "$n2" | sfdisk -q "$IMG"
dd if="$W/boot.img" of="$IMG" bs=512 seek=$start1 conv=notrunc,sparse status=none
dd if="$W/root.img" of="$IMG" bs=512 seek=$start2 conv=notrunc,sparse status=none
sha256sum "$IMG" > "$IMG.sha256"
echo "image: $IMG ($(( (start2 + n2) * 512 / MiB )) MiB, root $size MiB)"
