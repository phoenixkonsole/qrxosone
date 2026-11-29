#!/usr/bin/env python3
"""Aura's pictures as C arrays (0xAARRGGBB) from aura-logo.png (the AURA logo, 1254 x 1254):
  aura_badge_<n>   the cat's head and arms in a round badge with a violet rim, n x n: the desktop's
                   corner button (48) and Aura's avatar (64, 40, 28)
  aura_logo_<n>    the whole logo, n x n: Aura's welcome screen (176)
Usage: make-logo-headers.py aura-logo.png OUTDIR   writes OUTDIR/aura_logo.h (Aura) and
OUTDIR/aura_badge.h (only the 48 px badge, for QRXDesktop's corner button)"""
import os
import sys
from PIL import Image, ImageDraw, ImageFilter

src = Image.open(sys.argv[1]).convert("RGBA")
# the head with the turban and the crossed arms
head = src.crop((360, 60, 920, 620))

def badge(n):
    s = n * 4                                     # drawn 4x larger, then reduced: smooth edges
    im = head.resize((s, s), Image.LANCZOS)
    mask = Image.new("L", (s, s), 0)
    ImageDraw.Draw(mask).ellipse((0, 0, s - 1, s - 1), fill=255)
    im.putalpha(mask)
    rim = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    w = max(4, s // 22)
    ImageDraw.Draw(rim).ellipse((w // 2, w // 2, s - 1 - w // 2, s - 1 - w // 2), outline=(168, 85, 247, 255), width=w)
    rim = rim.filter(ImageFilter.GaussianBlur(w / 3))
    im = Image.alpha_composite(im, rim)
    return im.resize((n, n), Image.LANCZOS)

def emit(name, im):
    n = im.size[0]
    px = list(im.get_flattened_data()) if hasattr(im, "get_flattened_data") else list(im.getdata())
    print(f"static const unsigned int {name}[{n} * {n}] = {{")
    for i in range(0, len(px), 8):
        print("  " + ", ".join("0x%02x%02x%02x%02x" % (a, r, g, b) for r, g, b, a in px[i:i + 8]) + ",")
    print("};")

out = sys.argv[2]
head_line = "/* Aura's pictures, 0xAARRGGBB, written by tools/llama/aura/art/make-logo-headers.py from aura-logo.png */"
sys.stdout = open(os.path.join(out, "aura_logo.h"), "w")
print(head_line)
print("#ifndef AURA_LOGO_H\n#define AURA_LOGO_H")
for n in (28, 40, 64):
    emit(f"aura_badge_{n}", badge(n))
emit("aura_logo_176", src.resize((176, 176), Image.LANCZOS))
print("#endif")
sys.stdout = open(os.path.join(out, "aura_badge.h"), "w")
print(head_line)
print("#ifndef AURA_BADGE_H\n#define AURA_BADGE_H")
emit("aura_badge_48", badge(48))
print("#endif")
