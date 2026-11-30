#!/bin/bash
# Builds inet6test.c for QRX OS One 64 and runs it in the EC64 guest (tools/gimp/test/run-gui.sh,
# boot from a host folder) against a ping/pong server on the build machine: over a v4-mapped
# address always, over ::1 when the build machine has IPv6. Needs the toolchain paths of
# tools/pawslic3/env.sh (or tools/gimp/env.sh) and libqrxaroscompat built from build-compat.sh.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"; REPO="$(cd "$HERE/../../../../.." && pwd)"
. "$REPO/tools/pawslic3/env.sh"
T=$(mktemp -d); trap 'kill $SRV 2>/dev/null; rm -rf "$T"' EXIT
mkdir -p "$T/apps/inet6"
"$GIMP_TOOLS/cross/m68k64-aros-cc" -O2 -Wall "$HERE/inet6test.c" -o "$T/apps/inet6/inet6test"
PORT=$((20000 + RANDOM % 20000))
python3 -I - "$PORT" > "$T/server.log" 2>&1 <<'PY' &
import socket, sys, threading
port = int(sys.argv[1])
def serve(fam, addr):
    try:
        s = socket.socket(fam); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        if fam == socket.AF_INET6: s.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
        s.bind((addr, port)); s.listen(4)
    except OSError as e:
        print("no", addr, e, flush=True); return
    print("listening", addr, port, flush=True)
    while True:
        c, _ = s.accept()
        if c.recv(4) == b"ping": c.sendall(b"pong")
        c.close()
threading.Thread(target=serve, args=(socket.AF_INET, "127.0.0.1"), daemon=True).start()
serve(socket.AF_INET6, "::1")
threading.Event().wait()
PY
SRV=$!
sleep 1
ARGS="::ffff:127.0.0.1 $PORT"; HOST6=0
python3 -c "import socket; socket.socket(socket.AF_INET6)" 2>/dev/null && { ARGS="$ARGS ::1 $PORT"; HOST6=1; } || echo "build machine without IPv6: only the v4-mapped connection is tested"
QRX_APPS="$T/apps" QRX_PRE="Set QRX_HOST_IPV6 $HOST6" QRX_CMD="APPS:inet6/inet6test $ARGS" "$GIMP_TOOLS/test/run-gui.sh" /bin/true "${SECS:-150}" "$T/out.ppm" > /dev/null 2>&1 || true
grep -E "^(ok  |FAIL|inet6test:)" "$T/out.log"
grep -q "inet6test: 0 failures" "$T/out.log"
