# QuickDraw 3D for QRX OS One: Quesa with an offscreen OpenGL context

Phase 1 of QuickDraw 3D for classic Mac programs under Executor 2000 on QRX OS One 64. QuickDraw 3D
(and later RAVE) runs on the **host**, behind a door of the board like the GL doors: the guest hands
over its calls, the host draws with Quesa and the host GPU, and the picture goes straight into a
pixmap in the guest's RAM (Mac byte order: big-endian ARGB32).

This directory builds [Quesa](https://github.com/jwwalker/Quesa) (BSD 3-clause, commit
`a7dccbffb150a7590b5dea035f256d07c3c201de`) as a static library with a new platform,
`QUESA_OS_QRX`:

- `QUESA_OS_UNIX` without X11 (the X11 draw context, `Q3XDrawContext_*`, GLX are compiled out),
- `src/QRXGLContext.cpp`: the GL context of `kQ3DrawContextTypePixmap` draw contexts. It renders into
  a framebuffer object of the pane's size (RGBA8 + packed depth 24 / stencil 8) and, at the end of
  each frame (`Q3View_EndRendering` -> `SwapBuffers`), reads the pixels back into the pixmap's memory,
  top row first, at the pane's position, honouring `rowBytes` (padding stays untouched) and the
  pixmap's `byteOrder`:
  - 32 bit `kQ3PixelTypeARGB32` / `RGB32`: `GL_BGRA` with `GL_UNSIGNED_INT_8_8_8_8_REV` (machine
    order) or `GL_UNSIGNED_INT_8_8_8_8` (the other order: big endian on a little-endian host),
  - 16 bit `RGB16` / `ARGB16` (1-5-5-5) and `RGB16_565`, with `GL_PACK_SWAP_BYTES` for the other order,
  - 24 bit `RGB24`.
- where the context comes from:
  - Linux (x86-64, AArch64): EGL, surfaceless display (`EGL_MESA_platform_surfaceless`, else the
    default display), desktop OpenGL 3.2 core profile, no surface (1x1 pbuffer if
    `EGL_KHR_surfaceless_context` is missing). Tested with Mesa llvmpipe.
  - macOS: CGL, 3.2 core profile, no drawable (written after the engine's GL doors, **not compiled
    yet**).
  - m68k64 (QRX OS One 64 guest): the GL 3.3 door (service 13). Kept from the first plan, see below.
- Quesa needs OpenGL 3.2 core (GLSL 150 core shaders, VAOs). The GL 2.1 door cannot run it.
- `kQ3RendererTypeInteractive` (what QuickDraw 3D programs ask for; Quesa has no such class) is
  mapped to Quesa's OpenGL renderer (`kQ3RendererTypeOpenGL`).

Contexts share textures and buffers with an earlier QRX context when the draw context's
`kQ3DrawContextPropertyGLTextureSharing` is on (the default). Debug output of the context:
`QRX_QD3D_DEBUG=1`; Quesa's own log (`Q3_LOG_FMT`) goes to stderr or `QUESA_LOG_FILE`.

## Files

| file | what |
|---|---|
| `build.sh` | `src` (clone Quesa into `$QD3D_WORK/quesa`, check out the commit, apply `patches/`), `linux`, `test-linux`; `m68k64`, `test-m68k64` (the dropped guest build) |
| `CMakeLists.txt` | the library `quesa` (and `qrxgl3` for m68k64), test program `qd3d_test` (`-DQD3D_TESTS=OFF` to skip) |
| `src/QRXGLContext.cpp` | the offscreen context, `QRXGL_GetProcAddress`, `QRXGL_ScaleImage` (instead of `gluScaleImage`: no GLU) |
| `patches/0001-quesa-qrx-platform.patch` | the changes to Quesa, all behind `QUESA_OS_QRX` except three fixes of the Unix build |
| `test/qd3d_test.cpp` | pixmap draw context 320x240x32 (big-endian ARGB32, padded rows), Interactive renderer, camera, ambient + directional light, Phong shader, a Box and a TriMesh; writes a PPM and checks background, both objects, shading, row padding |
| `test/run-guest.sh` | runs the m68k64 test in QRX OS One 64 on `qrx_ec64_run` (not finished, see below) |
| `qrx/gen_qgl3_exports.py` | m68k64 only: gl* link symbols for the GL 3.3 door's guest library |

