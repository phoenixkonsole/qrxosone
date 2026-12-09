# AROS for the 68100EC64 (qrx-m68k64)

A 64-bit AROS target for the 68100EC64 in long mode, see
[docs/armithlon/68100ec64.md](../../../docs/armithlon/68100ec64.md). `aros-5b5fd4c-qrx-m68k64.patch` applies
to deadwood's AROS at commit `5b5fd4c` (github.com/deadwood2/AROS). It builds with the m68k64 clang from
[../ec64-llvm](../ec64-llvm).

## Build

On a network that does not reach the third-party sites AROS fetches from (Intel, SourceForge,
savannah, GitHub's archives), `fetch-sources.sh WORK` puts the archives into `WORK/build-qrx/bin/Sources`
first, from the Ubuntu archive and git tags. The Linux build needs flex, netpbm, gperf and Python's mako.

```sh
cd deadwood-AROS-5b5fd4c && git apply .../aros-5b5fd4c-qrx-m68k64.patch && \
    git apply .../aros-5b5fd4c-qrx-m68k64-stacked.patch && autoconf && cd ..
# The second patch places the scalar STACKED fields of method messages at the end of their
# 8-byte slot (aros/cpu.h of m68k64): DoMethod() builds messages as IPTR arrays, and on this
# big-endian 64-bit CPU a 32-bit MethodID at the start of the slot read 0. Without it Zune
# (MUI), GadTools gadgets and every other DoMethod() user fail.
mkdir build-qrx && cd build-qrx
# tc/bin holds clang and clang++ wrappers that add --target=m68k64-unknown-aros, and links to the LLVM tools;
# tc/lib/generic holds libclang_rt.builtins-m68k64.a from ../ec64-llvm/build-builtins.sh
CC=clang CXX=clang++ ../deadwood-AROS-5b5fd4c/configure --target=qrx-m68k64 --with-toolchain=llvm \
    --with-aros-toolchain=yes --with-aros-toolchain-install=$PWD/../tc --disable-crosstools
gmake kernel-utility kernel-qrx-m68k64          # bin/native-m68k64/gen/rom/boot/core.elf, AROS/Libs/utility.library
gmake linklibs-romhack kernel-dos kernel-timer kernel-bootloader kernel-shell
gmake kernel-expansion-quick kernel-econsole-quick kernel-dosboot-quick kernel-shellcommands-quick
gmake kernel-aros-quick kernel-lddemon-quick kernel-filesystem-quick kernel-fs-afs-quick kernel-qrxdisk-quick
gmake compiler-m-m68k64 compiler-m-quick compiler-stdlib-m68k64 compiler-stdlib-quick \
      compiler-crt-m68k64 compiler-crt-quick                # m.library, stdlib.library, crt.library
cp ../tc/lib/generic/libclang_rt.builtins-m68k64.a bin/native-m68k64/AROS/Development/lib/
gmake kernel-battclock-native-m68k64-qrx kernel-battclock-quick       # the board's host clock
gmake workbench-libs-uuid-quick workbench-libs-iffparse-quick workbench-libs-locale-quick
gmake workbench-c-quick workbench-c-sh-quick workbench-c-private-quick  # AROS/C: 107 commands
# The screen: graphics, Intuition and the board's framebuffer driver (ec64gfx.hidd, from vesagfx)
gmake kernel-oop kernel-graphics kernel-intuition kernel-hidd kernel-hidd-gfx kernel-layers kernel-keymap
gmake kernel-input-quick kernel-console-quick kernel-keyboard-quick kernel-gameport-quick kernel-fs-con-quick
gmake kernel-hidd-input kernel-hidd-kbd kernel-hidd-mouse kernel-hidd-ec64gfx-quick workbench-libs-cgfx-quick
gmake workbench-libs-gadtools-quick workbench-libs-workbench workbench-libs-diskfont-quick
# zlib: the fetched port has an empty zconf.h; take zconf.h.in, with unistd.h and stdarg.h on
gmake zlib-fetch
Z=bin/native-m68k64/Ports/zlib/zlib; cp $Z/zconf.h.in $Z/zconf.h
sed -i '' 's|^#ifdef HAVE_UNISTD_H .*|#if 1|; s|^#ifdef HAVE_STDARG_H .*|#if 1|' $Z/zconf.h
gmake linklibs-z-static workbench-libs-z-quick                       # libz.static.a, z1.library
gmake workbench-libs-asl-catalogs workbench-libs-coolimages-quick workbench-libs-asl-quick
```

The compiler must return a single 64-bit value in D0 and A0 (ec64-llvm, `m68k64-dual-return`): AROS
calls OOP methods and library vectors through prototypes with the other kind of result. A tree built
with an older compiler is rebuilt from scratch (delete the objects and archives under
`bin/native-m68k64/gen` first). Kickstart modules link `stdc.static`, not `stdlib.library`, which is on
disk and missing at cold start; `build-qrxos64.sh` puts the graphics modules into the kickstart. The
kernel marks all RAM as chip RAM as well: graphics allocates planar bitmaps there.

Programs build with the SDK: `clang --sysroot bin/native-m68k64/AROS/Development -O2 -o hello hello.c`,
with the build's `bin/darwin-aarch64/tools` (collect-aros) in `PATH`. The clang driver links
`libclang_rt.builtins-m68k64.a` for soft float. If a quick target stops with "Error 20" while
generating includes, create its `include/{proto,clib,defines,inline}` directories under `gen/` once.

The `-quick` targets build only the module: their full targets also pull in other workbench parts,
some of which (AROSTCP) do not build for this target yet. asl.library needs its catalog strings
first (`workbench-libs-asl-catalogs`).

### MetaMake's cache and missing targets (2026-12-02)

A build from scratch with `build-linux.sh` left out `L/qrxpipe-handler` and `L/qrxhostfs-handler`:
`mmake.cache` lacked the whole `workbench/fs` subtree after the first, parallel MetaMake runs of a fresh
tree, MetaMake answered "Nothing known about target workbench-fs-qrxpipe" with exit code 0, and it scans a
directory again only when the directory's time stamp changes, so later runs did not find them either.
`mk` in `build-linux.sh` now looks for that message: it drops `mmake.cache` and runs the step again with
one job (a full scan); a target that is still unknown then stops the build. Checked on the tree of
2026-12-02 with its old cache: the step reports the unknown target, scans again and links
`qrxhostfs-handler`. The `prebuilt-toolchains` archive of 2026-12-02 (5684e57) has both handlers.

### clipboard.device (2026-12-02)

`workbench-devs-clipboard-quick` builds AROS's clipboard.device unchanged; `build-qrxos64.sh` puts it into
`SYS:Devs`. Without it `Clip`, iffparse's `OpenClipboard()` and Zune's cut and paste had no clipboard. The
device keeps unit N in the file `CLIPS:N` and falls back to `RAM:Clipboards/N` when CLIPS: is not assigned
(it fails to open without RAM:); `Clip COUNT` and `Clip GET WAIT` use `CLIPS:` directly, so the
Startup-Sequence assigns CLIPS: to `RAM:Clipboards`, or `SYS:T/Clipboards` on a kickstart without
ram-handler. Checked on the engine: `Clip SET "hello from clipboard"`, then `Clip GET` prints it and
`Clip COUNT` 1, with CLIPS: in RAM:, in SYS:T and (COUNT 0) not assigned.

### AHI (2026-12-08)

`build-linux.sh` builds AROS's AHI (`workbench-devs-AHI-subsystem-quick`: ahi.device, AddAudioModes, the
AHI prefs, AHI-Handler for `AUDIO:`) with `qrxhost.audio`, the AHI driver for the board's sound ring
(`QEC64_AUDIO_*`, 48 kHz stereo 16 bit), like qrxhost.audio of the 32-bit QRX OS One on the ARMithlon door
(`upstream/armithlon/2.6/engine/guest/aros/ahi`), with the same mode ID 0x00510001
("QRXHost:16 bit stereo++"). AHI mixes in the guest; the driver's slave process keeps about 60 ms queued
on the board (QUEUED) and hands each mixed buffer over (ADDR, FRAMES, GO).

