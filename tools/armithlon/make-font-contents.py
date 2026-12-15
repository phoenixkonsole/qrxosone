#!/usr/bin/env python3
"""Write the Amiga font contents files (<name>.font) for bitmap font directories.

usage: make-font-contents.py FONTSDIR NAME...
FONTSDIR/NAME/<size> are Amiga font files (hunk files with a DiskFontHeader); diskfont.library
only finds a font through FONTSDIR/NAME.font, which AROS' source tree does not carry.
Format: UWORD fch_FileID (0x0f00), UWORD fch_NumEntries, then per size
char fc_FileName[256] ("name/size"), UWORD fc_YSize, UBYTE fc_Style, UBYTE fc_Flags (big-endian).
"""
import os, struct, sys

def header(path):
    d = open(path, 'rb').read()
    if d[:4] != b'\x00\x00\x03\xf3': return None
    i = 24                                  # one hunk: HUNK_HEADER, 0, 1, 0, 0, size
    if d[i:i + 4] not in (b'\x00\x00\x03\xe9', b'\x00\x00\x03\xea'): return None   # HUNK_CODE/DATA
    h = d[i + 8:]
    # moveq #n,d0; rts (4), Node (14), dfh_FileID (2) = 0x0f80, dfh_Revision, dfh_Segment, dfh_Name[32],
    # struct TextFont: Message (20), tf_YSize, tf_Style, tf_Flags
    if struct.unpack('>H', h[18:20])[0] != 0x0f80: return None
    return struct.unpack('>HBB', h[78:82])

def main():
    root = sys.argv[1]
    for name in sys.argv[2:]:
        d = os.path.join(root, name)
        ents = []
        for f in os.listdir(d):
            if not f.isdigit(): continue
            hd = header(os.path.join(d, f))
            if hd: ents.append((hd[0], f'{name}/{f}', hd[1], hd[2]))
        if not ents:
            print(f'{name}: no font files', file=sys.stderr); continue
        ents.sort()
        out = struct.pack('>HH', 0x0f00, len(ents))
        for ys, fn, st, fl in ents:
            out += fn.encode().ljust(256, b'\0') + struct.pack('>HBB', ys, st, fl)
        open(os.path.join(root, name + '.font'), 'wb').write(out)
        print(f'{name}.font: {len(ents)} sizes ({", ".join(str(e[0]) for e in ents)})')

main()
