# A SpiderMonkey JIT for the 68100EC64 (design, draft 1)

ThunderCat runs JavaScript in SpiderMonkey's C++ interpreter on QRX OS One 64. This is the plan for a
code generator for the 68100EC64's long mode (`m68k64`), so that SpiderMonkey's Baseline JIT and
later Ion (Warp) emit native code. On the emulator that code is translated once more by the engine's
JIT, which works without help: the engine notices writes into code it translated (`code_map`) and
translates again. On an FPGA 68100EC64 it runs as it is.

## Why not the Portable Baseline Interpreter

SpiderMonkey has a baseline tier without code generation (`--enable-portable-baseline-interp`). With
the big-endian fix of the stub fields (`CacheIRCompiler.h`, `getStubRawInt32`) it runs on m68k64, but
it is slower than the interpreter here: 5800 ms against 3480 ms for the same JS benchmark in
ThunderCat, property access 4100 against 2260 ms (2026-11-28). It interprets each CacheIR stub through
a large switch and calls; on an emulated CPU every call and indirect jump is expensive. Only generated
code removes that work.

## Stages

| Stage | What runs natively | Rough size | Gain expected |
| --- | --- | --- | --- |
| 1 | Assembler and MacroAssembler for the integer side, trampolines, Baseline Interpreter (generated) | 8 000 lines | The interpreter's dispatch and the ICs as code |
| 2 | Baseline JIT and CacheIR stubs | +3 000 | Property access, calls and loops as code: most of what pages run |
| 3 | Ion/Warp: Lowering, CodeGenerator, MoveEmitter | +8 000 | Hot loops, arithmetic, inlining |
| later | WebAssembly | | Not before Ion |

The files follow the other 64-bit backends (`js/src/jit/loong64`, about 19 000 lines without its
simulator): `Architecture-m68k64.{h,cpp}`, `Assembler-m68k64.{h,cpp}`, `MacroAssembler-m68k64{,-inl}.h`,
`MacroAssembler-m68k64.cpp`, `MoveEmitter-m68k64.*`, `SharedICHelpers-m68k64*.h`,
`SharedICRegisters-m68k64.h`, `Trampoline-m68k64.cpp`, later `Lowering-m68k64.*`, `CodeGenerator-m68k64.*`,
`LIR-m68k64.h`. `JS_CODEGEN_M68K64` in `js/moz.configure`, no simulator (the emulator is one).

## Registers

The 68100EC64 has D0 to D15 and A0 to A15 in long mode. The C ABI (version 0, `tools/armithlon/ec64-llvm`)
keeps D2 to D7 and A2 to A6 across calls; compiled code does not use D8 to D15 and A8 to A15 at all yet,
and AROS saves all 32 registers on a task switch (`struct ExceptionContext`). A8 holds the core's data
pointer and stays untouched.

