# Executor 2000 for QRX OS One 64 (classic Mac OS applications)

[Executor 2000](https://github.com/autc04/executor) (MIT; ARDI's Executor, open-sourced 2008, maintained by
Wolfgang Thaller) re-implements the classic Mac OS Toolbox and OS traps in C++, like Wine does for Windows.
It needs **no Apple ROM and no Apple system software**. 68k code runs on syn68k (here its portable
threaded-C mode), PowerPC code on PowerCore (an interpreter), the Mac's screen is drawn into an Intuition
window on QRXDesktop.

![Escape Velocity 1.0.5 (Ambrosia, 1996) on QRXDesktop in QRX OS One 64](../../docs/screenshots/macos-executor-escape-velocity-qrxdesktop.png)

Escape Velocity 1.0.5 (Ambrosia Software shareware, fat 68k/PPC) on QRXDesktop in QRX OS One 64, 4 EC64
cores, 2048 MB: its own title screen and buttons, 640x480 in 256 colours, 68k code on syn68k.

Why not the in-repo QRXPPC Mac HLE (`tools/qrxppc`, QRX68KRun/QRXAppRun)? Its Toolbox was written against
synthetic test programs; real applications stop in the first traps (calling conventions of the OS traps,
no Trap Manager, hundreds of missing InterfaceLib imports; `tools/qrxppc/qrx-mactriage.c` lists them).
The app checklist is [docs/MACOS_APPS_CHECKLIST.md](../../docs/MACOS_APPS_CHECKLIST.md).

## Build

```sh
tools/executor/build.sh            # fetch (pinned commits), patch, host tools, Boost, cross build
cp /opt/qrx-os-one/executor-work/executor/build-m68k64/executor System64/C/Executor
```

| Part | Where |
| --- | --- |
| `build.sh`, `env.sh` | clone Executor 2000 at `9b40476` (syn68k `1dd14ff`, PowerCore `e3ac568`), host build, Boost 1.88 for m68k64, cross build with the GIMP port's wrappers (`tools/gimp/cross`) |
| `patches/executor-aros.patch` | AROS branches in Executor (below) |
| `patches/syn68k-aros.patch`, `patches/powercore-aros.patch` | CPU detection: m68k64 is big-endian with 64-bit pointers |
| `front-end-aros/` | the Intuition front end (`-DFRONT_ENDS=aros`) |
| `qrx/qrx_executor_compat.h` | forced include: `posix_fadvise`, `tcflow`, `tcsendbreak`, `std::char_traits<unsigned char>` for libc++ 22 |
| `exshot.py` | Linux reference: runs an app under the host build with a control socket and saves PNG screenshots |
| `macapps/` | `mrdl.py` (search/download Macintosh Repository), `macextract.py` (StuffIt/BinHex/MacBinary/zip, DiskCopy 4.2, HFS via `machfs`, DMG via `dmg2img`, recursively; lists the `APPL`s), `tobasilisk.py` (Basilisk layout), `triage_all.sh` (QRXPPC triage), `exrun_all.sh` (host Executor batch with screenshots), `sheet.py` (contact sheet) |

What the patch changes, all under `__AROS__` or the cross-build switch:

- **Host tools**: `EXECUTOR_HOST_TOOLS` imports syngen, powergenerator, map_to_c and the QuickDraw table
  generators from the native build (their output does not depend on byte order: syngen writes `#ifdef BIGENDIAN`).
- **Volumes**: AROS' POSIX layer reads `/NAME/...` as the DOS volume `NAME:`, and `opendir("/")` lists the
  current volume, not the volumes. Executor's single root volume `/` therefore could not find anything;
  on AROS it mounts the boot volume (canonical `/qrx` on the host share), `/SYS` and `EXECUTOR_VOLUMES`.
- **File IDs**: the in-memory CNID mapper instead of LMDB (no shared writable `mmap`).
- **Timer**: the timer thread (as on Windows) instead of `SIGALRM`/`setitimer`.
- **Temporary folder** `T:` (was `/tmp`, which AROS reads as a volume `tmp:` and asks for), `HOME` defaults
  to `SYS:Home`; Executor unpacks its own System file, Browser and fonts to `$HOME/.executor` at first start.
- **PowerPC libraries** (`src-extra/`, also on Linux): QuickDraw 3D and RAVE (`qd3d/`, Quesa on the host;
  see its README), a small QuickTimeLib (Gestalt `qtim` 3.0, PICT graphics importers, movies skipped),
  DrawSprocket (a full-screen window) and InputSprocket (needs mapped to keys by their names).
- **Toolbox fixes**: Gestalt can add selectors (`qrx_gestalt_set`), `GetPictInfo`, `GetKeys` polls events
  first, `ResolveAlias` falls back to the alias file's folder; PowerCore gets `fres`, `frsqrte`, `fsel`, `fsqrt`.
