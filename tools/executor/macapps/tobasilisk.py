#!/usr/bin/env python3
"""Copy an extracted tree (file, file.rsrc, file.finf) into Basilisk II layout (.rsrc/, .finf/)."""
import os, sys, shutil
src, dst = sys.argv[1], sys.argv[2]
for dp, dn, fn in os.walk(src):
    rel = os.path.relpath(dp, src)
    # skip the copies of the downloaded archive and intermediate archives' own files
    out = os.path.join(dst, rel)
    for f in fn:
        if f.endswith((".rsrc", ".finf", ".triage.txt")): continue
        p = os.path.join(dp, f)
        os.makedirs(out, exist_ok=True)
        shutil.copyfile(p, os.path.join(out, f))
        if os.path.exists(p + ".rsrc"):
            os.makedirs(os.path.join(out, ".rsrc"), exist_ok=True)
            shutil.copyfile(p + ".rsrc", os.path.join(out, ".rsrc", f))
        if os.path.exists(p + ".finf"):
            os.makedirs(os.path.join(out, ".finf"), exist_ok=True)
            fi = open(p + ".finf", "rb").read()[:32].ljust(32, b"\0")
            open(os.path.join(out, ".finf", f), "wb").write(fi)