- `aros-5b5fd4c-qrx-ahi-m68k64.patch`: AHI's `config.sub` and `configure` know `m68k64-aros`; the mode
  files build with clang's integrated assembler (`-Wa,--defsym`, numbers only; `.ENDM` in capitals is
  turned into `.endm` through cpp) and `llvm-objcopy`; `Drivers/QRXHost` is added; and `database.c` reads
  the mode files' 32-bit tags as such on a big-endian 64-bit CPU (it took them as 64-bit TagItems: no
  mode was ever added, OpenDevice failed with -1 and AddAudioModes could crash).
- `qrxahi/`: the driver (`qrxhost-main.c`, `DriverData.h`, the mode file `QRXHOST.s`, `Makefile.in`),
  copied to `workbench/devs/AHI/Drivers/QRXHost`; it uses AHI's driver frame (`Drivers/Common`, sfdc
  gate stubs). `make-ahiprefs.py` writes `ahi.prefs` with the QRXHost mode for unit 0 and for the
  low-level API (AHI_NO_UNIT); `QRXAHITest.c` is the check below (AROS/C/QRXAHITest).
- `../build-qrxos64.sh` puts ahi.device, `Devs/AHI/qrxhost.audio`, `Devs/AudioModes/QRXHOST`,
  `Prefs/AHI`, `L/AHI-Handler` with `Devs/DOSDrivers/AUDIO` and `Prefs/Env-Archive/Sys/ahi.prefs` into
  System64; the Startup-Sequence copies ahi.prefs to `ENV:Sys` (unless there is one) and mounts AUDIO:.
  AHI's PCI drivers (HDAudio, AC97, ...) stay out, the board has no PCI; QRXHOST is the only mode, so
  it is also AHI's best mode without prefs.

Checked on the engine (`--audio-wav`, two cores, also with the desktop running): QRXAHITest plays one second of a 440 Hz
sine through `CMD_WRITE` on unit 0 (the WAV holds 48000 samples of 440.00 Hz, no gap), then through
`AHI_AllocAudio`/`AHI_LoadSound`/`AHI_Play` a looped 660 Hz sound for `Delay(50)` (660.0 Hz, 1.04 s);
`Copy FILE AUDIO:BITS=16/CHANNELS=1/FREQUENCY=48000` played a raw 880 Hz file. A buffer mixed while
AHI stops the driver is still handed over: without that the last 20 ms of a `CMD_WRITE` followed by
`CloseDevice` were lost. `Mount AUDIO: FROM DEVS:DOSDrivers/AUDIO` hung, `Mount DEVS:DOSDrivers/AUDIO`
works. Not checked: the AHI prefs window, recording (the driver plays only).

## Boot on the reference machine

`boot/qrxboot.c` is the boot loader for `qrx68100ec64_machine`: it relocates `core.elf` (kernel.resource,
exec.library, task.resource) and further modules below 4 GB, lays out the boot tags and starts the
kernel with A0 at them. The kernel's console is MOVEC `$8F0`: writing it puts a character out, reading
it takes the next input character.

```sh
E=upstream/armithlon/2.6/engine
cmake -S "$E" -B "$E/build" -DQRX_ENABLE_MUSASHI=ON
cmake --build "$E/build" --target qrxboot
"$E/build/qrxboot" core.elf <seconds> <cores> <RAM MB> <module>...
```

- `$QRXBOOT_CMDLINE` is the kernel command line, `selftest` by default.
- `$QRXBOOT_INPUT` is the console input, `\n` for a new line.
- `$QRXBOOT_MAP=<file>` writes the address of every function, for addresses in the console output.
- `$QRXBOOT_DISK=<image>` puts a disk image at the top of RAM, outside exec's memory, and adds
  `qrxdisk=<address>,<size>` to the command line. `qrxdisk.device` serves it and adds the boot node
  `DH0:` with the Fast File System. The contents stay over a reboot; `$QRXBOOT_DISK_WRITE` writes them
  back to the file at the end.
- When the system ends the run with a reboot (`ColdReboot()`, `ShutdownA()`), the loader loads it again
  and starts it with ` rebooted` added to the command line, as a reset would.

Command line words:

- `selftest`: after exec's start the kernel tests tasks (Signal/Wait, preemption by the timer, busy
  tasks on two cores, workers on every core that signal the boot task across cores), faults in user
  state (divide by zero, privilege, illegal, bus fault) that reach the task's trap handler, and the jump
  code of in-memory segments. It ends the machine with 0 when it all passed. With `reboottest` it calls
  `ColdReboot()` first, with `crashtest` a task faults without a trap handler first.
- `econsole`: dosboot boots from the emergency console `ECON:`, dos.library starts the AROS shell on
  the machine's console. `econsole-startup` does the same and runs `S:Startup-Sequence` first.
- `idledump`: when core 0 has run only its idle task for 5 seconds, the kernel prints every task with
  its state, signals and PC.

`boot/mkffsimg.py <directory> <image> [MB] [name]` makes an FFS (`DOS\1`) image from a host directory.
For booting from it, the directory needs a file `AROS.boot` that contains `m68k64`.

