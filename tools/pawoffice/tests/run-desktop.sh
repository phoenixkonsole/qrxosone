#!/bin/bash
# PawOffice on the QRX desktop: QRX OS One 64 on the EC64 machine (qrx_ec64_run, no host window,
# 2 cores, 2 GB), booted from a host directory (hostfs) with QRXDesktop, PawOffice installed in
# APPS:pawoffice from its App Store archive and started after the desktop. Screenshots as PPM.
#   run-desktop.sh ARCHIVE SECONDS OUT-PREFIX [document]
# writes OUT-PREFIX-<T>.ppm every QRX_EVERY seconds (60), OUT-PREFIX-end.ppm and OUT-PREFIX.log (console).
# The system tree is a copy of the desktop archive's System64 (prebuilt-toolchains:
# qrxos64-desktop-*.tar.xz, QRX_DESKTOP = its qrxos64/ directory) with the libraries and commands of
# the AROS 64 PawOffice was built against (QRX_AROS64, its native-m68k64), and that AROS 64's kernel
# and kickstart modules. QRX_EC64_RUN: qrx_ec64_run of this branch's engine. QRX_VIEW: screen size
# (1280x900). The document (default: a short German letter as RTF) is opened in Writer; PAW_ARGS
# replaces soffice.bin's arguments, SEGRUN=1 starts it through SegRun.
set -u
ARCHIVE=$1; SECS=$2; OUT=$3; DOC=${4:-}
HERE="$(cd "$(dirname "$0")" && pwd)"
. "$HERE/../env.sh"
B=${QRX_AROS64:?set QRX_AROS64 to the AROS 64 tree (native-m68k64)}; A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
DESK=${QRX_DESKTOP:?set QRX_DESKTOP to the qrxos64/ directory of the desktop archive}
RUN=${QRX_EC64_RUN:?set QRX_EC64_RUN to qrx_ec64_run}
W=${QRX_WORK:-$(mktemp -d)}; mkdir -p "$W"; SYS=$W/sys
rm -rf "$SYS"; cp -a "$DESK/System64" "$SYS"
# the AROS 64 PawOffice was linked against: its libraries and commands over the archive's
cp "$A"/Libs/*.library "$SYS/Libs/"
cp "$A"/C/* "$SYS/C/" 2>/dev/null
mkdir -p "$SYS/Apps" "$SYS/T" "$SYS/Prefs/Env-Archive"
rm -rf "$SYS/Apps/$PO_NAME"; tar -xJf "$ARCHIVE" -C "$SYS/Apps"
# the document: a short letter (RTF, Writer's own import) unless one is given
if [ -n "$DOC" ]; then cp "$DOC" "$SYS/Home/"; DOCNAME=$(basename "$DOC")
else
  DOCNAME=Willkommen.rtf
  cat > "$SYS/Home/$DOCNAME" <<'RTF'
{\rtf1\ansi\ansicpg1252\deff0{\fonttbl{\f0\fswiss DejaVu Sans;}{\f1\froman DejaVu Serif;}}
{\colortbl;\red32\green64\blue128;}
\paperw11906\paperh16838\margl1417\margr1417\margt1417\margb1134
\pard\sa240\f0\fs40\cf1\b Willkommen bei PawOffice\b0\cf0\par
\pard\sa160\f1\fs24 PawOffice ist die B\'fcrosuite f\'fcr QRX OS One 64: Textverarbeitung, Tabellenkalkulation,
Pr\'e4sentationen, Zeichnungen und Formeln, nativ auf dem 68100EC64 mit zwei Kernen und Hardware-FPU.\par
\pard\sa160 PawOffice basiert auf LibreOffice 26.8.3.1 und \'f6ffnet und speichert OpenDocument- und Microsoft-Office-Dateien.\par
\pard\sa80\f0\fs26\b Was drin ist\b0\par
\pard\fi-283\li283\sa60\f1\fs24 \bullet\tab Writer f\'fcr Briefe, Berichte und B\'fccher\par
\bullet\tab Calc f\'fcr Tabellen und Diagramme\par
\bullet\tab Impress und Draw f\'fcr Pr\'e4sentationen und Grafiken\par
\bullet\tab Export als PDF\par
\pard\sa160\par Viel Spa\'df!\par
}
RTF
fi
# SEGRUN=1: started through SegRun (segrun.c): a crash prints the PC and the stack as .text offsets
RUNNER="APPS:$PO_NAME/program/soffice.bin "
if [ -n "${SEGRUN:-}" ]; then
  "$GIMP_TOOLS/cross/m68k64-aros-cc" -O1 "$HERE/segrun.c" -o "$SYS/Apps/$PO_NAME/program/SegRun"
  RUNNER="APPS:$PO_NAME/program/SegRun APPS:$PO_NAME/program/soffice.bin "
fi
cat >> "$SYS/S/Startup-Sequence" <<SEQ
; PawOffice (tools/pawoffice/tests/run-desktop.sh)
Assign >NIL: ENVARC: SYS:Prefs/Env-Archive
Wait 5
Stack 16000000
Set LANG ${PAW_LANG:-de_DE.UTF-8}
CD APPS:$PO_NAME/program
$RUNNER${PAW_ARGS:---nologo --norestore /SYS/Home/$DOCNAME}
Echo "PawOffice ended, RC \$RC"
SEQ
set --
for m in Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource boot/native/Devs/timer.device \
         boot/native/Libs/expansion.library Devs/bootloader.resource Libs/dos.library Devs/lddemon.resource \
         L/econsole-handler Devs/FileSystem.resource L/afs-handler L/qrxsys-handler Devs/qrxdisk.device \
         Devs/shell.resource Devs/shellcommands.resource Devs/dosboot.resource Libs/oop.library \
         Devs/Drivers/hiddclass.hidd Devs/Drivers/gfx.hidd Libs/graphics.library Libs/layers.library \
         Libs/keymap.library Devs/Drivers/inputclass.hidd Devs/Drivers/keyboard.hidd Devs/Drivers/mouse.hidd \
         Devs/input.device Devs/keyboard.device Devs/gameport.device Libs/intuition.library \
         Devs/console.device L/con-handler Libs/cybergraphics.library Devs/Drivers/ec64gfx.hidd; do
  set -- "$@" "$A/$m"
done
EVERY=${QRX_EVERY:-60}; CAPS=""
for ((t = EVERY; t < SECS; t += EVERY)); do CAPS="$CAPS${CAPS:+,}$t:$OUT-$(printf %04d $t).ppm"; done
"$RUN" --cores ${QRX_CORES:-2} --ram ${QRX_RAM_MB:-2048} --hostfs "$SYS" --cmdline econsole-startup --seconds "$SECS" \
  --host-view ${QRX_VIEW:-1280x900} --capture-at "$CAPS" --capture "$OUT-end.ppm" "$CORE" "$@" > "$OUT.log" 2>&1
grep -E "Software Failure|Task :|Error:|ERROR|aborted" "$OUT.log" | head -20
ls "$OUT"-*.ppm 2>/dev/null | tail -3
