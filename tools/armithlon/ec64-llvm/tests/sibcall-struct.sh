#!/bin/bash
# Compiles sibcall-struct.cpp and checks that forward() either is no plain tail branch or stores the
# int into its argument slot first (before the fix: a bare "bra _Z4sinkPvi" that passed the slot's
# stale upper half). Usage: sibcall-struct.sh <llvm build dir>
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
for O in 1 2 s; do
  "$1/bin/clang" --target=m68k64-unknown-unknown -ffreestanding -fno-pic -O$O -S \
    -fno-exceptions -DSIBCALL_ASM_ONLY "$HERE/sibcall-struct.cpp" -o - 2>/dev/null \
  | awk -v O=$O '
    /^_Z7forwardPv3Off:/ { f = 1; body = ""; next }
    f && /^\.Lfunc_end/ { f = 0 }
    f && /^\t/ { body = body $0 "\n" }
    END {
      if (body == "") { print "-O" O ": forward not found"; exit 1 }
      # a tail branch without any store into the stack is the bug
      if (body ~ /\tbra\t_Z4sinkPvi/ && body !~ /\tmove\.[lq]\t[^\n]*, \([0-9]+,%sp\)/) {
        printf "-O%s: bare tail call:\n%s", O, body; exit 1 }
      print "-O" O ": ok" }'
done
