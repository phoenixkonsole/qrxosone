#!/bin/sh
# Build the Mac compatibility tools for the m68k64 AROS target
# (QRX OS One 64-bit SMP, 68100EC64).
#
#   ./build64.sh <aros tc/bin dir> <aros build-qrx/bin dir> <output dir>
#
# On Apple Silicon the toolchain tools sit under the "darwin-aarch64/tools"
# of the AROS tree; the sysroot is the AROS-64 development tree with headers
# and static libraries.
#
# The binaries are left as plain ELFs; the caller packs them via mkffsimg.
#
# Note: the m68k64 clang backend miscompiles qrx_toolbox.c at -O2 (and
# crashes at -O0 on this tree), so that one file is compiled with -O1 here.
set -eu

TC_BIN=${1:?"path to the AROS tc/bin directory"}
AROS_BIN=${2:?"path to the AROS build-qrx/bin directory"}
OUT_DIR=${3:?"output directory"}
OUT_DIR=$(mkdir -p "$OUT_DIR" && cd "$OUT_DIR" && pwd)   # absolute: sources are found from any directory
shift 3
[ $# -eq 0 ] || { echo "usage: $0 <tc/bin> <build-qrx/bin> <out-dir>"; exit 2; }

BASE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

export PATH="$AROS_BIN/darwin-aarch64/tools:$PATH"
clang() { "$TC_BIN/clang" --sysroot "$AROS_BIN/native-m68k64/AROS/Development" "$@"; }

PPC_SRCS="qrx_ppc.c qrx_ppc_fpu.c qrx_ppc_jit.c"
PEF_SRCS="qrx_pef.c qrx_macapp.c"
MM_SRCS="qrx_toolbox.c qrx_mix.c"
APP_SRCS="qrx_apprun.c qrx_appstub.c"
MOS_SRCS="qrx_mos.c qrx_mos_exec.c qrx_mos_dos.c qrx_mos_libs.c qrx_mos_gui.c qrx_mos_mui.c qrx_mos_native.c qrx_mos_stubs.c qrx_mos_sdl.c qrx_mos_socket.c qrx_mos_ahi.c qrx_mos_math.c qrx_mos_icon.c qrx_mos_iffparse.c qrx_mos_rexxbridge.c qrx_mos_os3libs.c qrx_mos_ixemul.c qrx_mos_xad.c qrx_mos_datatypes.c qrx_vorbis.c qrx_mos_fluid.c qrx_mos_reggae.c qrx_mod.c qrx_ttf.c qrx_mos_ttengine.c qrx_os3_maggie.c qrx_ppc_jit64.cpp qrx_ppc_door.c qrx_ppc_a64.c ../qrxgl68k/guest/qgl.c ../qrxgl68k/guest/qgl_gen.c ../qrxgl68k/guest/qgl_glu.c"

MUSASHI="$BASE/../../upstream/armithlon/2.6/engine/third_party/Musashi"
GEN_DIR=${MUSASHI_GEN:-$OUT_DIR/m68kgen}

build()
{
    # build <output name> <source>...
    out=$1; shift
    objs=""
    i=0
    for f in "$@"; do
        i=$((i + 1))
        obj="$OUT_DIR/.$out-$i.o"
        if [ "$f" = "qrx_toolbox.c" ]; then OPT="-O1"; else OPT="-O2"; fi
        # C++ (the PPC JIT's 68100EC64 encoder) without the C++ runtime
        case $f in *.cpp) OPT="$OPT -std=c++17 -fno-exceptions -fno-rtti" ;; esac
        INC="-I$BASE -I$BASE/.. -I$MUSASHI -I$GEN_DIR -DM68K_ILLG_HAS_CALLBACK=1"
        OPT="$OPT ${EXTRA_CFLAGS:-}"
        src=$f
        case $src in
            ../*) src="$BASE/$f" ;;    # the repository's other tools, from any directory
            */*) : ;;                  # a path given by a variable ($MUSASHI, $GEN_DIR)
            *)   src="$BASE/$f" ;;
        esac
        clang $OPT $INC -c "$src" -o "$obj"
        objs="$objs $obj"
    done
    clang -o "$OUT_DIR/$out" $objs ${EXTRA_LIBS:-}
    rm -f $objs
}

mkdir -p "$OUT_DIR"

build QRXMach qrx_macho.c qrx_dyld.c qrx_ppc.c qrx_ppc_fpu.c qrx-mach.c
build QRXMachTest qrx_macho.c qrx_dyld.c test_macho.c qrx_ppc.c qrx_ppc_fpu.c qrx_ppc_jit.c
build QRXPPC $PPC_SRCS $PEF_SRCS $MM_SRCS $APP_SRCS qrx_ppc_test.c
build QRXAppRun qrx_ppc.c qrx_ppc_fpu.c $PEF_SRCS $MM_SRCS $APP_SRCS qrx-app.c

# JPEG pictures (the picture datatype of QRXOS4 and QRXOS3, powersdl_image.library of QRXMorphOS) with the IJG libjpeg 9f of the AROS
# ports (build_jpeg.sh), when its source is there
JPEG_SRC=${JPEG_SRC:-$AROS_BIN/native-m68k64/Ports/jpeg/jpeg-9f}
JPEG_CFLAGS= JPEG_LIBS=
if [ -f "$JPEG_SRC/jdhuff.c" ]; then
    AR="$TC_BIN/llvm-ar" "$BASE/build_jpeg.sh" "$JPEG_SRC" "$OUT_DIR/libqjpeg.a" \
        "$TC_BIN/clang --sysroot $AROS_BIN/native-m68k64/AROS/Development" -w -mhard-float
    JPEG_CFLAGS="-DQRX_OS4_JPEG -I$JPEG_SRC"
    JPEG_LIBS="$OUT_DIR/libqjpeg.a"
