# Prebuilt toolchains and sources for QRX OS One

This branch (`prebuilt-toolchains`) holds built compilers and the source archives they need, so that a
new machine does not have to build them again. It has no history in common with the working branches;
fetch it on its own:

```sh
git fetch origin prebuilt-toolchains
git worktree add ../qrx-prebuilt origin/prebuilt-toolchains   # or: git archive / git show
cd ../qrx-prebuilt && ./unpack.sh /opt/qrx-os-one             # joins, checks SHA-256, unpacks
```

Files are split into parts below GitHub's 100 MB limit (`split -b 90M`); `unpack.sh` joins them and
checks every archive against `SHA256SUMS` before it unpacks anything. Built on x86-64 Ubuntu 24.04
(2026-11-24). LLVM and the C++ runtime rebuilt after the m68k64 frame-lowering fix (callee-saved slots in realigned frames), with `libqrxaroscompat.a`.

| Archive | What | Unpacks to (in the target dir) |
| --- | --- | --- |
| `m68k-aros-gcc-10.5.0-linux-x86_64.tar.xz` | Deadwood AROS m68k cross toolchain, GCC 10.5.0 (32-bit QRX OS One, `.build/qrx-sdk/bin/aros-gcc`) | `toolchain-core-m68k/` (was `deadwood-aros-build/toolchain-core-m68k`) |
| `m68k64-llvm-22.1.2-cxxrt-linux-x86_64.tar.xz` | LLVM 22.1.2 with the m68k64 backend (clang, lld, llc, llvm-mc, binutils tools), compiler-rt headers, and the C++ runtime for m68k64-unknown-aros (libc++, libc++abi, libunwind) | `ec64-llvm-22.1.2/` (was `ec64llvm/build`) |
| `rust-1.100.0-m68k64-linux-x86_64.tar.xz` | rustc 1.100.0 (stage 1) against this LLVM, with the host std, cargo, and the library sources for `-Zbuild-std`: `library/` with the AROS std patch and `libc-aros` (`lib/rustlib/src/rust`) | `rust-1.100.0-m68k64/` (was `rust/rustc-1.100.0-src/build/host/stage1`) |
| `aros64-5b5fd4c-qrx-m68k64.tar.xz` | AROS 5b5fd4c with the qrx-m68k64 and STACKED patches: the 64-bit system tree with its SDK (`AROS/Development`), kernel and kickstart modules (`gen/rom`), host tools (collect-aros, elf2hunk) | `native-m68k64/`, `linux-x86_64/tools` (was `aros64/build-qrx/bin`) |
| `qrxos64-desktop-5b5fd4c-m68k64.tar.xz` | QRX OS One 64 ready to boot: `System64` (`build-qrxos64.sh`) with QRXDesktop, its wallpapers and design icons, Zune, QRXMorphOS and the Mac tools, the App Store, EC64Input, OpenWB, QRXInfo, QRXHostSocket; `kickstart/` (core.elf, modules, modules.txt); `run.sh QRX_EC64_RUN [options]` | `qrxos64/` |

| Source | Checked against |
| --- | --- |
| `llvm-project-22.1.2.src.tar.xz` | `tools/armithlon/ec64-llvm/SHA256SUMS` |
| `rustc-1.100.0-src.tar.xz` | the Rust channel manifest of 2026-11-12 (`tools/armithlon/rust/build-rustc.sh`) |
| `aros-portssources.tar` | the third-party archives of the AROS build with their own `portssources.SHA256SUMS` |

How they were made: `tools/armithlon/ec64-llvm/build.sh`, `build-builtins.sh`, `build-runtimes.sh`,
`tools/armithlon/aros-qrx/build-linux.sh`, and the Deadwood toolchain build. The compilers come with the
patches of the working branch (`tools/armithlon/ec64-llvm/*.patch`, `tools/armithlon/aros-qrx/*.patch`)
at commit of 2026-11-24 applied.

Paths: the clang wrapper scripts of the AROS 64 build (`/opt/qrx-os-one/cc64`, `aros64/tc/bin/clang`)
point at absolute paths; after unpacking elsewhere, call `ec64-llvm-22.1.2/bin/clang --target=m68k64-unknown-aros
--sysroot <native-m68k64/AROS/Development>` directly.

Rust: build for QRX OS One 64 with the target spec of the working branch (`tools/armithlon/rust/m68k64-unknown-aros.json`):

```sh
RUSTC=$DIR/rust-1.100.0-m68k64/bin/rustc RUSTC_BOOTSTRAP=1 PATH=$DIR/linux-x86_64/tools:$PATH \
  $DIR/rust-1.100.0-m68k64/bin/cargo build --release -Zjson-target-spec -Zbuild-std=std,panic_unwind \
  -Zunstable-options --target m68k64-unknown-aros.json
```

