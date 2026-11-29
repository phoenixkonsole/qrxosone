#!/bin/bash
# Builds the C++ runtime for m68k64-unknown-aros (QRX OS One 64) like build-runtimes.sh, but with
# localization, wide characters and std::filesystem: <iostream>, <sstream>, <locale>, <regex>,
# <filesystem>, std::wstring. Only the C locale exists ("C", "POSIX", "" and "C.UTF-8" name it);
# the AROS locale support is runtimes/libcxx-22.1.2-aros-locale.patch, applied here to the source
# tree if it is not applied yet. The tree must carry the runtime parts of llvm-22.1.2-core.patch
# (libunwind for m68k64, system_error.cpp, chrono.cpp, cxa_thread_atexit), as for build-runtimes.sh.
# runtimes/aros-include has headers AROS lacks for building the library (sys/statvfs.h over statfs).
# The tree also needs llvm-project's libc/ directory (libc/shared, for from_chars).
# Installs into <prefix>/lib and <prefix>/include/c++/v1, not into the LLVM build: programs compile
# with -nostdinc++ -isystem <prefix>/include/c++/v1 and link with -L<prefix>/lib. Wide characters
# need -lqrxaroscompat (rust/compat/qrxwchar.c).
# Usage: build-runtimes-loc.sh <llvm build dir> <llvm-project source dir> <AROS Development dir> <work dir> <prefix>
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
B="$1"; SRC="$2"; SDK="$3"; W="$4"; P="$5"
[ -x "$B/bin/clang" ] && [ -d "$SRC/runtimes" ] && [ -d "$SDK/include" ] && [ -n "$W" ] && [ -n "$P" ] || {
    echo "usage: $0 <llvm build> <llvm-project src> <AROS Development> <work dir> <prefix>"; exit 2; }
PATCH="$HERE/runtimes/libcxx-22.1.2-aros-locale.patch"
# llvm-22.1.2-core.patch now carries part of it (aros.h, __config, locale_base_api.h, operations.cpp):
# the rest is applied when its marker (aros_wchar.h) is missing, already applied hunks are skipped
if [ -f "$SRC/libcxx/include/__locale_dir/support/aros_wchar.h" ]; then
  echo "aros-locale patch already applied"
else
  patch -d "$SRC" -p1 -s -N -r - < "$PATCH" || true
  [ -f "$SRC/libcxx/include/__locale_dir/support/aros_wchar.h" ] || { echo "aros-locale patch did not apply"; exit 1; }
  # the header list may now name aros.h twice
  awk '!(/__locale_dir\/support\/aros.h/ && seen++)' "$SRC/libcxx/include/CMakeLists.txt" > "$SRC/libcxx/include/CMakeLists.txt.new" &&
    mv "$SRC/libcxx/include/CMakeLists.txt.new" "$SRC/libcxx/include/CMakeLists.txt"
fi
T=m68k64-unknown-aros
cmake -G Ninja -S "$SRC/runtimes" -B "$W" -DCMAKE_BUILD_TYPE=Release \
  -DLLVM_ENABLE_RUNTIMES="libunwind;libcxxabi;libcxx" \
  -DCMAKE_C_COMPILER="$B/bin/clang" -DCMAKE_CXX_COMPILER="$B/bin/clang++" -DCMAKE_ASM_COMPILER="$B/bin/clang" \
  -DCMAKE_C_COMPILER_TARGET=$T -DCMAKE_CXX_COMPILER_TARGET=$T -DCMAKE_ASM_COMPILER_TARGET=$T \
  -DCMAKE_SYSROOT="$SDK" -DCMAKE_SYSTEM_NAME=Generic -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
  -DCMAKE_PROJECT_INCLUDE="$HERE/runtimes/generic-shared.cmake" \
  -DCMAKE_C_FLAGS="-isystem $HERE/runtimes/aros-include" -DCMAKE_CXX_FLAGS="-isystem $HERE/runtimes/aros-include" \
  -DCMAKE_AR="$B/bin/llvm-ar" -DCMAKE_RANLIB="$B/bin/llvm-ranlib" -DCMAKE_NM="$B/bin/llvm-nm" \
  -DCMAKE_INSTALL_PREFIX="$P" -DLLVM_INCLUDE_TESTS=OFF \
  -DLIBUNWIND_IS_BAREMETAL=ON -DLIBUNWIND_ENABLE_SHARED=OFF -DLIBUNWIND_ENABLE_THREADS=ON -DLIBUNWIND_USE_COMPILER_RT=OFF \
  -DLIBCXXABI_ENABLE_SHARED=OFF -DLIBCXXABI_USE_LLVM_UNWINDER=ON -DLIBCXXABI_ENABLE_THREADS=ON \
  -DLIBCXXABI_HAS_PTHREAD_API=ON -DLIBCXXABI_USE_COMPILER_RT=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF \
  -DLIBCXXABI_HAS_CXA_THREAD_ATEXIT_IMPL=OFF \
  -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXX_HAS_PTHREAD_API=ON -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXX_USE_COMPILER_RT=OFF \
  -DLIBCXX_ENABLE_STATIC_ABI_LIBRARY=OFF -DLIBCXX_ENABLE_FILESYSTEM=ON -DLIBCXX_ENABLE_RANDOM_DEVICE=OFF \
  -DLIBCXX_ENABLE_LOCALIZATION=ON -DLIBCXX_ENABLE_WIDE_CHARACTERS=ON -DLIBCXX_ENABLE_TIME_ZONE_DATABASE=OFF \
  -DLIBCXX_INCLUDE_TESTS=OFF -DLIBCXX_INCLUDE_BENCHMARKS=OFF
ninja -C "$W"
ninja -C "$W" install
