# QRXOS4: AmigaOS 4 programs on QRX OS One

QRXOS4 runs AmigaOS 4 PowerPC programs as a high-level emulation (HLE) layer, the way QRXMorphOS
(`docs/QRXMORPHOS.md`) runs MorphOS programs, on the same PowerPC interpreter (`tools/qrxppc/qrx_ppc.c`).
No AmigaOS 4 system file is needed or used.

## How it works

- **Loader** (`qrx_os4.c`): an AmigaOS 4 program is an ELF32 big-endian PowerPC executable linked
  with its relocations kept (`ld -q`). The PT_LOAD segments go into one block anywhere in the guest
  address space; the absolute relocations move by the load offset, as AmigaOS' elf.library does.
- **Interfaces**: the program finds IExec at `ExecBase->MainInterface` (offset 632). Every method
  pointer of an interface QRXOS4 hands out points into the reserved window above guest memory
  (library indexes 0x800 and up, `QRX_OS4_MAGIC`); the fault there names interface and method.
  A method is handled by QRXOS4 itself (Obtain, OpenLibrary, GetInterface, AllocVecTags...), or
  forwarded to the QRXMorphOS HLE function of its classic library vector, with the SysV
  arguments (r4...) put into the 68k registers. Everything else is logged and returns 0.
- **Tables** (`gen_os4.py`): built at compile time from the AmigaOS 4.1 SDK (Hyperion): the slot
  order from the C headers (`include_h/interfaces/*.h`, which keep private placeholders the XML
  leaves out), the arguments from `interfaces/*.xml`, and, where the XML has no 68k slot (dos),
  the classic vector and registers from AROS' library `.conf` files. They are derived from the SDK,
  so they are generated, not committed (`os4gen/` is ignored).
- **newlib.library** (`qrx_os4_newlib.c`): the C library of AmigaOS 4 programs. Their libc.a only
  has stubs (`li r12,OFFSET; b __NewlibCall`); the offsets come from the SDK's libc.a. The private
  start at offset 80 opens dos.library, runs `.ctors`, calls `main(argc, argv)` (Amiga shell
  quoting), then atexit functions and `.dtors`. printf and friends read SysV variable arguments
  (r3..r10, f1..f8, the caller's parameter save area, or a `va_list`); FILE streams are guest
  structures with `_r = _w = 0`, so the inline getc/putc macros always call into QRXOS4.

## Build

```sh
cd tools/qrxppc
python3 gen_os4.py <SDK>/Include/interfaces <SDK newlib>/lib/libc.a os4gen/qrx_os4_gen.h <AROS source>
cc -O2 -I. qrx_os4.c qrx_os4_newlib.c qrx_mos.c qrx_mos_exec.c qrx_mos_dos.c qrx_mos_libs.c \
   qrx-os4.c qrx_ppc.c qrx_ppc_fpu.c -lm -o qrx-os4
./qrx-os4 [--trace] [--stats] [--assign NAME=dir]... program [arguments]
```

## State (2026-11-29)

| Program (OS4Depot) | Built | Result |
| --- | --- | --- |
| Colors 1.0 | 2016, GCC 4.2.4 newlib | Runs, on the Linux host and in QRX OS One 64 (EC64, 2 cores): the whole ANSI colour table, 2421 interface calls, none missing |
| Fortune 1.0 | 2014 | Runs, on the host and in QRX OS One 64: reads its 700 KB file with FReadLine, prints a fortune; 77055 calls, none missing |
| D 2.2 | 2019 | Starts; needs reactive.library (a third-party AmigaOS 4 library: loading those is not done yet) |
| iTimeCalc 1.1 | 2006, pre-release SDK | Its IExec table differs from the released one: not supported |

AmigaOS 4 dos.library additions done (`qrx_os4_dos.c`): AllocDosObject for DOS_FREADLINEDATA and
DOS_EXAMINEDATA, ExamineObject(Tags), ObtainDirContext(Tags)/ExamineDir/ReleaseDirContext,
FReadLine, GetFileSize, GetFilePosition, ChangeFilePosition.

In QRX OS One 64: `build64.sh` builds `QRXOS4`; run it like `QRXOS4 --assign S=dir program args`.

Not yet: loading AmigaOS 4
libraries (ELF .library files), Intuition windows and ReAction, Hollywood Player.
