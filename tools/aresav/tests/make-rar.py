#!/usr/bin/env python3
"""RAR test archives for ARES AV, written from the published format descriptions (no RARLAB code, no RAR
packer needed): entries are stored (not compressed), which is a valid RAR archive every reader accepts.
  make-rar.py 4|5 OUT.rar NAME=FILE [NAME=FILE ...]
RAR4: marker block, main header, a file header per entry (method 0x30 "store"), end block; the header
checksum is the low 16 bits of the CRC32 of the header from its type byte on.
RAR5: signature, main header, a file header per entry (compression info 0 = store) with the data's CRC32,
end header; every header carries the CRC32 of its size field and everything after it."""
import struct
import sys
import zlib


def rar4(entries):
    out = bytearray(b"Rar!\x1a\x07\x00")

    def block(htype, flags, body):
        head = struct.pack("<BHH", htype, flags, 7 + len(body)) + body
        return struct.pack("<H", zlib.crc32(head) & 0xFFFF) + head

    out += block(0x73, 0, struct.pack("<HI", 0, 0))
    for name, data in entries:
        n = name.encode()
        body = struct.pack("<IIBIIBBHI", len(data), len(data), 2, zlib.crc32(data), 0x5B7D0000, 29, 0x30, len(n), 0x20) + n
        out += block(0x74, 0x8000, body) + data
    out += block(0x7B, 0x4000, b"")
    return bytes(out)


def vint(v):
    b = bytearray()
    while True:
        c = v & 0x7F
        v >>= 7
        b.append(c | (0x80 if v else 0))
        if not v:
            return bytes(b)


def rar5(entries):
    out = bytearray(b"Rar!\x1a\x07\x01\x00")

    def header(fields):
        size = vint(len(fields))
        return struct.pack("<I", zlib.crc32(size + fields)) + size + fields

    out += header(vint(1) + vint(0) + vint(0))                       # main: type 1, no flags, archive flags 0
    for name, data in entries:
        n = name.encode()
        fields = (vint(2) + vint(2) + vint(len(data)) +              # file, data area follows, its size
                  vint(4) + vint(len(data)) + vint(0x20) +           # file flags: CRC32 present; size; attributes
                  struct.pack("<I", zlib.crc32(data)) +
                  vint(0) + vint(0) + vint(len(n)) + n)              # store, Windows, name
        out += header(fields) + data
    out += header(vint(5) + vint(0) + vint(0))                       # end of archive
    return bytes(out)


ver, outp = sys.argv[1], sys.argv[2]
ents = []
for a in sys.argv[3:]:
    name, path = a.split("=", 1)
    ents.append((name, open(path, "rb").read()))
open(outp, "wb").write(rar4(ents) if ver == "4" else rar5(ents))