## Build and test (Linux host)

    tools/qd3d/build.sh                 # src linux m68k64 test-linux by default
    tools/qd3d/build.sh src linux test-linux

Needs cmake, ninja, a C++17 compiler, EGL and OpenGL headers/libraries (`libegl-dev`, `libgl-dev`;
`libopengl0` gives glvnd's libOpenGL, which CMake prefers over libGL: libGL pulls in libX11 at load
time, though nothing of X11 is used). Output: `$QD3D_WORK/build-linux/libquesa.a`,
`$QD3D_WORK/out/linux.ppm` (default `QD3D_WORK=/opt/qrx-os-one/qd3d-work`).

## In the engine (upstream/armithlon/2.6/engine)

The QuickDraw 3D door will live in the engine. To build Quesa there:

```cmake
# CMakeLists.txt of the engine, next to the GL doors (qrx_ec64)
enable_language(CXX)                       # the engine project is C; Quesa is C++17
set(QUESA_DIR "${QRX_QD3D_QUESA_DIR}" CACHE PATH "")   # the patched tree (tools/qd3d/build.sh src)
set(QD3D_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(${QRX_REPO}/tools/qd3d ${CMAKE_BINARY_DIR}/qd3d EXCLUDE_FROM_ALL)
target_link_libraries(qrx_ec64 PUBLIC quesa)   # brings EGL + OpenGL (Linux) / OpenGL.framework (macOS)
```

- Libraries: Linux exactly what the GL doors already link (`QRX_LINUX_GL_LIBS`: `libEGL` and glvnd's
  `libOpenGL`, else `libGL`), plus libm and the C++ runtime (link `qrx_ec64` programs with the C++
  linker, e.g. `LINKER_LANGUAGE CXX`); macOS `-framework OpenGL`. No GLU, no X11.
- The host must offer an OpenGL 3.2 core context: Mesa llvmpipe gives 4.5, Apple CGL 4.1. Whether
  Mesa's V3D driver on the Raspberry Pi gives desktop 3.2 core is not checked (it long offered only
  desktop GL 3.1); the GL 3.3 door has the same need.
- The guest's pixmap: `TQ3Pixmap.image = g->ram + guest address`, `byteOrder = kQ3EndianBig`,
  `pixelType = kQ3PixelTypeARGB32` (or RGB16 for 16-bit screens), `rowBytes` of the GWorld/PixMap
  (`& 0x3FFF`). After `Q3View_EndRendering` the pixels are in guest RAM; the guest blits them.
- Threads: an EGL/CGL context is current on one thread. `QRXGLContext` makes its context current
  and does **not** restore the previous one, so the QD3D door must not run Quesa on a thread that
  owns another door's context without making that one current again afterwards (the GL 2.1 door
  runs its contexts on the 68k CPU thread; the GL 3.3 door has its own worker thread). Simplest: a
  worker thread for Quesa, as `qrx_gl3.c` does.
- Quesa's symbols (`Q3*`, `E3*`, `GL*` helpers, `QORenderer::`) do not clash with the engine's.

## The m68k64 guest build (dropped)

The first plan ran Quesa inside the guest. That build compiles and links
(`build.sh m68k64`: `libquesa.a`, `libqrxgl3.a`, `qd3d_test` as AROS ELF) with the compilers of the
Executor port (`tools/executor/env.sh`) against the GL 3.3 door. Notes kept for it:
- the door passes buffer data to the host as bytes (little endian); `QRXGLContext` wraps
  `glBufferData`/`glBufferSubData` and swaps 32-bit words (all of Quesa's buffer data is `GL_FLOAT`
  or `GL_UNSIGNED_INT`); pixel transfers are already big endian for the guest;
- the door only offers its functions through `qgl3_GetProcAddress`; `qrx/gen_qgl3_exports.py` makes
  `gl*` aliases so Quesa links;
- a guest run (`test/run-guest.sh`) was started but not finished (stopped after the change of plan),
  so nothing was verified on the guest.

## Endianness and 64 bit

Quesa runs on 64-bit macOS (x86-64, arm64) and once on PPC. Endianness matters in only a few places,
all handled: 3DMF binary files (reader/writer swap per file byte order), texture upload (pixels are
converted byte by byte to BGRA bytes by pixel type and byte order), and the pixmap readback above.
