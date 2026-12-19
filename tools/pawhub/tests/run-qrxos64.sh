#!/bin/bash
# PawHub in the QRX OS One 64 desktop system as the distribution has it (after
# tools/pawslic3/test/run-qrxos64.sh): the qrxos64 tree of prebuilt-toolchains (System64, kickstart/,
# run.sh), ThunderCat and PawHub installed in SYS:Apps from their App Store archives, a git repository
# in SYS:Home/proj, PawHub started after QRXDesktop by the system's own Startup-Sequence with it.
#   run-qrxos64.sh QRXOS64-DIR THUNDERCAT-ARCHIVE PAWHUB-ARCHIVE SECONDS OUT-PREFIX
# Writes OUT-PREFIX-<T>.ppm every QRX_EVERY seconds (60), OUT-PREFIX-end.ppm and OUT-PREFIX.log.
# QRX64_CORES (2), QRX64_RAM (MB, 4096), QRX_VIEW (1280x900), QRX_EC64_RUN (the engine).
set -u
Q=$1; TC=$2; PH=$3; SECS=$4; OUT=$5
RUN=${QRX_EC64_RUN:-/opt/qrx-os-one/armx86/build/qrx_ec64_run}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; trap 'exit 143' TERM INT
cp -a "$Q" "$W/q"
SYS=$W/q/System64
tar -xJf "$TC" -C "$SYS/Apps"
tar -xJf "$PH" -C "$SYS/Apps"
# the repository: made with git on the host (hostfs), a change and a new file waiting to be committed
R=$SYS/Home/proj; mkdir -p "$R/src"
G() { git -C "$R" -c user.name='Paw Tester' -c user.email=paw@example.com "$@"; }
G init -q -b main
printf 'int main(void) {\n    return 0;\n}\n' > "$R/src/main.c"
printf '# Hello from QRX OS One 64\n' > "$R/README.md"
G add -A; G commit -q -m 'Initial commit'
printf 'int main(void) {\n    return hello_world(42);\n}\n' > "$R/src/main.c"
echo new > "$R/new.txt"
mkdir -p "$SYS/Home/PawHub"; printf '[user]\n\tname = Paw Tester\n\temail = paw@example.com\n' > "$SYS/Home/PawHub/.gitconfig"
# QRX_SKIP_WELCOME=1: PawHub's localStorage (web/shims/storage.js) says the welcome flow is done, the
# window opens on the repository (there is no mouse or keyboard input in this test)
if [ -n "${QRX_SKIP_WELCOME:-}" ]; then
  mkdir -p "$SYS/Home/PawHub/Storage"
  printf '{"has-shown-welcome-flow":"1","stats-opt-out":"1","has-seen-usage-stats-note":"1"}' > "$SYS/Home/PawHub/Storage/localstorage.json"
fi
# the Startup-Sequence is a hard link into the original tree: write a new file
S=$SYS/S/Startup-Sequence; cp "$S" "$S.new"; rm "$S"; mv "$S.new" "$S"
# QRX_HEADLESS=1: the server, then ThunderCat without a window (--headless --screenshot, as
# tools/armithlon/spidermonkey/tests/run-firefox.sh): Gecko renders PawHub into SYS:T/shot.png,
# the server's log (SYS:T/server.log, -v) shows the calls the page made
# QRX_DIAG=1: the server and the browser started apart, the browser's output in SYS:T/browser.log
# QRX_SCRIPT=1: APPS:pawhub/Browser itself on the boot console (with an Echo after each line), the
# server started apart as in QRX_HEADLESS
if [ -n "${QRX_SCRIPT:-}" ]; then
  B=$SYS/Apps/pawhub/Browser
  awk '{ print } /^[A-Za-z]/ && !/^(If|Else|EndIf|FailAt|\.)/ { printf "Echo \"PAWHUB-STEP %d rc=$RC\"\n", NR }' "$B" > "$B.dbg" && mv "$B.dbg" "$B"
  mkdir -p "$SYS/Home/PawHub/Browser/chrome"
  cp "$SYS/Apps/pawhub/profile/user.js" "$SYS/Home/PawHub/Browser/"
  cp "$SYS/Apps/pawhub/profile/chrome/userChrome.css" "$SYS/Home/PawHub/Browser/chrome/"
  printf 'Wait 5\nRun >SYS:T/server.log APPS:pawhub/pawhub-server --web APPS:pawhub/web --home SYS:Home/PawHub --ca APPS:pawhub/cacert.pem --token diag --port 8339 -v SYS:Home/proj\nWait 10\nEcho "PAWHUB-STEP start"\nSet PawHubURL http://127.0.0.1:8339/?tkn=diag\nExecute APPS:pawhub/Browser\nEcho "PAWHUB-STEP end rc=$RC"\n' >> "$S"
