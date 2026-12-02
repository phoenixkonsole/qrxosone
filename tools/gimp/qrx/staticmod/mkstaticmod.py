#!/usr/bin/env python3
"""Turns "modules" (relocatable objects that cross/m68k64-aros-cc made for -shared: GEGL
operations, babl extensions, GIMP modules, GTK's print backends) into parts of a program.

    mkstaticmod.py OUTDIR [--self PROGRAM] MODULE.so...

Each module's global symbols get a prefix of their own (llvm-objcopy --redefine-syms), so the
modules' equal entry points (gegl_module_register, init, ...) do not clash; references between
the module's own files stay as they are. OUTDIR gets one object per module and table.c: the
table qrx_static_symbols that libqrxaroscompat's dlopen/dlsym and GLib's gmodule-aros.c search.
A module's name is "<directory>/<file name without .so>", as dlopen computes it from the path.
--self PROGRAM adds the program's own *_get_type functions as module "" (GtkBuilder looks up
types it does not know yet with g_module_symbol on the program itself); give it the program
linked once without the table.
Prints the objects to link (OUTDIR/*.o and table.c)."""
import os, re, subprocess, sys

llvm = os.environ.get('QRX_LLVM', '/opt/qrx-os-one/ec64llvm-fpu/build') + '/bin'

def defined_globals(path):
    out = subprocess.run([llvm + '/llvm-nm', '--defined-only', '--extern-only', path],
                         capture_output=True, text=True, check=True).stdout
    syms = []
    for line in out.splitlines():
        p = line.split()
        if len(p) == 3 and p[1] in 'TDBRCVW':
            syms.append(p[2])
    return syms

def main():
    args = sys.argv[1:]
    out = args.pop(0)
    self_prog = None
    if args and args[0] == '--self':
        args.pop(0); self_prog = args.pop(0)
    os.makedirs(out, exist_ok=True)
    entries, decls, objs = [], [], []
    for i, mod in enumerate(args):
        key = os.path.basename(os.path.dirname(mod)) + '/' + re.sub(r'\.(so|la|dll)$', '', os.path.basename(mod))
        tag = 'qrxmod%d_' % i
        syms = defined_globals(mod)
        mapping = os.path.join(out, 'mod%d.syms' % i)
        with open(mapping, 'w') as f:
            for s in syms:
                f.write('%s %s%s\n' % (s, tag, s))
        obj = os.path.join(out, 'mod%d.o' % i)
        subprocess.run([llvm + '/llvm-objcopy', '--redefine-syms=' + mapping, mod, obj], check=True)
        objs.append(obj)
        for s in syms:
            # AROS's library markers (__aros_libreq_SysBase.0) are no C identifiers and nothing
            # looks them up with dlsym: renamed with the rest, but left out of the table
            if not re.match(r'^[A-Za-z_][A-Za-z0-9_]*$', s):
                continue
            decls.append('extern char %s%s[];' % (tag, s))
            entries.append('  { "%s", "%s", %s%s },' % (key, s, tag, s))
    if self_prog:
        for s in defined_globals(self_prog):
            if s.endswith('_get_type'):
                decls.append('extern char %s[];' % s)
                entries.append('  { "", "%s", %s },' % (s, s))
    with open(os.path.join(out, 'table.c'), 'w') as f:
        f.write('/* made by tools/gimp/qrx/staticmod/mkstaticmod.py */\n')
        # C linkage also when the program's link compiles this file as C++ (a const array would be
        # internal there, and the weak reference in dlopen would stay 0)
        f.write('#ifdef __cplusplus\nextern "C" {\n#endif\n')
        f.write('struct qrx_static_symbol { const char *module; const char *symbol; void *address; };\n')
        f.write('\n'.join(decls) + '\n')
        f.write('extern const struct qrx_static_symbol qrx_static_symbols[];\n')
        f.write('const struct qrx_static_symbol qrx_static_symbols[] = {\n')
        f.write('\n'.join(entries) + '\n  { 0, 0, 0 }\n};\n')
        f.write('#ifdef __cplusplus\n}\n#endif\n')
    print(' '.join(objs + [os.path.join(out, 'table.c')]))

main()
