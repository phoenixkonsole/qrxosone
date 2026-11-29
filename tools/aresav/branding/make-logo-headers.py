#!/usr/bin/env python3
"""ARES AV's pictures from ares-av-logo.png (the ARES AV logo, 1254 x 1254, navy background):
  ares_emblem_<n>   helmet, shield and laurel, n x n, opaque on the logo's navy: the window's
                    title (36) and the overview (128)
  ares_wordmark     "ARES AV / ANTIVIRUS", 224 px wide: the overview and the about box
and ares-av-icon.png (512 x 512, rounded square with transparency), from which
tools/armithlon/appstore/make-icon-header.py makes the App Store icon (icon_aresav.h), and the
package's logo.png (128) and Start.info (64 x 64 PNG: the AROS icon of the Start script).
Usage: make-logo-headers.py ares-av-logo.png OUTDIR   writes OUTDIR/ares_logo.h, ares-av-icon.png,
logo.png and Start.info"""
import os
import sys
from PIL import Image, ImageDraw

src = Image.open(sys.argv[1]).convert("RGB")
out = sys.argv[2]
os.makedirs(out, exist_ok=True)
emblem = src.crop((215, 25, 1039, 849))
word = src.crop((60, 872, 1194, 1060))

def arr(name, im):
    im = im.convert("RGBA")
    w, h = im.size
    px = list(im.get_flattened_data()) if hasattr(im, "get_flattened_data") else list(im.getdata())
    lines = [f"#define {name}_W {w}", f"#define {name}_H {h}", f"static const unsigned int {name}[{w} * {h}] = {{"]
    for i in range(0, len(px), 8):
        lines.append("  " + ", ".join("0x%02x%02x%02x%02x" % (a, r, g, b) for r, g, b, a in px[i:i + 8]) + ",")
    lines.append("};")
    return "\n".join(lines)

parts = ["/* ARES AV pictures, 0xAARRGGBB; written by branding/make-logo-headers.py from ares-av-logo.png */",
         "#define ARES_LOGO_BG 0x00051C   /* the logo's navy: the window's background */"]
for n in (36, 128):
    parts.append(arr(f"ares_emblem_{n}", emblem.resize((n, n), Image.LANCZOS)))
ww = 224
parts.append(arr("ares_wordmark", word.resize((ww, round(word.height * ww / word.width)), Image.LANCZOS)))
with open(os.path.join(out, "ares_logo.h"), "w") as f:
    f.write("\n".join(parts) + "\n")

# the app icon: the emblem in a rounded square (transparent corners)
s = 512
icon = emblem.resize((s, s), Image.LANCZOS).convert("RGBA")
mask = Image.new("L", (s * 4, s * 4), 0)
ImageDraw.Draw(mask).rounded_rectangle((0, 0, s * 4 - 1, s * 4 - 1), radius=s * 4 // 5, fill=255)
icon.putalpha(mask.resize((s, s), Image.LANCZOS))
icon.save(os.path.join(out, "ares-av-icon.png"))
icon.resize((128, 128), Image.LANCZOS).save(os.path.join(out, "logo.png"))
icon.resize((64, 64), Image.LANCZOS).save(os.path.join(out, "Start.info"), format="PNG")
