# GLEW 2.2 over the GL door: glewInit takes the entry points from qrx_gl_proc_address (patch,
# instead of glXGetProcAddress), which the program provides: PawSlic3 asks its current Qt context,
# whose AROS plugin reports the door's OpenGL 2.1 and its extensions, not the host's. Static, no GLU.
rm -rf "$B"; mkdir -p "$B" && cd "$B"
m68k64-aros-cc $FC_OPT_CFLAGS -DGLEW_STATIC -DGLEW_NO_GLU -DQRX_AROS_GL -I"$S/include" -I"$PS_STAGE/include" -c "$S/src/glew.c" -o glew.o
m68k64-aros-ar rcs libGLEW.a glew.o
install -D -m644 libGLEW.a "$PS_STAGE/lib/libGLEW.a"
mkdir -p "$PS_STAGE/include/GL"; cp "$S"/include/GL/glew.h "$S"/include/GL/eglew.h "$S"/include/GL/glxew.h "$PS_STAGE/include/GL/"
mkdir -p "$PS_STAGE/lib/pkgconfig"
printf 'prefix=%s\nlibdir=${prefix}/lib\nincludedir=${prefix}/include\nName: glew\nDescription: GLEW over the QRX GL door\nVersion: 2.2.0\nCflags: -I${includedir} -DGLEW_STATIC -DGLEW_NO_GLU\nLibs: -L${libdir} -lGLEW -lGL\n' "$PS_PREFIX" > "$PS_STAGE/lib/pkgconfig/glew.pc"
