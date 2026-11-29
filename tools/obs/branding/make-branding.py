#!/usr/bin/env python3
"""PawCast's logo and icons, drawn here (no artwork of the OBS Project is used).

The emblem: a white paw print on a rounded square, from violet at the top to coral at the bottom,
with three broadcast waves at its upper right. Drawn at 4x and scaled down (smooth edges).
  make-branding.py OUTDIR
writes OUTDIR/emblem-512.png  the emblem, transparent corners, 512 x 512
       OUTDIR/logo.png        128 x 128 (in the package, as the other App Store apps have)
       OUTDIR/Start.info      64 x 64 PNG: the AROS icon of the package's Start script
       OUTDIR/obs.png         256 x 256: the frontend's window and About icon (replaces
                              frontend/forms/images/obs.png in the build)
The App Store's icon header: tools/armithlon/appstore/make-icon-header.py OUTDIR/emblem-512.png pawcast."""
import math, os, sys
from PIL import Image, ImageDraw

out = sys.argv[1]
os.makedirs(out, exist_ok=True)
S = 2048  # drawing size (4 x 512)

def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))

# the rounded square with a vertical gradient
top, bottom = (106, 61, 232), (255, 112, 101)
grad = Image.new("RGB", (S, S))
gd = ImageDraw.Draw(grad)
for y in range(S):
    gd.line([(0, y), (S, y)], fill=lerp(top, bottom, y / (S - 1)))
mask = Image.new("L", (S, S), 0)
ImageDraw.Draw(mask).rounded_rectangle([64, 64, S - 64, S - 64], radius=420, fill=255)
img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
img.paste(grad, (0, 0), mask)
d = ImageDraw.Draw(img)

white = (255, 255, 255, 255)
# the paw: a main pad and four toes, a little left of and below the centre
cx, cy = 900, 1260
d.ellipse([cx - 360, cy - 250, cx + 360, cy + 330], fill=white)
for ang, dist, rx, ry in ((-62, 560, 150, 190), (-22, 600, 160, 205), (22, 600, 160, 205), (62, 560, 150, 190)):
    a = math.radians(ang - 90)
    tx, ty = cx + dist * math.cos(a), cy + dist * math.sin(a) + 40
    d.ellipse([tx - rx, ty - ry, tx + rx, ty + ry], fill=white)

# three broadcast waves at the upper right
ox, oy = 1430, 640
for i, r in enumerate((150, 290, 430)):
    w = 70
    d.arc([ox - r, oy - r, ox + r, oy + r], start=-75, end=-15, fill=(255, 255, 255, 235 - 35 * i), width=w)
d.ellipse([ox - 55, oy - 55, ox + 55, oy + 55], fill=white)

em = img.resize((512, 512), Image.LANCZOS)
em.save(os.path.join(out, "emblem-512.png"))
img.resize((128, 128), Image.LANCZOS).save(os.path.join(out, "logo.png"))
img.resize((64, 64), Image.LANCZOS).save(os.path.join(out, "Start.info"), format="PNG")
img.resize((256, 256), Image.LANCZOS).save(os.path.join(out, "obs.png"))
print("branding written to", out)
