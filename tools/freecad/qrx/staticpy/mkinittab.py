#!/usr/bin/env python3
"""Writes the table of FreeCAD's built-in Python modules for QRX OS One 64.

AROS 64 has no shared libraries: each FreeCAD module (Part, PartGui, Sketcher, ...) is a static
archive (CMake builds FreeCAD's SHARED libraries as static ones on this platform) and is linked into
the FreeCAD program whole (relink.sh). Python finds them as built-in modules: this script looks up the PyInit_<name>
function each object defines (llvm-nm) and writes a C file whose qrx_freecad_register_modules()
calls PyImport_AppendInittab for every one. FreeCAD's main() calls it before Python starts
(patches/freecad). Built-in modules come first in Python's import order, so "import Part" gets the
linked-in module and the Mod/Part directory keeps its Python files (Init.py, BOPTools, ...).

    mkinittab.py NM OUT.c MODULE.a...
"""
import os, subprocess, sys

def qualified(name, archive):
    """The import name: PySide6's modules (lib/Qt*.cpython-313.a) live in the package PySide6; a
    module under site-packages in the package of its directory (shiboken6/Shiboken, pivy/_coin,
    numpy/_core/_multiarray_umath, ...); FreeCAD's are top level."""
    base = os.path.basename(archive)
    if base.startswith('Qt') and '.cpython-' in base and '/site-packages/' not in archive:
        return 'PySide6.' + name
    if '/site-packages/' in archive:
        pkg = os.path.dirname(archive.split('/site-packages/', 1)[1])
        return '.'.join(pkg.split('/') + [name]) if pkg else name
    return name

def main():
    nm, out, objs = sys.argv[1], sys.argv[2], sys.argv[3:]
    names = []
    for o in objs:
        syms = subprocess.run([nm, '--defined-only', '-g', o], capture_output=True, text=True, check=True).stdout
        for line in syms.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[1] == 'T' and parts[2].startswith('PyInit_'):
                names.append((parts[2][len('PyInit_'):], o))
    seen = {}
    for n, o in names:
        if n in seen:
            sys.exit(f'mkinittab: PyInit_{n} in both {seen[n]} and {o}')
        seen[n] = o
    with open(out, 'w') as f:
        f.write('/* written by tools/freecad/qrx/staticpy/mkinittab.py: FreeCAD\'s linked-in Python modules */\n')
        f.write('#include <Python.h>\n\n')
        for n, _ in sorted(names):
            f.write(f'extern PyObject *PyInit_{n}(void);\n')
        f.write('\nvoid qrx_freecad_register_modules(void)\n{\n')
        for n, o in sorted(names):
            f.write(f'    PyImport_AppendInittab("{qualified(n, o)}", PyInit_{n});\n')
        f.write('}\n')
    print(f'{len(names)} modules: ' + ' '.join(sorted(qualified(n, o) for n, o in names)))

main()
