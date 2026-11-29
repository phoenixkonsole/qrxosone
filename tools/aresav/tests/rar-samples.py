#!/usr/bin/env python3
"""Compressed RAR samples for ARES AV's tests from libarchive's own test suite (in the pinned
upstream/gimp/libarchive_3.8.11.orig.tar.xz, uuencoded): RAR 2.9/3.x, RAR5 compressed, RAR5 solid,
RAR4 and RAR5 with encrypted data or names.  rar-samples.py LIBARCHIVE.tar.xz OUTDIR"""
import binascii
import os
import sys
import tarfile

WANT = {
    "test_read_format_rar.rar.uu": "rar3.rar",
    "test_read_format_rar5_compressed.rar.uu": "rar5-compressed.rar",
    "test_read_format_rar5_multiple_files_solid.rar.uu": "rar5-solid.rar",
    "test_read_format_rar4_encrypted.rar.uu": "rar4-encrypted.rar",
    "test_read_format_rar5_encrypted_filenames.rar.uu": "rar5-encrypted-names.rar",
}
out = sys.argv[2]
os.makedirs(out, exist_ok=True)
with tarfile.open(sys.argv[1]) as t:
    for m in t.getmembers():
        base = os.path.basename(m.name)
        if base not in WANT:
            continue
        data = bytearray()
        for line in t.extractfile(m).read().decode().splitlines():
            if line.startswith("begin ") or line in ("end", "`", ""):
                continue
            try:
                data += binascii.a2b_uu(line)
            except binascii.Error:          # a few encoders pad differently
                n = (((ord(line[0]) - 32) & 63) * 4 + 5) // 3
                data += binascii.a2b_uu(line[:n])
        open(os.path.join(out, WANT[base]), "wb").write(data)