| Use | Register |
| --- | --- |
| Stack pointer | A7 |
| Frame pointer | A6 (as the C code's frame pointer, so unwinding and QRX_BACKTRACE see JIT frames) |
| JSReturnOperand (a boxed Value), Baseline's R0 | D1 (D0 is ReturnReg, which the shared code wants free) |
| Baseline frame / IC stub / IC tail call | A5, A4, A3 |
| Scratch registers | D5 (ScratchReg, for the shared code), D6 and D7 (the MacroAssembler's single operations), A15 (addresses it forms); all data ones below D8, as MUL.L and DIV.L name D0-D7 only |
| Allocatable integer registers | D0 to D4, D8 to D15 (data); A0 to A5, A9 to A14 (pointers) |

The data and address registers differ: arithmetic goes to D registers, addressing modes take A
registers as bases and D or A as index. SpiderMonkey's register allocator knows one class of general
registers; the MacroAssembler copies between the two kinds where an instruction needs the other, and
Ion's register hints prefer A registers for pointers. A Value lives in one register (`JS_PUNBOX64`).

## Big endian

SpiderMonkey's JIT assumes little endian throughout: `js/src/jit` does not mention byte order once. A
boxed Value is a 64-bit word, so loads and stores of whole Values are the same on big endian. What
changes is every access to half of a word:

- the int32 payload of a Value in memory is at offset 4, not 0 (`unboxInt32(Address)`, `load32` of
  Value slots, the boolean and the tag compare in `branchTestInt32(Address)` and the like);
- stub fields of 32 bits are kept in words (`RawInt32`: read the word, as `getStubRawInt32` now does);
- typed arrays, DataView and Wasm memory are little endian in JS, so loads and stores of their
  elements swap bytes (`load32SwapBytes` exists for big-endian DataView already);
- any `Address(base, offsetof(...))` that reads a 32-bit field out of a 64-bit one.

The MacroAssembler takes care of the Value payload: `ToPayload(Address)` adds 4 on m68k64, as
NUNBOX32 platforms already split tag and payload. The shared code (`CacheIRCompiler.cpp`,
`BaselineCodeGen.cpp`, `CodeGenerator.cpp`) is audited for raw `load32`/`store32` on 64-bit fields; each
fix is small, but missing one gives wrong values, not a crash. The js shell's jit-tests run in the
guest for that (stage 1 on, all of them with `--baseline-eager`).

## Code

- **Branches:** `Bcc.L` with a 32-bit displacement (68020 form) for all labels; short forms are an
  optimisation for later. Jumps and calls to other JIT code are `BRA.L`/`BSR.L`, patched when the code
  is copied (the JIT's memory is one region of 64 MB); calls to C++ (VM functions, ABI calls) use
  `MOVE.Q #imm64,A15` and `JSR (A15)`. Toggled jumps and calls switch the first word between
  `BRA.L`/`BSR.L` and `CMPI.L #imm32,D0`, which has the same length.
- **Doubles in integer registers:** `FMOVE.D Dn,FPm` and `FMOVE.D FPm,Dn` move a double's raw bits (an
  addition to the FPU, as Dn has 64 bits in long mode), so boxing and unboxing a double is one
  instruction.
- **Calls into C++:** the m68k64 C ABI passes all arguments on the stack in 8-byte slots, right to left,
  32-bit values in the slot's high half (big endian: at +4). `ABIArgGenerator` only assigns stack slots.
  The compiler returns a single 64-bit result in both D0 and A0 ("dual return",
  `tools/armithlon/ec64-llvm`), so D0 is right for pointers and integers alike; doubles come back as
  bits in D0 (soft float) and go to FP0 with `FMOVE.D D0,FP0`.
- **Flags:** compare-and-branch maps directly (signed and unsigned conditions as on x86). `MOVE` sets
  flags; the prefix's N bit keeps them where a move must sit between a compare and its branch.
- **Constants:** 64-bit immediates under the W prefix (`MOVE.Q #imm64`); pointers to GC things are
  recorded for tracing as on x64 (`writeDataRelocation`).
- **Executable memory:** AROS has no memory protection, so `ExecutableAllocator` takes memory from
  AROS and does not need W^X switching; on the emulator the engine notices the writes. The cache flush
  (`FlushICache`) becomes `CPUSHA` (the 68040's instruction), which the engine treats as an
  invalidation of the range and an FPGA core as what it is.

## Floating point

JavaScript numbers are doubles, and the Baseline ICs already use floating-point registers (`DoubleAdd`
and the other arithmetic stubs, number comparisons, conversions); Ion more so. The 68100EC64 has no FPU.
Two ways:

1. **An FPU in the ISA.** A double-precision FPU like ColdFire's: FP0 to FP7, FMOVE.D, FADD, FSUB, FMUL,
   FDIV, FSQRT, FCMP with FBcc, FINT/FINTRZ, conversions to and from 32- and 64-bit integers. The engine
   runs it with the host's SSE or NEON (the JIT translates each one to one or two host instructions),
   an FPGA core implements it, and the SpiderMonkey backend uses it like any other. C code keeps using
   soft float and `$AFnn` until LLVM learns the FPU too, which is a separate step.
2. **No FPU.** Floating-point registers become slots in memory, and each operation a call to the
   `$AFnn` routines (D0, D1 in, D0 out). Possible, but every double operation costs a call and
   register shuffling, Ion's register allocation of floats has nothing to work with, and an FPGA
   68100EC64 has no host to hand `$AFnn` to.

Decided (2026-11-28): 1. The FPU is in the ISA ("FPU" in [68100ec64.md](68100ec64.md)) and the
reference interpreter; the engine's JITs run its instructions through the interpreter until they
translate them, and AROS saves FP0-FP7, FPCR and FPSR with a task. The backend uses FP0-FP7 as its
float registers, with FP7 as the scratch register.

## Progress

- The encoder (`tools/armithlon/spidermonkey/jit-m68k64/Encoding-m68k64.h`, no SpiderMonkey types):
  moves and constants, every addressing mode it makes (with D8-D15/A8-A15 through the prefix), the
  integer ALU, shifts, 64-bit multiply and divide, branches with 32-bit displacements, JSR/RTS,
  LINK/UNLK, CAS, bit operations, and the FPU. `tests/ec64_encoding_tests.cpp` in the engine runs what it
  encodes on the reference interpreter: 4939 checks. It found that the interpreter never reached
  EXTB.L (0x49C0 fits LEA's pattern, which came first); since the fix the 68040 comparison against
  Musashi covers those 54 more instructions, with no difference.

- The backend (`tools/armithlon/spidermonkey/jit-m68k64`, copied into `js/src/jit/m68k64` by `fetch.sh`):
  the assembler (labels chained through the 32-bit displacements, relocations, patching, the toggled
  jumps and calls), the MacroAssembler with all 486 methods of the set m68k64 shares with loong64
  (`DEFINED_ON(loong64)`), the MoveEmitter, the Baseline IC registers and helpers, and the trampolines
  (entry from C++, VM function wrappers, bailouts, the pre-barrier). Ion is off by default on m68k64; its
  CodeGenerator and Lowering are placeholders until stage 3. Wasm stays off: SpiderMonkey has no
  WebAssembly on big-endian machines.
- Shared code: `MacroAssembler.h` has a `DEFINED_ON` token `m68k64` for what a backend without a link
  register needs (x86's `callAndPushReturnAddress`); irregexp reads one character at a time on m68k64
  (its QuickCheck packs several characters little endian) and takes its argument from the stack, as on
  x86; `Poison.h`, `WasmAnyRef.h` and `FlushICache.h` know the architecture.
- AROS: the JIT's code memory is 64 MB from `posix_memalign` (no virtual memory to reserve 2 GB in), and
  W^X is off (no memory protection to switch).

### First results (2026-11-28)

The js shell (debug build, `obj-js-jit`) runs in QRX OS One 64 with the Baseline Interpreter and the
Baseline JIT; Ion is off. A micro-benchmark (`bundle/System64/JS/bench.js`), interpreter
(`--no-blinterp --no-baseline --no-ion`) against Baseline (`--no-ion`), on the emulator:

| Test | Interpreter | Baseline Interpreter | Baseline JIT |
| --- | --- | --- | --- |
| loop (int32 arithmetic) | 18340 ms | 11680 ms | 740 ms |
| calls | 31760 ms | 12880 ms | 2920 ms |
| props | 14520 ms | 4920 ms | 200 ms |
| double | 9400 ms | 4620 ms | 420 ms |
| array (push, index) | 19240 ms | 6220 ms | 1520 ms |
| string (concatenation) | 1800 ms | 1200 ms | 400 ms |
| total | 95060 ms | 41520 ms | 6200 ms (15x) |

Big-endian bugs in the shared code found on the way, each fixed for big endian only:

- Bytecode operands are little endian (`BytecodeUtil.h`): the Baseline Interpreter's operand loads swap
  them.
- A 32-bit CacheIR stub field (`RawInt32`) sits in a word that JIT code reads with `load32` at its address
  and C++ cut to 32 bits: on 64-bit big endian the value goes in both halves.
- A function's flags and argument count are a Value in a fixed slot: their 32 bits are its second half
  (`JSFunction::offsetOfFlagsAndArgCountPayload()`). Read at the slot's address, every scripted call
  pushed thousands of `undefined` arguments.
- The m68k64 C ABI reads a struct passed by value at its stack slot's start, an integer in the slot's
  high half: the VM wrapper copies a 32-bit struct argument (`GCThingIndex`) into both halves.
- Flags and counters that live as an int32 in a Value slot were tested with 32-bit accesses at the
  slot's address, which on big endian is the tag. `ValueInt32PayloadOffset` (`MacroAssembler.h`, 4 on
  big-endian 64-bit) now moves those accesses to the payload. The RegExp stubs' `Global`/`Sticky` test
  (`RegExpObject::offsetOfFlags`, also used under Baseline) was the costly one: a global regexp never
  advanced `lastIndex`, so `while (re.exec(s))` never ended. ThunderCat ran out of memory in such a
  loop, then hung in AROS's low-memory handler. Also fixed: `BoundFunctionObject`'s
  constructor flag and the Map/Set iterator's index and count (Ion).
- `for…in` (`iteratorMore`) advanced the `uint32_t` cursor of a `NativeIterator` with a
  pointer-sized add, which on big endian adds to the next field: the loop never ended. Its
  `uint8_t` flags were tested and set with 32-bit operations, which on big endian hit another
  byte; on big endian the field is a `uint32_t` now (`vm/Iteration.h`). ThunderCat's
  `ConsoleAPI` constructor (`for (let prop in this) this[prop] = this[prop].bind(this)`) bound
  the same function again and again until memory ran out. With both fixes ThunderCat starts and
  renders with the Baseline JIT.
- `breakpoint()` (assumeUnreachable, debug checks) calls a C function that ends the program with
  `abort()` before its `ILLEGAL`: AROS leaves a task with an illegal instruction waiting on a
  requester, which stopped whole test runs in the guest.
- Debug builds only: `checkStackAlignment()` checked the JIT's 16-byte alignment in C ABI code
  (irregexp), which has 8, and hit its breakpoint on every native regexp.

Assertion failures in the guest (`MOZ_ASSERT` in debug builds) wait on the console for an answer, so a
failing test looks like a hang: `QRX_EC64_ENDREGS=1` (registers and stack of each core at the end) and
the profiler's per-PC counts (`qrx_ec64_run --profile`) find them.

### ThunderCat with the JIT (2026-11-29)

ThunderCat starts and renders qrx.rocks with the Baseline Interpreter and the Baseline JIT (Ion and
wasm off). The JS benchmark page (`Web/jsbench`, 2 cores, x86-64 host):

| part | C++ interpreter | Baseline JIT |
|---|---|---|
| total | 3480 ms | 1240 ms (2.8x) |
| props | 2260 ms | 720 ms |
| arrays | | 200 ms |
| strings | | 240 ms |
| fib | | 80 ms |

The JIT run had the jit-tests running on the host's other two cores. Startup is not faster: the
page appears after 200 to 300 s either way, most of that is C++ (layout, style, startup scripts
that run once).

### Register and flag rules the MacroAssembler follows

- Data and address registers: arithmetic, logic and shifts run on data registers. With an address
  register as the destination the operation runs in D6 and `MOVEA.Q` copies the result over, which keeps
  the flags. A data register as the base of an address is `(bd32,ZA,Dn.L)`, so loads and stores never
  copy.
- Scratch registers: D5 (`ScratchReg`, for the shared code), D6 and D7 (the MacroAssembler's single
  operations, which may clobber both), A15 (addresses it forms). All data ones are below D8, as `MUL.L`
  and `DIV.L` name D0-D7 only.
- 32-bit values in 64-bit registers have a zero upper half (x64's rule): `.L` writes clear it; `MOVEQ`
  sign-extends, so 32-bit constants use it only when positive.
- Values: the tag is bits 63-47 (`SWAP.Q` and 15 bits of `LSR.L`); a 32-bit payload in memory is at +4.
  Unboxing a pointer XORs the shifted tag, as on x64.
- Shifts by a register mask the count to the operand size; rotates need no mask. `MULS.L` sets V on
  overflow and its result goes back with `EXG`/`MOVEA`, which keep V. Division by zero traps on the 68k:
  the shared code checks the divisor first, as it must on x86.

## Testing

- The assembler: a table of instructions with their encodings, checked against `llvm-mc` and the
  engine's interpreter (`tests/ec64_jit_tests.c` runs code both ways already).
- SpiderMonkey's `jit-tests` in the js shell in the guest, first with `--no-ion`, then
  `--baseline-eager`, then Ion; the debug build of the shell (`--enable-debug`) keeps its assertions.
- ThunderCat: the JS benchmark page (`Web/jsbench`) and qrx.rocks, against the interpreter's 3480 ms.
