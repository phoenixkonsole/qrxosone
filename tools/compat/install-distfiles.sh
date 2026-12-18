#!/bin/sh
# install-distfiles.sh DISTFILES SYSROOT
# Installs every manifest entry with weitergabe=ja into the system tree SYSROOT (the drawer that
# becomes SYS:). DISTFILES is the repository's distfiles/ drawer (manifest.tsv, <runner>/<id>/).
# Entries with weitergabe=nein are skipped: they are only recorded, never shipped.
#
# Programs (Typ App, Spiel, Demo) go to SYS:Apps/<platform>/<App> (APPS:), the platform after the
# runner (AmigaOS 3, AmigaOS 4, MorphOS, AROS, Windows, Linux, Mac OS Classic, Mac OS X); each is
# listed in SYS:S/QRXApps.tsv, which the start menu's "All Apps" tab shows by platform:
#   platform TAB name TAB command TAB drawer
# The command is the manifest's Start column with %D replaced by the program's drawer; without
# one, a click opens the drawer. Libraries (Typ Library) go to their Ziel under SYS:
# (a Ziel under Software/ counts as a program).
# An archive holding just one drawer is unpacked without it: %D is that drawer's contents.
#
# Format: lha | zip | tar (tar.gz/xz/bz2) | files (the entry's files/ drawer, copied as it is)
#         | copy (Datei copied unchanged).
set -eu
D=$(cd "${1:?distfiles drawer}" && pwd); T="${2:?system tree}"
M="$D/manifest.tsv"
[ -f "$M" ] || { echo "no $M"; exit 0; }
mkdir -p "$T/S" "$T/Apps"
L="$T/S/QRXApps.tsv"
printf '# platform\tname\tcommand\tdrawer (tools/compat/install-distfiles.sh)\n' > "$L"
USED=$(mktemp)
trap 'rm -f "$USED"' EXIT

platform() {
    case "$1" in
        QRXOS3) echo "AmigaOS 3" ;;      QRXOS4) echo "AmigaOS 4" ;;
        QRXMorphOS) echo "MorphOS" ;;    QRXAROS86) echo "AROS" ;;
        qrx-win32|qrx-win64) echo "Windows" ;;
        qrx-x64) echo "Linux" ;;         Executor) echo "Mac OS Classic" ;;
        qrx-darwin) echo "Mac OS X" ;;   *) echo "Other" ;;
    esac
}

tail -n +2 "$M" | while IFS='	' read -r id app ver typ runner orig lic wg file sha fmt ziel url sess start; do
    [ -n "$id" ] || continue
    [ "$wg" = ja ] || continue
    src="$D/$runner/$id"
    # a library goes where its runner loads it (Ziel: Libs68k, LibsMOS, Libs, Classes68k ...);
    # one without such a Ziel (Software/...) is listed like a program
    if [ "$typ" = Library ] && [ "${ziel#Software/}" = "$ziel" ]; then
        dst="$T/$ziel"; adir=""
    else
        plat=$(platform "$runner")
        name=$(printf '%s' "$app" | tr '/:"*?#' '------' | sed 's/^ *//; s/ *$//')
        if grep -qxF "$plat/$name" "$USED"; then name="$name $ver"; fi
        echo "$plat/$name" >> "$USED"
        dst="$T/Apps/$plat/$name"; adir="APPS:$plat/$name"
    fi
    rm -rf "$dst"; mkdir -p "$dst"
    if [ "$fmt" != files ]; then
        f="$src/$file"
        if [ ! -f "$f" ]; then echo "distfiles: $id: $f missing"; continue; fi
        if [ "$(sha256sum "$f" | cut -d' ' -f1)" != "$sha" ]; then echo "distfiles: $id: sha256 mismatch"; continue; fi
    fi
    case "$fmt" in
        lha)   # lha reports 1 for Amiga protection bits it cannot set: what counts is what came out
               (cd "$dst" && { lha xqf "$f" >/dev/null 2>&1 || true; })
               [ -n "$(ls -A "$dst")" ] || (cd "$dst" && lhasa xqf "$f" >/dev/null 2>&1 || true) ;;
        zip)   unzip -qo "$f" -d "$dst" || true ;;
        tar)   tar -xf "$f" -C "$dst" ;;
        files) cp -R "$src/files/." "$dst/"
               # a file over GitHub's limit is kept as NAME.part00, NAME.part01 ... (split -b 90M -d):
               # put it back together
               find "$dst" -type f -name '*.part00' | while IFS= read -r p; do
                   b=${p%.part00}; cat "$b".part[0-9][0-9] > "$b" && rm -f "$b".part[0-9][0-9]
               done ;;
        copy)  cp "$f" "$dst/" ;;
        *)     echo "distfiles: $id: unknown format $fmt"; continue ;;
    esac
    if [ -z "$(ls -A "$dst")" ]; then echo "distfiles: $id: nothing unpacked from $file"; continue; fi
    # a program archive with a single drawer (beside it at most its icon and readme or text files,
    # as Aminet archives have them): the drawer's contents become the program's drawer
    if [ -n "$adir" ]; then
        sub=""; nd=0; other=0
        for e in "$dst"/* "$dst"/.[!.]*; do
            [ -e "$e" ] || continue
            if [ -d "$e" ]; then nd=$((nd + 1)); sub="$e"
            else case "$e" in *.info|*.readme|*.txt|*.doc) ;; *) other=1 ;; esac; fi
        done
        if [ $nd = 1 ] && [ $other = 0 ]; then
            rm -f "$sub.info"
            for e in "$dst"/*; do [ "$e" = "$sub" ] || [ ! -f "$e" ] || mv "$e" "$sub/" ; done
            tmp="$dst.flat.$$"; mv "$sub" "$tmp"; rm -rf "$dst"; mv "$tmp" "$dst"
        fi
    fi
    # licence texts travel with the program
    for l in "$src"/LICENSE* "$src"/COPYING* "$src"/*.readme; do
        [ -f "$l" ] && cp "$l" "$dst/" || true
    done
    if [ -n "$adir" ]; then
        # (\, | and & are special in sed's replacement: "Blackflow - Oil & Industry")
        rep=$(printf '%s' "$adir" | sed 's/[\\|&]/\\&/g')
        cmd=$(printf '%s' "$start" | sed "s|%D|$rep|g")
        printf '%s\t%s\t%s\t%s\n' "$plat" "$app" "$cmd" "$adir" >> "$L"
        echo "distfiles: $id -> $adir"
    else
        echo "distfiles: $id -> SYS:$ziel"
    fi
done
