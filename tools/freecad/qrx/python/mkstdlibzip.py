#!/usr/bin/env python3
"""Packs CPython's standard library for QRX OS One 64 into one ZIP file, lib/python313.zip.

Every module as bytecode only (module.pyc next to where module.py was, which zipimport loads),
compiled here by the build machine's 3.13 (same bytecode and magic number), stored without
compression: Python on the target opens one file instead of thousands, reads no source, compiles
nothing and inflates nothing. It is also the only way the library fits a disk with Amiga file
names (30 characters at most: __future__.cpython-313.opt-1.pyc is 32). Python puts
<prefix>/lib/python313.zip on sys.path by itself (PYTHONHOME is the app's folder).

    mkstdlibzip.py LIBDIR OUT.zip      LIBDIR: the installed lib/python3.13
"""
import importlib.util, os, py_compile, sys, zipfile, tempfile

SKIP_DIRS = {'test', 'tests', 'idlelib', 'tkinter', 'turtledemo', 'ensurepip', 'lib2to3', 'site-packages',
             '__pycache__', 'lib-dynload', 'venv', 'pydoc_data', 'unittest/test'}

def main():
    lib, out = sys.argv[1], sys.argv[2]
    n = 0
    with tempfile.TemporaryDirectory() as tmp, zipfile.ZipFile(out, 'w', zipfile.ZIP_STORED) as z:
        for root, dirs, files in os.walk(lib):
            rel = os.path.relpath(root, lib)
            dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS and not d.startswith('config-')
                             and os.path.join(rel, d).replace('./', '') not in SKIP_DIRS)
            for f in sorted(files):
                if not f.endswith('.py'):
                    continue
                src = os.path.join(root, f)
                arc = os.path.normpath(os.path.join(rel, f[:-3] + '.pyc'))
                pyc = os.path.join(tmp, 'x.pyc')
                try:
                    py_compile.compile(src, cfile=pyc, dfile='/stdlib/' + arc[:-1], doraise=True,
                                       invalidation_mode=py_compile.PycInvalidationMode.UNCHECKED_HASH)
                except py_compile.PyCompileError as e:
                    print('skipped', arc, e.msg.splitlines()[-1])
                    continue
                zi = zipfile.ZipInfo(arc, date_time=(2026, 1, 1, 0, 0, 0))
                z.writestr(zi, open(pyc, 'rb').read())
                n += 1
    print(f'{n} modules in {out}')

main()
