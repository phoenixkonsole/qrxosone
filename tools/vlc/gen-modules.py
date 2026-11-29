#!/usr/bin/env python3
"""Writes modules.h, the table vlc_static_modules of the VLC modules linked into qrxvlc.
A module's entry point is vlc_entry__<MODULE_NAME>, which is not always the library's name
(libpacketizer_h264_plugin.a has vlc_entry__h264): the entry points come from llvm-nm.
usage: gen-modules.py modules.h nm-output-file"""
import re, sys
names = []
for line in open(sys.argv[2]):
    m = re.search(r" T vlc_entry__(\w+)$", line.strip())
    if m and m.group(1) not in names:
        names.append(m.group(1))
with open(sys.argv[1], 'w') as f:
    f.write('/* written by tools/vlc/gen-modules.py: do not edit */\n')
    f.write('typedef int (*vlc_set_cb)(void *, void *, int, ...);\n')
    f.write('typedef int (*vlc_plugin_cb)(vlc_set_cb, void *);\n')
    for n in names:
        f.write('int vlc_entry__%s(vlc_set_cb, void *);\n' % n)
    f.write('vlc_plugin_cb vlc_static_modules[] = {\n')
    for n in names:
        f.write('    vlc_entry__%s,\n' % n)
    f.write('    0\n};\n')
print(len(names), 'modules:', ' '.join(names))
