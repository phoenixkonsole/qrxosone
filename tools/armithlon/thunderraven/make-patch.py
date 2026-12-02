#!/usr/bin/env python3
"""Writes thunderraven-153.8.0-aros.patch from a work tree: every file under comm/ with a .qrxorig copy
(kept by spidermonkey/qorig.sh before its first change) against that copy, and every new file under
comm/ listed in qrx-new-files.txt at the top of the tree. Only comm/: Gecko's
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
new = []
nf = os.path.join(top, 'qrx-new-files.txt')
if os.path.exists(nf):
    new = sorted({l.strip() for l in open(nf) if l.strip().startswith('comm/')})
for rel in sorted(pairs) + new:
    cur = os.path.join(top, rel)
    orig = cur + '.qrxorig'
    a = open(orig, encoding='utf8').read().splitlines(True) if os.path.exists(orig) else []
    b = open(cur, encoding='utf8').read().splitlines(True)
    out += difflib.unified_diff(a, b, 'a/' + rel if a else '/dev/null', 'b/' + rel)
open(os.path.join(here, 'thunderraven-153.8.0-aros.patch'), 'w', encoding='utf8').writelines(out)
print(f'{len(pairs)} changed, {len(new)} new files')
