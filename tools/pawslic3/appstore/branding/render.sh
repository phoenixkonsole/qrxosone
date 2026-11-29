#!/usr/bin/env bash
# Renders PawSlic3's branding from pawslic3.svg into OUT (default: icons/ next to this script): the
# PNG sizes PrusaSlicer loads under its own file names (package-appstore.sh puts them over Prusa's
# logos in resources/icons), the App Store icon and the 600x600 splash picture. Needs rsvg-convert
# and Python with PIL. The results are in the repository; run this only after changing the SVG.
set -Eeuo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; OUT="${1:-$HERE/icons}"; mkdir -p "$OUT"
svg="$HERE/pawslic3.svg"
r() { rsvg-convert -w "$1" -h "$1" "$svg" -o "$2"; }
cp "$svg" "$OUT/PrusaSlicer.svg"; cp "$svg" "$OUT/PrusaSlicer-gcodeviewer.svg"
r 154 "$OUT/PrusaSlicer.png"
for n in 32 128 192; do r $n "$OUT/PrusaSlicer_${n}px.png"; r $n "$OUT/PrusaSlicer-gcodeviewer_${n}px.png"; done
r 192 "$OUT/PrusaSlicer_192px_transparent.png"; r 128 "$OUT/PrusaSlicer-mac_128px.png"; r 128 "$OUT/PrusaSlicer-gcodeviewer-mac_128px.png"
r 256 "$OUT/icon.png"; r 512 "$OUT/logo.png"
python3 -I - "$OUT" <<'PY'
import sys
from PIL import Image, ImageDraw, ImageFilter
out = sys.argv[1]
g = Image.open(out + "/PrusaSlicer_192px.png").convert("LA").convert("RGBA")
g.save(out + "/PrusaSlicer_192px_grayscale.png")
# splash: the printed head on a dark, layered background (the GUI draws the name to the left of it)
W = 600
img = Image.new("RGB", (W, W), (38, 44, 60))
d = ImageDraw.Draw(img)
for y in range(0, W, 12):
    c = 44 + (y * 30) // W
    d.rectangle([0, y, W, y + 5], fill=(c, c + 6, c + 22))
logo = Image.open(out + "/logo.png").convert("RGBA").resize((440, 440), Image.LANCZOS)
glow = Image.new("RGBA", (W, W), (0, 0, 0, 0))
ImageDraw.Draw(glow).ellipse([90, 110, 510, 530], fill=(255, 120, 40, 90))
img = Image.alpha_composite(img.convert("RGBA"), glow.filter(ImageFilter.GaussianBlur(40)))
img.alpha_composite(logo, (80, 80))
img.convert("RGB").save(out + "/splashscreen.jpg", quality=92)
img.convert("RGB").save(out + "/splashscreen-gcodepreview.jpg", quality=92)
PY
ls "$OUT"
