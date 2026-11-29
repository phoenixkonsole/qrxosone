#!/usr/bin/env python3
"""Checks every library vector of QRXMorphOS (qrx_mos_*.c) and of the test
programs (mos-tests/mos.h) against the .fd files of an AROS SDK, which use
the same vectors as AmigaOS and MorphOS.

    check_mos_lvos.py <AROS SDK fd directory, e.g. .../AROS/Development/fd>

MorphOS-only functions without an AROS counterpart are listed in KNOWN."""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
KNOWN = {"NewGetSystemAttrsA": -906}   # exec, MorphOS only (seen in real binaries)
LIBS = {"exec": "exec_lib.fd", "dos": "dos_lib.fd", "utility": "utility_lib.fd",
        "intuition": "intuition_lib.fd", "graphics": "graphics_lib.fd",
        "gadtools": "gadtools_lib.fd", "cybergraphics": "cybergraphics_lib.fd",
        "locale": "locale_lib.fd", "timer": "timer_lib.fd"}
BASES = {"SysBase": "exec", "DOSBase": "dos", "UtilityBase": "utility",
         "IntuitionBase": "intuition", "GfxBase": "graphics", "GadToolsBase": "gadtools",
         "CyberGfxBase": "cybergraphics"}


def read_fd(path):
    lvos, bias = {}, None
    for line in open(path, encoding="latin-1"):
        line = line.strip()
        if line.startswith("##bias"):
            bias = int(line.split()[1])
            continue
        if not line or line[0] in "#*":
            continue
        lvos[line.split("(")[0]] = -bias
        bias += 6
    return lvos


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    fds = {k: read_fd(os.path.join(sys.argv[1], v)) for k, v in LIBS.items()}
    bad = checked = 0
    src = "".join(open(os.path.join(HERE, f)).read() for f in
                  ("qrx_mos_exec.c", "qrx_mos_dos.c", "qrx_mos_libs.c", "qrx_mos_gui.c"))
    for lvo, name in re.findall(r'\{\s*(-\d+),\s*"(\w+)",', src):
        checked += 1
        want = [d[name] for d in fds.values() if name in d] or \
            ([KNOWN[name]] if name in KNOWN else [])
        if int(lvo) not in want:
            print(f"FAIL {name}: table {lvo}, fd {want or 'unknown'}")
            bad += 1
    hdr = open(os.path.join(HERE, "mos-tests", "mos.h")).read()
    for name, base, lvo in re.findall(
            r"static inline [^\n]*?\b(\w+)\([^\n]*?call_os\((\w+), (-\d+)\)", hdr):
        if base not in BASES:          # a library without an .fd entry here (MUIMasterBase)
            continue
        checked += 1
        if fds[BASES[base]].get(name) != int(lvo):
            print(f"FAIL mos.h {name}: {lvo}, fd {fds[BASES[base]].get(name)}")
            bad += 1
    print(f"{checked} library vectors checked, {bad} wrong")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
