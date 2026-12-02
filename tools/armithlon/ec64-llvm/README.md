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
CMake: soft float for `float` and `double` (used unless `-mhard-float`) and the 64- and 128-bit integer helpers.
`long double` is the same as `double` on m68k64.

## ABI, version 0

| | |
| --- | --- |
| Triple | `m68k64-unknown-unknown`, for AROS `m68k64-unknown-aros` |
| Predefined | `__m68k64__`, `__mc68100ec64__`, `__LP64__`. Not `__m68k__` or `__mc68000`: code that tests those expects the 32-bit m68k ABI |
| Data model | LP64, big endian, natural alignment, 8-byte stack alignment |
| Arguments | On the stack, an 8-byte slot each, right to left. Small values at the slot's high address; a small struct passed by value (byval) at the slot's start |
| Results | Integers in D0, D1. Pointers in A0 |
| Kept by the callee | D2 to D7, A2 to A6 |
| Code reach | PC relative, 32 bits: everything within 2 GB |
| Pointers in data | Relocation `R_68K64_64`, number 240, ours |
| Inline asm | `d`, `a` and `r` take 64-bit values. A8 is not allocated, AROS keeps its per-core data pointer there |

This ABI is a starting point and will change with AROS 64-bit.

## C++ runtime with localization

`build-runtimes.sh` builds libc++ without localization, wide characters and `std::filesystem`.
`build-runtimes-loc.sh` builds it with all three, into a prefix of its own:

```sh
tools/armithlon/ec64-llvm/build-runtimes-loc.sh <llvm build> <llvm-project src> <AROS Development> <work dir> <prefix>
```

The source tree needs the runtime parts of `llvm-22.1.2-core.patch` and llvm-project's `libc/`
directory. The script applies `runtimes/libcxx-22.1.2-aros-locale.patch`:

- `__locale_dir/support/aros.h`: the locale base API for AROS. Only the C locale exists. `"C"`,
  `"POSIX"`, `""` and `"C.UTF-8"` name it, other names throw `std::runtime_error`.
  `ctype<char>` uses libc++'s own table.
- `__locale_dir/support/aros_wchar.h`, included by libc++'s `<wchar.h>` and `<wctype.h>`: `wctype_t` and
  the wide-character functions that AROS's headers hide. `rust/compat/qrxwchar.c` implements them,
  so programs link `-lqrxaroscompat`.
- `std::filesystem::remove_all` without `openat`, and `bitset::count` without `_BitInt` on m68k64
  (for a clang from before the `_BitInt` change).

`runtimes/aros-include/sys/statvfs.h` maps `statvfs` to AROS's `statfs` for the build. It is not installed.

Programs compile with `-nostdinc++ -isystem <prefix>/include/c++/v1` and link with `-L<prefix>/lib`.
The driver adds `-lc++ -lc++abi -lunwind`. The `-L` given first wins over the LLVM build's `lib`.

Tested in the guest with `tests/run-cxxloc.sh`: `std::cout`, `std::cerr`, string streams with integers
and doubles, `std::locale::classic()`, `std::wstring` and wide streams, `std::regex` and `std::wregex`,
`std::fstream`, and `std::filesystem` (`current_path`, `directory_iterator`, `file_size`,
`create_directory`, `space`, `remove_all`, `filesystem_error`). libtiff 4.7.1's `libtiffxx` writes and
reads a TIFF through string streams.

Limits:
- Doubles: streams format through AROS's `snprintf` and parse through its `strtod`. Both are exact to
  about 15 digits only. `0.1 + 0.2` prints as `0.3` with `setprecision(17)`, and `std::hexfloat` prints
  `0x0.0p0`. `std::to_chars` and `std::from_chars` are exact.
- In the C locale, `wcrtomb` gives one byte for code points up to 255 (Latin-1), not UTF-8.
- `std::filesystem` with AROS paths: `path("SYS:") / "C"` is `SYS:/C`, which AROS reads as the parent
  of `SYS:`. Directory iteration over `SYS:` lists the entries, but `file_size` on them fails. With
  `nixmain.o` (Unix paths, `/SYS/C`) everything works. `current_path()` is `QRXSYS:` or `/QRXSYS/`.
- No `wctrans`/`towctrans`, `wscanf` family, `std::random_device`, or time zone database.

## Frames larger than 32 KB

