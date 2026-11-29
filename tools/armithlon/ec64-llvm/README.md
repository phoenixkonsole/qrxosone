# m68k64: LLVM and clang for the 68100EC64

`clang`, `llvm-mc`, `ld.lld` and `llc` for the instruction set in [docs/armithlon/68100ec64.md](../../../docs/armithlon/68100ec64.md),
on LLVM 22.1.2. It is a copy of LLVM's M68k backend (`make-fork.py`) with
`llvm-22.1.2-m68k64.patch` on top, and `llvm-22.1.2-core.patch` for the triple and clang. The core patch
also carries AROS's own clang driver (from AROS's `tools/crosstools/llvm` patches for clang 20), so
`--target=m68k64-unknown-aros` links through AROS's `collect-aros`.

```sh
tools/armithlon/ec64-llvm/build.sh <work dir>      # with the LLVM archive in <work dir>/dl
tools/armithlon/ec64-llvm/make-patches.py <work dir>   # after changing the tree
tools/armithlon/ec64-llvm/build-builtins.sh <llvm build> <llvm-project src> <out dir>
```

`build-builtins.sh` builds compiler-rt's generic builtins as `libclang_rt.builtins-m68k64.a` without
CMake: soft float for `float` and `double` (the core has no FPU) and the 64- and 128-bit integer helpers.
`long double` is the same as `double` on m68k64.

## ABI, version 0

| | |
| --- | --- |
| Triple | `m68k64-unknown-unknown`, for AROS `m68k64-unknown-aros` |
| Predefined | `__m68k64__`, `__mc68100ec64__`, `__LP64__`. Not `__m68k__` or `__mc68000`: code that tests those expects the 32-bit m68k ABI |
| Data model | LP64, big endian, natural alignment, 8-byte stack alignment |
| Arguments | On the stack, an 8-byte slot each, right to left. Small values at the slot's high address |
| Results | Integers in D0, D1. Pointers in A0 |
| Kept by the callee | D2 to D7, A2 to A6 |
| Code reach | PC relative, 32 bits: everything within 2 GB |
| Pointers in data | Relocation `R_68K64_64`, number 240, ours |
| Inline asm | `d`, `a` and `r` take 64-bit values. A8 is not allocated, AROS keeps its per-core data pointer there |

This ABI is a starting point and will change with AROS 64-bit.

## Fixed: SUBX after CMP (2026-11-29)

`llvm-22.1.2-m68k64-setcc-carry.patch` (applied by `build.sh` after the m68k64 patch). The x86-derived
lowering of `select (x == 0), -1, y` (and `x != 0`) made `cmpi #1, x` followed by `SETCC_CARRY`, which is
`subx dN, dN`. On the 68k, CMP sets C but leaves X unchanged, so SUBX used a stale X flag. Found by the
LibreOffice port: libc++'s `std::u16string_view::find` returned `(nullptr - data) / 2` instead of `npos`
when the character was missing, so `OUString::indexOf` failed and every file URL was rejected.
`tests/setcc_carry.cpp` shows it in the guest (expected output in the file). The lowering now uses SUB,
which sets the same flags and X like C.

Everything built with an earlier clang can carry the bug: the AROS 64 system, libc++, compiler-rt's
builtins (soft float), `libqrxaroscompat`, the ports. They need to be rebuilt with the fixed compiler.
Checked after the fix (2026-11-29): `tests/setcc_carry.cpp` in the guest gives `-1`, the LibreOffice
bridge test (`tools/libreoffice/tests/run-bridgeabi.sh`) still passes with the rebuilt builtins.

`llvm-22.1.2-m68k64-dual-return-ssp.patch` (applied after the SETCC patch, 2026-11-29): the dual
return (a single 64-bit result in D0 and A0) read the result back from the register just written
(CopyFromReg). With a stack protector, SelectionDAG splits the return block before the
"terminator sequence" of copies into the return registers, and a copy from a physical register
into a virtual one ends that sequence (findSplitPointForStackProtector): the copies before it stayed
in the block before the guard check, where the physical register is not live out, and were
deleted. Every function compiled with `-fstack-protector*` that returns a pointer returned it in D0
only, and callers read A0. LibreOffice builds with `-fstack-protector-strong`; its
`unordered_map::operator[]` in PathSettings handed back a stale A0 and soffice.bin crashed. The
second register now gets the value through an explicit `movn.q` (MOVN64rr) of the result, whose
output is a virtual register. `tests/dual_return_ssp.cpp` checks it in the guest.

## Not there yet

Registers D8 to D15 and A8 to A15 in the allocator, the disassembler, the privileged instructions in the
assembler, hardware floating point (the reference core has no FPU, floats go through the builtins), TLS,
shared libraries in lld (no GOT and no PLT), DWARF relocations, C++.

## Tests

- `tests/run-tests.sh` runs `tests/basic.ll`.
- `tests/run-c-tests.sh` runs `tests/ctests.c`: the same C source on the Mac and in the reference core,
  with a small loader in place of a linker.
- `tests/run-rt-tests.sh` builds the builtins and runs `tests/rttests.c` the same way: `float` and
  `double` arithmetic, comparisons and conversions, and 128-bit multiply, divide and shifts. The results
  are bit patterns and must equal the Mac's IEEE results exactly.
- `tests/kernel/run.sh` builds a small kernel with `llvm-mc`, `clang` and `ld.lld` and runs it on two
  cores. It covers user state tasks with their own stacks, preemption by the timer, a shared run queue
  under a spin lock, a signal to start the second core, system calls, and three faults that end only
  their task. The result is compared with the same task code run on the Mac.
