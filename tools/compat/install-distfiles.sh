#!/bin/sh
# install-distfiles.sh DISTFILES SYSROOT
# Installs every manifest entry with weitergabe=ja into the system tree SYSROOT (the drawer that
# becomes SYS:). DISTFILES is the repository's distfiles/ drawer (manifest.tsv, <runner>/<id>/).
# Entries with weitergabe=nein are skipped: they are only recorded, never shipped.
# Format: lha | zip | tar (tar.gz/xz/bz2) | files (the entry's files/ drawer, copied as it is)
#         | copy (Datei copied unchanged into Ziel).
# Ziel is a path relative to SYS:, e.g. Software/QRXOS3/Bloboats or Libs68k.
set -eu
D=$(cd "${1:?distfiles drawer}" && pwd); T="${2:?system tree}"
M="$D/manifest.tsv"
[ -f "$M" ] || { echo "no $M"; exit 0; }
n=0; bad=0
tail -n +2 "$M" | while IFS='	' read -r id app ver typ runner orig lic wg file sha fmt ziel url sess; do
    [ -n "$id" ] || continue
    [ "$wg" = ja ] || continue
    src="$D/$runner/$id"
    dst="$T/$ziel"
    mkdir -p "$dst"
    if [ "$fmt" != files ]; then
        f="$src/$file"
        if [ ! -f "$f" ]; then echo "distfiles: $id: $f missing"; continue; fi
        got=$(sha256sum "$f" | cut -d' ' -f1)
        if [ "$got" != "$sha" ]; then echo "distfiles: $id: sha256 mismatch"; continue; fi
    fi
    case "$fmt" in
        lha)   (cd "$dst" && { lha xqf "$f" >/dev/null 2>&1 || lhasa xqf "$f" >/dev/null; }) ;;
        zip)   unzip -qo "$f" -d "$dst" ;;
        tar)   tar -xf "$f" -C "$dst" ;;
        files) cp -R "$src/files/." "$dst/" ;;
        copy)  cp "$f" "$dst/" ;;
        *)     echo "distfiles: $id: unknown format $fmt"; continue ;;
    esac
    # licence texts travel with the program
    for l in "$src"/LICENSE* "$src"/COPYING* "$src"/*.readme; do
        [ -f "$l" ] && cp "$l" "$dst/" || true
    done
    echo "distfiles: $id -> SYS:$ziel"
done