Frame objects are reached through `(d16,An)`. In a frame larger than 32 KB the displacement of the far
objects (the arguments, the saved registers, big local arrays) wrapped around to a negative one:
Firefox's IndexedDB (`ObjectStoreAddOrPutRequestOp::DoDatabaseWork`, 35 KB of frame) read its `this`
from the wrong place, and 64 other functions of Firefox (media codecs, ANGLE, Hunspell, Glean) had the
same problem. `eliminateFrameIndex` now forms such an address with the pseudo `LEA64far` in a virtual
address register (one definition, so frame index scavenging can give it a register), which
`M68k64ExpandPseudo` turns into `lea (0,An)` and `adda.q #offset` (neither touches the condition codes),
and uses `(0,An)`. Frames that large get two emergency spill slots near the register their locals are
reached from (SP, unless they go through the frame pointer). The offsets are sign-extended from 32 bits:
`getFrameIndexReference` hands negative ones back as 32-bit patterns. `tests/ctests.c` (`bigframe`)
covers it.

## Hardware floating point (-mhard-float)

`clang --target=m68k64-unknown-aros -mhard-float` (backend feature `+hard-float`) uses the long mode
FPU ([68100ec64.md](../../../docs/armithlon/68100ec64.md), "FPU") for `float` and `double`. Without
the flag, or with `-msoft-float`, everything goes through compiler-rt's soft float as before. The
flag defines `__m68k64_hard_float__`. The instructions are in `M68k64InstrFPU.td`.

- **ABI:** unchanged (version 0). Arguments in 8-byte stack slots, a float at the slot's high
  address. Results as raw bits in D0 (a float in the low 32 bits; a double also in A0). Code built
  with and without the flag calls each other, and the soft float libraries (m.library, compiler-rt).
- **Registers:** FP0 to FP7, all of them caller-saved: a function keeps no FP register across a call.
  AROS task switches save them. They spill as 8 bytes (`fmove.d`). A float lives in an FP register as
  the double of the same value. `long double` stays `double`.
- **Instructions:** `fsadd`/`fdadd`, `fssub`/`fdsub`, `fsmul`/`fdmul`, `fsdiv`/`fddiv` (also with a
  memory or immediate source), `fssqrt`/`fdsqrt`, `fsabs`/`fdabs`, `fsneg`/`fdneg`, `fsmove` (double
  to float), `fintrz` (trunc, and casts to integers), `fint` (rint, nearbyint). floor and ceil are
  `fintrz`, a compare and one add. Constants are `fmove.d #imm` or `fmove.s #imm`.
- **Moves:** `fmove.d Dn,FPn` and back for the raw bits at calls and returns, `fmove.s` for floats.
- **Conversions:** int32 and int64 to float or double with one rounding (`fmove.l`, `fmove.q`,
  `fsmove.l`). int64 to float only when the value fits a double exactly (`fsmove.q` rounds twice
  otherwise): other int64 and uint64 to float call `__floatdisf`/`__floatundisf`. uint64 to double
  is LLVM's expansion. Casts to integers round toward zero (`fintrz`, then `fmove.l`/`fmove.q`).
- **Compares:** `fcmp` with the 68881's IEEE conditions; every IR predicate is one condition, NaN
  included. A compare and its `fbcc.l` or `fscc` stay together as one pseudo (`FBCC`, `FSETCC`) until
  the asm printer writes them out: a register copy (`fmove.x`) sets the FPU's condition codes and
  must not come between them. Selects on a floating-point compare are a branch around a block.
- **Not done:** `fma`, `fmin`/`fmax`, `round`, `copysign` (integer bits), `fmod` and the
  transcendental functions stay library calls or generic code. The assembler does not know the FPU
  instructions (they are code generation only): `-S` output with them does not assemble, and inline
  asm cannot use them.
- `sqrt()` becomes `fdsqrt` only with `-fno-math-errno` (clang's default on AROS sets errno, so
  it calls m.library). `__builtin_sqrt` likewise.

Results differ from soft float only in the bits of NaNs: the FPU gives the host's (x86-64) default
NaN, which is negative, where compiler-rt gives a positive one; with two NaN operands it returns the
second, compiler-rt the first; a float signalling NaN becomes quiet when it is loaded into an FP
register (also for copysign, fabs and negation). The FPU never traps.

