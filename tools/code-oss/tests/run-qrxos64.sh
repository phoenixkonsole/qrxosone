#!/bin/bash
# QRXCode in the QRX OS One 64 desktop system as the distribution has it (after
# tools/pawslic3/test/run-qrxos64.sh): the qrxos64 tree of prebuilt-toolchains (System64, kickstart/,
# run.sh), ThunderCat and QRXCode preinstalled in SYS:Apps from their App Store archives, a small C
# project in SYS:Projects/hello, and QRXCode started after QRXDesktop by the system's own
# Startup-Sequence (Start with VERBOSE: the server logs each request to the console log).
#   run-qrxos64.sh QRXOS64-DIR THUNDERCAT-ARCHIVE QRXCODE-ARCHIVE SECONDS OUT-PREFIX
# Writes OUT-PREFIX-<T>.ppm every QRX_EVERY seconds (60), OUT-PREFIX-end.ppm and OUT-PREFIX.log.
# QRX64_CORES (2), QRX64_RAM (MB, 4096), QRX_VIEW (1280x900), QRX_EC64_RUN (the engine), QRX_BROWSER_PRE,
# QRX_KEEP=<dir>: the System64 tree as the guest left it (ThunderCat's profile with its caches),
# QRX_SYSTEM=<dir>: start from such a kept tree instead (a second start: the bytecode cache is warm).
set -u
Q=$1; TC=$2; ARCHIVE=$3; SECS=$4; OUT=$5
RUN=${QRX_EC64_RUN:-/opt/qrx-os-one/engine-build/qrx_ec64_run}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; trap 'exit 143' TERM INT
cp -a "$Q" "$W/q"
SYS=$W/q/System64
if [ -n "${QRX_SYSTEM:-}" ]; then
  rm -rf "$SYS"; cp -a "$QRX_SYSTEM" "$SYS"
else
  tar -xJf "$TC" -C "$SYS/Apps"
  tar -xJf "$ARCHIVE" -C "$SYS/Apps"
  # QRX_BROWSER_PRE: Shell lines for the test copy's Browser script, before ThunderCat starts
  # (e.g. "Set QRX_BACKTRACE 1": libqrxaroscompat's abort() prints the task and a backtrace)
  if [ -n "${QRX_BROWSER_PRE:-}" ]; then
    B=$SYS/Apps/qrxcode/Browser
    awk -v pre="$QRX_BROWSER_PRE" '/^APPS:thundercat\/ThunderCat/ { print pre } { print }' "$B" > "$B.new" && mv "$B.new" "$B" && chmod 755 "$B"
  fi
  P=$SYS/Projects/hello; mkdir -p "$P/src"
  printf '#include <stdio.h>\n\nint hello_world(int n)\n{\n    printf("Hello, QRX OS One %%d!\\n", n);\n    return 0;\n}\n\nint main(void)\n{\n    return hello_world(64);\n}\n' > "$P/src/main.c"
  printf '# hello\n\nA small project for QRXCode on QRX OS One 64.\n' > "$P/README.md"
  # the Startup-Sequence is a hard link into the original tree: write a new file
  S=$SYS/S/Startup-Sequence; cp "$S" "$S.new"; rm "$S"; mv "$S.new" "$S"
  printf 'Wait 5\n%s\nExecute APPS:qrxcode/Start SYS:Projects/hello VERBOSE\n' "${QRX_PRE:-}" >> "$S"
fi
EVERY=${QRX_EVERY:-60}; CAPS=""
for ((t = EVERY; t < SECS; t += EVERY)); do CAPS="$CAPS${CAPS:+,}$t:$OUT-$(printf %04d $t).ppm"; done
QRX64_RAM=${QRX64_RAM:-4096} "$W/q/run.sh" "$RUN" --seconds "$SECS" --host-view "${QRX_VIEW:-1280x900}" \
  --capture-at "$CAPS" --capture "$OUT-end.ppm" > "$OUT.log" 2>&1
[ -n "${QRX_KEEP:-}" ] && { rm -rf "$QRX_KEEP"; cp -a "$SYS" "$QRX_KEEP"; }
grep -E "Software Failure|error\]|terminate|QRXCODE READY" "$OUT.log" | head -20
grep -c 'qrxcode: GET' "$OUT.log" | sed 's/^/requests served: /'
# what the browser start printed (Start with VERBOSE: --browser-log T:qrxcode-browser.log)
[ -f "$SYS/T/qrxcode-browser.log" ] && { echo "---- browser output ----"; tail -c 4000 "$SYS/T/qrxcode-browser.log"; cp "$SYS/T/qrxcode-browser.log" "$OUT-browser.log"; }