The spec names the linker `/opt/qrx-os-one/aros64/tc/bin/clang`, the sysroot and `-L /opt/qrx-os-one/ec64llvm/build/lib`
(libunwind, libqrxaroscompat) by absolute path; elsewhere, adjust those three entries in a copy of the spec.

Update (2026-11-24, evening): `aros64-5b5fd4c-qrx-m68k64` rebuilt with the fixed m68k64 LLVM (every object
compiled again) and with `L/qrxpipe-handler` (PIPE: for pipe() and std::process). `libqrxaroscompat.a` in the LLVM
archive predates the sockets, processes, pipes and host entropy of the working branch: run
`tools/armithlon/rust/compat/build-compat.sh <ec64-llvm-22.1.2> <native-m68k64/AROS/Development>` after unpacking
(a few seconds).

Update (2026-11-29): `m68k64-llvm-22.1.2-cxxrt` and `aros64-5b5fd4c-qrx-m68k64` rebuilt from `claude/qrx-22.5.11`
(commit 7c550f9 and before). The LLVM knows the 68100EC64's FPU (`-mhard-float`, 031f334), comes with the
C++ runtime (`build-runtimes.sh`) and with `libqrxaroscompat.a` of that branch (all its files, with the empty
weak `qrx_static_symbols` table, so programs without their own table link). AROS 64 (`build-linux.sh` with
`QRX_BUILD_PTHREAD=1`, compiled with this LLVM) saves the FPU with each task (4507ebe), has the m68k64 atomics
with CAS (69cdfb1: SMP with `QRX_EC64_SMP_SPREAD=1` works) and wakes an idle core for a ready task (e5f42b4).
Checked after `unpack.sh`: a C program with `-mhard-float` and four threads (FPU context, also spread over two
cores) and a C++ program with `std::thread` run in the EC64 guest (x86-64 JIT engine of that branch); VLC
3.0.24 (`tools/vlc`) builds and plays with them. The Rust archive is unchanged (rustc has its LLVM built in;
its std is soft float, which links with hard-float code: the ABI is the same).
Link with `<dir>/linux-x86_64/tools` in `PATH` (collect-aros); collect-aros still looks for the linker at
`/opt/qrx-os-one/aros64/tc/bin/ld.lld`: link `/opt/qrx-os-one/aros64/tc/bin` to `<dir>/ec64-llvm-22.1.2/bin`.
Update (2026-11-29, later): `aros64-5b5fd4c-qrx-m68k64` again, from `claude/qrx-22.5.11` d19fda1: timer.device to the
millisecond (core 0 ticks every 1 ms, time from the board's microsecond clock; before, every wait took at least
20 ms) and `aros/posixc/unistd.h` honouring the feature macros under a strict `-std`. `boot/run-tests.sh` passes.
Update (2026-11-29, afternoon): `aros64-5b5fd4c-qrx-m68k64` from `claude/qrx-22.5.11` 4264b0e: the kernel also saves
D8-D15 and A9-A15 with each task (SpiderMonkey's JIT uses them; `tools/armithlon/aros-qrx/tests/ec64-regs.c` loses
none of 900 rounds). `boot/run-tests.sh` passes; the 8-core selftest, which failed once in a run on a 4-core host,
passed 5 of 5 times again (as with the kernel before; it is known to be flaky under host load).

