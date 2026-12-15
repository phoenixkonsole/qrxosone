#!/usr/bin/env python3
"""Write a Zune (MUI) global.prefs that sets only the normal font.

usage: make-zune-prefs.py OUT FONT   (FONT as Zune stores it, e.g. "arial/13")
IFF FORM PREF: PRHD (struct PrefHeader, 6 bytes) and MUIC, a list of big-endian
(ULONG id, ULONG len, data) records; id 0x1e is MUICFG_Font_Normal (configdata.h).
Unset entries keep Zune's defaults; the other font presets fall back to the normal font.
"""
import struct, sys

def chunk(cid, data):
    return cid + struct.pack('>I', len(data)) + data + (b'\0' if len(data) & 1 else b'')

out, font = sys.argv[1], sys.argv[2]
val = font.encode() + b'\0'
muic = struct.pack('>II', 0x1e, len(val)) + val
body = b'PREF' + chunk(b'PRHD', struct.pack('>BBI', 0, 0, 0)) + chunk(b'MUIC', muic)
open(out, 'wb').write(b'FORM' + struct.pack('>I', len(body)) + body)
