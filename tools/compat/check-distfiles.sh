#!/bin/sh
# check-distfiles.sh [DISTFILES]  -  run before committing to distfiles/
# Checks every manifest entry: 15 columns, unique id, weitergabe ja|nein, a licence file and the
# archive with the right sha256 for weitergabe=ja, no file over 95 MB, nothing committed for nein.
D=$(cd "${1:-$(dirname "$0")/../../distfiles}" && pwd); M="$D/manifest.tsv"; err=0
tail -n +2 "$M" | awk -F'\t' 'NF!=15{print "line " NR+1 ": " NF " columns, need 15"; e=1} {if(seen[$1]++){print "duplicate id " $1; e=1}} END{exit e}' || err=1
tail -n +2 "$M" | while IFS='	' read -r id app ver typ runner orig lic wg file sha fmt ziel url sess start; do
    src="$D/$runner/$id"
    case "$wg" in
    ja)  lf=; for l in "$src"/LICENSE* "$src"/COPYING* "$src"/*.readme; do [ -f "$l" ] && lf=1; done
         [ -n "$lf" ] || echo "$id: no licence file in $src"   # one of them is enough
         if [ "$fmt" = files ]; then [ -d "$src/files" ] || echo "$id: $src/files missing"
         elif [ ! -f "$src/$file" ]; then echo "$id: $src/$file missing"
         elif [ "$(sha256sum "$src/$file" | cut -d' ' -f1)" != "$sha" ]; then echo "$id: sha256 mismatch"; fi ;;
    nein) [ -e "$src" ] && echo "$id: weitergabe=nein, but $src is committed: remove it" ;;
    *)   echo "$id: weitergabe must be ja or nein" ;;
    esac
done
find "$D" -type f -size +95M -exec echo "too big for GitHub (95 MB): {}" \;
exit $err
