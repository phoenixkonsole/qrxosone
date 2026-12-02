#!/bin/bash
# Builds llama.cpp's ggml for the host from the patched tree ($LLAMA_SRC, fetch.sh) and runs
# door-test.c against the engine's ggml door (upstream/armithlon/2.6/engine/full68k/qrx_ggml_door.c).
set -eu
. "$(dirname "$0")/../env.sh"
E=$QRX_REPO/upstream/armithlon/2.6/engine
H=${LLAMA_HOST_BUILD:-$LLAMA_WORK/host-build}
cmake -S "$LLAMA_SRC" -B "$H" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DGGML_NATIVE=ON \
  -DLLAMA_BUILD_COMMON=OFF -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_TOOLS=OFF -DLLAMA_BUILD_EXAMPLES=OFF \
  -DLLAMA_BUILD_SERVER=OFF -DLLAMA_BUILD_APP=OFF -DLLAMA_OPENSSL=OFF -DGGML_OPENMP=OFF >/dev/null
ninja -C "$H" ggml ggml-base ggml-cpu >/dev/null
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cc -O2 -I"$LLAMA_SRC/ggml/include" -I"$E/include" "$(dirname "$0")/door-test.c" "$E/full68k/qrx_ggml_door.c" \
  "$H/ggml/src/libggml.a" "$H/ggml/src/libggml-cpu.a" "$H/ggml/src/libggml-base.a" -lstdc++ -lm -lpthread -o "$T/door-test"
"$T/door-test"