A system disk for the boot below: `C/` with the commands from `bin/native-m68k64/AROS/C`, `Libs/` with
crt, stdlib, m, locale, iffparse and uuid.library from `AROS/Libs`, `AROS.boot` (`m68k64`), and
`S/Startup-Sequence` (`SetClock LOAD` first sets the clock from the host). With the kernel command
line `econsole-startup` instead of `econsole` the Startup-Sequence runs on the emergency console;
`Shutdown` ends the run.

To the shell from disk: the modules utility.library, aros.library, battclock.resource
(`AROS/boot/native/Devs`), timer.device, expansion.library,
bootloader.resource, dos.library, lddemon.resource, econsole-handler, FileSystem.resource,
afs-handler, qrxdisk.device, shell.resource, shellcommands.resource and dosboot.resource, the image
in `$QRXBOOT_DISK`, and `QRXBOOT_CMDLINE=econsole` (the console is the emergency console, there is
no `CON:` without intuition). `SYS:` is then the disk, `C:` and `LIBS:` load from it.

To the shell without a disk: the modules utility.library, timer.device, expansion.library, bootloader.resource,
dos.library, econsole-handler, shell.resource, shellcommands.resource and dosboot.resource, and
`QRXBOOT_CMDLINE=econsole`.

With `QRXBOOT` set to the built executable and `CLANG` set to the
m68k64 clang wrapper, `boot/run-tests.sh <build-qrx/bin/native-m68k64>` runs the selftest on
1, 2, 4 and 8 cores, the reboot, exec's alert for a fault, the DOS boot with shell commands from the
console input, and the boot from an FFS disk with `boot/tests/hello.c`, built with the m68k64 clang
against the AROS C library: printf, arguments, qsort, soft float, malloc, and a file written and read
back on the disk.

### Native Gecko runtime checks

Build the AROS SDK with `QRX_BUILD_PTHREAD=1` when calling `build-linux.sh`.
For a previously built SDK, run `gmake -C "$WORK/build-qrx" pthread-includes-copy linklibs-pthread`.
Then run from the repository root:

```sh
QRXBOOT="$PWD/upstream/armithlon/2.6/engine/build/qrxboot" \
CLANG="$WORK/tc/bin/clang" CLANGXX="$WORK/tc/bin/clang++" \
tools/armithlon/aros-qrx/boot/run-tests.sh --gecko "$WORK/build-qrx/bin/native-m68k64" "$WORK/gecko-tests"
```

The runner builds `GeckoPThread` and `GeckoRuntime` separately and records the compiler,
linker and guest console output. Each linked program boots from its own FFS image with two
EC64 cores and the standard task affinity. A passing probe requires its success line and normal
guest shutdown. The pthread probe covers per-thread keys and their destructors independently
of C++. The C++ probe requires a target C++ standard library, exception unwinding and C++
thread-local storage support.

**Both probes pass (2026-11-24)** with the C++ runtime from `tools/armithlon/ec64-llvm/build-runtimes.sh`:

```sh
tools/armithlon/ec64-llvm/build-builtins.sh "$LLVM/build" "$LLVM/llvm-project-22.1.2.src" "$SDKLIB" "$WORK/build-qrx/bin/native-m68k64/AROS/Development"
tools/armithlon/ec64-llvm/build-runtimes.sh "$LLVM/build" "$LLVM/llvm-project-22.1.2.src" "$WORK/build-qrx/bin/native-m68k64/AROS/Development" "$LLVM/rt-build"
```

(`$SDKLIB` is where the AROS build takes `libclang_rt.builtins-m68k64.a` from, its `Development/lib`.)
What it is:

- **libunwind** with a new m68k64 target (d0-d7, a0-a7, pc; `__unw_getcontext` and `jumpto` in
  assembler), in bare-metal mode: it reads `__eh_frame_start`/`__eh_frame_end`, which collect-aros's
  linker script provides, without an `.eh_frame_hdr` index.
- **The compiler's call frame information** was fixed for this (see `llvm-22.1.2-m68k64.patch`): CIE
  `sp+8`, the PC as DWARF register 26 and the return address column, CFA offsets, and the callee-saved
  registers in MOVEM's layout. `__builtin_eh_return_data_regno` gives d0/d1.
- **libc++abi and libc++** (static, pthreads; no filesystem, localization, wide characters or random
  device yet). `strerror_r` and `__cxa_atexit` do not exist on AROS: libc++ uses `strerror`, clang
  registers destructors with `atexit` on AROS (`-fno-use-cxa-atexit` is the default there).
- **`thread_local`** is emulated TLS on AROS (the default of this clang for AROS), with compiler-rt's
  `emutls.c` in the builtins; as on Android it frees its storage one destructor round late, so the
  `__cxa_thread_atexit` destructors of libc++abi still find their objects.
- `max_align_t` was added to AROS's C99 `stddef.h` (aros-5b5fd4c-qrx-m68k64.patch).

Checked on the x86-64 EC64 reference machine (`qrxboot`, two cores): GeckoPThread and GeckoRuntime pass;
a separate test showed `throw`/`catch` of `int` and `std::runtime_error`, destructors run while
unwinding, also on a second thread, per-thread `thread_local` values and their destructors at thread exit.
The compiler tests (basic.ll, ctests, rttests, the test kernel) and the AROS tests are unchanged; the
kernel selftest on 8 cores failed once in a busy run and passed twice when repeated (kernel and engine
not changed by this work). Not yet: iostreams/locales, `std::filesystem`, a large C++ program, the
AArch64 JIT engine.

The host needs gawk, netpbm and Python's mako. The AROS build downloads third-party source archives
(zlib, libpng, freetype and others) by itself, without checksums.

## In the emulator

The engine has the machine as its own program, `qrx_ec64_run` (built with the engine, see
`upstream/armithlon/2.6/engine`). The 32-bit QRX OS One (`qrx68100_full_run`) does not link any of it;
its binaries are byte for byte the same as before. The loader is the engine's `full68k/qrx_ec64_boot.c`,
the devices are `full68k/qrx_ec64_board.c` (see "ARMithlon board" in
[docs/armithlon/68100ec64.md](../../../docs/armithlon/68100ec64.md)).

```sh
qrx_ec64_run [--cores N] [--ram MB] [--disk disk.img [--disk-write]] [--cmdline "econsole"]
             [--window | --stdin] [--input TEXT] [--seconds S] [--stats] [--capture fb.ppm] \
             core.elf <the modules of the disk boot above>
```

- Without `--window` the console is stdout, with `--stdin` the shell reads stdin.
- `--window` opens a Mac window: the console, and the board's framebuffer once a program turns it on.
  Typed text goes to the console.
