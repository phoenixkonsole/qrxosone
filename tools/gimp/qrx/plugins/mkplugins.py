#!/usr/bin/env python3
"""GIMP's plug-ins as one program, for QRX OS One 64 (statically linked, each plug-in would be
about 40 MB).

    mkplugins.py GIMP-BUILD-DIR OUTDIR STATICMOD-OBJECTS...

For every plug-in executable of the build (lib/gimp/3.0/plug-ins/<name>/<name>), its link command
(ninja -t commands) names its object files and its own archives (those under plug-ins/); they
become one relocatable object whose main is qrxplugin_<n>_main and whose other symbols are
local, so plug-ins with equal function names do not clash. A dispatcher main() picks the plug-in
by the basename of argv[0]. All of it, with the libraries of all the link commands and the
static modules, makes OUTDIR/gimp-plugins. OUTDIR/stub is the program that goes into each
plug-in's place (plugin-stub.c). Writes OUTDIR/plugins.txt: the plug-in names."""
import os, re, shlex, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
tools = os.path.dirname(os.path.dirname(here))
llvm = os.environ.get('QRX_LLVM', '/opt/qrx-os-one/ec64llvm-fpu/build') + '/bin'
cc = os.path.join(tools, 'cross', 'm68k64-aros-cc')
build, out = sys.argv[1], sys.argv[2]
modobjs = sys.argv[3:]
os.makedirs(out, exist_ok=True)

targets = subprocess.run(['ninja', '-C', build, '-t', 'targets', 'all'], capture_output=True, text=True,
                         check=True).stdout
plugins = []
for line in targets.splitlines():
    t = line.split(':')[0]
    if t.startswith('plug-ins/') and line.split(':', 1)[1].strip() in ('c_LINKER', 'cpp_LINKER'):
        name = os.path.basename(t)
        if '.' in name:
            continue
        plugins.append(t)
plugins.sort()

libs_seen, libs = set(), []
table = []
objs = []
for n, t in enumerate(plugins):
    name = os.path.basename(t)
    cmd = subprocess.run(['ninja', '-C', build, '-t', 'commands', t], capture_output=True, text=True,
                         check=True).stdout.strip().splitlines()[-1]
    argv = shlex.split(cmd)
    ins, i = [], 1
    while i < len(argv):
        a = argv[i]
        if a == '-o':
            i += 2; continue
        if a.endswith('.o'):
            ins.append(os.path.join(build, a))
        elif a.endswith('.a') and 'plug-ins/' in a:
            ins += ['--whole-archive', os.path.join(build, a), '--no-whole-archive']
        elif not a.startswith('-Wl,--start-group') and not a.startswith('-Wl,--end-group'):
            key = a
            if a.endswith('.a') and not os.path.isabs(a):
                a = os.path.join(build, a); key = a
            if key not in libs_seen:
                libs_seen.add(key); libs.append(a)
        i += 1
    sym = 'qrxplugin_%d_main' % n
    o = os.path.join(out, name + '.o')
    subprocess.run([llvm + '/ld.lld', '-r', '-o', o + '.tmp'] + ins, check=True)
    subprocess.run([llvm + '/llvm-objcopy', '--redefine-sym', 'main=' + sym, '--keep-global-symbol=main',
                    o + '.tmp', o], check=True)
    os.unlink(o + '.tmp')
    objs.append(o)
    table.append((name, sym))

with open(os.path.join(out, 'dispatch.c'), 'w') as f:
    f.write('/* made by tools/gimp/qrx/plugins/mkplugins.py: GIMP\'s plug-ins as one program */\n')
    f.write('#include <stdio.h>\n#include <string.h>\n')
    f.write('#ifdef __cplusplus\nextern "C" {\n#endif\n')
    for name, sym in table:
        f.write('int %s (int argc, char **argv);\n' % sym)
    f.write('#ifdef __cplusplus\n}\n#endif\n')
    f.write('static const struct { const char *name; int (*main) (int, char **); } plugins[] = {\n')
    for name, sym in table:
        f.write('  { "%s", %s },\n' % (name, sym))
    f.write('  { 0, 0 }\n};\n')
    f.write('''int main (int argc, char **argv)
{
  const char *n = argc > 0 && argv[0] ? argv[0] : "";
  const char *s = strrchr (n, '/'), *c = strrchr (n, ':');
  if (c && (!s || c > s)) s = c;
  if (s) n = s + 1;
  for (int i = 0; plugins[i].name; i++)
    if (strcmp (plugins[i].name, n) == 0)
      return plugins[i].main (argc, argv);
  fprintf (stderr, "gimp-plugins: no plug-in named %s\\n", n);
  return 20;
}
''')
with open(os.path.join(out, 'plugins.txt'), 'w') as f:
    f.write('\n'.join(name for name, _ in table) + '\n')

drv = cc.replace('m68k64-aros-cc', 'm68k64-aros-c++')
subprocess.run([drv, '-O2', '-o', os.path.join(out, 'gimp-plugins'), os.path.join(out, 'dispatch.c')] + objs + modobjs +
               libs, check=True)
subprocess.run([cc, '-O2', '-o', os.path.join(out, 'stub'), os.path.join(here, 'plugin-stub.c')], check=True)
print('%d plug-ins' % len(table))