Tested:
- `tests/run-fpu-tests.sh` builds `tests/fputests.c` twice, once with `-mhard-float` and once soft
  float, and compares the bits: `+ - * /`, sqrt, fabs, negation, copysign, all IR compare predicates
  as values, branches and selects, float to double and back, trunc, floor, ceil, rint, casts to
  int32, uint32, int64 and uint64, int16, uint8, uint16, int32, uint32, int64 and uint64 to float and
  double, a loop with 18 live values
  (spills), a pixel blend, and calls between the two builds with float, double, int and varargs
  arguments. Inputs: 45 doubles and 40 floats with zeros, denormals, infinities, NaNs and the
  integer limits, all pairs, 3000 random pairs, and 32 + 3000 integers. The soft float build uses
  integer reference versions of sqrt, trunc, floor, ceil and rint. In the reference core at
  -O0, -O1, -O2, -O3 and -Os with `-verify-machineinstrs`: 249183 comparisons, 0 differences.
  In the QRX OS One 64 guest (qrxboot, JIT, -O2): 249183 comparisons, 0 differences, 4129 results
  NaN in both with other NaN bits (3808 of them sqrt of negative numbers). The prebuilt
  `native-m68k64` of 2026-11-24 has no `qrxsys-handler`, which the current `run-guest.sh` loads:
  `RUN_GUEST` names an older copy of that script.
- `tests/run-rt-tests.sh` with `EC64_CFLAGS=-mhard-float`: `rttests.c` on the FPU gives the host's
  IEEE results at every level. `run-c-tests.sh` with and without the flag, `run-tests.sh` and
  `kernel/run.sh` pass as before.
- printf of doubles and m.library calls (`pow`, `floor`, `atof`) from a `-mhard-float` program in the
  guest give the soft float program's output.

`tests/run-fpubench.sh` runs `tests/fpubench.c` in the guest (2 cores, JIT, x86-64 host with other
load), 1000 times over 4096 elements, built three ways. The checksums agree. Times from
`gettimeofday` (20 ms steps), instructions of both cores less a run that only starts the program:

| loop | soft float | host FP (`$AFnn`) | FPU |
| --- | --- | --- | --- |
| `y = a*b + c` (float) | 2.88 s | 0.24 s | 0.14 s |
| `sqrtf(a*a + b*b)` | 9.72 s | 0.36 s | 0.18 s |
| float to int and back | 9.24 s | 0.66 s | 0.40 s |
| RGBA "over" blend, clamp, to 8 bits | 54.68 s | 4.10 s | 2.24 s |
| double rational polynomial | 28.26 s | 0.92 s | 0.36 s |
| all | 104.8 s | 6.28 s | 3.32 s |
| instructions | 23.36 billion | 2.39 billion | 0.62 billion |

## Not there yet

Registers D8 to D15 and A8 to A15 in the allocator, the disassembler, the privileged instructions in the
assembler, hardware floating point by default (it needs `-mhard-float`, see above), TLS,
shared libraries in lld (no GOT and no PLT), DWARF relocations, C++.

## Tests

- `tests/run-tests.sh` runs `tests/basic.ll`.
- `tests/run-c-tests.sh` runs `tests/ctests.c`: the same C source on the Mac and in the reference core,
  with a small loader in place of a linker.
- `tests/run-rt-tests.sh` builds the builtins and runs `tests/rttests.c` the same way: `float` and
  `double` arithmetic, comparisons and conversions, and 128-bit multiply, divide and shifts. The results
  are bit patterns and must equal the Mac's IEEE results exactly.
- `tests/run-fpu-tests.sh` and `tests/run-fpubench.sh`: see "Hardware floating point".
- `tests/sibcall-struct.sh` checks `tests/sibcall-struct.cpp` on the assembly (the program itself
  prints PASS in the guest): a tail call that forwards a 4-byte struct argument as an `int`. The struct
  lies byval at its slot's start, the `int` belongs in the slot's high half; `MatchingStackOffset`
  compared the plain slot offset and took the slot as already in place, and the callee read the
  stale upper half (LibreOffice: `SwNodes::InsertNode` → `BigPtrArray::Insert` got `SysBase` as its
  index). The comparison now uses the offset `LowerMemArgument` reads from (+7, +6, +4 for i8, i16,
  i32/f32).
- `tests/run-cxxloc.sh` runs `tests/cxxloc.cpp` in the QRX OS One 64 guest against the runtime of
  `build-runtimes-loc.sh`, once with AROS paths and once with `nixmain.o`.
- `tests/kernel/run.sh` builds a small kernel with `llvm-mc`, `clang` and `ld.lld` and runs it on two
  cores. It covers user state tasks with their own stacks, preemption by the timer, a shared run queue
  under a spin lock, a signal to start the second core, system calls, and three faults that end only
  their task. The result is compared with the same task code run on the Mac.