- `--capture` writes the framebuffer at the end as a PPM.
- `boot/tests/fbtest.c` draws into the framebuffer, `boot/tests/bench.c` measures with the board's clock
  and instruction count.
- `include/qrx_instance.h` is the interface for a second instance, Classic (the 32-bit system), in
  the same machine. Classic does not use it yet.

Measured on the M1 (2026-11-12), `bench` (an integer hash, a sort, a prime sieve), the same results as
the Mac build:

| | Time | |
| --- | --- | --- |
| Native on the M1, `cc -O2` | 14 ms | |
| AROS 64 on the EC64 interpreter in the engine | 1103 ms | 82 million instructions a second, 79 times slower |
| For comparison: the 32-bit 68100, `bench68k` (docs/armithlon/performance-2026-11-03.md) | | interpreter 128, JIT about 2900 million a second |

Two `bench` at once take as long on 4 cores as on 1: a new task stays on the core that creates it
(`EXECF_CPUAffinity`), so the shell's programs share one core. Spreading them needs an SMP-safe
`Forbid()` and semaphores first (see State). A long-mode JIT is the next large step for speed.

## What is in the patch

- `configure.in`: the `qrx*` target, the integrated assembler (there is no GNU assembler for this CPU), and
  an `-elf-clang` kernel compiler wrapper (`scripts/elf-clang.in`).
- `arch/m68k64-all`: CPU headers (LP64, big endian, library base in A1 for stubs, vectors are pointers),
  exception context, atomics, soft-float `fenv.h`, exec stubs, `StackSwap`, `NewStackSwap`, task
  context setup, setjmp/longjmp, vfork.
- `arch/m68k64-native`: the kernel for the reference machine. One exception entry for all 256 vectors
  builds a `struct ExceptionContext` on the supervisor stack. The timer (level 5) drives the VBlank
  quantum, `TRAP #0` is the kernel call (`KrnCli`, `KrnSti`, `KrnIsSuper` and the scheduler). Per-core
  data is reached through A8, which the compiler never allocates and user code may read.
- Generic headers: the m68k64 case in `aros/cpu.h`, `genmodule.h`, `asmcall.h`, `libcall.h`,
  `exec/interrupts.h`, `fenv.h`, `fpmath.h` (`long double` is `double`), `dos/elf.h`, `printertag.h`,
  `exec_util.h`.
- `collect-aros`: the `elf64m68k` format, and weak `__aros_libreq_*` symbols, since lld does not accept
  the same absolute symbol twice.
- `rom/kernel/mmakefile.src`: a rule for `kernel-print-includes`, which the snapshot announces but lacks.
- SMP for the 68100EC64 (`kernel_smp.c`): spinlocks with CAS, CPU masks, starting the other cores
  (a core that takes its first signal with A8 still 0 enters `cpu_SecondaryStart`), IPIs on level 6,
  `core_DoCallIPI`, the x86 scheduler with this port's affinity test.
- Faults: the kernel's exception handlers first, then the task's `tc_TrapCode` or exec's, which turns the
  fault into an alert for the task; in supervisor state a register dump and a stop.
- Reboot and power off: a reset callback at the end of exec's chain ends the run with `$100` plus the
  `SD_ACTION`, the boot loader starts the system again for a reboot.
- `RemTask(NULL)` on SMP leaves the TaskRunning list before the housekeeper frees the task
  (`EXEC_REMTASK_NEEDSSWITCH`, as on x86). Before, the freed task stayed linked there and tasks of the
  ready list got lost.
