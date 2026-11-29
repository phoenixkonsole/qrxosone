#!/bin/bash
# Runs pawhub-server in the QRX OS One 64 guest (qrxboot, AROS 64, EC64 cores) on a git repository
# made on the host, and drives it from the host as PawHub's UI does (guest-client.py): status,
# log, diff, branch, staging, commit, checkout, ahead/behind; every answer is compared with git
# itself on an identical copy of the repository. Built after tools/code-oss/tests/run-guest-server.sh.
# Usage: run-guest-server.sh <pawhub-server (m68k64)> [seconds]
# QRXBOOT: the qrxboot binary; QRX_AROS64: AROS 64's bin/native-m68k64; QRX_CORES (2); QRX_PORT (8342)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../../.." && pwd)"
PROG="${1:?usage: run-guest-server.sh <pawhub-server> [seconds]}"; SECS="${2:-1800}"
B=${QRX_AROS64:-/opt/qrx-os-one/native-m68k64}; A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
QRXBOOT=${QRXBOOT:-/opt/qrx-os-one/armx86/build/qrxboot}
PORT=${QRX_PORT:-8342}
BOOT="$REPO/tools/armithlon/aros-qrx/boot"
CLIENT=; W=$(mktemp -d); trap 'rm -rf "$W"; kill $CLIENT 2>/dev/null || true' EXIT
SYS=$W/sys; mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/L $SYS/Devs/DOSDrivers $SYS/Home/PawHub
echo m68k64 > $SYS/AROS.boot
for l in crt stdlib m locale iffparse uuid z1; do [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/; done
cp $A/C/* $SYS/C/
printf 'SetClock LOAD\n' > $SYS/S/Startup-Sequence
cp "$PROG" $SYS/C/pawhub-server
mkdir -p $SYS/PawHub/web
echo '<html>{{PAWHUB_CONFIG}}</html>' > $SYS/PawHub/web/index.html
echo '// test' > $SYS/PawHub/web/renderer.js
# the repository: made with git on the host in a host folder the guest mounts as HOST: (the hostfs
# handler, as Work: is a host folder on a real QRX OS One 64; Amiga FFS images allow no names over
# 30 characters, git's objects have 38), one copy for the comparison
cp $A/L/qrxhostfs-handler $SYS/L/
printf 'Handler = L:qrxhostfs-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\nStartup = "Host"\n' > $SYS/Devs/DOSDrivers/HOST
mkdir -p $W/share; export QRXBOOT_HOSTFS=$W/share
R=$W/share/proj; mkdir -p $R/src
G() { git -C "$R" -c user.name='Paw Tester' -c user.email=paw@example.com "$@"; }
export GIT_AUTHOR_DATE='1767225600 +0100' GIT_COMMITTER_DATE='1767225600 +0100'
G init -q -b main; G config core.autocrlf false
printf 'int main(void) {\n    return 0;\n}\n' > $R/src/main.c
printf '# Hello from QRX OS One\n' > $R/README.md
G add -A; G commit -q -m 'Initial commit'; G tag v1.0
printf 'int main(void) {\n    return hello_world(42);\n}\n' > $R/src/main.c
echo new > $R/new.txt
G config user.name 'Paw Tester'; G config user.email paw@example.com
cp -a $R $W/hostcopy
PRE='Assign L: SYS:L\nAssign DEVS: SYS:Devs\nAssign T: SYS:T\nMount HOST:\nAssign Work: HOST:\nStack 1000000\n'
# QRX_PROBE=<program>: run it first (diagnostics of paths and libc in the guest)
PROBE=; if [ -n "${QRX_PROBE:-}" ]; then cp "$QRX_PROBE" $SYS/C/probe; PROBE='C:probe\nSet PAWHUB_VERBOSE 1\nC:pawhub-server --git /Work/proj rev-parse --git-dir\nUnset PAWHUB_VERBOSE\n'; fi
CMD="C:pawhub-server --web SYS:PawHub/web --home SYS:Home/PawHub --token guesttest --port $PORT --idle-exit 30 -v"
python3 -I $BOOT/mkffsimg.py $SYS $W/t.img ${QRX_IMG_MB:-64} QRXSYS >/dev/null
python3 -I "$HERE/guest-client.py" $PORT guesttest $W/hostcopy /Work/proj > $W/client.txt 2>&1 &
CLIENT=$!
mods=()
for m in Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource boot/native/Devs/timer.device \
         boot/native/Libs/expansion.library Devs/bootloader.resource Libs/dos.library Devs/lddemon.resource \
         L/econsole-handler Devs/FileSystem.resource L/afs-handler L/qrxsys-handler Devs/qrxdisk.device \
         Devs/shell.resource Devs/shellcommands.resource Devs/dosboot.resource; do
  [ -e "$A/$m" ] && mods+=("$A/$m")
done
export PATH="${QRX_AROS64_TOOLS:-$B/../linux-x86_64/tools}:$PATH"
QRXBOOT_DISK=$W/t.img QRXBOOT_CMDLINE=econsole-startup QRXBOOT_INPUT="${PRE}${PROBE}${CMD}\nshutdown\n" \
  "$QRXBOOT" $CORE "$SECS" ${QRX_CORES:-2} ${QRX_MEM_MB:-512} "${mods[@]}" > $W/out.txt 2>&1 || true
wait $CLIENT || true
echo "---- guest console (pawhub-server) ----"
grep -a "PROBE\|^\.git\|fatal\|1> C:" $W/out.txt | head -20
sed -n "\\|1> C:pawhub|,\\|1> shutdown|p" $W/out.txt | sed '1d;$d' | head -60
grep -E "Software Failure|Guru" $W/out.txt | head -3 || true
echo "---- host client ----"
cat $W/client.txt
grep -q '^API PASS' $W/client.txt