- **Not available**: the agent control socket (Boost.Asio's POSIX back end), MacTCP (no `ifaddrs`),
  `SetDateTime` (no `settimeofday`); serial ports use termios without break/flow control.

The front end: the emulator thread runs the Mac, the process's main task owns the window. The emulator
signals the main task for repaints; dirty rectangles are decoded to ARGB by `VideoDriver::updateBuffer()`
and written with `WritePixelArray(RECTFMT_ARGB)` (a host `uint32_t` 0xAARRGGBB is already ARGB in memory on
this big-endian CPU). Left button = mouse button, right button = Control-click, Amiga keys = Command,
Alt = Option, raw keys are mapped to Mac virtual key codes positionally (US layout).

## Run

```
Assign ENV: SYS:T                        ; only on a system without ENV:
Executor --size=640x480 --bpp=8 --system=7.5.5 "/SYS/Mac/EV/Escape Velocity"
Executor --ppc ...                       ; prefer the PowerPC code of fat applications
```

The application keeps its resource fork in the Basilisk II layout next to it (`.rsrc/NAME`, `.finf/NAME`)
or as AppleDouble (`%NAME`); the scripts in `macapps/` make that layout on the Linux side. Diagnostics go to stdout (stderr is joined to it), so
`Run >SYS:T/ex.log C:Executor ...` keeps them. `QRXBT anchor` in that log is for `ec64prof.py`/`ec64offcpu.py`.

## PowerPC libraries, clipboard, archives

- `src-extra/qrx_ppclibs.cpp`: PowerPC entries Executor lacks (MathLib, the simple StdCLib incl. setjmp/longjmp,
  InterfaceLib gaps, Display Manager on the main device, wide maths); registered from `traps::init()`.
- Clipboard: `putScrap`/`getScrap` of the front end use `clipboard.device` (needs the device and `CLIPS:`,
  built since 2026-12-02 by `tools/armithlon/aros-qrx/build-linux.sh`).
- Archives: `QRXUnSit ARCHIVE DEST MAC` (tools/armithlon/diskimage) writes the Basilisk layout Executor starts
  from; HFS images go to Executor through `MacVolumes`.
- PowerPC on the host (`src-extra/qrx_ppcdoor.cpp`, 2026-12-08): on QRX OS One 64 Executor hands its
  PowerPC code to board service 18 (the PPC door, `tools/qrxppc/qrx_ppc_door.h`): the engine runs it with
  QRXPPC's JIT (interpreter as fallback) directly on the Mac memory (region 0, `ROMlib_offsets[0]`) instead
  of PowerCore, interpreted inside the emulated 68k. PowerCore's registers stay the machine state; the door
  comes back for `sc` (Executor's library stubs; `builtinlibs::handleSC` runs them in the guest), after
  400000 instructions (Executor's timer interrupts are served between runs), and on faults (memory outside
  region 0, unknown instructions), where one block runs on PowerCore. For this the library stubs
  (`PPCCallback`s, which hold the `sc` code) moved from Executor's globals into the Mac system heap, and
  `MakeDataExecutable` bumps a code generation that flushes the JIT. `EXECUTOR_NO_PPCDOOR=1` keeps
  PowerCore, `EXECUTOR_PPCDOOR_STATS=1` prints counts at exit; the engine prints `[EC64-PPC]` at its end.
  Note: `SetEnv` in the guest writes to `ENV:` = `SYS:T` on hostfs and persists between runs.
  Measured with Nanosaur: see the checklist (docs/MACOS_APPS_CHECKLIST.md).

## Sound

Executor 2000 itself has no sound output on any host (only `SoundFake`, which paces the Sound Manager
and drops the samples). `src-extra/qrx_sound.cpp` keeps that pacing and plays the mixed buffers (8-bit
mono, 22255 Hz): through `ahi.device` on QRX OS One 64 (two linked `CMD_WRITE` requests from a writer
thread; built when the SDK has `devices/ahi.h`) and into a WAV file named by `EXECUTOR_SOUND_WAV` on any
host. With an output the Sound Manager mixes for real (`soundon`), so `SndPlayDoubleBuffer` streams play:
Escape Velocity's sounds came out as 28 s of WAV with about 4 s of audio (Linux reference, 2026-12-08).

## Findings on the way

- AROS: `Setenv` fails without `ENV:`; `If NOT EXISTS ENV:` blocks the Startup-Sequence on a requester.
- AROS: `Run` has no separate stderr redirection (`*>` is not understood).
- `/` vs volumes (above): any POSIX program that walks paths upwards from `/` meets the same.

## Licences

Executor 2000: MIT (the cxmon debugger inside it is GPL v2+, so the binary is GPL); syn68k and PowerCore:
MIT. No Apple software is used or shipped. The applications under test are demos, shareware and freeware
downloaded from Macintosh Repository; they are not in this repository.
