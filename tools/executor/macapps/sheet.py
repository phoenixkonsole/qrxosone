#!/usr/bin/env python3
"""Contact sheet: sheet.py OUT.png TITLE=FILE ... (thumbnails 320x240 with labels, 4 per row)."""
import sys
from PIL import Image, ImageDraw
items = [a.split("=", 1) for a in sys.argv[2:]]
W, H, L, C = 320, 240, 16, 4
rows = (len(items) + C - 1) // C
sheet = Image.new("RGB", (C * W, rows * (H + L)), (40, 40, 40))
d = ImageDraw.Draw(sheet)
for i, (t, f) in enumerate(items):
    x, y = (i % C) * W, (i // C) * (H + L)
    try:
        im = Image.open(f).convert("RGB"); im.thumbnail((W, H)); sheet.paste(im, (x, y + L))
    except Exception as e:
        d.text((x + 4, y + L + 4), "no image", fill=(255, 80, 80))
    d.text((x + 3, y + 2), t[:52], fill=(255, 255, 255))
sheet.save(sys.argv[1])
