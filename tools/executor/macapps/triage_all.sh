#!/usr/bin/env bash
# extract every download under dl/<sys>/<app>/ and triage every application found
cd /opt/macapps
T=/opt/qrx-build/host/qrx-mactriage
for f in dl/os*/*/*; do
  sys=$(echo "$f" | cut -d/ -f2); app=$(echo "$f" | cut -d/ -f3)
  out=x/$sys/$app
  [ -f "$out/apps.tsv" ] || { mkdir -p "$out"; timeout 900 python3 -I bin/macextract.py "$f" "$out" > /dev/null 2>"$out/extract.err"; }
done
: > triage.tsv
for a in x/os*/*/apps.tsv; do
  d=$(dirname "$a"); sys=$(echo "$d" | cut -d/ -f2); app=$(echo "$d" | cut -d/ -f3)
  if [ ! -s "$a" ]; then printf "%s\t%s\t-\tno application found\t-\t-\n" "$sys" "$app" >> triage.tsv; continue; fi
  while IFS=$'\t' read -r p ty cr ds rs; do
    r=(); [ -f "$p.rsrc" ] && r=("$p.rsrc")
    log="$p.triage.txt"
    timeout 120 "$T" "$p" "${r[@]}" --imports > "$log" 2>&1
    kind=$(grep -m1 '^KIND' "$log" | cut -d' ' -f2)
    res=$(grep '^RESULT' "$log" | cut -d' ' -f2 | paste -sd' ')
    first=$(grep '^FIRST' "$log" | cut -d' ' -f2- | paste -sd'; ')
    miss=$(grep -m1 'imports without a table entry' "$log" | grep -oE '[0-9]+$')
    printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\n" "$sys" "$app" "$(basename "$p")" "$kind" "$res" "$first" "${miss:--}" >> triage.tsv
  done < "$a"
done