fi

# MorphOS PPC programs side by side with native ones (HLE, see docs/QRXMORPHOS.md).
# Built with the 68100EC64 FPU; checked in the EC64 guest with tools/qrxppc/test_mos_guest.sh.
EXTRA_CFLAGS="-mhard-float $JPEG_CFLAGS" EXTRA_LIBS="$JPEG_LIBS -l:libz.static.a" build QRXMorphOS $MOS_SRCS qrx_os3_bridge.c qrx_os3_handler.c qrx_os4_boopsi.c qrx_os4_reaction.c qrx_os4_gfx.c qrx_os4_font.c qrx_os4_png.c qrx_os4_jpeg.c qrx_os4_ilbm.c qrx_ppc.c qrx_ppc_fpu.c qrx-mos.c
build WBOpen wbopen.c          # test_mos_guest.sh: a Workbench start without Wanderer

# AmigaOS 4 PPC programs (HLE on QRXMorphOS' base, see docs/QRXOS4.md). Needs os4gen/qrx_os4_gen.h
# from gen_os4.py (generated from the AmigaOS 4.1 SDK, not in the repository).
if [ -f "$BASE/os4gen/qrx_os4_gen.h" ]; then
    OS4_CFLAGS="-mhard-float $JPEG_CFLAGS" OS4_LIBS="$JPEG_LIBS -l:libz.static.a"
    # mesa.library on the board's GL door (qrx_os4_mesa.c), when gen_os4_mesa.py has made its table
    # from the Mesa SDK (OS4Depot development/library/graphics/mesa.lha)
    MESA_SRCS=qrx_os4_mesa.c
    if [ -f "$BASE/os4gen/qrx_os4_mesa_gen.h" ]; then
        OS4_CFLAGS="$OS4_CFLAGS -DQRX_OS4_MESA -I$BASE/../qrxgl68k/guest"
        # and GLES 3 programs on its OpenGL ES contexts (qgl3; qrx_os4_gles_gen.h from gen_os4_gles.py)
        MESA_SRCS="qrx_os4_mesa.c ../qrxgl68k/guest/qgl3.c ../qrxgl68k/guest/qgl3_gen.c"
    fi
    EXTRA_CFLAGS=$OS4_CFLAGS EXTRA_LIBS=$OS4_LIBS build QRXOS4 qrx_os4.c qrx_os4_dos.c qrx_os4_newlib.c \
        qrx_os4_gfx.c qrx_os4_png.c qrx_os4_jpeg.c qrx_os4_ilbm.c qrx_os4_boopsi.c qrx_os4_reaction.c qrx_os4_pthreads.c qrx_os4_system.c qrx_os4_font.c $MESA_SRCS qrx_os4_dyn.c $MOS_SRCS qrx_ppc.c qrx_ppc_fpu.c qrx-os4.c
else
    echo "note: QRXOS4 needs os4gen/qrx_os4_gen.h (gen_os4.py, AmigaOS 4.1 SDK)" >&2
fi

# AmigaOS 3.x 68k programs (QRXOS3, see docs/QRXOS3.md): QRXMorphOS' HLE libraries and the 68100EC64's
# own 32-bit mode (upstream/armithlon/2.6/engine/full68k/qrx68100ec64.c); board service 19 runs the
# 68k code on the host when the engine has it.
EC64="$BASE/../../upstream/armithlon/2.6/engine"
EXTRA_CFLAGS="-mhard-float -I$EC64/include -I$EC64/full68k -D_setjmp=setjmp -D_longjmp=longjmp $JPEG_CFLAGS" \
    EXTRA_LIBS="$JPEG_LIBS -l:libz.static.a -lpthread" build QRXOS3 qrx_os3.c qrx_os3_math.c qrx_os3_audio.c qrx_os3_ocs.c qrx_os3_libs68.c qrx_os3_dt68.c qrx_os3_bridge.c qrx_os3_handler.c qrx_os3_minigl.c qrx_os4_boopsi.c \
    qrx_os4_reaction.c qrx_os4_gfx.c qrx_os4_font.c qrx_os4_png.c qrx_os4_jpeg.c qrx_os4_ilbm.c $MOS_SRCS qrx_ppc.c qrx_ppc_fpu.c "$EC64/full68k/qrx68100ec64.c" qrx-os3.c

# 68k classic runtime (Musashi). The opcode table must already have been
# generated (build.sh does it into .build/qrxppc/m68kgen); pass MUSASHI_GEN
# to point elsewhere.
if [ -f "$MUSASHI/m68kcpu.c" ] && [ -f "$GEN_DIR/m68kops.c" ]; then
    build QRX68KRun qrx_m68k.c qrx_macapp.c qrx_pef.c qrx_ppc.c qrx_ppc_fpu.c "$MUSASHI/m68kcpu.c" "$MUSASHI/softfloat/softfloat.c" "$GEN_DIR/m68kops.c" qrx-68k.c
else
    echo "note: QRX68KRun needs Musashi + generated m68kops.c ($GEN_DIR/m68kops.c)" >&2
fi

echo "ok: $OUT_DIR/QRXMach $OUT_DIR/QRXMachTest $OUT_DIR/QRXPPC $OUT_DIR/QRXAppRun $OUT_DIR/QRXMorphOS $OUT_DIR/QRXOS3"
