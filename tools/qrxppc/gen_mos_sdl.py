#!/usr/bin/env python3
"""gen_mos_sdl.py SDK_INCLUDE TINYGL_INC QGL_GEN_C QRX_MOS_SDL_C SDL2_FD... > qrx_mos_sdl_gen.h

The vector tables of MorphOS' powersdl.library, powersdl_mixer.library, powersdl_image.library,
powersdl_ttf.library, tinygl.library and sdl2.library for QRXMorphOS (qrx_mos_sdl.c). All take the PPC SysV ABI.

  SDK_INCLUDE  Developer/usr/local/include of Aminet's dev/misc/powersdl_sdk.lha (its ppcinline
               headers give each function's vector offset; powersdl_mixer.library takes its base
               in r12 and the arguments from r3 on)
  TINYGL_INC   Free Pascal's packages/opengl/src/tinygl.inc (the tinygl.library vectors; C
               programs call them with the GLContext in r3, the GL function's arguments after it)
  SDL2_FD      src/core/morphos/sdk/fd/sdl2_lib.fd of MorphOS' SDL2 port (github.com/BeWorld2018/SDL,
               branch release-2.32.x-MOS; sdl2.library 53): base in r12, arguments from r3 on,
               except SDL_InitTGL, SDL_InitTGL2 and SDL_SetExitPointer (base in r3); after it the
               .fd files of sdl2_image, sdl2_mixer and sdl2_ttf (BeWorld2018/SDL_image, SDL_mixer,
               SDL_ttf, branch SDL2-MOS), all handled by S2_<function>

Each entry names a handler S_<function> when there is one (made here, or defined in
QRX_MOS_SDL_C, which is read for them: run this again when it gains one); a function without one
has a null handler, which QRXMorphOS reports as "not implemented" when it is called.
EXTRA_GL lists vectors that are not in tinygl.inc.

Both sources give the offset of the vector's address word, which a PPC caller loads and jumps to:
the vector itself (its LVO) is two bytes further down, at -(offset + 2)."""
import os
import re
import sys

# tinygl.library vectors outside tinygl.inc (Free Pascal's tinygl.pas): (offset, name)
EXTRA_GL = [(634, 'TGLGetContexts'), (640, 'GLInit'), (646, 'GLClose'), (838, 'GLAInitializeContextWindowed'),
            (844, 'GLADestroyContextWindowed'), (850, 'GLASwapBuffers'), (1060, 'GLAInitializeContextScreen'),
            # and vectors MorphOS programs call that neither lists: named by their arguments at the
            # call sites (Kenta Cho's games: glPixelStorei(GL_UNPACK_ALIGNMENT, 1), glVertex2f(x, y))
            # or by the names of PolyPanzer's TinyGL stubs
            (406, 'glPixelStorei'), (3886, 'glVertex2f'), (1258, 'glGetError'), (196, 'glLoadMatrixf'),
            (382, 'glTexEnvi'), (502, 'glFrontFace'), (568, 'glDrawArrays'), (2398, 'glFogi'),
            (4438, 'tglGetProcAddress'),
            # Modulo (Papio-3D): AllocBitMap, then this with the context and the bitmap
            (1072, 'GLAInitializeContextBitMap'), (1078, 'GLADestroyContextBitMap'),
            # Modulo again: glPolygonMode(GL_FRONT_AND_BACK, GL_FILL) between glCullFace and glBegin,
            # glColor3ub(r, g, b) with byte values, glFinish() right before GLASwapBuffers
            (58, 'glPolygonMode'), (124, 'glColor3ub'), (2362, 'glFinish'),
            # Bloboats: glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE) arrives here with
            # a pointer to the float, between glTexEnvi and glTexParameteri
            (388, 'glTexEnvfv')]


def fd(path):
    """(offset, name) of the functions of an .fd file (##bias, one vector of 6 bytes each)"""
    out, bias = [], 30
    for line in open(path):
        line = line.strip()
        if line.startswith('##bias'):
            bias = int(line.split()[1])
        elif line and not line.startswith(('#', '*')):
            m = re.match(r'(\w+)\(', line)
            if m:
                out.append((bias - 2, m.group(1)))
                bias += 6
    return out


def ppcinline(path):
    """(offset, name) of every '#define name(...) ... BASE_NAME) - offset' in a ppcinline header"""
    text = open(path, encoding='latin-1').read()
    out = {}
    for m in re.finditer(r'#define\s+(\w+)\(([^)]*)\)\s*\\\n(.*?)(?=\n#define|\n#endif)', text, re.S):
        name, body = m.group(1), m.group(3)
        o = re.search(r'(?:_BASE_NAME\)|__base)\s*-\s*(\d+)\)', body)
        if o:
            out[int(o.group(1))] = name
    return sorted(out.items())


def tinygl(path):
    text = open(path, encoding='latin-1').read()
    out = {}
    for m in re.finditer(r'(?:procedure|function)\s+_(\w+)\s*(?:\([^)]*\))?[^;]*;(?:\s*inline;)?\s*\nsyscall sysvbase TinyGLBase (\d+);', text):
        name = m.group(1)
        if name.startswith('GLUT'):
            name = 'glut' + name[4:]
        elif name.startswith('GLU'):
            name = 'glu' + name[3:]
        elif name.lower().startswith('gl'):
            name = 'gl' + name[2:]
        out[int(m.group(2))] = name
    for off, name in EXTRA_GL:
        out[off] = name
    return sorted(out.items())