Update (2026-11-29, night): `aros64-5b5fd4c-qrx-m68k64` from `claude/qrx-22.5.11` 4795aa4, built from scratch
(`build-linux.sh`, pthread SDK as before) with both patches: `aros-5b5fd4c-qrx-m68k64.patch` (with the pthread
TLS and timer.device fixes of that day) and `aros-5b5fd4c-qrx-m68k64-stacked.patch`. The STACKED fields of
method messages now sit at the end of their 8-byte slot, so DoMethod() works on the big-endian 64-bit CPU:
Zune (muimaster.library, with rexxsyslib, commodities, datatypes and icon, now in the tree) and GadTools
gadgets work. New: `qrxos64-desktop-5b5fd4c-m68k64`, the whole desktop system with wallpapers (Convergence,
Horizon, Aurora from `desktop/gen-assets.py`, Inter instead of Avenir Next) and the m68k64 programs
listed above, without qrx-win32. Checked: `boot/run-tests.sh` (selftest on 1, 2, 4, 8 cores, ColdReboot, fault,
DOS boot, disk boot, C program) passes; QRXMorphOS's `test_mos_guest.sh`, `test_mos_gui.sh`, `test_mos_mui.sh`,
`test_mos_gadgets.sh`, `test_mos_screen.sh` and `test_mos_mcc.sh` pass on it; `run.sh` boots to QRXDesktop with its
wallpaper. Programs that fill BOOPSI message structures (`STACKED` fields) themselves and were built against
the earlier SDK put MethodID at the other end of the slot: build them again with the new headers.
Update (2026-11-30): `m68k64-llvm-22.1.2-cxxrt` and `aros64-5b5fd4c-qrx-m68k64` rebuilt from `claude/qrx-22.5.11` 6c8af51.
LLVM: the m68k64 fixes 10ccb6b (divides stay behind their guard) and c806671 (tail calls and small structs);
C++ runtime and `libqrxaroscompat.a` (IPv6, WireGuard, compat fixes) rebuilt with it. AROS 64 from scratch with
the current patch: SMP per-core data in one instruction and IPI senders that do not deadlock (87ebaa4), the
timer.device list lock on SMP (b0673aa), pthread TLS destructors (0f78588), STACKED for big endian and Zune
(muimaster, rexxsyslib, commodities, datatypes; c2258d4, b67a17a), commodities' InvertKeyMap fixed (6c8af51:
it wrote 8 bytes past ie_TimeStamp and stopped build-linux.sh). Checked: boot/run-tests.sh 9 of 9, the 8-core
selftest 5 of 5 more, ec64-regs.c no lost rounds, smp-timing.c 1 ms waits, a C++ program with std::thread, and
KittyPlay (MP3, H.264/AAC, MPEG-4/AC-3, VP8/Opus; 60 s H.264 beside QRXDesktop) with QRX_EC64_SMP_SPREAD=1.
Update (2026-12-01): in `aros64-5b5fd4c-qrx-m68k64` only `AROS/Development/lib/libpthread.a` is new, built with
`tools/armithlon/aros-qrx/build-pthread.sh` from `claude/qrx-22.5.11` (patch state c787bdd): static mutexes,
conditions and rwlocks (`PTHREAD_*_INITIALIZER`) are initialized once, also when several cores use them for the
first time together (`_pthread_mutex_lazyinit`, before: two semaphores, sporadic SMP hangs). Everything else in the
archive is byte for byte the 2026-11-30 tree. Programs with static mutexes (Qt, std::mutex, KittyPlay) need only a
relink. Checked: KittyPlay relinked (rev 2) plays MP3, H.264, MPEG-4/AVI and VP8/WebM on 4 cores and H.264 + VP8
5 of 5 runs on 8 cores with QRX_EC64_SMP_SPREAD=1.
Update (2026-12-02): `aros64-5b5fd4c-qrx-m68k64` and `qrxos64-desktop-5b5fd4c-m68k64` from `claude/qrx-22.5.11`
(patch state of 5bd2c53/025697c), AROS 64 built from scratch with `build-linux.sh`: **RAM above 2 GB** (cb8ca7a: a
second memory region "High Memory" above 2 GB, `MEMF_31BIT` stays below) and **no freeze when memory runs out**
(d1bbe65: genmodule's `<module>_null` returns IPTR, every module rebuilt). `libpthread.a` and the compiler-rt
builtins are byte for byte those of 2026-12-01; `L/qrxpipe-handler` and `L/qrxhostfs-handler` are taken over unchanged
from that tree (plain programs, not genmodule modules; `build-linux.sh` creates their source directories after
MetaMake's first scan, so a build from scratch reports "Nothing known about target workbench-fs-qrxpipe").
The desktop archive now has the **Zune classes** (`System64/Classes/Zune`: Balance, NList, NListview, Virtgroup,
Scrollgroup, Title... 29 classes) and `coolimages.library`, with `Assign LIBS: SYS:Classes ADD` in the
Startup-Sequence (the one `build-qrxos64.sh` writes), the kernel and every kickstart module of the new build,
`C:QRXOS3` (AmigaOS 3.x 68k programs, `docs/QRXOS3.md`) and `C:QRXMorphOS` built from that branch (with the IEEE
math libraries). Board service 19 (QRXOS3's 68k code on the host) needs the engine of that branch.
Checked with the engine of that branch (x86-64, `qrx_ec64_run`): `QRX64_RAM=4096`, 4 cores: "High memory
0x80000000 -> 0x100000000", `Avail` 4270 MB free; QRXDesktop; `QRXOS3 hello`; `QRXMorphOS mcc` (a Zune custom
class) opens its window; Velox 0.1.5 (68k, Aminet) shows a page on QRXDesktop.
