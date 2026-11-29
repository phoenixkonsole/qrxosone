#!/bin/bash
# Runs qrxcode-server in the QRX OS One 64 guest (qrxboot, AROS 64, EC64 cores) and tests its API
# from the build host while it runs: the guest's listen() goes through the board's host door, so
# the server is reachable on the host at 127.0.0.1:<port>. api-test.py makes the requests, the
# server ends by itself (--idle-exit) and the guest shuts down.
# Usage: run-guest-server.sh <qrxcode-server (m68k64)> [seconds]
# QRXBOOT: the qrxboot binary; QRX_AROS64: AROS 64's bin/native-m68k64 (default: the prebuilt
# toolchains' /opt/qrx-os-one/native-m68k64); QRX_CORES: cores (2); QRX_PORT: port (8340).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../../.." && pwd)"
PROG="${1:?usage: run-guest-server.sh <qrxcode-server> [seconds]}"; SECS="${2:-900}"
B=${QRX_AROS64:-/opt/qrx-os-one/native-m68k64}; A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
QRXBOOT=${QRXBOOT:-/opt/qrx-os-one/armx86/build/qrxboot}
PORT=${QRX_PORT:-8340}
BOOT="$REPO/tools/armithlon/aros-qrx/boot"
CLIENT=; W=$(mktemp -d); trap 'rm -rf "$W"; kill $CLIENT 2>/dev/null || true' EXIT
SYS=$W/sys; mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/L $SYS/Devs/DOSDrivers
echo m68k64 > $SYS/AROS.boot
for l in crt stdlib m locale iffparse uuid z1; do [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/; done
cp $A/C/* $SYS/C/
cp $A/L/qrxpipe-handler $SYS/L/
printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > $SYS/Devs/DOSDrivers/PIPE
printf 'SetClock LOAD\n' > $SYS/S/Startup-Sequence
cp "$PROG" $SYS/C/qrxcode-server
# the test tree: a project and a minimal page in place of the workbench (the file with an umlaut
# in its name is written through the API: mkffsimg.py hashes such names unlike the afs-handler)
mkdir -p $SYS/Work/proj/src $SYS/QRXCode/web/qrx $SYS/QRXCode/qrx-host
printf 'int main(void)\n{\n    return hello_world(42);\n}\n' > $SYS/Work/proj/src/main.c
printf 'Hallo QRX\nzweite Zeile mit hello_world\n' > $SYS/Work/proj/README.txt
printf '<html><meta id="vscode-workbench-web-configuration" data-settings="{{WORKBENCH_WEB_CONFIGURATION}}">{{WORKBENCH_WEB_BASE_URL}}</html>\n' > $SYS/QRXCode/web/qrx/workbench.html
printf '{"folderUri":"${FOLDER_URI}","port":${PORT}}\n' > $SYS/QRXCode/qrxcode.json
printf '{"name":"qrx-host"}\n' > $SYS/QRXCode/qrx-host/package.json
python3 -I $BOOT/mkffsimg.py $SYS $W/t.img ${QRX_IMG_MB:-48} QRXSYS >/dev/null
PRE='Assign L: SYS:L\nAssign DEVS: SYS:Devs\nAssign T: SYS:T\nMount DEVS:DOSDrivers/PIPE\nAssign Work: SYS:Work\nStack 1000000\n'
CMD="C:qrxcode-server --web SYS:QRXCode/web --ext SYS:QRXCode/qrx-host --config SYS:QRXCode/qrxcode.json --token guesttest --port $PORT --idle-exit 20 -v Work:proj"
# QRX_FS_TEST=<fs-test program>: run tests/fs-test.c's program on Work:proj instead (no network)
if [ -n "${QRX_FS_TEST:-}" ]; then
  cp "$QRX_FS_TEST" $SYS/C/fstest
  python3 -I $BOOT/mkffsimg.py $SYS $W/t.img ${QRX_IMG_MB:-48} QRXSYS >/dev/null
  CMD="C:fstest Work:proj"
  echo "(fs test)" > $W/client.txt
else
  python3 -I "$HERE/api-test.py" $PORT guesttest guest > $W/client.txt 2>&1 &
  CLIENT=$!
fi
mods=()
for m in Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource boot/native/Devs/timer.device \
         boot/native/Libs/expansion.library Devs/bootloader.resource Libs/dos.library Devs/lddemon.resource \
         L/econsole-handler Devs/FileSystem.resource L/afs-handler L/qrxsys-handler Devs/qrxdisk.device \
         Devs/shell.resource Devs/shellcommands.resource Devs/dosboot.resource; do
  [ -e "$A/$m" ] && mods+=("$A/$m")
done
export PATH="${QRX_AROS64_TOOLS:-$B/../linux-x86_64/tools}:$PATH"
QRXBOOT_DISK=$W/t.img QRXBOOT_CMDLINE=econsole-startup QRXBOOT_INPUT="${PRE}${CMD}\nshutdown\n" \
  "$QRXBOOT" $CORE "$SECS" ${QRX_CORES:-2} ${QRX_MEM_MB:-512} "${mods[@]}" > $W/out.txt 2>&1 || true
[ -n "$CLIENT" ] && { wait $CLIENT || true; }
echo "---- guest console (qrxcode-server) ----"
sed -n "\\|1> C:|,\\|1> shutdown|p" $W/out.txt | sed '1d;$d' | head -80
grep -E "Software Failure|Guru" $W/out.txt | head -3 || true
echo "---- host client ----"
cat $W/client.txt
grep -q '^API PASS' $W/client.txt