- `KrnMayGetChar` (TRAP #4), the 64-bit relocation in dos.library's ELF loader, setjmp/longjmp for
  dos.library (`linklibs-romhack`).
- The C library (deadwood's `m`, `stdlib` and `crt` libraries) with the m68k64 setjmp, longjmp,
  vfork and fenv; library entry points are jumps (`AROS_GM_STACKALIAS`), since an ELF alias to a
  symbol of another object stays undefined with the integrated assembler.
- `qrxdisk.device` (`arch/m68k64-native/qrx/qrxdisk`), a disk in RAM for the reference machine.
- Generic fixes: `InitResident` reads the AutoInit size as IPTR, `Tag` is an IPTR on big-endian
  64-bit, `taskres_Exit` only restores what it patched, `THIS_PROGRAM_HANDLES_SYMBOLSET` is weak for lld.
- Generic fixes found on the way to the shell, all in this AROS snapshot:
  - `ObtainSystemLock()` and `ObtainLock()` in `exec_locks.c` tested the flags with `&&` instead of `&`, so
    every lock with a flag took both `Disable()` and `Forbid()` and gave back only one: after the boot
    the boot task was left with `TDNestCnt` 15 and `IDNestCnt` 4, and higher priority tasks did not
    preempt it. This also affects x86 SMP.
  - `RunCommand()` only ran segments that `LoadSeg()` registered as ELF, so the shell's built-in
    commands (made in memory) always failed with -1. Unregistered segments now count as native code,
    68k hunk segments are still refused.
  - `ECON:` did not know the name `*`, the current console, so the shell could not open its error stream.
  - econsole and shellcommands link `stdc.static`, as the other ROM modules do.
  - New boot argument `econsole-startup` (dosboot, dos.library's boot): the emergency console skipped
    the Startup-Sequence always; there is no `CON:` without intuition.
- `battclock.resource` for the board (`arch/m68k64-native/qrx/battclock`): the host's UTC time.
  - `vfwprintf.c` passed a `wchar_t` callback where an `int` one is declared; clang 22 makes that an
    error.
  - The FAT handler does not convert all its little-endian fields (it writes cluster numbers and
    sizes unswapped), so it does not work on a big-endian CPU. Not fixed: the disk uses FFS.
  - exec's semaphores on SMP: ObtainSemaphore, AttemptSemaphore, ReleaseSemaphore, Procure, Vacate and
    ObtainSemaphoreList guarded their wait queues with Forbid() only, which keeps only the calling
    core from switching tasks ("TODO: SMP-aware versions of this code likely need to use spinlocks").
    With two cores two tasks changed one queue at once; Firefox's threads then crashed in
    ReleaseSemaphore on a waiter that was garbage. One spinlock (ExecSemaphoreLock) over all
    semaphore structures, taken inside Forbid() and dropped before Wait(). And a waiter now waits
    until ReleaseSemaphore has really handed the semaphore over (it clears the request's mln_Pred):
    SIGF_SINGLE also comes from pthread (a new thread's start, condition variables), and a task woken
    by one of those returned with its request still in the queue, whose stack frame then held
    "/SYS/Home/..." when the next release signalled it. Such signals are given back afterwards.
    graphics.library's fake framebuffer (the software pointer) had its own copy of the semaphore
    code ("SPECIAL_LOCKING", Forbid() only); on SMP it uses exec's semaphores now.
  - Thread stacks of at least 1 MB on m68k64: `pthread_attr_init` (a thread inherits its creator's
    stack, a thread made by a small-stacked task got AROS's 64 KB) and `pthread_attr_setstack`, which
    `pthread_attr_setstacksize` calls (Gecko gives its threads 256 KB, sized for x86-64; m68k64's frames
    are larger). A precaution: the Firefox crashes first suspected of a stack overflow (in IndexedDB's
    `DoDatabaseWork`) came from the compiler, frames over 32 KB (`tools/armithlon/ec64-llvm/README.md`).

## timer.device: 1 ms (2026-11-29)

Core 0's timer ticks every millisecond (`M68K64_TIMER0_US`, `arch/m68k64-native/kernel/intr.c`); the other cores
stay at 20 ms. Each tick runs the `IRQ_TIMER` handlers; the VBlank work (`INTB_VERTB`: exec's quantum, graphics'
`WaitTOF`, gameport) still comes every 20th tick, at 50 Hz. timer.device has its own platform part for this machine
(`arch/m68k64-native/timer`): its time is the board's microsecond clock (`$300`), computed whenever it is read (so
exact between ticks, and the same from every core), the EClock runs at 1 MHz, and its `IRQ_TIMER` handler returns the
due `UNIT_MICROHZ`/`ECLOCK`/`WAITUNTIL` requests on every tick. Before, every wait took at least one VBlank.

Measured (`tools/vlc/tests/smp-timing.c`, 2 cores, x86-64 JIT engine): a 5 ms timed condition wait took 19.9 ms
and now 6.0 ms, `nanosleep(2 ms)` 20 ms and now 3 ms (the rest is the tick); the same with `QRX_EC64_SMP_SPREAD=1`.
Host CPU of an idle guest over 30 s: 1.78 s before, 1.86 s after. `boot/run-tests.sh` passes (9 tests, 1 to 8 cores).

`aros/posixc/unistd.h`: the POSIX, XSI and GNU declarations follow the feature macros
(`_POSIX_C_SOURCE`, `_XOPEN_SOURCE`, `_GNU_SOURCE`, `_BSD_SOURCE`, `_DEFAULT_SOURCE`) also under a strict `-std=c11/c17`
(`__STRICT_ANSI__`), which hid `sysconf`, `getcwd` and the rest whatever the program asked for.

## pthread: TLS destructors without the key lock (2026-11-30)

`StarterFunc` (`compiler/pthread/pthread_create.c`) ran a thread's TLS destructors while it held `tls_sem` shared.
A destructor that creates a key (`pthread_key_create` takes `tls_sem` exclusively) then waited for itself, and every
other thread waited at its next `pthread_key_create`. Rust's std does exactly that on m68k64-unknown-aros (no native
TLS): `thread_local::os::destroy_value` calls `guard::enable()`, which creates its `CLEANUP` key the first time. So
the first thread that had used a Rust thread-local never ended (found with ARES AV, `tools/aresav`, whose
scanner threads run libclamav's Rust part). Now `tls_sem` is taken only to read a key's destructor and value, the
destructor runs without it.

`libpthread.a` is a static library linked into the programs: `build-pthread.sh` rebuilds just it from the AROS
archive and this patch, into an existing AROS 64 tree (`build-pthread.sh <AROS archive> <llvm bin> <native-m68k64>`,
a few seconds; it keeps the old one as `libpthread.a.orig` and leaves the marker `lib/libpthread.qrx`, a hash of the
patch's pthread part: an SDK with that hash is left alone). The exported
symbols are the same as before. Programs relinked with it have the fix; the kernel and the kickstart are unchanged.

## pthread: statically initialised mutexes on SMP (2026-12-01)

Found with PawCAD (`tools/freecad`): its GUI hung at start in about 4 of 5 runs on 2 cores, both cores in
`KrnSpinLock` on `ExecSemaphoreLock` and nothing else running. A RAM dump at the end (`QRX_EC64_DUMP`) and AROS' task
lists showed why: the main task was in `pthread_cond_timedwait` → `pthread_mutex_unlock` → `ReleaseSemaphore`, which
raised `AN_SemCorrupt`; the alert (`Alert` → `UserAlert` → `AllocMem` → `TaggedOpenLibrary` → lddemon's
`ObtainSemaphore`) then waited for the spinlock `ReleaseSemaphore` itself held, and the other core waited for it too.

The corrupt semaphore came from the lazy initialisation of statically initialised objects
(`PTHREAD_MUTEX_INITIALIZER`, a C++ `std::mutex`, here the one in Qt's `QSemaphore` for parallel raster blending):
`pthread_mutex_lock`/`unlock`/`trylock`, `pthread_cond_timedwait`/`broadcast` and the rwlock functions called
`InitSemaphore` whenever `SemaphoreIsInvalid` said so, unlocked. Two threads that used such a mutex for the first time
together both initialised it; the second wiped out the first one's ownership. Now `_pthread_mutex_lazyinit`,
`_pthread_cond_lazyinit` and `_pthread_rwlock_lazyinit` (`pthread.c`) check again under a lock and make the semaphore
valid (`ln_Type = NT_SIGNALSEM`) only after all its fields are written. `build-pthread.sh` puts the library into
the SDK; programs need only a relink.

Found independently by the PawOffice session (0fd8311: the alert 0x81000008 in document conversions on two cores);
its patch sections and these were both in the patch after a merge, which then no longer applied. Only this
version is kept (it also covers rwlocks and makes the semaphore valid last).
`build-pthread.sh` names the pthread part of this patch in `lib/libpthread.qrx` (a hash) and rebuilds only when that
differs, so a later pthread fix reaches SDKs that have an older one (ARES AV, `tools/aresav/build-deps.sh`).

Done (2026-12-01): `ReleaseSemaphore` raised its alerts while it held `ExecSemaphoreLock`, so any
`AN_SemCorrupt` stopped the whole machine instead of showing a requester. It now notes the alert and raises it after
`SEMAPHORE_UNLOCK()`/`LOCAL_PERMIT()` (`rom/exec/releasesemaphore.c`; the other users of the lock raise theirs
outside it already). Kernel (core.elf) rebuilt and booted with two cores.

## SMP: per-core data in one instruction, IPI senders that do not wait for each other (2026-11-30)

Found with PawCast (`tools/obs`): with 2 cores and the tasks spread (`QRX_EC64_SMP_SPREAD`, the default), a
recording stopped after 30 to 40 s in about 4 of 5 runs, both cores at 100 % in the kernel (`KrnSpinLock`, `Signal`,
`m68k64_KickLowerCores`), or exec stopped with "ObtainSemaphore/ReleaseSemaphore called in supervisor mode!!!" for a
pthread thread. Three causes:

- **Per-core data through a stale copy of A8** (`arch/m68k64-native/kernel/tls.h`). `TLS_PTR_GET()` copies A8, the
  core's TLS pointer, into a register; the field is read or changed by the next instruction. A task that is not in
  `Forbid()`/`Disable()` can be preempted in between and go on on the other core, with the old core's pointer. It then
  read that core's `ThisTask` (`FindTask(NULL)` gave the other core's task), its `SuperDepth` (`KrnIsSuper()` said
  supervisor while that core was in an interrupt: the semaphore message), its `CPUNumber`; and worst, `Forbid()` and
  `Disable()` (`TDNESTCOUNT_INC`, `IDNESTCOUNT_INC`, `LOCAL_FORBID()`/`LOCAL_DISABLE()`) counted up the *other* core's
  level, so that core stayed forbidden or disabled and this one not. Now `TLS_GET`/`TLS_SET` and the counters and
  flags (`TLS_INC_B`, `TLS_DEC_B`, `TLS_OR_L`, `TLS_AND_L`) are each one instruction that addresses A8 itself (the B
  prefix `$A001` makes the source register A8, R `$A004` the destination's), so they act on the core they run on.
  `exec_platform.h`, `exec_local.h`, `issuper.c`, the spinlock counters and `m68k64_KickLowerCores` use them; kernel code
  with the interrupts off may still take `TLS_PTR_GET()`.
- **IPI senders waiting for each other** (`core_DoCallIPI`, `kernel_smp.c`). A sender waits for a free one of the 32
  hook slots, a synchronous one also until the others have run its hook. Two cores that do this with their interrupts
  off (`Signal()` inside `Disable()` or from an interrupt) each waited for the other. A waiting sender now runs the hooks
  that are waiting for its own core.
- timer.device's request lists without a lock on SMP (b0673aa, `tb_ListLock` from execlock.resource).

Measured, PawCast recording 3 minutes with the host's H.264 encoder, 2 cores, tasks spread, x86-64 JIT engine:
before, 4 of 5 runs hung (AROS from `prebuilt-toolchains`, 4fab819); with the timer lock and the IPI change 2 of 3
ran through, the third stopped at the start with the semaphore message; with all three changes 4 of 4 ran through
(3598 to 3602 frames, 2.2 to 2.3 % frames repeated for rendering lag, against 8 to 33 % before). `boot/run-tests.sh`
passes (9 tests, 1 to 8 cores). The AROS archive in `prebuilt-toolchains` has the fixes from f5fa148 on.

## More than 2 GB of RAM (2026-12-02)

The kernel put all RAM into one TLSF region. `krnCreateTLSFMemHeader()` gives a region `MEMF_31BIT` only
when all of it lies below 2 GB, and dos.library asks for `MEMF_31BIT` memory for every process
(`CreateNewProc()`) and the ELF loader for every segment. From 2049 MB on there was no such memory at all:
the first `CreateNewProc()` failed, the low-memory handlers ran, and the boot stood still ("Boot Mount"
spinning on `MemListSpinLock`, see below). `kernel_startup.c` now makes RAM above 2 GB a second region,
"High Memory" (`MEMF_FAST | MEMF_PUBLIC | MEMF_LOCAL`, priority -10), as AROS' other 64-bit ports do; the
first region below 2 GB keeps `MEMF_31BIT`, `MEMF_CHIP` and `MEMF_KICK`. Allocations without
`MEMF_31BIT` use high memory once the low region is full, so code that keeps pointers in 32 bits stays
below 2 GB unless it asks for more than that.

Checked (qrxboot, two cores, the system on hostfs, `QRX_MEM_MB`): 2049, 4096 and 8192 MB boot;
with 8192 MB `AvailMem()` reports 8189 MB (2045 MB of it `MEMF_31BIT`), `malloc()` returns 24 blocks of
256 MB up to 0x1A0002220, every page keeps its pattern, and a file written from and read back into a
buffer at 6.4 GB through the host file system is the same. ThunderRaven starts with 8192 MB as with 2048.
The board needs no MMU for this: addresses are 64 bits wide and RAM is mapped flat.

Running out of memory froze the machine (fixed the same day, with 2 GB as with 8 GB): when an allocation
failed, lddemon's low-memory handler expunged libraries with no openers (`LDFlush` -> `RemLibrary`).
genmodule gives a library without an expunge (`noexpunge`, e.g. expansion.library, dos.library) the
stand-in `<module>_null` for its ExpungeLib and ExtFuncLib vectors, and declared it `int`. On m68k64
only a 64-bit result goes to A0 as well as D0, and `RemLibrary()` takes the seglist (a BPTR) from A0:
it got the vector's own address, `UnLoadSeg()` freed the module's code, and the bus fault's alert then
waited for `MemListSpinLock`, which the task held. `tools/genmodule/writestart.c` now declares the
stand-in `IPTR`. Every module's `*_start.c` is generated again: in an existing build tree, delete
`bin/native-m68k64/gen/**/*_start.c` before building. Checked: a program that allocates 256 MB blocks
until `malloc()` returns NULL gets 7 of them with 2 GB and 29 with 8 GB and ends normally.

`qrxboot` with `QRXBOOT_LIVE_STACK=1` now also prints each core's D0-D7 and A0-A7 with each sample (the
spinlock a core waits on is in A0 in `Kernel_52_KrnSpinLock`).

## ADF and HDF images: QRXMount (2026-12-02)

QRX OS One 64 mounts Amiga disk images as drives, from the shell and from QRXDesktop:

```
QRXMount SYS:Images/Workbench.adf          ; DF8: (or the next free DF unit), the disk's volume
QRXMount Work:Games.hdf                    ; every partition of a Rigid Disk Block (DH0:, Work: ...)
QRXMount Work:Plain.hdf NAME DH5 READONLY  ; a single-partition HDF, read-only
QRXMount SYS:Images/Workbench.adf EJECT    ; the image's volumes go away, the file is closed
QRXMount Work:Games.hdf LIST               ; its partitions and file systems, nothing mounted
QRXMount Work:New.hdf FS SFS FORMAT Data   ; a blank image (an empty file of any size, or a new
                                           ; ADF of 901120 bytes) with OFS, FFS, SFS or PFS3, formatted
```

| File system | Handler | Tested in the guest (4 cores, 4096 MB) |
| --- | --- | --- |
| OFS/FFS (DOS\0-DOS\7) | afs-handler | ADF, RDB HDF with two partitions, plain HDF (xdftool/rdbtool images); read, write (found in the image by xdftool), EJECT, mounted again; a blank ADF formatted |
| SFS (SFS\0, SFS\2) | sfs-handler | blank 64 MB HDF formatted, files and a drawer written, EJECT, mounted again, all there |
| PFS3 (PFS\1-3, PDS\3) | pfs3-handler | blank 64 MB HDF formatted, files and a drawer written, EJECT, mounted again (also after a reboot), all there |
| any, above 2 and 4 GB | | sparse 6 GB RDB HDF, an FFS partition from 4.4 GB: read, written, found by xdftool |

- `aros-5b5fd4c-qrx-fdsk-qrximage.patch` (fdsk.device):
  - a unit opens the file the global variable `QRXImage/Unit<n>` names, otherwise `FDSK:Unit<n>`;
  - the 64-bit commands (TD_READ64/WRITE64/SEEK64/FORMAT64 and the NSCMD_TD_ forms, listed in
    NSCMD_DEVICEQUERY, which the handlers use); seeks beyond 2 GB as an ACTION_SEEK packet (its
    arguments are 64 bits wide on AROS 64, qrxhostfs takes them; Seek() has a LONG), the file's size
    measured the same way (fib_Size is a LONG);
  - TD_ADDCHANGEINT/TD_REMCHANGEINT keep their own nodes: the request itself was linked into the
    change list and replied at the same time, and TD_REMCHANGEINT through the unit's port relinked
    it, so the next disk change followed broken pointers;
  - reads, writes and TD_GETGEOMETRY after an eject report TDERR_DiskChanged.
- `aros-5b5fd4c-qrx-sfs-nodisk.patch`: SFS read the disk at the end of an Inhibit even when it had
  been taken away meanwhile, and then asked to reinsert it.
- `aros-5b5fd4c-qrx-pfs3-64bit.patch` (pfs3aio, which did not build): clang 22 (QUAD from
  exec/types.h, BPTR/IORequest/RAWARG casts), ExecBase from the handler's entry instead of address 4
  (and the entry now runs EntryPoint instead of returning its address), stdc.static for the C
  functions, `union objectinfo`'s volume/file test on IPTR fields (a ULONG over a pointer read its
  upper half, 0, on a big-endian 64-bit CPU: every file looked like the volume), the disk change
  interrupt as AROS_INTH1 (its SysBase argument was the interrupt mask), and FORMAT makes a classic
  PFS\3 disk instead of the experimental large-file PFS\2 (with a requester).
- `qrxmount/qrxmount.c` picks a free unit, sets the variable, reads the geometry (ADF 901120 /
  1802240 bytes: 80 cylinders, 2 heads, 11/22 sectors; RDB: RDSK in blocks 0-15, the PART chain and
  each partition's DosEnvec and name; else one partition over the whole file) and the file system,
  writes a mountlist to T:, runs `Mount` and waits until the volume is there. EJECT sends ACTION_FLUSH,
  inhibits, ejects (fdsk closes the file) and uninhibits: the device stays with "No disk present",
  and its unit is not given to another image until the next boot (its variable is "-").
- System64 gets Devs/fdsk.device, L/afs-handler, L/sfs-handler, L/pfs3-handler and C/QRXMount
  (build-qrxos64.sh, with QRX_CC64); the Startup-Sequence assigns ENV: to RAM:Env (SYS:T/Env without
  RAM:) and deletes the QRXImage variables of the last boot.
- QRXDesktop (build-desktop.py): opening an .adf or .hdf mounts it (its volumes appear on the
  desktop), Eject on the image takes them away again.
- Open: C:Info shows a PFS3 volume's name without its first letter (the Volumes list is right).

## RAM: (2026-12-02)

ram-handler is in the kickstart (build-qrxos64.sh's module list): it makes the DOS device RAM: itself,
the volume "RAM Disk" appears on first use, and the Startup-Sequence puts ENV: there as on AmigaOS.
It never started before: clang 22 turns the loop in its StrSize() into a strlen() call, which came
from an auto-opened stdlib.library that is not there when the handler starts, so its startup packet
was never answered and the first use of RAM: (or a Mount of it) waited for ever.
`aros-5b5fd4c-qrx-ram-handler.patch` builds it with -fno-builtin. Programs that write to RAM: (StoneBench's
report under QRXOS3, installers, ENV:) now find it.

`aros-5b5fd4c-qrx-zune-scrollgroup.patch`: when Zune's Scrollgroup is built as an external class
(`Classes/Zune/Scrollgroup.mui`), genmodule makes its dispatcher from the method list in
`scrollgroup.conf`, which lacked OM_GET. `Scrollgroup__OM_GET` was never called, so
`MUIA_Scrollgroup_Contents`, `_HorizBar` and `_VertBar` read as 0 (RapaGUI programs such as Vault
then called methods on NULL). Built into muimaster, the hand-written dispatcher had it all along.

`aros-5b5fd4c-qrx-zune-list-format.patch` (Zune's List.mui): MUI 4/5 read `MUIA_List_Format` with
the template `COL=C/K/N,DELTA=D/K/N,PREPARSE=P/K,WEIGHT=W/K/N,MINWIDTH=MIW/K,MAXWIDTH=MAW/K,BAR/S,
ISOBJECT/S,H=HIDDEN/S,SORTABLE/S,ORDER/K,ELIDE=E/K`. Zune knew only the older keywords, and then
ReadArgs failed and every column was shown with no format at all (RapaGUI's Vault showed its
hidden ID column). Zune also read COL= and never used it. With the patch:
- Zune reads the whole template.
- COL selects the string (and preparse) a column shows.
- HIDDEN columns take no room and are not drawn.
- MINWIDTH/MAXWIDTH take "<n>px".
- A click on the title of a SORTABLE column sets `MUIA_List_SortColumn` (V21, 0x8042cafb) and
  sorts the list by that column. Another click on the same title reverses the order.
  `ORDER=DESC` starts descending.
- `MUIM_List_Compare` gets the sort column in `sort_type1`.
- Without a compare hook of the program's, Zune compares the texts the column shows
  (`MUIM_List_Display`, escape sequences left out).
- A `MUIA_List_SortColumn` the program sets is also used by `MUIM_List_Sort`.
- The title of the column the list is sorted by shows a small triangle beside the text: up for
  ascending, down for descending. A SORTABLE title is 9 pixels wider for it. After a click the
  title is drawn again (a sort alone redraws only the entries).
- ISOBJECT: the display hook returns an object (an Image, a Bitmap, ...) instead of a string.
  Zune turns it into an image with `MUIM_List_CreateImage` (once per object; the images are
  removed when the list is disposed) and draws it with the `\33O[...]` escape.
- ELIDE=LEFT, CENTER (CENTRE, MIDDLE) or RIGHT: a text wider than its column, or than the list,
  is cut and "..." put in at the start, in the middle or at the end. Only for plain texts:
  a text with escape sequences is drawn as it is.
- The strings/preparses arrays have room for 64 columns.

Test: `mos-tests/mui` shows a list with the format `H,SORTABLE BAR,E=RIGHT` and a title. The
test clicks the title twice: first ascending, then descending. The screenshot shows the up
triangle after the first click.

## State (2026-11-11)

- Boots on the reference machine: kernel, exec with multitasking, task.resource, utility.library,
  timer.device (VBlank based, 50 Hz; 1 ms since 2026-11-29, see above), expansion.library, bootloader.resource, dos.library, dosboot, the
  emergency console and the AROS shell with its 28 built-in commands, and from an FFS disk with
  `SYS:`, `C:` and `LIBS:` on it. C programs built with the m68k64 clang run with the C library from
  disk. `boot/run-tests.sh` passes all 8 tests: the selftest on 1, 2, 4 and 8 cores (also 40 of 40
  repeated runs), reboot, the fault alert, the shell (also on 1 and 8 cores), and the disk boot with
  the C program.
- SMP: tasks are bound to the core that creates them (`EXECF_CPUAffinity`, as on x86 AROS); `Signal()`
  to a task on another core runs there through `core_DoCallIPI`. Tasks without affinity, such as the
  shell, run on any core.
- Not SMP-safe in this AROS itself: exec's semaphores and everything else that relies on `Forbid()`
  only keep out tasks on the same core. A test with roaming tasks and a shared semaphore hung in 9 of
  10 runs, which is why the tests bind their tasks. Making `Forbid()` and the semaphores SMP-safe is
  AROS work for later.
- No FPU context: the 68100EC64 has no FPU, floating point is soft float and keeps no state (`fenv` has
  no flags and one rounding mode). There is nothing to save until the core gets an FPU.
- The C: commands of `workbench/c` build (107 files) and the common ones are tested from the shell:
  Dir, List, Type, Info, Avail, Version, Assign, MakeDir, Copy, Rename, Delete, Wait, Date, Which,
  SetClock, Shutdown.
- Missing: `CON:` (console.device and intuition), time zones (the clock is UTC), graphics, intuition and the
  drivers for them (the reference machine has no display); C++ is untested;
  the rest of the workbench libraries (libpng and zlib do not build yet); D8-D15 and A9-A15 are not saved
  in the task context, since the compiler does not use them yet; the idle task spins in user state; the
  spinlock fail hook (task spinning) is not used.
- Found on the way, fixed in the patch: big-endian 64-bit bugs in AROS that little-endian x86_64 hides
  (the AutoInit table size read as ULONG, a 32-bit `Tag` at the start of IPTR tag arrays), and
  task.resource putting back vectors it never patched. afs.handler copied path components and new
  names into 32- and 34-byte stack buffers without a length check: Firefox's profile has longer
  names, which ran over the handler's stack and left eight characters of a hex file name as the key
  of a lock (a bus fault in examine). Longer names are now ERROR_OBJECT_NOT_FOUND on lookup and
  ERROR_INVALID_COMPONENT_NAME on create; the Fast File System keeps at most 30 characters.

`aros-5b5fd4c-qrx-intuition-decor-switch.patch` (Intuition and `C:Decoration`): one look for all
windows, switched while they are open. Stock AROS binds the decorator to a screen in `OpenScreen()`,
so `ChangeDecoration()` only reached screens opened later. Now it rebinds every screen that follows
the global decorator and its windows at once (exit, new objects, init, system gadgets laid out
again, frames redrawn), keeping their border sizes so no layer changes; `DECORATION_DEFAULT` goes
back to the built-in decorator. `DecorSwitchSem` keeps `OpenWindow()`/`OpenScreen()` from binding
a window in the middle of a switch. `C:Decoration BUILTIN` returns to bare Intuition, the running
Decoration keeps its first decorator (the classes later themes reuse), and `WindowTitleColors`
gives plain titles in the theme's colours (active, inactive); `GadgetsLeft = Yes` puts close,
depth and zoom all on the left (the Mac look). The themes QRX, WIN and MAC
(`../themes/make-themes.py`, drawn there, with the built-in decorator's border sizes) and AMI
(bare Intuition) follow QRXDesktop's look (`qrx_decor_apply()` in `../desktop/qrx_shell.c`).

`aros-5b5fd4c-qrx-foreign-programs.patch` (dos.library's `LoadSeg()`): programs of other systems
start like native ones, by typing their name in a shell (also through `Path`, `Run` and scripts)
or by double-clicking their icon. `LoadSeg()` looks at the first 20 bytes of the file and, for
a program it knows, gives the segments of its runner instead:
- a 32-bit big-endian PowerPC ELF of type ET_REL (MorphOS) → `C:QRXMorphOS`
- a 32-bit big-endian PowerPC ELF of type ET_EXEC (AmigaOS 4) → `C:QRXOS4` (ET_DYN files are
  AmigaOS 4 shared objects, which QRXOS4 loads itself)
- on m68k64, a 68k HUNK executable (this CPU's AROS cannot run its code) → `C:QRXOS3`

The runner is only used when it is installed; otherwise `LoadSeg()` goes on as before. The
runner finds the program itself: the shell sets PROGDIR: to the program's drawer and the command
name to what was typed (`GetProgramDir()`, `GetProgramName()`); the Workbench passes the
program's drawer and name in the WBStartup message. All arguments are the program's. If the
runner's own name is its command name (`QRXMorphOS prog`), it works as before. QRXMorphOS and
QRXOS4 (`qrx-os4.c`) do this. A MorphOS or AmigaOS 4 library that a native program opens from
LIBS: also loads as the runner; ramlib finds no library in it, and OpenLibrary() returns 0 (tested
with an OS4 library). On a host directory (`--hostfs`, HOST: or QRXSYS:) every file has `rwed`, with or without the
Unix x bit (qrx_ec64_hostfs.c maps only r and w), so a copied program runs without `chmod +x`
(checked: a native program and a MorphOS program with mode 0644, started from HOST:). Test:
`tools/qrxppc/test_mos_guest.sh` (MorphOS programs started by name and from the Workbench, with
`WBOpen` from `build64.sh` and a tool icon). The Workbench starts a program without its own icon
as a CLI program (as on AmigaOS); real programs bring their icons.
