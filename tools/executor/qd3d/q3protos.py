#!/usr/bin/env python3
"""Prototypes of the Quesa (QuickDraw 3D) API: q3protos.py QUESA_INCLUDE_DIR [NAMES_FILE]
Prints "ret|name|type1,type2,..." for every Q3_EXTERN_API_C function (or the names in NAMES_FILE)."""
import os, re, sys

def protos(inc):
    out = {}
    pat = re.compile(r'Q3_EXTERN_API_C\s*\(\s*(.*?)\s*\)\s*(\w+)\s*\((.*?)\)\s*;', re.S)
    for f in sorted(os.listdir(inc)):
        if not f.endswith(".h"): continue
        txt = open(os.path.join(inc, f), errors="replace").read()
        txt = re.sub(r'/\*.*?\*/', '', txt, flags=re.S)
        for m in pat.finditer(txt):
            ret, name, args = m.group(1), m.group(2), m.group(3)
            types = []
            for a in args.split(","):
                a = re.sub(r'\b_N(ullable|onnull)\b', '', a).strip()
                a = re.sub(r'\s+', ' ', a)
                if a in ("", "void"): continue
                t = re.sub(r'\s*\b\w+\s*(\[\s*\d*\s*\])?$', lambda mm: '*' if mm.group(1) else '', a).strip()
                types.append(t.replace(" *", "*"))
            out[name] = (re.sub(r'\s+', ' ', ret), types)
    return out

if __name__ == "__main__":
    p = protos(sys.argv[1])
    names = [l.strip() for l in open(sys.argv[2])] if len(sys.argv) > 2 else sorted(p)
    miss = []
    for n in names:
        if n in p:
            r, t = p[n]
            print(f"{r}|{n}|{','.join(t)}")
        elif n.startswith(("Q3", "E3")):
            miss.append(n)
    if miss:
        print("NOT IN QUESA: " + " ".join(miss), file=sys.stderr)