# powersdl.library's own vectors beyond the SDK's: the functions of the SDL_RWops it makes (their
# pointers point at these vectors), called with the RWops in r3
PRIVATE_SDL = [(1198, 'QRX_RWSeek'), (1204, 'QRX_RWRead'), (1210, 'QRX_RWWrite'), (1216, 'QRX_RWClose')]

HOST_MANUAL = {'glGenLists', 'glGenTextures', 'glGetIntegerv', 'glGetFloatv'}     # without the door too (qrx_mos_sdl.c)
MANUAL = {'glGetString', 'glViewportOld', 'glIndexi', 'glFlush', 'glFinish'}


def qgl_protos(path):
    out = {}
    for m in re.finditer(r'^(.+?)\bqgl_(\w+)\((.*?)\);$', open(path).read(), re.M):
        args = [] if m.group(3).strip() in ('', 'void') else [a.strip() for a in m.group(3).split(',')]
        out[m.group(2)] = (m.group(1).strip(), args, m.group(0))
    return out


def handlers(entries, protos):
    done = set()
    for off, n in entries:
        if n in MANUAL or n not in protos or not n.startswith('gl') or n.startswith('glu'):
            continue
        ret, args, proto = protos[n]
        done.add(n)
        HAVE.add('S_' + n)
        print(proto)
        print('uint32_t S_%s(qrx_mos_t *m)\n{' % n)
        print('    tgl_args_t a = TGL_ARGS(m);')
        names = []
        for i, t in enumerate(args):
            ty = re.sub(r'\s*\b\w+$', '', t) if not t.endswith('*') else t
            if '*' in t:
                ty = t[:t.rindex('*') + 1]
                print('    %s a%d = (%s)tgl_p(&a);' % (ty, i, ty))
            elif re.match(r'(const\s+)?double\b', t):
                print('    double a%d = tgl_f(&a);' % i)
            elif re.match(r'(const\s+)?float\b', t):
                print('    float a%d = (float)tgl_f(&a);' % i)
            else:
                print('    %s a%d = (%s)tgl_i(&a);' % (ty, i, ty))
            names.append('a%d' % i)
        call = 'qgl_%s(%s)' % (n, ', '.join(names))
        if ret == 'void':
            print('    %s;\n    return 0;\n}' % call)
        else:
            print('    return (uint32_t)%s;\n}' % call)
    return done


HAVE = set()


def weak(entries, done=(), pre='S_'):
    for n in sorted(set(n for _, n in entries) - set(done)):
        if pre + n in HAVE:
            print('uint32_t %s%s(qrx_mos_t *m);' % (pre, n))


def emit(var, libname, entries, pre='S_'):
    print('/* %s */' % libname)
    print('static const qrx_mos_func_t %s[] = {' % var)
    for off, n in entries:
        print('    { -%d, "%s", %s, 1 },' % (off + 2, n, pre + n if pre + n in HAVE else '0'))
    print('};\n')


def main():
    inc, tgl, qgl = sys.argv[1], sys.argv[2], sys.argv[3]
    HAVE.update(re.findall(r'^uint32_t (S2?_\w+)\(qrx_mos_t \*m\)', open(sys.argv[4]).read(), re.M))
    print('/* Generated by gen_mos_sdl.py from the PowerSDL SDK (Aminet dev/misc/powersdl_sdk.lha) and Free')
    print(' * Pascal\'s tinygl.inc: the vector offsets of powersdl.library, powersdl_mixer.library,')
    print(' * powersdl_image.library, powersdl_ttf.library, powersdl_net.library and tinygl.library. Do not edit. */\n')
    sdl = ppcinline(inc + '/ppcinline/powersdl.h') + PRIVATE_SDL
    weak(sdl)
    emit('sdl_funcs', 'powersdl.library', sdl)
    weak(ppcinline(inc + '/ppcinline/powersdl_mixer.h'))
    emit('mix_funcs', 'powersdl_mixer.library', ppcinline(inc + '/ppcinline/powersdl_mixer.h'))
    # powersdl_image.library and powersdl_ttf.library: base in r12, arguments from r3 on, as the mixer's
    for hdr, var in (('powersdl_image', 'img_funcs'), ('powersdl_ttf', 'ttf_funcs'),
                     ('powersdl_net', 'net_funcs')):
        funcs = ppcinline(inc + '/ppcinline/%s.h' % hdr)
        weak(funcs)
        emit(var, hdr + '.library', funcs)
    for path in sys.argv[5:]:
        lib = os.path.basename(path)[:-len('_lib.fd')]          # sdl2, sdl2_image, ...
        funcs = fd(path)
        weak(funcs, pre='S2_')
        emit(lib + '_funcs', lib + '.library', funcs, 'S2_')
    gl = tinygl(tgl)
    print('#if !defined(__AROS__)')
    print('/* no GL door: the GL functions do nothing */')
    done = set()
    for off, n in gl:
        if n not in MANUAL and n not in HOST_MANUAL and n in qgl_protos(qgl) and n.startswith('gl') and not n.startswith('glu') and n not in done:
            done.add(n)
            HAVE.add('S_' + n)
            print('uint32_t S_%s(qrx_mos_t *m) { (void)m; return 0; }' % n)
    weak(gl, done)
    print('#else')
    done = handlers(gl, qgl_protos(qgl))
    weak(gl, done)
    print('#endif')
    emit('tgl_funcs', 'tinygl.library', gl)


if __name__ == '__main__':
    main()