# QRX_WINDOW=1: as QRX_HEADLESS, but ThunderCat in a window on the desktop (the screenshots show it)
elif [ -n "${QRX_HEADLESS:-}" ] || [ -n "${QRX_WINDOW:-}" ]; then
  GECKO="--headless --screenshot /SYS/T/shot.png --window-size 1280,900"; [ -n "${QRX_WINDOW:-}" ] && GECKO="--new-instance"
  mkdir -p "$SYS/Home/PawHub/Browser/chrome"
  cp "$SYS/Apps/pawhub/profile/user.js" "$SYS/Home/PawHub/Browser/"
  printf 'user_pref("browser.startup.homepage_override.mstone", "ignore");\nuser_pref("toolkit.asyncshutdown.crash_timeout", 86400000);\n' >> "$SYS/Home/PawHub/Browser/user.js"
  printf 'Wait 5\nRun >SYS:T/server.log APPS:pawhub/pawhub-server --web APPS:pawhub/web --home SYS:Home/PawHub --ca APPS:pawhub/cacert.pem --token diag --port 8339 -v SYS:Home/proj\nWait 10\nStack 2000000\nAssign >NIL: FONTS: APPS:thundercat/Fonts ADD\nSet TMPDIR /T\nSet HOME /SYS/Home\nSet MOZ_FORCE_DISABLE_E10S 1\nAPPS:thundercat/ThunderCat --profile /SYS/Home/PawHub/Browser %s http://127.0.0.1:8339/?tkn=diag >SYS:T/browser.log\n' "$GECKO" >> "$S"
elif [ -n "${QRX_DIAG:-}" ]; then
  mkdir -p "$SYS/Home/PawHub/Browser/chrome"
  cp "$SYS/Apps/pawhub/profile/user.js" "$SYS/Home/PawHub/Browser/"
  cp "$SYS/Apps/pawhub/profile/chrome/userChrome.css" "$SYS/Home/PawHub/Browser/chrome/"
  printf 'Wait 5\nRun >SYS:T/server.log APPS:pawhub/pawhub-server --web APPS:pawhub/web --home SYS:Home/PawHub --ca APPS:pawhub/cacert.pem --token diag --port 8339 -v SYS:Home/proj\nWait 10\nRun >SYS:T/browser.log Set PawHubURL http://127.0.0.1:8339/?tkn=diag\nExecute APPS:pawhub/Browser\n' >> "$S"
else
  # QRX_TRACE=1: APPS:pawhub/Browser notes each step in SYS:T/browser-steps.log, ThunderCat's
  # messages go to SYS:T/PawHub-Browser.log, the server's (-v) to SYS:T/server.log
  if [ -n "${QRX_TRACE:-}" ]; then
    B=$SYS/Apps/pawhub/Browser
    awk '{ print } /^[A-Za-z]/ && !/^(If|Else|EndIf|FailAt|\.)/ { printf "Echo >>SYS:T/browser-steps.log \"%d rc=$RC\"\n", NR }' "$B" | sed 's|T:PawHub-Browser.log|SYS:T/PawHub-Browser.log|' > "$B.dbg" && mv "$B.dbg" "$B"
    sed -i '1i Echo >SYS:T/browser-steps.log "start $PawHubURL $PawHubProfile"' "$B"
    sed -i 's|^APPS:pawhub/pawhub-server |APPS:pawhub/pawhub-server >SYS:T/server.log -v |' "$SYS/Apps/pawhub/Start"
    # the page's own trace (web/shims/storage.js): SYS:Home/PawHub/trace-js.log
    mkdir -p "$SYS/Home/PawHub"; : > "$SYS/Home/PawHub/trace-js"
  fi
  printf 'Wait 5\nExecute APPS:pawhub/Start SYS:Home/proj\n' >> "$S"
fi
EVERY=${QRX_EVERY:-60}; CAPS=""
for ((t = EVERY; t < SECS; t += EVERY)); do CAPS="$CAPS${CAPS:+,}$t:$OUT-$(printf %04d $t).ppm"; done
QRX64_RAM=${QRX64_RAM:-4096} "$W/q/run.sh" "$RUN" --seconds "$SECS" --host-view "${QRX_VIEW:-1280x900}" \
  --capture-at "$CAPS" --capture "$OUT-end.ppm" > "$OUT.log" 2>&1
grep -aE "Software Failure|error\]|terminate|PAWHUB READY|pawhub" "$OUT.log" | head -20
git -C "$R" log --oneline 2>/dev/null | head -3
for f in "$SYS"/T/*.log "$SYS"/T/*.err "$SYS"/Home/PawHub/trace-js.log; do [ -f "$f" ] && { echo "== $f"; tail -60 "$f"; }; done
[ -f "$SYS/Home/PawHub/trace-js.log" ] && cp "$SYS/Home/PawHub/trace-js.log" "$OUT-trace-js.log"
[ -f "$SYS/T/shot.png" ] && cp "$SYS/T/shot.png" "$OUT-shot.png" && echo "screenshot: $OUT-shot.png"
