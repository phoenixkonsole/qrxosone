#!/usr/bin/env python3
"""Writes os3-tests/asl, a QRXOS3 test of asl.library (no assembler needed): AllocAslRequest with
ASLFR_InitialDrawer "T:", AslRequest, then prints "fr_Drawer / fr_File" and FreeAslRequest.
QRX_MOS_ASL="drawer|file" answers the requester; an empty value cancels it."""
import struct, sys, os
code = bytearray()
fix = []                                   # (position of the displacement word, label)
def w(*ws):
    for x in ws: code.extend(struct.pack('>H', x))
def lea_pc(reg, label):                    # lea label(pc),An
    w(0x41FA | (reg << 9)); fix.append((len(code), label)); w(0)
def jsr(lvo): w(0x4EAE, lvo & 0xFFFF)
w(0x2C78, 0x0004)                          # move.l 4.w,a6
lea_pc(1, 'asl'); w(0x7025); jsr(-552)      # OpenLibrary("asl.library", 37)
w(0x2A40)                                  # move.l d0,a5
lea_pc(1, 'dos'); w(0x7024); jsr(-552)      # OpenLibrary("dos.library", 36)
w(0x2840)                                  # move.l d0,a4
lea_pc(0, 'tags'); lea_pc(1, 'drw'); w(0x2149, 0x0004)   # tags[0].ti_Data = "T:"
w(0x2C4D, 0x7000); jsr(-48)                # AllocAslRequest(ASL_FileRequest, tags)
w(0x2640, 0x204B, 0x93C9); jsr(-60)        # AslRequest(req, NULL)
w(0x2C4C, 0x222B, 0x0008); jsr(-948)       # PutStr(fr_Drawer)
lea_pc(0, 'sep'); w(0x2208); jsr(-948)      # PutStr(" / ")
w(0x222B, 0x0004); jsr(-948)               # PutStr(fr_File)
lea_pc(0, 'nl'); w(0x2208); jsr(-948)       # PutStr("\n")
w(0x2C4D, 0x204B); jsr(-54)                # FreeAslRequest(req)
w(0x7000, 0x4E75)                          # moveq #0,d0; rts
labels = {}
def data(name, b):
    while len(code) % 4: code.append(0)
    labels[name] = len(code); code.extend(b)
data('tags', struct.pack('>IIII', 0x80080009, 0, 0, 0))
data('asl', b'asl.library\0'); data('dos', b'dos.library\0'); data('drw', b'T:\0')
data('sep', b' / \0'); data('nl', b'\n\0')
while len(code) % 4: code.append(0)
for pos, l in fix:
    code[pos:pos+2] = struct.pack('>h', labels[l] - pos)
n = len(code) // 4
hunk = struct.pack('>IIIIII', 0x3F3, 0, 1, 0, 0, n) + struct.pack('>II', 0x3E9, n) + bytes(code) + struct.pack('>I', 0x3F2)
open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'asl'), 'wb').write(hunk)
