#!/usr/bin/env bash
# Run every main application of mac/<sys>/<app> under the host Executor, one screenshot each.
cd /opt/macapps
EXE=${EXE:-/opt/exec-host/executor}
mkdir -p /opt/exshots
: > ${OUTTSV:-exrun.tsv}
for a in x/os*/*/apps.tsv; do
  d=$(dirname "$a"); s=${d#x/}
  while IFS=$'\t' read -r p ty cr ds rs; do
    n=$(basename "$p")
    case "$n" in *"Read Me"*|*Readme*|*ReadMe*|*Documentation*|GliderTech*|*Cockpit*|*cheat*|*patch*|Register*|"Arun's"*|*SimpleText*) continue;; esac
    rel=${p#$d/tree/}
    mp="$PWD/mac/$s/$rel"
    [ -f "$mp" ] || continue
    tag=$(echo "$s-$n" | tr -c 'A-Za-z0-9._-' '_')
    res=$(HOME=/opt/exhome timeout 200 python3 /home/user/qrxosone/tools/executor/exshot.py "$EXE" "$mp" "/opt/exshots/${PFX:-}$tag.png" --wait ${WAIT:-25} --arg --size=640x480 --arg --bpp=8 ${EXTRA:-} 2>&1 | head -1)
    printf "%s\t%s\t%s\t%s\n" "$s" "$n" "${PFX:-}$tag.png" "$res" | tee -a ${OUTTSV:-exrun.tsv}
  done < "$a"
done
