#!/usr/bin/env python3
"""KittyPlay's icons and logos, from kittyplay-logo.png (the logo with its name, on white).

The emblem is the logo above the name (rows 0 to 977), its white background made transparent by a
flood fill from the edges (the black outlines keep the cat's white fur), cut to a square.
  make-branding.py OUTDIR
writes OUTDIR/emblem-512.png   the emblem, transparent, 512 x 512
       OUTDIR/logo.png         128 x 128 (in the package, as the other App Store apps have)
       OUTDIR/Start.info       64 x 64 PNG: the AROS icon of the package's Start script
       OUTDIR/kittyplay_logo.h the emblem for the player window's idle screen: 112 x 112 XRGB,
                               already blended onto black (the video area), for WritePixelArray
The App Store's icon header comes from tools/armithlon/appstore/make-icon-header.py emblem-512.png."""
import os, sys
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
out = sys.argv[1]
os.makedirs(out, exist_ok=True)
src = Image.open(os.path.join(HERE, "kittyplay-logo.png")).convert("RGB")
w, h = src.size
em = src.crop((0, 0, w, 978))

# flood the white background from every edge pixel that is white, marking it with a colour the logo lacks
MARK = (1, 254, 3)
work = em.copy()
for x in range(0, work.width, 8):
    for y in (0, work.height - 1):
        if min(work.getpixel((x, y))) > 230:
            ImageDraw.floodfill(work, (x, y), MARK, thresh=60)
for y in range(0, work.height, 8):
    for x in (0, work.width - 1):
        if min(work.getpixel((x, y))) > 230:
            ImageDraw.floodfill(work, (x, y), MARK, thresh=60)
rgba = em.convert("RGBA")
px, wp = rgba.load(), work.load()
for y in range(rgba.height):
    for x in range(rgba.width):
        if wp[x, y] == MARK:
            px[x, y] = (255, 255, 255, 0)
box = rgba.getbbox()
rgba = rgba.crop(box)
side = max(rgba.size) * 104 // 100
sq = Image.new("RGBA", (side, side), (255, 255, 255, 0))
sq.paste(rgba, ((side - rgba.width) // 2, (side - rgba.height) // 2))
sq.resize((512, 512), Image.LANCZOS).save(os.path.join(out, "emblem-512.png"))
sq.resize((128, 128), Image.LANCZOS).save(os.path.join(out, "logo.png"))
sq.resize((64, 64), Image.LANCZOS).save(os.path.join(out, "Start.info"), format="PNG")

N = 112
small = sq.resize((N, N), Image.LANCZOS)
black = Image.new("RGBA", (N, N), (0, 0, 0, 255))
flat = Image.alpha_composite(black, small).convert("RGB")
with open(os.path.join(out, "kittyplay_logo.h"), "w") as f:
    f.write("/* KittyPlay's emblem, %d x %d XRGB on black; written by tools/vlc/branding/make-branding.py */\n" % (N, N))
    f.write("#define KITTYPLAY_LOGO_SIZE %d\n" % N)
    f.write("static const unsigned int kittyplay_logo[%d * %d] = {\n" % (N, N))
    data = list(flat.get_flattened_data()) if hasattr(flat, "get_flattened_data") else list(flat.getdata())
    for i in range(0, len(data), 8):
        f.write("  " + ", ".join("0x00%02x%02x%02x" % p for p in data[i:i + 8]) + ",\n")
    f.write("};\n")
print("branding written to", out)
