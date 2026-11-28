#!/usr/bin/env python3
"""Writes thunderraven-153.8.0-aros.patch from a work tree: every file under comm/ with a .qrxorig copy
(kept by spidermonkey/qorig.sh before its first change) against that copy. Only comm/: Gecko's
changes belong to ThunderCat's patch (../spidermonkey/make-patch.py), and the branding directory
comm/mail/branding/thunderraven is made by branding/install-branding.sh.
Usage: make-patch.py <thunderbird-153.8.0 tree>"""
import difflib, os, sys
here = os.path.dirname(os.path.abspath(__file__))
top = os.path.abspath(sys.argv[1])
out, pairs = [], []
for d, _, files in os.walk(os.path.join(top, 'comm')):
    for f in files:
        if f.endswith('.qrxorig'):
            pairs.append(os.path.relpath(os.path.join(d, f[:-8]), top))
for rel in sorted(pairs):
    cur = os.path.join(top, rel)
    a = open(cur + '.qrxorig', encoding='utf8').read().splitlines(True)
    b = open(cur, encoding='utf8').read().splitlines(True)
    out += difflib.unified_diff(a, b, 'a/' + rel, 'b/' + rel)
open(os.path.join(here, 'thunderraven-153.8.0-aros.patch'), 'w', encoding='utf8').writelines(out)
print(f'{len(pairs)} changed files')
