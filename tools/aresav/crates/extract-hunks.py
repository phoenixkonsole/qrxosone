#!/usr/bin/env python3
# Prints the part of a unified diff that changes files under PREFIX/<crate>/, with that prefix
# removed (paths a/<file>, b/<file>), so it applies with patch -p1 inside the unpacked crate.
#   extract-hunks.py DIFF PREFIX CRATE [FILE]   (FILE: only that file of the crate)
# Used to take the AROS changes of errno, getrandom and rustix from the ThunderRaven patch
# (tools/armithlon/thunderraven) instead of keeping a second copy of them here.
import sys
diff, prefix, crate = sys.argv[1], sys.argv[2].strip('/'), sys.argv[3]
only = sys.argv[4] if len(sys.argv) > 4 else None
want = f'{prefix}/{crate}/'
out, keep = [], False
lines = open(diff, encoding='utf-8', errors='surrogateescape').read().split('\n')
i = 0
while i < len(lines):
    l = lines[i]
    if l.startswith('--- ') and i + 1 < len(lines) and lines[i + 1].startswith('+++ '):
        new = lines[i + 1][4:].split('\t')[0]
        keep = new.startswith('b/' + want) and (only is None or new == 'b/' + want + only)
        if keep:
            old = l[4:].split('\t')[0]
            rel = new[len('b/' + want):]
            out.append('--- a/' + rel if old != '/dev/null' else '--- /dev/null')
            out.append('+++ b/' + rel)
        i += 2
        continue
    if l.startswith('diff ') or l.startswith('Index: ') or l.startswith('Only in '):
        keep = False
    elif keep:
        out.append(l)
    i += 1
sys.stdout.write('\n'.join(out) + ('\n' if out else ''))
