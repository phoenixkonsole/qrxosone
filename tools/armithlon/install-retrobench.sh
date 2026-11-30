#!/bin/bash
# Fetches Windows benchmarks of 1997 to 2001 for QRX OS One / ARMithlon and puts them into the
# Apps folder, on the user's request. None of them ships with QRX OS One: their licences allow a
# personal copy only (Final Reality, licence.html: "personal, non-transferable ... You will not
# copy, reproduce"; 3DMark: UL's legacy page offers them "for entertainment only").
#
#   tools/armithlon/install-retrobench.sh [--yes] [--from FILE]... [apps-folder]
#
#   Final Reality 1.01 (Remedy/VNU, 1997, Direct3D): downloaded from scene.org, checked by SHA-256,
#     unpacked to APPS:windows_games/finalreality-setup. Install it in QRX OS One with
#     "Execute S:FinalReality-Setup" (the original InstallShield 3 setup runs under qrx-win32),
#     then start it with "Execute S:FinalReality".
#   3DMark99 MAX, 3DMark2000, 3DMark2001 SE (Futuremark): UL refuses downloads that do not come
#     from a browser, so download them yourself from https://benchmarks.ul.com/legacy-benchmarks
#     and pass them with --from (3dmark99.exe, 3dmark2000.exe, 3dmark2001.exe). They are copied
#     to APPS:windows_games/<name>-setup. Their setups have not been tried under qrx-win32 yet.
#
# Needs curl, unzip and shasum or sha256sum. Results: docs/armithlon/retro-benchmarks-2026-11.md
set -euo pipefail
FR_URL="https://files.scene.org/get/demos/groups/remedy/fr101.exe"
FR_SHA256="d27ac77087bc7757b881b993a2b19a87df8e8150022097dde0820e96e8526a4b"
YES=0 APPS="" FROM=()
while [ $# -gt 0 ]; do
    case "$1" in
    --yes) YES=1 ;;
    --from) FROM+=("$2"); shift ;;
    -h|--help) sed -n '2,19p' "$0"; exit 0 ;;
    *) APPS="$1" ;;
    esac
    shift
done
[ -n "$APPS" ] || APPS="$(defaults read org.qrxosone.armithlon.aros AppsDirectory 2>/dev/null || echo "$HOME/Downloads/test-apps")"
GAMES="$APPS/windows_games"
sha() { if command -v sha256sum >/dev/null; then sha256sum "$1" | cut -d' ' -f1; else shasum -a 256 "$1" | cut -d' ' -f1; fi; }
for tool in curl unzip; do command -v "$tool" >/dev/null || { echo "$tool fehlt" >&2; exit 2; }; done
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$GAMES"

# ---- Final Reality 1.01
DEST="$GAMES/finalreality-setup"
if [ -e "$DEST" ]; then
    echo "Final Reality: $DEST existiert bereits"
else
    echo "Final Reality 1.01: $FR_URL (8 MB)"
    echo "Es gelten die Lizenzbedingungen von VNU/Remedy (nur eine persoenliche Kopie)."
    if [ "$YES" != 1 ]; then
        printf "Herunterladen? [j/N] "
        read -r answer
        case "$answer" in j|J|y|Y) ;; *) echo "Abgebrochen."; exit 1 ;; esac
    fi
    curl -fL --progress-bar -o "$WORK/fr101.exe" "$FR_URL"
    [ "$(sha "$WORK/fr101.exe")" = "$FR_SHA256" ] || { echo "fr101.exe: falsche SHA-256" >&2; exit 3; }
    mkdir -p "$DEST"
    # a WinZip self-extractor: the zip inside holds the InstallShield 3 setup
    unzip -q -o "$WORK/fr101.exe" -d "$DEST"
    echo "Final Reality-Setup in $DEST. In QRX OS One: Execute S:FinalReality-Setup"
fi

# ---- 3DMark setups given with --from
for f in "${FROM[@]}"; do
    [ -f "$f" ] || { echo "nicht gefunden: $f" >&2; exit 2; }
    base="$(basename "$f")"
    name="$(echo "${base%.*}" | tr 'A-Z' 'a-z')"
    case "$name" in 3dmark99*|3dmark2000*|3dmark2001*) ;; *) echo "unbekannt: $base (erwartet 3dmark99/2000/2001)" >&2; exit 2 ;; esac
    mkdir -p "$GAMES/$name-setup"
    cp "$f" "$GAMES/$name-setup/"
    echo "$base -> $GAMES/$name-setup ($(sha "$f"))"
done
