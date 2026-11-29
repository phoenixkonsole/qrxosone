#!/bin/bash
# Builds llama.cpp for QRX OS One 64: the port's compat library (qrx/), ggml with its CPU backend and
# libllama as static libraries (CMake, cross/toolchain.cmake), then the programs of qrx/ and aura/:
#   aura-llm    Aura's engine as a command line chat, with tokens per second (qrx/aura-llm.cpp)
#   Aura        the assistant's window with the AI Assistant Settings (aura/Aura.c, aura_prefs.c)
# Result in $LLAMA_OUT (the SYS:Aura folder of QRX OS One 64).
#   build.sh [configure|libs|progs|all]   (default all)
set -eu
. "$(dirname "$0")/env.sh"
step=${1:-all}
[ -d "$LLAMA_SRC" ] || "$LLAMA_TOOLS/fetch.sh"
mkdir -p "$LLAMA_BUILD/qrx" "$LLAMA_OUT"
CC="$LLAMA_TOOLS/cross/m68k64-aros-cc"; CXX="$LLAMA_TOOLS/cross/m68k64-aros-c++"
AR="$QRX_LLVM/bin/llvm-ar"

compat() {
  local objs=()
  for c in "$LLAMA_TOOLS"/qrx/compat/*.c; do
    o="$LLAMA_BUILD/qrx/$(basename "${c%.c}").o"
    "$CC" $LLAMA_OPT_CFLAGS -Wall -c "$c" -o "$o"
    objs+=("$o")
  done
  rm -f "$LLAMA_BUILD/qrx/libqrxllama.a"; "$AR" rcs "$LLAMA_BUILD/qrx/libqrxllama.a" "${objs[@]}"
}

configure() {
  compat
  cmake -S "$LLAMA_SRC" -B "$LLAMA_BUILD/cmake" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$LLAMA_TOOLS/cross/toolchain.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS_RELEASE="$LLAMA_OPT_CFLAGS -DNDEBUG" -DCMAKE_CXX_FLAGS_RELEASE="$LLAMA_OPT_CFLAGS -DNDEBUG" \
    -DBUILD_SHARED_LIBS=OFF -DGGML_BACKEND_DL=OFF -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF -DGGML_LLAMAFILE=OFF \
    -DGGML_CPU_REPACK=OFF -DGGML_CPU_KLEIDIAI=OFF -DGGML_METAL=OFF -DGGML_BLAS=OFF \
    -DLLAMA_BUILD_COMMON=OFF -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_TOOLS=OFF -DLLAMA_BUILD_EXAMPLES=OFF \
    -DLLAMA_BUILD_SERVER=OFF -DLLAMA_BUILD_APP=OFF -DLLAMA_OPENSSL=OFF -DLLAMA_SUBPROCESS=OFF \
    -DLLAMA_BUILD_IS_DEV=OFF -DLLAMA_ALL_WARNINGS=OFF
}

libs() { ninja -C "$LLAMA_BUILD/cmake" llama ggml ggml-base ggml-cpu; }

progs() {
  local B="$LLAMA_BUILD/cmake" O="$LLAMA_BUILD/obj" inc=(-I"$LLAMA_SRC/include" -I"$LLAMA_SRC/ggml/include" -I"$LLAMA_TOOLS/qrx")
  local L=("$B/src/libllama.a" "$B/ggml/src/libggml.a" "$B/ggml/src/libggml-cpu.a" "$B/ggml/src/libggml-base.a")
  mkdir -p "$O"
  "$CXX" -std=gnu++17 $LLAMA_OPT_CFLAGS "${inc[@]}" -c "$LLAMA_TOOLS/qrx/aura_engine.cpp" -o "$O/aura_engine.o"
  "$CXX" -std=gnu++17 $LLAMA_OPT_CFLAGS "${inc[@]}" -c "$LLAMA_TOOLS/qrx/aura-llm.cpp" -o "$O/aura-llm.o"
  "$CXX" "$O/aura-llm.o" "$O/aura_engine.o" "${L[@]}" -o "$LLAMA_OUT/aura-llm"
  # the window: AROS C (intuition, graphics, cybergraphics), linked with the C++ engine
  for c in Aura aura_prefs; do
    "$CC" -O2 -Wall -Wno-unused-function -I"$LLAMA_TOOLS/qrx" -I"$LLAMA_TOOLS/aura" -c "$LLAMA_TOOLS/aura/$c.c" -o "$O/$c.o"
  done
  "$CXX" "$O/Aura.o" "$O/aura_prefs.o" "$O/aura_engine.o" "${L[@]}" -o "$LLAMA_OUT/Aura"
  cp "$LLAMA_TOOLS/aura/models.tsv" "$LLAMA_TOOLS/aura/knowledge.tsv" "$LLAMA_OUT/"
  ls -la "$LLAMA_OUT"
}

case $step in
  configure) configure ;;
  libs) libs ;;
  progs) progs ;;
  all) configure; libs; progs ;;
  *) echo "usage: $0 [configure|libs|progs|all]"; exit 2 ;;
esac
