# QRXOS3: AmigaOS 3.x 68k programs in QRX OS One 64

QRXOS3 runs classic AmigaOS 3.x programs (68k HUNK executables) unchanged in QRX OS One 64,
the 64-bit SMP AROS on the 68100EC64. No AmigaOS ROM, Kickstart or Workbench file is needed or
used.

![Velox 0.1.5 (68k) on QRXDesktop in QRX OS One 64, 4 cores, 4096 MB](screenshots/qrxos3-velox-qrxdesktop.png)

The screenshot shows **Velox**, the web browser for AmigaOS 3.x written in 68k assembler
([amiga-news.de, 30 Nov 2026](https://www.amiga-news.de/de/news/AN-2026-11-00181-DE.html),
[GitHub](https://github.com/johansmolinski/velox), GPLv3). The binary is the unchanged release from
Aminet (`comm/www/velox.lha`, 0.1.5; 0.1.6 was not on Aminet yet on 2 December 2026). It runs on
QRXDesktop in QRX OS One 64 with 4 EC64 cores and 4096 MB (the kernel with RAM above 2 GB, see
below), fetches the page with its own HTTP code through bsdsocket, lays out the HTML and CSS
(flexbox, tables, lists), and decodes and dithers the PNG itself.

## Why a layer, and why this one

A 32-bit AmigaOS program cannot run natively on the 64-bit AROS: every system structure
(`Window`, `RastPort`, `Process`, `TagItem`...) has 8-byte pointers there, and the 68100EC64 cannot
switch between long mode and 32-bit mode at a library call (`docs/armithlon/qrx64-umstieg.md`).
The decision of 2026-11-11 was "Classic now, native later". The Classic instance is still only an
interface (`upstream/armithlon/2.6/engine/include/qrx_instance.h`) and is not implemented.

QRXOS3 does it the way QRXMorphOS (`docs/QRXMORPHOS.md`) and QRXOS4 (`docs/QRXOS4.md`) do for PowerPC
programs: the program gets its own 32-bit address space inside an ordinary AROS process, and only its
code is emulated. Two existing parts fit almost as they are:

- **The CPU**: the 68100EC64's own **32-bit mode**, the 68040's integer instruction set
  (`upstream/armithlon/2.6/engine/full68k/qrx68100ec64.c`, checked against Musashi's 68040 by
  `qrx_ec64_diff_tests`). It runs the 68020+ code of AmigaOS 3.x programs (32-bit multiply and
  divide, bit fields, scaled indexes).
- **The libraries**: QRXMorphOS' HLE functions already take their arguments in the 68k registers
  (MorphOS calls its libraries with the 68k ABI), and its library jump tables are real 68k
  `JMP` instructions into the magic window. A 68k `JSR -LVO(A6)` therefore needs no glue: it
  arrives at the same function a MorphOS program reaches.

## How it works

- **Loader** (`tools/qrxppc/qrx_os3.c`): the HUNK executable (`HUNK_HEADER`, `CODE`/`DATA`/`BSS`,
  `RELOC32`, `RELOC32SHORT`/`DREL32`, `SYMBOL`, `DEBUG`) is loaded into the guest heap as an AmigaDOS
  seglist (size, next BPTR, hunk); `cli_Module` points at it. The program starts as an AmigaOS CLI
  program: A0 the argument line, D0 its length, the return address and the stack size on the stack.
- **CPU** (`qrx_os3.c`, `run68`): a `qec64_cpu` with `m64 = false` on QRXMorphOS' guest memory. Its
  registers live in the task's `qrx_ppc_state_t` (D0-D7 in `gpr[16..23]`, A0-A7 in `gpr[24..31]`),
  so QRXMorphOS' scheduler, signals, semaphores and task switches work unchanged. When the code
  reaches the magic window (a library vector or a service), the registers go into the EmulHandle,
  the return address is taken from the stack, and QRXMorphOS' dispatcher calls the HLE function;
  D0 (and D1, A0, A1 as the function left them) go back.
- **QRXMorphOS core** (`qrx_mos.c`): `cpu68_run` and `lib_override` hooks; a blocked 68k call is run
  again on wake-up even with one task; 68k tasks (`CreateNewProc` with `NP_Entry` or `NP_Seglist`),
  68k callbacks (`qrx_mos_call_68k`: hooks, `PutChProc`) and the start of the program.
- **68k-specific calls** (`lib_override`): `StackSwap` (Velox runs its loader as a coroutine on its
  own stack), `Supervisor` (the function runs to its `RTE`; QRXOS3 builds a 68020 format-0 frame and
  emulates `RTE`, which the 32-bit mode does not have), `Alert` (reported; a dead-end alert stops
  the program), `GetCC`, `SetSR`, `CacheClearU/E`, `Debug`; dos `GetVar`/`SetVar` on the system's
  real `ENV:` (AmigaOS programs keep their settings there; QRXMorphOS maps them to host variables);
  `LockDosList`/`AttemptLockDosList`/`NextDosEntry`/`FindDosEntry`/`UnLockDosList` with an empty list.
- **rexxsyslib, commodities, lowlevel** (`qrx_mos_os3libs.c`, also open to MorphOS programs):
  argstrings and RexxMsg packets in guest memory as on AmigaOS (`CreateArgstring`, `LengthArgstring`,
  `CreateRexxMsg`, `FillRexxMsg`, `IsRexxMsg`, `CVa2i`/`CVi2a`...; no ARexx server, so a program's
  port receives no commands); commodity brokers and objects (`CxBroker` with `NBU_UNIQUE`,
  `ActivateCxObj`, `CreateCxObj`...; no input handler, so no commodity message arrives); lowlevel's
  game ports (port 0 a mouse, 1-3 an idle joystick), `GetKey`/`QueryKeys` (no key down), interrupt
  handles that are accepted but not run, `ElapsedTime` on the host clock.
- **ReAction, BOOPSI and datatypes pictures** (`qrx_os3_bridge.c`): QRXOS4's classes
  (`qrx_os4_reaction.c`: window.class, layout/button/string/integer/checkbox/chooser/listbrowser/
  clicktab/scroller/slider/space/fuelgauge/getfile/radiobutton gadgets, label/bevel/glyph/bitmap
  images, requester.class; `qrx_os4_boopsi.c`: rootclass, imageclass, gadgetclass, MakeClass;
  `qrx_os4_gfx.c`: datatypes pictures, PNG and JPEG) draw their gadgets themselves and need none of
  the tables generated from the AmigaOS 4 SDK. The bridge gives them their arguments in AmigaOS 4
  order from the 68k registers, the class libraries (`window.class`, `gadgets/layout.gadget`,
  `images/label.image`...: `X_GetClass` at -30, the node functions of listbrowser, chooser, clicktab
  and radiobutton, layout's `RethinkLayout`..., the class in `cl_Class` at offset 36), intuition's
  BOOPSI vectors for these objects (`NewObjectA`, `DisposeObject`, `SetAttrsA`, `GetAttr`,
  `SetGadgetAttrsA`, `DoGadgetMethodA`, `MakeClass`, `DrawImage`...; Zune's MUI objects and everything
  else stay QRXMorphOS'), and `datatypes.library` for pictures. A 68k `DoMethod()` calls the class'
  `h_Entry` with A0, A2, A1: the system classes' entries lie in the extension window (`ext68` hook),
  a program's own class is 68k code (`qrx_mos_call_ppc` runs it as a 68k hook in QRXOS3).
  ![ReAction window of a 68k program on QRXDesktop](screenshots/qrxos3-reaction-qrxdesktop.png)
- **68k libraries from disk** (`qrx_os3_libs68.c`): `OpenLibrary` of a library the HLE does not
  have looks in `PROGDIR:Libs/`, `PROGDIR:` and `LIBS:` for a HUNK file, finds its RomTag and runs
  its auto-init (MakeLibrary with absolute or relative vectors, `InitStruct`, the init function) or
  its own init, then its Open vector; `CloseLibrary` calls its Close vector. Its code runs on the 68k
  CPU like the program's (`os3-tests/libload` with `os3-tests/Libs/os3test.library`).
- **What the Aminet and amiga-news programs needed** (AmiBlitz, Hangar, AmiSnip): a `TRAP #n` runs
  the task's `tc_TrapCode` on a 68020 frame (Blitz Basic's supervisor calls); `Forbid`, `Permit`,
  `Disable` and `Enable` keep every register (Blitz relies on D0); `SuperState`/`UserState`;
  `console.device` opened as a library for `RawKeyConvert` (keymap's `MapRawKey`); intuition
  `GetScreenData` and `IntuitionBase->FirstScreen`/`ActiveScreen` without `LockIBase`; dos
  `AssignPath`, `StartNotify`/`EndNotify`; QRXMorphOS' gate words (`0xFF00` + function, the
  `h_Entry` of a Zune class proxy) reached from 68k code: 68k MUI programs run on Zune.
- **CPU addition** (`qrx68100ec64.c`, 32-bit mode only): the 68020 memory indirect addressing modes
  `([bd,An,Xn],od)` and `([bd,An],Xn,od)` (also PC relative). `qrx_ec64_diff_tests` compares them
  with Musashi's 68040 now: 0 differences, 2700 fewer cases skipped as not implemented.
- **New in the shared HLE** (`qrx_mos_gui.c`), for AmigaOS 3 programs: graphics regions
  (`NewRegion`, `OrRectRegion`, `AndRectRegion`, `AndRegionRegion`, `OrRegionRegion`, `ClearRegion`,
  `DisposeRegion`), `BitMapScale`, `TextFit`, `SetSoftStyle`, `AskSoftStyle`, and a
  **layers.library** (`NewLayerInfo`, `CreateUpfrontLayer`/`CreateBehindLayer` on a program's bitmap,
  `DeleteLayer`, `InstallClipRegion` on a window's `WLayer` or a program's layer). Text functions
  accept a RastPort without a bitmap (programs measure text with an `InitRastPort()` RastPort; before,
  `TextLength` returned 0 there and every word of a line was drawn at its start).

## The 68k door: board service 19

In the guest, the 32-bit mode is interpreted by m68k64 code, which the EC64 runs in turn. Board
service 19 (`tools/qrxppc/qrx_m68k_door.h`, host side
`upstream/armithlon/2.6/engine/full68k/qrx_ec64_m68kdoor.c`) runs the same interpreter natively on the
host, directly on the program's memory in the EC64's RAM, until the program needs the guest (the
magic window, a fault) or the budget is spent, exactly like the PowerPC door (service 18). Each call
has its own core state, so several cores use it at once. `QRX_EC64_M68KDOOR=0` (engine) or
`QRX_OS3_NODOOR` (guest variable) turns it off; the engine prints `[EC64-68K] runs=... 68k=...` at
the end. Velox ran 13.6 million 68k instructions in 11801 door calls for the page in the screenshot.

The interpreter is now endian neutral (`QEC64_BE16/32/64` in `qrx68100ec64.c`): it was written for
little endian hosts and read every word byte-swapped on the big endian EC64 itself.

## The 68881/68882

AmigaOS 3.x programs compiled for a 68881/68882 (gcc `-m68881`, SAS/C `MATH=68881`, StormC, Blitz
Basic, AmiBench's FPU test...) run their floating point on the 68100EC64's 32-bit mode with the flag
`fpu68881` (`include/qrx68100ec64.h`), which QRXOS3 sets; `AttnFlags` then say AFF_68881 | AFF_68882
(0x37). In that mode the F-line covers what the 68881/68882 has and the long-mode FPU leaves out:

- the formats extended `.X` (96 bits) and packed decimal `.P` (static and dynamic k-factor), next to
  `.B .W .L .S .D`; `FMOVEM.X` with 12 bytes per register, static and dynamic lists;
- `FMOVECR` (the ROM constants), the transcendental operations (FSIN, FCOS, FTAN, FASIN, FACOS,
  FATAN, FSINH, FCOSH, FTANH, FATANH, FETOX, FETOXM1, FTWOTOX, FTENTOX, FLOGN, FLOGNP1, FLOG10,
  FLOG2), FSINCOS, FMOD and FREM (with the quotient byte in FPSR), FSCALE, FGETEXP, FGETMAN, FSGLDIV,
  FSGLMUL;
- FDBcc, FTRAPcc, FSAVE/FRESTORE with null frames, FNOP.

The registers hold doubles, as in long mode (the 68881's 64-bit mantissa is rounded to 53 bits). Each
QRXOS3 task keeps its own FPU registers (in its saved state: `fpr[0-7]`, FPCR/FPSR, FPIAR), and the 68k
door (board service 19) carries them to the host and back (`QRX_M68KD_FPU`, the block at 128 of the
request; older guests without it run as before). Long mode is unchanged: its `qrx_ec64_fpu_tests` and
the 32-bit integer core's diff test against Musashi (0 differences) give the same results.
`tests/ec64_fpu881_tests.c` checks the 68881 mode (formats, FMOVEM.X, FMOVECR, the transcendental
operations, FMOD/FSCALE/FGETEXP/FGETMAN, FSINCOS, FCMP/FBcc, FDBcc, FSAVE/FRESTORE).

AmiBench 2.0 (Aminet util/moni) finds the FPU and runs its FPU test, on the host and in QRX OS One 64
through the door; the F-line stops of the Aminet uploads of November (AmiQuake, AmiQuake2, LayView,
AAText) are gone.

## The 68080 (Vampire programs)

Programs for the Apollo 68080 (Vampire V2/V4 accelerators, the V4 standalone) check `AttnFlags` bit 10
(AFF_68080), use the 68080's SIMD unit AMMX and draw into SAGA's chunky display. QRXOS3 gives them all
three; `QRX_OS3_NO68080=1` turns the 68080 off (AttnFlags then read 0x37 again).

- **AMMX** (`op_ammx` in `qrx68100ec64.c`, flag `ac68080` of the 32-bit mode): line $FE00, 64-bit
  registers D0-D7 (the upper halves in `dhi[]`, which the 32-bit integer instructions leave alone) and
  E0-E23, `<vea>` with every addressing mode, `#imm.W` repeated to 64 bits and (Bn) addressing through
  B0-B7. Implemented: LOAD, LOADI, STORE, STOREI, STOREM, STOREILM, STOREC, PAND, POR, PEOR, PANDN,
  PADDB/W, PSUBB/W and the unsigned saturated forms, PMUL88, PMULH, PMULL, PMULA, PAVGB, PCMPEQ/HI/GE/GT
  (bytes, words), PMIN/PMAX (signed, unsigned; bytes, words), BSEL, C2P, MINTERM, TRANSHI, TRANSLO,
  BFLYB/W, PACK3216, UNPACK1632, PACKUSWB, LSLQ, LSRQ, VPERM. The semantics follow the 68080
  Programmer's Reference Manual (AC68080PRM, the AMMX pages of the Apollo Knowledge Base);
  `tests/ec64_ammx_tests.c` runs its examples. The condition codes stay as they are.
- **MOVE16** (68040/68060/68080) in the 32-bit mode: all five forms (CopyMemAIO's 68080 routines).
- **Registers per task**: each task slot keeps its AMMX registers (QRXOS3 swaps them with the task),
  and the 68k door carries them to the host and back (`QRX_M68KD_AMMX` at 120, the block from 208 of
  the request).
- **The chips** (`chipset_init`/`chipset_tick` in `qrx_os3.c`): $BF0000-$DFFFFF stays out of the
  heap, so programs that touch CIA, custom or SAGA registers write into memory of their own. CIA-A's
  port reads with the buttons up, VPOSR/VHPOSR run with the host's clock (50 Hz, 313 lines), SAGA's
  clock counter ($DE0008) counts at 80 MHz. A frame buffer address written to SAGA's $DFF1EC is shown
  on the program's screen 50 times a second (`qrx_mos_gui_saga`), brought to the front with its first
  picture and scaled to fill it with its aspect kept (black bars), as a Vampire's monitor shows it: in
  the resolution and format of SAGA's GFXMODE ($DFF1F4) with its modulo ($DFF1E6), or, as most programs leave GFXMODE 0, in the size and depth
  the program asked for (OpenScreen, BestCModeIDTagList: R5G6B5 for 16 bits); programs that asked
  cybergraphics for the mode's format (SDL) in the depth they were told. The write-only registers read
  back at $DFE000. BestCModeIDTagList falls back to the nearest native mode (the native display has
  only deep ones).
- serial.device and parallel.device open as null devices (Jake and Peppy needs one).
- **Vertical blank**: `AddIntServer(INTB_VERTB)` servers run 50 times a second between two slices of
  the program (A1 is_Data, A5 is_Code, A6 SysBase), as exec calls them.
- cybergraphics' `BestCModeIDTagList`, `IsCyberModeID` and `GetCyberIDAttr` on the native display
  database; exec's `AllocAbs` at any address (aligned buffers: Forbid, AllocMem, FreeMem, AllocAbs) and
  `TaggedOpenLibrary`; workbench's AppIcons, AppWindows and AppMenuItems (accepted, not shown).

- **CIA timers**: ciaa/ciab.resource (AddICRVector, RemICRVector, AbleICR, SetICR); the timer A/B
  vectors run at the rate of the timer latch the program writes into the chip area (The Player 6.1
  in befehl), and audio.device grants the channels asked for.
- **Interrupts while waiting**: the scheduler's idle loop runs the due VBlank and CIA interrupts, so
  a program that waits for its interrupt's signal goes on; lowlevel's AddVBlankInt runs with them.
- **SAGA's frame counter** at $DFF204 runs up through each frame (SDL waits for the next frame on it).
- **maggie.library** (`qrx_os3_maggie.c`): SAGA's 3D unit as a software renderer with the library's
  API (Full Panic's MaggieLibrary, MIT): matrices, near clipping, culling, perspective-correct
  textured polygons, the 16-bit w-buffer, DXT1/RGB/RGBA textures with mips, lighting, texgen,
  sprites, immediate mode. A program that shows SAGA's picture without a screen of its own (it took
  the display over) gets one.
- **Input**: lowlevel's GetKey, QueryKeys and ReadJoyPort read the keys the program's windows saw
  (RAWKEY; the host window always reports them): port 1 is a game controller made of keys (cursor
  keys, Space/Return/Ctrl red, Alt/Backspace blue, H yellow, G green, P/Enter play, Esc back).

## The IEEE math libraries on the 68881

A program without an FPU calls mathieeedoubbas/-doubtrans (and the single libraries) for every
floating point operation; each call leaves the 68k code for the HLE, which in QRX OS One 64 costs
far more than the operation. With the 68881, QRXOS3 points their vectors at a few 68881
instructions instead (`qrx_os3_math.c`; FP0 is saved and restored, doubles in D0/D1 and D2/D3,
singles in D0/D1), which the 68k door runs like the program's own code: Fix, Flt, Cmp, Tst, Abs,
Neg, Add, Sub, Mul, Div, Floor, Ceil, Sin, Cos, Tan, Atan, Asin, Acos, Sinh, Cosh, Tanh, Exp, Log,
Log10, Sqrt, Tieee, Fieee (Pow and Sincos stay HLE). `os3-tests/mathfast.c` checks them on the
EC64 (45 checks). `QRX_OS3_HLEMATH=1` keeps the HLE functions. exec's own vectors go through NOP+JMP
stubs in RAM, so that programs can read the code behind a vector (CopyMemAIO's benchmarks).

## Paula and Arne

Programs that play on the sound chips themselves (ProTracker and P61 replays, ApolloLib's Arne
sounds) are heard: `qrx_os3_audio.c` follows Paula's four channels ($DFF0A0, 8-bit, volume 0-64,
channels 0/3 left, 1/2 right) and Arne's sixteen ($DFF400: 8/16-bit, stereo, one-shot, volume
0-$40 per side as Paula's, more is full; channels 0-3 are Paula's voices) at the PAL colour clock, reloads a playing
channel's buffer from its registers when it ends (as the chips do: players double-buffer so), and
mixes them to 48 kHz stereo 100 ms ahead into the board's audio ring, next to AHI's requests.
DMACON ($DFF096) and DMACON2 ($DFF296) are taken from the chip area after every slice, so that a
channel latches its sample when its DMA starts; DMACONR/DMACON2R read the state, DMAEN is on as
the system leaves it. What makes the replays run:

- exec's Cause() runs a software interrupt at once (PTPlay's CIA interrupt starts its player so);
- every due CIA tick runs, also between long slices, so that the music keeps its tempo; a one-shot
  timer stops before its handler, which may start it again; the ICR reads the timer's bit;
- calls into the program from the host (interrupt handlers) run in short slices (4000
  instructions), so that a replay that waits a few raster lines for the DMA sees the beam move;
- $DFF3FC (VAMPIRE VERSION) reads a V4, whose programs then use Arne.

`QRX_OS3_AUDIODEBUG=1` logs DMACON writes, channel starts, volumes and CIA calls.

Not there: the 68080's integer extensions beyond MOVE16 (none of the tested programs used them).

## AmiSSL and other 68k libraries from disk (2026-12-02)

AmiSSL 5 and 6 for AmigaOS 3 run as 68k code: `amisslmaster.library` builds itself with exec
MakeLibrary and opens `LIBS:AmiSSL/amissl_v362.library` (over 4000 functions; the 68k loader used to
cut jump tables at 2048). QRXOS3 looks for a 68k library in PROGDIR:Libs/, PROGDIR:, SYS:Libs68k/ and
LIBS:, a `LIBS:Drawer/name` path in each of them; files that are no HUNK files are skipped. SYS:Libs68k
keeps the 68k AmiSSL apart from QRXOS4's PowerPC AmiSSL with the same names (build-qrxos64.sh:
QRX_AMISSL68 = a drawer with amisslmaster.library, AmiSSL/amissl_v*.library and Certs, from
util/libs/AmiSSL-v5-OS3.lha and AmiSSL-v6-OS3.lha). Tested: WhatsAmi 1.37 (comm/misc).
`QRX_OS3_FAULTDUMP=1` logs the registers and the code around pc at a bus fault.

## ARexx between programs (2026-12-02)

Each QRXOS3 or QRXMorphOS program is its own process with its own memory, so a public port one adds
was in its own exec list only. `qrx_mos_rexxbridge.c`: on AROS a named port added with AddPort is also
a native port "QRXBR:<name>"; FindPort in another process finds it and gets a stand-in, and a RexxMsg
put there travels as text (rm_Action, string or number arguments, and back rm_Result1 and a string or
number rm_Result2) and arrives as a RexxMsg in the other program's memory. The ports are polled with
the timers. Tested: amigent-status shows amigentd's state over its ARexx port AMIGENT.

## MOVEC: CPU detection

Programs and MMU tools find the CPU by MOVEC (StoneBench `movec pcr,d0`, MMULib `movec cacr,d2`).
SFC, DFC, CAAR and MSP keep what is written, CACR reads 0 (no caches to switch), ISP is A7 (one
stack), USP and VBR are the core's own. With the 68080 (the default, AttnFlags 0x47F: 68040 and
68080) TC, ITT0/1, DTT0/1, MMUSR, URP and SRP are 68040 registers that keep what is written (TC 0:
the MMU is off). As a 68030 (QRX_OS3_NO68080=1, AttnFlags 0x37) they are an illegal instruction;
BUSCR and PCR (68060) always are: the task's tc_TrapCode gets vector 4 at the MOVEC, as probing code
expects, and without trap code they read 0 and writes are ignored. PMOVE (68030 MMU, F-line
coprocessor 0) is not emulated.

## RAM above 2 GB

The screenshot runs on AROS 64 rebuilt from this branch with `aros-5b5fd4c-qrx-m68k64.patch` as of
cb8ca7a and d1bbe65 (RAM above 2 GB as a second region "High Memory"; out of memory no longer
freezes the machine). The `prebuilt-toolchains` archive (527155d) is older and does not have them.
Boot log with `QRX64_RAM=4096`, 4 cores:

```
[EC64] 4 cores, 4096 MB, kickstart up to 0000000000319bf8
[Kernel] High memory 0x0000000080000000 -> 0x0000000100000000
Type     Available        In-Use       Maximum       Largest
total   4270948688      23936400    4294885088    2147475232
```

The 68k program's own space stays 32-bit (QRXOS3 `--mem`, default 96 MB); the system around it has
all the RAM.

## Planar screens, screen buffers, interrupts (2026-12-03)

- **Planar screens.** A 68k program that opens a screen of depth 8 or less gets the guest
  `Screen` with an interleaved-free planar `BitMap` in its own memory (BytesPerRow, Rows, Depth,
  Planes as the program expects). Its size is the one asked for (`SA_Width`/`SA_Height` or the
  NewScreen's), also when smaller than the display. After each `WaitTOF` and every chipset tick the
  planes are compared with the last picture; if they changed they are converted through the
  screen's palette (`GetRGB32`) and scaled to the window like a SAGA picture.
  `QRX_OS3_NOPLANAR=1` turns it off, `QRX_PLANARDEBUG=1` logs each presented frame.
- **Screen buffers.** `AllocScreenBuffer`/`ChangeScreenBuffer`/`FreeScreenBuffer` on such a screen
  give planar bitmaps; changing shows the new one and replies the `DBufInfo`'s safe and display
  messages. `GetBitMapAttr` reads planar bitmaps' own fields.
- **graphics/intuition additions.** `InitTmpRas`, `Flood`, `OwnBlitter`/`DisownBlitter`,
  `ViewPortAddress`, `SetPointer`/`ClearPointer`; GfxBase reports AGA chips and a PAL display.
- **exec.** `InitStruct`, `MakeFunctions` (absolute or word-offset tables) and `AddLibrary` (the
  library is found by later `OpenLibrary` calls by its name); `input.device`, `keyboard.device` and
  `gameport.device` stand in exec's DeviceList (programs that walk the list find them).
- **Hunks.** A CODE/DATA/BSS hunk that follows a filled hunk without `HUNK_END` starts the next
  hunk (some linkers write files so).
- **Audio interrupts.** `SetIntVector` for AUD0-3 is kept; after each VBlank a channel's handler
  runs only while its request bit is still up in INTREQR ($DFF01E): a handler that serves two
  channels clears the other's request and so it does not run twice (OpenLara's double buffer).
- **`--start-at <s>`** (host tool `qrx-os3`) waits until the board's uptime reaches s seconds
  before loading the program, so that several runs start in a fixed order; with `--seconds s`,
  `--hold` lets a program that ends earlier still take the s seconds.

## The Amiga's own display: copper, bitplanes, sprites, blitter (2026-12-08)

Programs that take the machine over (games and demos that write their own copper list to COP1LC,
start blits themselves and put their own interrupt handler into the vector table) are shown as the
chips would show them:

- **Copper and bitplanes** (`tools/qrxppc/qrx_os3_ocs.c`): when COP1LC ($DFF080) holds a list and
  DMACON has DMAEN, BPLEN and COPEN, a frame is built from the list 50 times a second (at most as
  often as leaves the program two thirds of the time): the copper runs line by line (MOVE, WAIT,
  SKIP, COPJMP1/2; a change after the start of the display takes effect on the next line), and every
  line of the display window is fetched from 1-8 planes: lores, hires and superhires, BPLCON1's
  scroll delays, modulos, DDFSTRT/DDFSTOP (FMODE's wider fetches), dual playfield, EHB, HAM6 and
  HAM8, AGA's colour banks (BPLCON3) and BPLCON4's XOR, ECS' DIWHIGH. The registers keep what the
  copper wrote in the last frame unless the program wrote them since; DMACON writes in the list
  switch the bitplanes on and off line by line. The picture is cropped to the display window,
  lines doubled (not with interlace) and scaled to the program's screen like SAGA's.
- **Sprites**: the eight sprites' DMA (position and control words, data, the next pair), attached
  pairs, the playfield priorities of BPLCON2.
- **Blitter and palette in the CPU** (`upstream/.../full68k/qrx_amiga_chips.h`, `qec64_cpu.amiga_chips`,
  also through the 68k door): a write of BLTSIZE ($DFF058) or BLTSIZH ($DFF05E) runs the blit at
  once (copy mode with the four channels, masks, shifts, descending mode, inclusive and exclusive
  fill; line mode with its octants, texture and one dot per line), the pointers left as the chip
  leaves them, BZERO and BLIT set; writes of COLOR00-31 go with BPLCON3's bank and LOCT into a
  256-entry palette at $DFD000; DMACON's set/clear writes are kept at $DFD400. `QRX_OS3_NOBLITTER=1`
  turns this off.
- **The beam**: VPOSR and VHPOSR ($DFF004) read the position at the moment of the read (the core's
  `amiga_clock`; through the door from the guest's time at the call and the host's clock), so a
  loop that waits for a line sees it come (before they changed only between slices, and a wait for
  the lines after 255 could miss them for ever).
- **A program's own level 3 interrupt**: a handler written to VBR+$6C with VERTB and INTEN set in
  INTENA runs once a frame as the interrupt: an RTE frame on the stack, VERTB in INTREQR until the
  handler clears it in INTREQ. INTREQ's other bits are kept as written (`qrx_os3_intreq`).
- graphics `LoadView` does nothing (the program's own copper list is shown).

`QRX_OCSDEBUG=1` logs the registers of a frame and every change of the display window, DDF and
BPLCONx down the frame (and the number of blits); with `QRX_OCSLIST=1` also the copper list.

| Program | |
| --- | --- |
| Dangerous Dave 1.1 (game/jump) | loads, title screen, attract mode with its blitter objects ([screenshot](screenshots/qrxos3-ocs-dangerousdave.png)) |
| Greetings from Remanence (demo/ecs) | the lab picture, snow as sprites ([screenshot](screenshots/qrxos3-ocs-greetings.png)) |
| REDPILL Game Creator (RedPillEditor) | title and editor panel in two copper splits, lores over hires ([screenshot](screenshots/qrxos3-ocs-redpill.png)) |

Not there: copper interrupts (COPER), the blitter's own interrupt handler, the level 2 (CIA, keyboard)
and level 6 vectors of a program's own table, collisions, AGA's 32/64-pixel sprites.

## minigl.library on the GL door (2026-12-08)

RadeonGL's minigl.library 29.1 (the shared MiniGL of GLQuake RadeonGL edition, Quake 2, Heretic II,
ioq3) drives an ATI Radeon R200. QRXOS3 has its own `minigl.library` instead
(`tools/qrxppc/qrx_os3_minigl.c`, AROS build only):

- LVO -30 (GetDispatch) returns a `struct MGLDispatchTable` of dispatch ABI 5: abiVersion 5,
  structSize, flags, then `currentContext` and 205 function pointers. Each pointer is one of the
  library's own vectors (-36 - 6 * slot), so a client's `MiniGLDispatch->GLBegin(ctx, mode)` lands in
  the HLE with gcc's 68k stack arguments (QRXOS3 has popped the return address: they start at A7).
- `gen_os3_minigl.py` makes `qrx_os3_minigl_gen.h` from the SDK's `libraries/minigl_dispatch.h`:
  the slot list, the argument offsets, and a forward to the GL door (`tools/qrxgl68k`, host Mesa)
  for each gl* slot that the door has. The rest is by hand.
- mglCreateContext opens a window of the asked size on the Workbench screen; mglSwitchDisplay reads
  the frame back (`qgl_read_frame`) and writes it into the window with WritePixelArray.
- MiniGL's own tokens: `MGL_UBYTE_ARGB`/`BGRA` colour arrays are reordered at each draw,
  `MGL_UNSIGNED_SHORT_4_4_4_4`/`5_6_5` become GL's packed formats, `MGL_Z_OFFSET` a polygon offset;
  its hints and capabilities are kept as state. GL_EXTENSIONS leaves out `GL_MGL_ARB_multitexture`
  and the `GL_RGL_*` ones, so GLQuake takes its plain-GL paths.
- `QRX_OS3_MINIGLDEBUG=1` logs the context and every 100th frame; `QRX_OS3_NOMINIGL=1` leaves
  minigl.library to the disk (a 68k one, e.g. with Wazp3D).

GLQuake040 (`-windowmode -width 640 -height 480`, shareware id1) plays its demo at about 12 frames
per second in the guest: `docs/aminet/glquaker200-minigl-qrxos3-qrxdesktop.png`.

## The program's own BOOPSI classes in ReAction layouts (2026-12-08)

ReAction for 68k programs is QRXOS4's (`qrx_os4_reaction.c`): it lays its own classes out and
draws them into one ARGB picture of the window. AmiMatters puts objects of classes it made itself
(MakeClass on gadgetclass and imageclass: its message pane, the compose box, glyph buttons, a
team chooser) into its layouts. Such a child is now an `R_FOREIGN` object:

- size: GM_DOMAIN (GDOMAIN_MINIMUM) with a GadgetInfo of the public screen before the window
  is open; an image gives the Width/Height of its struct Image
- the box goes into the struct Gadget (absolute, the GFLG_REL* flags cleared), GM_LAYOUT when it
  changes, then GM_RENDER (GREDRAW_REDRAW) into the window's RastPort after the picture of the
  other gadgets; images get IM_DRAW, also as GA_Image of a button (in its middle)
- input: a click is GM_HITTEST and GM_GOACTIVE; while the gadget is active the window's mouse,
  tick and key messages go to it as GM_HANDLEINPUT (the window takes RAWKEY instead of
  VANILLAKEY meanwhile); GMR_VERIFY is a WMHI_GADGETUP with its GadgetID and the termination code
- SetGadgetAttrsA and DoGadgetMethodA put the window's GadgetInfo into the message, and
  intuition's ObtainGIRPort answers the GadgetInfo's RastPort, so a class can redraw at once
- ReAction windows have WA_MinWidth/Height (the layout's minimum) and WA_MaxWidth/Height 0xFFFF
  as defaults, so they can be sized; WA_Left/Top/Width/Height on an open window object move it

Test: `QRXOS3 --wb AmiMatters` against a small mock Mattermost server (REST and the websocket's
hello/authentication_challenge): Connect logs in, Town Square shows its posts, a typed message
goes out as `POST /api/v4/posts` and appears in the transcript
([picture](aminet/amimatters-mattermost-qrxos3-qrxdesktop.png)).

Debugging aids that came with it: `QRX_OS3_BREAK=offset,...` (hex, from the program's first hunk)
logs the registers whenever the program passes there, and goes on; `QRX_REACTION_LOG=3` traces
the program's next 300 library calls after a gadget-up, the bridged BOOPSI ones with their tags.
Note: `--tracelib` matches the full library name (`bsdsocket.library`, not `bsdsocket`).

## ReAction: space.gadget, texteditor.gadget, window hooks (2026-12-08)

AmiRocket (Rocket.Chat) runs unchanged in the QRXDesktop
([picture](aminet/amirocket-rocketchat-qrxos3-qrxdesktop.png)). What it needed:

- **space.gadget** draws through `SPACE_RenderHook` (A0 hook, A2 object, A1 a gpRender with the
  window's RastPort). `SPACE_AreaBox` is an IBox in window coordinates, `SPACE_MouseX/Y` the last
  click in it. The window is no longer blitted as a whole: a space with a render hook is left out
  of the blit unless the window is fully refreshed (open, NEWSIZE, REFRESHWINDOW) or the space moved,
  and only then is its hook called, so what the program drew itself stays.
- **WINDOW_IDCMPHook / WINDOW_IDCMPHookBits**: the hook sees each IntuiMessage of those classes
  before it is replied.
- **texteditor.gadget** is editable. A click goes through the object's class (GM_HITTEST,
  GM_GOACTIVE, then GM_HANDLEINPUT with RAWKEY events), so a program's subclass sees the keys first
  (AmiRocket sends on Return). Methods: ExportText (an AllocVec copy, the program FreeVecs it),
  ClearText, InsertText (cursor/top/bottom), BlockInfo (no block). Attributes: Contents,
  CursorX/Y, ReadOnly, HasChanged. NDK 3.2's `gadgets/texteditor.h` redefines `TEXTEDITOR_Dummy` as
  0x45000 before its methods, so programs pass `GA_TEXTEDITOR_*` as 0x45000+n; both numberings work.
- Intuition semantics of string gadgets: a click only activates (no GADGETUP); Return and Tab end
  it with a GADGETUP (Tab with code 9, after moving the focus). Vanilla keys 13/9/8/127 reach a
  program's gadget as rawkeys 0x44/0x42/0x41/0x46.
- `SCROLLER_Orientation`/`SLIDER_Orientation` take FREEVERT (4) for vertical.
- `QRX_REACTION_TREE=1` prints the layout tree with boxes once per window size;
  `QRX_REACTION_LOG=1` also logs texteditor attributes and unknown methods.

## MUI: AmiScord, NListtree, PushMethod, Zune on a big-endian 64-bit CPU (2026-12-08)

AmiScord (Discord, MUI) runs unchanged in the QRXDesktop
([picture](aminet/amiscord-discord-qrxos3-qrxdesktop.png)) against the Discord test server in
`tools/qrxppc/os3-tests/discord` (`mock_discord.py`: REST and a zlib-stream gateway on port 443;
`mkcerts.py` makes a test CA whose `<hash>.0` goes into `AmiSSL/Certs`, valid from 1970 because a
guest without a battery clock starts at 01.01.). What it needed:

- **NListtree.mcc** is bridged like Listtree (same node layout: MinNode, tn_Name, tn_Flags,
  tn_User). Its hooks (Construct, Destruct, Display, Compare, Open/Close, MultiTest, CopyToClip,
  FindName, FindUserData) get A1 as an array {HookID, arguments}, translated both ways.
- **MUIM_Application_PushMethod** makes its destination object and method message host values
  (`method_to_host`, shared with MUIM_Notify). Zune keeps the copy and sends it later, so guest
  pointers in it crashed the host. Arguments after a MUIM_CallHook hook stay guest values (the
  hook runs in the guest).
- **Object mirrors** have room for MUI_NotifyData and MUI_AreaData (68 bytes, which sync_area
  writes; plain objects had 20 bytes before, so the next heap block was overwritten), and
  carry `mnd_GlobalInfo` from the first application on: `_app(obj)` works for objects that were
  added at run time (InitChange, OM_ADDMEMBER, ExitChange) and not called since.
- The scheduler's idle loop polls Zune's signals (`qrx_mos_mui_poll`): with the program's network
  tasks waiting on timeouts, the main task's Wait() for its MUI signal never ran the GUI pump.
- **bsdsocket errno is per task**: SetErrnoPtr / SBTC_ERRNO*PTR, Errno() and h_errno belong to the
  task that opened its own base. AmiScord's REST task saw the gateway task's EINPROGRESS and closed
  its TLS connection.
- exec AllocSignal/FreeSignal take a byte (68k code does `move.b #-1,d0`).
- **Zune's `get()` macro** (muimaster, NList, TextEditor;
  `aros-5b5fd4c-qrx-zune-get-be64.patch`) converts the IPTR to the storage's type instead of
  overlaying both in a union. On a big-endian 64-bit CPU a LONG in that union was the IPTR's
  upper half (0): Balance always thought its group was vertical (so a horizontal group with a
  Balance had a fixed height), Scrollgroup lost its virtual size.
- 68k libraries of the distribution: `tools/armithlon/fetch-libs68.sh` fetches from Aminet into
  `Libs68k/` what Aminet programs commonly expect and users would otherwise have to hunt for:
  codesets.library (+ Charsets), AmiSSL 5 and 6 (68020-40 builds, amisslmaster, CA certs),
  regex.library, controlpad.library, utf8rastport.library, xpkmaster + compressors,
  freetype2/harfbuzz. Each archive's licence/readme goes to `Libs68k/Licenses/<name>`.
  `build-qrxos64.sh` copies them (QRX_LIBS68): Libs68k → SYS:Libs68k, Charsets →
  LIBS:Charsets, Certs → AmiSSL:Certs.
- Debugging: `QRX_MOS_MUILOG=1` also logs MUIM_Notify targets, CallHook hooks and the MinMax of
  the program's own classes; `QRX_MOS_MUITREE=n` prints every window's object tree (class, box,
  MinMax) n seconds after the first NewInput, `QRX_MOS_MUITREE=exit` the group after each
  MUIM_Group_ExitChange.

## input.device and clipboard.device; asynergyc (2026-12-08)

asynergyc (a Synergy client: the keyboard and mouse of a PC on the Amiga) runs unchanged, with
its MUI settings program Synergy
([picture](aminet/asynergyc-synergy-qrxos3-qrxdesktop.png)); `tools/qrxppc/os3-tests/synergy/
mock_synergy.py` is a Synergy 1.6 server that sends a script of pointer moves, clicks and text.

- **input.device**: IND_WRITEEVENT (one event) and IND_ADDEVENT (a chain) put the guest's
  InputEvents into AROS' input.device, so they reach the active window of QRX OS One, native
  windows as well (the test types into the QRX Terminal). IECLASS_NEWPOINTERPOS with
  IESUBCLASS_PIXEL gets its IEPointerPixel's screen translated (else the front screen).
  Afterwards the guest IntuitionBase's MouseX/MouseY (70/68) and every mirrored screen's
  MouseX/MouseY (18/16) hold the pointer, which also LockIBase and the screen mirror fill in.
  IND_ADDHANDLER and the settings commands are accepted (handlers are not called).
  `QRX_INPUT_LOG=1` logs each event.
- **clipboard.device** works on the clip files iffparse uses (CLIPS:<unit>, where AROS'
  clipboard.device keeps them): CMD_READ (io_Offset advances, io_Data NULL skips), CMD_WRITE
  (collected), CMD_UPDATE (the clip is written), CBD_POST, CBD_CURRENTREADID/WRITEID;
  CBD_CHANGEHOOK is accepted and not called.
- keymap.library **MapANSI** (the system keymap on AROS, the US layout elsewhere), intuition
  **GetPrefs/GetDefPrefs** (AmigaOS 3's defaults: PointerTicks 1, double-click and key repeat).
- AROS applies its mouse acceleration to relative moves, so asynergyc's check of where a move
  landed fails for large moves and it warps the pointer (its own fallback): the pointer ends
  where the server put it.

## File system handlers as AROS devices: `--mount` (2026-12-08)

A 68k DOS handler (AmiNFSv3's `L:nfs-handler`, NFSv3 over TCP) runs as a real AROS device:

    Run >NIL: QRXOS3 --mount NFS0: DEVS:DOSDrivers/NFS0
    List NFS0:          ; or the volume, by its name: List Linux:
    QRXOS3 NFSDismount NFS0:

![AmiNFSv3: Info and List of NFS0: in the QRX Terminal of QRXDesktop](aminet/aminfsv3-nfs-qrxos3-qrxdesktop.png)

- **Mount** (`qrx-os3.c`, `qrx_os3_handler.c`): QRXOS3 reads the DOSDriver (`Handler`, `Startup`, its
  comments skipped), loads the handler like a program and starts it the way AmigaOS' Mount does:
  the startup packet (`dp_Arg1` the device name, `dp_Arg2` dn_Startup, `dp_Arg3` the DeviceNode)
  waits on its `pr_MsgPort`, and `dn_Startup` is the Startup string as a BSTR, quotes and all.
  On the AROS side QRXOS3 adds a `DLT_DEVICE` whose `dol_Task` is a native port of its own.
- **Packets**: AROS' DOS sends its 64-bit packets there. The idle loop (`os3_idle`) takes them and
  hands them to the handler one at a time as a 32-bit StandardPacket in the guest memory; its
  `ReplyPkt` to the bridge's guest port comes back to QRXOS3, which fills in the native packet and
  replies it. Locks get a native FileLock (`fl_Key` the guest BPTR, `fl_Task` the device port,
  `fl_Volume` the native volume); a native FileHandle's `fh_Arg1` is the guest FileHandle; the
  FileInfoBlock (BSTR names, 64-bit sizes on AROS) and InfoData are copied field by field. On
  m68k64 AROS has `AROS_FAST_BSTR`: the names in the packets are C strings, the guest gets BSTRs.
  Actions the bridge does not carry (ExAll, notification, links) are answered
  `ERROR_ACTION_NOT_KNOWN`; AROS then does ExAll with ExNext itself.
- **Volume**: the handler's `MakeDosEntry`/`AddDosEntry` of its `DLT_VOLUME` adds a native volume of
  the same name; `RemDosEntry` removes it. ACTION_DIE (NFSDismount, or CTRL-C to the QRXOS3
  process) ends the handler, and the device goes with it.
- **The other direction**: a 68k program's `FindDosEntry` finds AROS' devices and volumes, and
  `DoPkt` to their `dol_Task` sends packets with number arguments (DIE, FLUSH, IS_FILESYSTEM,
  INHIBIT, MORE_CACHE) to the native port. That is how `NFSDismount` reaches the handler.
- **Test server**: `tools/qrxppc/os3-tests/nfs/nfsd.py` is a small NFSv3 server (portmap, mountd,
  nfsd over TCP) that passes AmiNFSv3's own `nfswire.py selftest`. The guest reaches it as
  `127.0.0.1:/export`.
- `QRX_OS3_MOUNTLOG=1` logs every packet and name; `QRX_MOS_KPRINTF=1` shows the handler's
  RawPutChar output.

## Build and run

```sh
# host (Linux, macOS): HLE without windows; tests
tools/qrxppc/test_os3.sh [path/to/Velox]       # hello (68020 code, dos), HUNK loader, Velox CLI fetch
# QRX OS One 64 (m68k64): part of build64.sh, next to QRXMorphOS
tools/qrxppc/build64.sh <tc/bin> <build-qrx/bin> <out>   # -> QRXOS3
# engine with service 19, and its test
cmake --build <engine build> --target qrx_ec64_run qrx_ec64_m68kdoor_tests
```

In QRX OS One 64 (`C:QRXOS3`, options as QRXMorphOS: `--stats`, `--trace`, `--tracelib`,
`--heartbeat`, `--mem`):

```
If NOT EXISTS ENV:Velox
  MakeDir ENV:Velox
EndIf
SetEnv Velox/Window "120 60 760 600"
CD SYS:Apps/Velox
C:QRXOS3 SYS:Apps/Velox/Velox http://127.0.0.1:8099/index.html
```

## State (2026-12-02)

| Program | Result |
| --- | --- |
| `os3-tests/hello` (vasm, 68020) | Runs on the host and in QRX OS One 64, through the door and without it |
| `os3-tests/reaction` (vasm) | window.class, layout.gadget, button.gadget, label.image; WM_OPEN through h_Entry: on the host (headless picture) and on QRXDesktop in QRX OS One 64 |
| `os3-tests/libload` (vasm) | a 68k library from `PROGDIR:Libs`: RomTag, auto-init, InitStruct, its functions |
| `os3-tests/doslist` (vasm) | LockDosList/NextDosEntry/FindDosEntry: on the host the root's drawers as volumes and the assigns; in QRX OS One 64 the system's devices, volumes (QRXSYS, RAM Disk, mounted ADF/HDF images) and assigns, as file managers (LittleFile, DOpus) show them |
| `os3-tests/nullbase` (vasm) | a library call through the 0 base of a failed OpenLibrary stops with the LVO, the return address and the library's name (it was "EmulHandle service 0xfffc4": JSR -60(A6) with A6 0 lands at 0xFFFFFFC4) |
| `os3-tests/contask` (vasm) | dos Get/SetConsoleTask and Get/SetFileSysTask on pr_ConsoleTask (164) and pr_FileSystemTask (168) |
| `os3-tests/movec` (vasm) | MOVEC as CPU detection uses it: a 68030's SFC/DFC/CACR/CAAR/MSP/ISP; PCR, TC and the other 68040/060 registers as an illegal instruction to tc_TrapCode (without one they read 0) |
| Hangar 0.24.0 (Aminet) | 68k MUI on Zune: main window and requester on QRXDesktop ([screenshot](screenshots/qrxos3-hangar-qrxdesktop.png)) |
| CrylicEdit 1.4, SkinPrefs (SkinPatch 1.3) | run on QRXDesktop ([screenshot](screenshots/qrxos3-skinprefs-crylicedit.png)) |
| `os3-tests/libs` (vasm) | rexxsyslib, commodities (a second unique broker gets CBERR_DUP), lowlevel |
| `os3-tests/cpu` (vasm, 68020) | Supervisor/RTE, memory indirect addressing, Alert, DOS list: on the host and in QRX OS One 64 through the door |
| Velox 0.1.5 (Aminet), CLI mode (`URL INFO`) | Fetches a page on the host: bsdsocket, Velox's own HTTP |
| Velox 0.1.5, GUI | Runs on QRXDesktop in QRX OS One 64: window with its gadgets, tabs, the page laid out (HTML, CSS flexbox, tables, lists), PNG decoded in its image decoder process (a second 68k process), off-screen strip layer, clip regions |

Open:

- **An image that finishes decoding after the page was painted is not painted** until the page is
  painted again (in the screenshot the PNG comes from Velox's own disk cache of an earlier visit,
  painted with the page). The decoder writes all rows and signals Velox, Velox saves the page to its
  cache, but `GuiPaintImage` paints nothing: not found yet.
- https: AmiSSL 6 for AmigaOS 3 is a set of 68k libraries; loading 68k libraries from `LIBS:` (the
  way QRXMorphOS loads native MorphOS libraries) is not done yet. Velox's `velox-proxy.py` works.
- `datatypes.library`, `rexxsyslib.library` and `amisslmaster.library` are not there (Velox runs
  without them: its own decoders, no ARexx port).
- The FPU: a 68881/68882 since 2026-12-02 (see "The 68881/68882" below); `QRX_OS3_NOFPU=1` turns it off.
- Long mode still has no memory indirect addressing (its JIT does not translate it).
- Triage of the Aminet uploads of November 2026 (session "Aminet releases compatibility checklist",
  `docs/AMINET_2026-11-28.md`): exec `Allocate`/`Deallocate`/`AllocEntry` and the `mathieee*`
  libraries are being done there; commodities, ReAction classes, rexxsyslib, lowlevel, xpkmaster and
  muimaster for 68k code are open; rexxsyslib, commodities, lowlevel, ReAction and datatypes
  pictures are there now. The ReAction class libraries' vectors beyond `X_GetClass` (listbrowser,
  chooser, clicktab, radiobutton, layout) follow the OS 3.2 autodocs from memory; there was no NDK
  3.2 here to check them against. AmiMatters calls a library vector on a NULL base (`JSR -30(A6)`
  with A6 = 0, reported as EmulHandle service 0xfffe2).
- No JIT for the 32-bit mode; the door interprets at host speed.

## iffparse.library (2026-12-08)

The IFF parser runs on the host (tools/qrxppc/qrx_mos_iffparse.c). The guest IFFHandle is 16 bytes
(iff_Stream, iff_Flags, iff_Depth). Streams: InitIFFasDOS (dos Read/Write on the file handle),
InitIFFasClip (the clip of a unit is the file CLIPS:<unit>, else RAM:Clipboards/<unit>) and InitIFF
with a stream hook. Reading fetches only the bytes the parse needs; writing collects the outermost
chunk and hands it to the stream when it is popped, with all sizes filled in. StopChunk(s),
PropChunk(s)/FindProp, CollectionChunk(s)/FindCollection, StopOnExit, CurrentChunk/ParentChunk,
the local context items and GoodID/GoodType/IDtoStr work; entry and exit handlers are accepted and
not called. FindPlus (Aminet util/dir) runs with it: docs/screenshots/qrxos3-findplus.png.

## nonvolatile.library (2026-12-08)

HLE in `qrx_mos_os3libs.c`. Jeder Eintrag ist eine Datei `ENVARC:nv/<App>/<Titel>` (fehlt ENVARC:,
dann ENV:, T: oder SYS:). Größen in Zehn-Byte-Einheiten wie bei AmigaOS, Speicher 1 MB.
GetCopyNV, GetNVInfo und GetNVList geben je einen Gastblock zurück, den FreeNVData freigibt;
GetNVList(NULL) liefert jede App (NVEF_APPNAME) mit ihren Titeln. Die Sperre (NVEF_DELETE) steht
in der Datei `.<Titel>` daneben, DeleteNV verweigert gesperrte Titel.

## commodities: --cx-popup (2026-12-08)

There is no input handler, so commodity hotkeys never fire. `QRXOS3 --cx-popup` stands in for
Exchange's "Show" and one press of the hotkey: the first broker that is activated gets a
CXM_COMMAND/CXCMD_APPEAR message, and the first CX_SEND object (port and ID kept by CreateCxObj) a
CXM_IEVENT with its ID. CxMsgType, CxMsgID and CxMsgData answer these messages. Beam68 opens its
launcher window this way.

## DOS list and openurl.library: DefBrowser (2026-12-08)

- `NextDosEntry` was answered by the --mount handler bridge with 0 before the DOS list was looked at,
  so programs that walk the list (DefBrowser: volumes, then devices, then assigns) saw nothing. Now only
  `FindDosEntry` of a device goes to the bridge first; everything else walks the list LockDosList built.
- Each AROS handler has a guest port of its own in `dol_Task` (the bridge's proxy, so DoPkt on it
  reaches the handler); a volume and its device share it. Programs name a volume by its device
  that way (DefBrowser shows `HFS0:Network/AWeb_APL/AWeb`). Before, every entry had the same port.
- A library the HLE only has as a placeholder (qrx_mos_stubs.c: no functions) yields to a 68k file
  of that name: `openurl.library` 7.18 (68k, public domain/LGPL) comes from Aminet via
  `tools/armithlon/fetch-libs68.sh` into SYS:Libs68k and is opened instead of the stub.
- `--tracelib dos.library` also logs LockDosList (with the list), NextDosEntry and FindDosEntry.
- JPEG pictures: build64.sh now builds libjpeg (build_jpeg.sh) once and links it into QRXOS3 too, not
  only QRXOS4, so NewDTObject reads JPEG files (LumiGram's chat background).

## Console, RawDoFmt, sockets: bebboget (2026-12-09)

bebboget (comm/net, own TLS 1.3 over bsdsocket) downloads in the QRXDesktop guest; bebboget00 (68000)
too. What it needed:

- `RawDoFmt` with a 68k PutChProc: the procedure advances A3 itself (`move.b d0,(a3)+`); the A3 it
  leaves is kept for the next character (`call68_a3`). Before, every character landed on the same
  byte and `-?` grew its buffer without end.
- `SetMode(fh, mode)` (-426): raw mode on the shell's console (AROS: `SetMode` on `Input()`/`Output()`).
- `Write(Input(), ...)`: on AmigaOS the shell's console is one handle both ways; bebboget sends the
  window-size query `CSI 0 SP q` to `Input()` and waits for the answer with `WaitForChar`. That write now
  goes to the console; before it stayed in stdin's FILE until the process ended, and the console's
  answer then sat in the shell's input, which waited for a line end.
- `shutdown()` shuts a direction once; at program end the sockets the program left open are closed and
  bsdsocket.library is closed (as `CloseLibrary` does for an opener on AmigaOS).
- Test certificates (os3-tests/discord/mkcerts.py) end in 2037: bebboget's TLS reads the dates
  with a 32-bit `time_t`, a certificate valid until 2049 counts as expired.

## Input() buffer, Seek, NP_ExitData: bebbossh (2026-12-09)

bebbossh, bebboscp and bebbosshkeygen (comm/net, libcryptossh.library in Libs68k) work in the
QRXDesktop guest against OpenSSH. What they needed:

- The argument line in `Input()`'s buffer: AmigaOS' RunCommand leaves it there, so `FGetC`, `FGets`
  and `FRead` on `Input()` read it first, and `Flush(Input())` or `ReadArgs` drops it. bebbossh reads a
  character and flushes at start, so that its "yes" prompt reads what the user types next. Before, the
  `FGetC` waited on the console for a line (in a script: for good). `Read()` (unbuffered) does not see
  the line.
- `Seek` past the end of a file fails with ERROR_SEEK_ERROR, and the position stays, as on FFS/SFS
  (AmigaOS 3 programs only; MorphOS programs keep the positions past the end that sqlite needs).
  bebbossh seeks +1 in an empty known_hosts and then writes at 0; before, the file started with a 0 byte.
- `CreateNewProc` takes `NP_ExitData` (pr_ExitData +200) and `NP_ExitCode` (+196). bebbosshd's shell
  task finds its channel in pr_ExitData.
- Host build: `WaitSelect` widens nfds to the open sockets below 64. A stack numbers an opener's
  sockets from 0, Linux from 3, and bebbosshd passes nfds 1 for its first socket.

Open: bebbosshd runs a command with native `SystemTags` and NIL: for input and output. Its own
filehandles (fh_Type = a port in the guest, a packet console with ACTION_WAIT_CHAR...) would need a
native handler that forwards to that port while the guest keeps running.

## Program gadgets, VBeamPos, ENVARC: BitSkim (2026-12-09)

- A program's own `struct Gadget` (a boolean gadget it filled in itself, with Images, Borders or
  IntuiTexts) is rebuilt on the host when it is a GadTools gadget's `previous`, is in a window's
  gadget list (`WA_Gadgets`, NewWindow) or goes to `AddGList`/`AddGadget`. The host list follows the
  guest's links. BitSkim hangs its arrow buttons behind the GadTools context. Before, `CreateGadgetA`
  refused a `previous` it did not know, and BitSkim quit. Proportional and string gadgets of the
  program's own are not rebuilt yet (logged with --trace).
- graphics `VBeamPos` (-384): the beam line of a PAL frame from the clock.
- QRX OS One 64 assigns `ENVARC:` to SYS:Prefs/Env-Archive and copies it to ENV: at boot, as AmigaOS
  does (build-qrxos64.sh). Programs that keep settings there (BitSkim, bebbossh) now find it.


## NP_Arguments in A0/D0: AmiDuke (2026-12-09)

A process created by CreateNewProc with NP_Entry and NP_Arguments starts
with the argument line in A0 and its length in D0, as on AmigaOS. The SDL
port in AmiDuke passes its thread data as a decimal pointer in that line
and parses it with strtol(A0). With the registers at zero, the thread
jumped into its own Task structure ("instruction 0048 c9d0 is not
supported"). Both AmiDuke builds now start and stop at the missing
DUKE3D.GRP.

## Keyboard, joystick, CIA TOD; blitter in the guest engine: Bruce (2026-12-09)

- **Blitter in the guest:** the blitter runs inside the 68k core (qrx_amiga_chips.h). The 68k door
  of the host engine executes it, so `qrx_ec64_run` has to be built from a source tree that has it.
  An engine from before 2026-12-08 skipped every blit. In Bruce, the second screen buffer still held
  the ADPCM samples decoded into it as scratch: noise behind the menu.
- **Keyboard for programs that read the chips:** when QRXOS3 opens its own screen for the chips'
  picture, it puts a borderless backdrop window behind the picture to take RAWKEY and the mouse
  buttons. Keys from the program's own windows go into the same queue. Each frame delivers one key:
  - CIA-A's serial register `$BFEC01` gets the code as the keyboard sends it (inverted, rotated
    left, bit 0 set for key up).
  - SP is set in the ICR and PORTS in INTREQ.
  - The key goes to the program's own level 2 handler (VBR + `$68`, when INTENA enables PORTS), or
    else to ciaa.resource's SP interrupt.
- **Mouse buttons and joystick:** the left mouse button is /FIR0 in CIA-A's PRA, the right one bit
  10 of POTGOR. The cursor keys act as a joystick in port 2 (JOY1DAT) and either Alt key as its fire
  button (/FIR1). The joystick state follows the delivered keys, so a short tap holds for a frame.
- **CIA TOD:** CIA-A's TOD counts the vertical blanks (50 a second) and CIA-B's counts the lines
  (15625 a second). A value the program writes, with CRB's ALARM bit clear, counts on from there.
  Bruce's main loop waits for CIA-A's TOD to change.
- **Testing without a screen:** `QRX_OS3_KEYS="3:0x44,3.1:0xc4"` sends raw keys at those times (in
  seconds). `QRX_OCS_PPM=file` writes every 50th chip frame as a PPM.

## VERTB without a handler, INTREQ at once, ICR read-clear: La noche más corta (2026-12-09)

- **VERTB without a handler:** VERTB is now set in INTREQR every 20 ms even when the program has no
  level 3 handler of its own. La noche más corta waits for frames by clearing VERTB in INTREQ and
  polling INTREQR.
- **INTENA and INTREQ at once:** the core (qrx_amiga_chips.h) applies set and clear writes to
  INTENAR and INTREQR as soon as they are written, not on QRXOS3's next look at the chip registers.
  A "clear, then poll" loop therefore no longer sees the old bit.
- **ICR read-clear:** reading a CIA's ICR ($BFED01, $BFDD00) clears it, as on the 8520 (in the
  core's rd). A key's SP is seen once; before this, a program that polls the ICR read the same key
  every frame until the key-up arrived.
- Both core changes need the guest engine `qrx_ec64_run` rebuilt.

## input.device handlers, mouse counters, superhires HAM: BlockQuest (2026-12-09)

- **input.device handlers:** IND_ADDHANDLER and IND_REMHANDLER keep the handlers (struct
  Interrupt) in priority order. Every frame QRXOS3 sends them the new key (IECLASS_RAWKEY), the
  mouse's movement (IECLASS_RAWMOUSE with IEQUALIFIER_RELATIVEMOUSE) and button changes
  (IECODE_LBUTTON/RBUTTON) as an InputEvent chain. Each handler gets A0 = the events and A1 =
  is_Data, and returns the chain it passes on in D0.
- **Mouse for programs with their own windows:** while handlers are installed, the program's host
  windows also report MOUSEBUTTONS and MOUSEMOVE. The handlers get these; the program gets them
  only if it asked for those IDCMP classes. The movement comes from the change in pointer position.
- **Mouse on the chips' screen:** the backdrop input window now also goes on a screen the program
  opened itself, as long as the program has no window there. It reports the movement as
  DELTAMOVE, which counts on in JOY0DAT's counters (the mouse in port 1).
- **Superhires HAM:** both superhires pixels of each hires pixel now go through HAM's hold, and the
  two are shown blended. BlockQuest's HAM7 sets one colour component per superhires pixel;
  sampling only every other pixel had lost the green.
- **Testing without a screen:** `QRX_OS3_MOUSE="seconds:dx:dy:buttons,..."` moves the mouse and
  sets its buttons (bit 0 left, bit 1 right) at those times.

## cybergraphics WriteLUTPixelArray: Grafx2 (2026-12-09)

Grafx2 2.9 (SDL 1.2 backend on an RTG screen) draws its 8-bit screen with
`WriteLUTPixelArray` (LVO -198: src A0, srcx D0, srcy D1, srcmod D2, rp A1, ctable A2,
destx D3, desty D4, width D5, height D6, format D7). The HLE (qrx_mos_gui.c,
`c_writelutpixelarray`) supports CTABFMT_XRGB8 (0): every index is looked up in the
guest's big-endian ULONG table, whose bytes are already A,R,G,B in memory, and the
row is written with `WritePixelArray(RECTFMT_ARGB)`. In the QRXDesktop guest the main
window shows the toolbar, the palette and the info dialog
([picture](aminet/grafx2-qrxos3-qrxdesktop.png)).

BlockQuest's RTG version accepts the mouse click in the guest and gets to
"Generating the world..." (the bar is almost full at about 180 s of guest time).

## a-graph (2026-12-09)

a-graph 0.9.5 opens its own 24-bit RTG screen in the guest, shows the start page,
the "New Document" dialog (a click on "New file") and, after "Create", the editor
with its tool bar, layers and colour picker
([picture](aminet/a-graph-qrxos3.png)). The only things that were missing were
intuition `ShowTitle` (LVO -282, passed to the host screen) and `SetWindowPointerA`
(LVO -816, a no-op: the host pointer stays).

## FormatDate, pen getters, area fill: Trasfondo (2026-12-09)

- locale.library `FormatDate` (LVO -60): the template goes through `strftime` (English names;
  `%q`/`%Q` are the hours without a leading zero). Each character and then the final NUL go to
  the guest's putCharFunc hook (A0 hook, A2 locale, A1 character), as in AmigaOS.
- graphics.library `GetAPen`/`GetBPen`/`GetDrMd`/`GetOutlinePen` (LVOs -858 … -876) read the
  guest RastPort's own fields (FgPen 25, BgPen 26, DrawMode 28, AOlPen 27).
- graphics.library area fill: `InitArea` (-282) sets up the guest's AreaInfo over its own buffer.
  `AreaMove`/`AreaDraw`/`AreaEllipse` (-252/-258/-186) collect the vertices there.
  `AreaEnd` (-264) replays them on the native RastPort with the host's area fill and a TmpRas
  the size of the bitmap.
- layers.library `InstallLayerInfoHook` (-204) is a no-op that returns the old hook (none).

TrasfondoPanel (Trasfondo's panel with clock, calendar and notifications) draws in the guest
([picture](aminet/batch2-2026-12-09-qrxos3.png), right). The same session also checked
AMP, AmiNeoGeo, AmiArcadia, AmiMSX, Wzonka-Lad, GoMenuHint, Herald, Lupa, AmiSnip,
AmiGameBoyCE and JMRIController in the guest; they needed no change. The commodities
(Herald, Lupa, AmiSnip) show their window with `--cx-popup`.

## expansion.library, AddMemHandler, ObtainDataTypeA: Identify, AmbianceMC (2026-12-09)

- expansion.library (qrx_mos_os3libs.c, v40) describes a system without Zorro boards.
  ExpansionBase's BoardList (+60) is an empty list (made in `make_library`), `FindConfigDev`
  finds nothing, `AllocConfigDev`/`FreeConfigDev` allocate and free a 68-byte ConfigDev, and
  the other vectors return 0. identify.library would not initialise without it, and AmbianceMC
  opens it at start.
- exec `AddMemHandler`/`RemMemHandler` (-774/-780) are no-ops.
- datatypes `ObtainDataTypeA`/`ReleaseDataType` (-36/-42) answer 0 ("no DataType records").

Identify's ListExp, Guru and Function run in the guest. AmbianceMC's interface works with
the cursor keys ([picture](aminet/ambiancemc-qrxos3.png)).

## NList hooks and methods, Execute, console task: ZodiTV (2026-12-09)

- MUI bridge (qrx_mos_mui.c): NList.mcc's classic hooks get List's arguments. Those are
  `MUIA_NList_DisplayHook`/`ConstructHook`/`DestructHook`/`CompareHook`, 0x9d510050 to
  0x9d510053; for the display hook, array[-1] holds the entry position as an IPTR.
  `MUIM_NList_InsertSingle`/`Insert`/`GetEntry` (0x9d510076/75/74) are translated like
  List's (Insert with Flags after Pos). Before this, the entry's guest address reached NList
  as a number, and QRXOS3 failed with a privilege violation as soon as the list drew it.
  `MUIA_NList_Format` is a string.
- dos `Execute` (-222) runs the command synchronously through `SystemTagList`, with NIL:
  streams. `GetConsoleTask`/`SetConsoleTask`/`GetFileSysTask`/`SetFileSysTask`
  (-510 … -528) are the process fields pr_ConsoleTask (164) and pr_FileSystemTask (168).
- QRX OS One 64 has to ship TextEditor.mcc in SYS:Classes/Zune. build-linux.sh builds it
  and build-qrxos64.sh copies all of Classes/Zune; an older image may lack it.

ZodiTV opens its main window in the guest ([picture](aminet/zoditv-qrxos3.png)).

## The program's windows in LockIBase's screens: EdgeSnap (2026-12-09)

`LockIBase` now also fills in the window chain of the screens it mirrors into the guest
IntuitionBase (ActiveScreen 56, FirstScreen 60): Screen+4 (FirstWindow) and Window+0
(NextWindow) link the program's own windows on that screen, in the order they were opened.
Other programs' windows are not in its memory and are left out. edgesnap.library (MorphOS)
validates windows this way; before, every window of its test program was "stale". Now
esnaptest passes all checks except those about stacking order ("a window behind A and B").

## Text counts are UWORDs: PSBShot (2026-12-09)

graphics `Text`, `TextLength` and `TextExtent` take their count in D0 as a UWORD, as in
AmigaOS. PSBShotGUI-GT leaves garbage in D0's upper half (`ffff000b`). The HLE checked
the whole 32-bit value as a string length, so it measured every label as 0 pixels wide,
and the GadTools gadgets ended up on top of their labels.
([picture](aminet/psbshot-qrxos3.png) after the fix.)

## 16-bit screens on the 32-bit display: ZeldaROTH (2026-12-09)

The native display only has 32-bit modes. A program that opens a 15/16-bit screen there now sees
16-bit memory (R5G6B5, big endian) instead of the host's ARGB32, so SDL draws in its own format
and does not convert every pixel in 68k code (ZeldaROTH's AMMX-libSDL ran at about one frame per
second in its logo before). The screen's bitmap and the bitmaps allocated as its friends (or with
`BMF_SPECIALFMT` and `PIXFMT_RGB16`) are marked (`bm16` in qrx_mos_gui.c): their guest shadow has two
bytes per pixel and is converted to and from ARGB when it is synced with the host bitmap;
`LockBitMap`, `GetCyberMapAttr` (PIXFMT_RGB16, BPPIX 2, DEPTH 16, XMOD width×2) and RECTFMT_RAW
`WritePixelArray`/`ReadPixelArray` answer for 16 bits. `GetCyberIDAttr` reports RGB16/16/2 for the
display mode of the open 16-bit screen, because SDL builds its pixel masks from the mode's format,
not the bitmap's. `QRX_OS3_NO16` turns this off. ZeldaROTH now shows its logo, title and player
select in the right colours, plays its AHI music and reacts to the keyboard
([title](aminet/zeldaroth-qrxos3.png), [menu](aminet/zeldaroth-menu-qrxos3.png)).

## Arne volume and string gadgets: Monster Smash, DOpus4Vamp (2026-12-09)

Arne's AUDxVOL ($DFF4x8, left byte, right byte) is mixed on Paula's scale: $40 is full, more is
full too. Monster Smash scales its voices to a maximum and writes at most about $1C per side;
read as 0-255, its effects played at a tenth and its music at 1 %. The scale is inferred from
the program (the SAGA documentation was not reachable from here).

The programs' own string gadgets (GTYP_STRGADGET with a StringInfo, not GadTools') are rebuilt on
the host like their boolean gadgets: a host StringInfo with its own buffers, the StringExtend
pens when GFLG_STRINGEXTEND is set (the font stays the window's). The guest's text goes to the
host on AddGList, RefreshGList and RefreshGadgets, and back (buffer, positions, LongInt) with
every IDCMP message about the gadget. DOpus4Vamp's path fields show the directory now
([picture](aminet/dopus4vamp-qrxos3.png)). Its lists were never broken: it starts without a
directory, and its drive buttons read one. Proportional gadgets are still the program's own.
`QRX_MOS_GADLOG=1` logs every imported gadget.

## DOS list: RAM: for file managers (2026-12-09)

LittleFile lists a device only when a volume with the same `dol_Task` exists. AROS mounts the
RAM handler's volume ("RAM Disk") on first access, so the list built by `LockDosList` had the
RAM device without a volume and LittleFile showed only HFS0: and the assigns. `dl_build`
(QRXOS3) and `d_lockdoslist` (QRXMorphOS) now lock and unlock `RAM:` once before reading the
system list. QRXMorphOS also gives each host handler its own guest port (`dl_port`), as QRXOS3
already did, so a device and its volume can be paired.

## Shared UserPort, system requesters, project icons: CrylicEdit 1.5, AmiPCEngine 2.7 (2026-12-15)

CrylicEdit 1.5 opens its editor window without IDCMP, puts its own port into `wd_UserPort` and
then calls `ModifyIDCMP` (the shared-port idiom). It checks afterwards that `wd_UserPort` is
still its port. `ModifyIDCMP` used to put a new port of its own there, so CrylicEdit closed the
window and reported "Not enough memory or system resources to create the editor window".
`ModifyIDCMP` now keeps a port the program has set, marked `OF_USERPORT` like a port passed to
`OpenWindowTagList`, so `CloseWindow` removes only that window's messages and leaves the port.

That message needed `BuildEasyRequestArgs`, which was missing. `BuildEasyRequestArgs`,
`SysReqHandler` and `FreeSysRequest` are now in intuition:
- The requester is answered at once, as `EasyRequestArgs` is.
- Results 0 and 1 go back unchanged; `SysReqHandler` passes them through as on AmigaOS.
- Any other gadget number goes back as a small stand-in window whose UserPort is already
  signalled.

`C:QRXOS3 --wb PROGRAM FILE...` now starts PROGRAM from the Workbench with each FILE as another
WBArg (lock of its drawer and its name), like a double click on a project icon. AmiPCEngine 2.7
reads its `RTG` ToolType from the `RTG` project icon this way (`C:QRXOS3 --wb AGA RTG`). From a
Shell, `C:QRXOS3 AGA Homebrew/PadTest.pce RTG` runs a HuCard on the RTG screen.

## Lamp.mcc, NList subclasses: LumiSMB 1.0 (2026-12-15)

LumiSMB's status lamps are `Lamp.mcc`. AROS has it in its own tree
(`workbench/classes/zune/lamp`), and it is now built with the other Zune classes in
`tools/armithlon/aros-qrx/build-linux.sh` and installed to `SYS:Classes/Zune/Lamp.mcc`.

LumiSMB subclasses NList and implements `MUIM_NList_Construct` and `MUIM_NList_Display` itself.
The bridge now translates both methods:
- **Display** (entry, position, strings, preparses): the guest gets 32-bit copies of both arrays.
  The position sits in front of the strings, as in Zune List's array. What the program writes
  goes back to the host arrays, and what NList's own Display writes after a super call goes to
  the guest's copies.
- **Construct**: the entry returned by the guest becomes a host pointer, as the result of
  `MUIA_NList_ConstructHook` already does.

LumiSMB still stops with a bus error in the first list display after these changes (open).

## Verschachteltes Warten, NList-Hook2, neue Funktionen (2026-12-15)

- `Wait`/`WaitPort` innerhalb eines verschachtelten 68k-Aufrufs (Init/Open einer 68k-Disk-Library, Hook, Dispatcher) lassen jetzt die anderen Tasks laufen (`nested_run`, wie in QRXMorphOS). Bisher kehrte `WaitPort` sofort leer zurück. dopus5.library löschte daraufhin seinen Port, und die spätere `ReplyMsg` von DO_LAUNCHER schrieb in freigegebenen Speicher: die AddTail-Abstürze von Directory Opus 5 (OS3).
- NList: `MUIA_NList_CompareHook2/ConstructHook2/DestructHook2/DisplayHook2` (0x9d5100FB–FE) bekommen ihre `struct NList_*Message` als 32-Bit-Gastkopie; was der Display-Hook schreibt, geht als Host-Strings zurück.
- Ein Host-Zeiger in den Gastspeicher als Methodenergebnis (z. B. der Eintrag aus NLists Construct-Supermethode) wird als Gastadresse zurückgegeben, nicht auf 32 Bit abgeschnitten. LumiFTP zeigt damit seine lokale Dateiliste.
- graphics `AskFont` (-474), dos `FindVar` (-918, liest die Umgebungsvariable `QRXMOS_<name>`), `strgclass`/`propgclass` als Superklassen für `MakeClass`.
- `QRXOS3 --log DATEI` leitet die Meldungen (stderr) in eine Datei um, auch bei `Run >NIL:`.

## Directory Opus 5.107: LibList, Shared-Semaphoren, RastPort-Kopien (2026-12-15)

- **68k-Bibliotheken in `SysBase->LibList`:** Von Disk geladene Bibliotheken (`OpenLibrary`, `AddLibrary`) stehen jetzt in der Bibliotheksliste von exec.
  - DOpus 5 patcht `OpenWindowTagList` per `SetFunction`. Der Patch sucht `dopus5.library` mit `FindName` in der LibList.
  - Ohne Eintrag kehrte der Patch zurück, ohne ein Fenster zu öffnen.
- **`OM_ADDTAIL`/`OM_REMOVE` auf MUI/BOOPSI-Proxies:** Die Gastliste übernimmt den MinNode 12 Bytes vor dem Proxy, wie bei rootclass. Das passt zu `NextObject`.
  - Vorher bekam das Host-Objekt den Gast-Listenzeiger und schrieb an eine falsche Adresse (Absturz in QRXOS3).
- **Neue dos-Funktionen:**
  - `GetDeviceProc`/`FreeDeviceProc`: DevProc mit dem Handler-Port der HLE und einem Lock auf die Wurzel.
  - `DoPkt` auf diesen Port: `ACTION_IS_FILESYSTEM`, `ACTION_DISK_INFO`, `ACTION_INFO`.
- **Neue graphics-Funktion:** `XorRectRegion`.
- **`ObtainSemaphoreShared` und `AttemptSemaphoreShared` sind jetzt echt shared**, auch im Fast-Path:
  - Leser lassen `ss_Owner` auf NULL, `ss_NestCount` zählt sie.
  - Der Lister und der Haupttask von DOpus halten dieselbe Liste shared und schicken sich dabei Nachrichten. Vorher blieb der Lister deshalb auf „BUSY“.
- **Kopien von `Window->RPort`:** Eine solche Kopie trägt als `rp_Layer` den WLayer-Token des Fensters. Sie zeichnet jetzt in den Layer des Fensters statt in Bildschirmkoordinaten.
- **Planare Bitmaps:**
  - Ein Plane-Zeiger 0 gilt jetzt als Plane aus 0-Bits, -1 als Plane aus 1-Bits.
  - `InitBitMap` auf dieselbe Struktur übernimmt die neue Tiefe.
- **Stand:** DOpus 5.107 (OS3) läuft mit eigenem Screen, Lister (Name/Größe/Datum/Rechte), Button-Bank und Geräteleiste.
  - Die Toolbar-Bilder des Listers sind noch verrauscht.
- **Image2PDF 2.12 (RapaGUI):** Ein `MUIA_Cycle_Entries`, das an den Dispatcher einer Gast-Unterklasse geht (`OM_NEW`), ist jetzt wieder ein Array von Gast-Strings.
  - Vorher bekam der Dispatcher den Zeiger auf das Host-Array. Sein `DoSuperNew` las ihn als leeres Array, und die Cycles hatten keine Beschriftung.
  - MUILOG zeigt String-Arrays jetzt mit ihren ersten Einträgen.

## Picasso96-Bildschirme mit 8 Bit: Blackflow, FireFront (2026-12-16)

Bisher beantwortete QRXOS3 `p96OpenScreenTagList` und `p96BestModeIDTagList` mit 0. Programme,
die einen eigenen RTG-Bildschirm brauchen, gaben deshalb auf. Die QRXOS3-Brücke
(`qrx_os3_bridge.c`, `os3_p96`) behandelt diese Aufrufe jetzt selbst; QRXOS4 behält seine Fenster
auf der Workbench.

- **p96BestModeIDTagList:** fragt cybergraphics' `BestCModeIDTagList` nach Breite, Höhe und
  Tiefe. Ein Bildschirm auf diesem Modus wird damit ein Chunky-Bildschirm.
- **p96OpenScreenTagList:** öffnet einen intuition-Bildschirm. Die P96SA_-Tags werden als SA_-Tags
  weitergegeben; bis `P96SA_DClip` haben beide dieselbe Reihenfolge, die übrigen werden einzeln
  zugeordnet, `P96SA_RGBFormat` entfällt. `p96CloseScreen` ruft `CloseScreen`.
- **p96GetModeIDAttr / p96GetBitMapAttr:** melden für diesen Modus und die BitMaps von
  8-Bit-Bildschirmen 8 Bit mit Farbtabelle (`RGBFB_CLUT`).
- **p96AllocBitMap (bis 8 Bit, NONE oder CLUT):** wird zu graphics' `AllocBitMap`. Damit arbeiten
  `BltBitMap`, `WritePixel` und RastPorts darauf wie auf jeder anderen BitMap.
  `p96LockBitMap` liefert für diese BitMaps 0, die Programme zeichnen dann über graphics.

Ergebnis:

- **Blackflow – Oil & Industry (Demo 0.9.3):** läuft mit 40–45 Bildern/s. Getestet bis zur
  Sprachauswahl und Firmenauswahl.
- **FireFront Final:** öffnet seinen 800x600-Bildschirm und lädt Ton und Grafik. Zuerst schrieb
  es seine Bilder Punkt für Punkt mit `WritePixel` (etwa 3 ms pro Aufruf), nach 3 Minuten war
  noch kein Titelbild zu sehen. Mit den Änderungen der Aminet/QRXMorphOS-Session (a11fb351:
  CLUT-P96-Bitmaps über WriteChunkyPixels) steht das Titelbild nach 0,3 s; Sprachauswahl und
  Ladebalken laufen. Die Ladephase ist magenta (Palettenindex 0).

Beide Spiele melden „AmigaOS 4 erkannt“, weil exec Version 51 meldet, und fragen dann nach der
Auflösung.

## 68k-Picture-Datatypes: Lumi-Datatypes, pdfpic (2026-12-19)

Bisher dekodierte QRXOS3s `datatypes.library` nur PNG, JPEG und IFF ILBM selbst. 68k-Datatype-Klassen
wurden nicht geladen. Jetzt kann `NewDTObjectA` jede 68k-Picture-Klasse nutzen
(`qrx_os3_dt68.c`):

- **Deskriptoren:** In `SYS:Devs/DataTypes68k/` (und `PROGDIR:Devs/DataTypes/`) wird jede Datei
  `FORM DTYP` gelesen; berücksichtigt wird nur die Gruppe `pict`. Aus `DTHD` kommen Basisname,
  Maske, Flags (`DTF_CASE`) und Priorität.
- **Erkennungscode:** Ein `DTCD`-Chunk ist eine eigene HUNK-Datei. Sie wird geladen und mit
  einem `DTHookContext` aufgerufen (SysBase, DOSBase, IFFParse, Utility, Lock, FIB, Dateihandle,
  die ersten 1024 Bytes). pdfpic liest dabei selbst mit `Seek`/`Read` in der Datei.
- **Klasse:** Die Klasse kommt aus `datatypes/<basename>.datatype`, also aus `SYS:Classes68k/DataTypes/`
  über `qrx_os3_open68`. `ObtainEngine` (-30) gibt die Klasse, `NewObjectA` erhält `DTA_SourceType`,
  `DTA_Handle` und `DTA_Name` (bzw. `DTA_SourceAddress`/`DTA_SourceSize` für `DTST_MEMORY`).
- **picture.datatype:** eine eingebaute BOOPSI-Klasse (`B_PICDT` in `qrx_os4_boopsi.c`) unter
  gadgetclass. Sie ist auch eine HLE-Library `picture.datatype` (Version 45): `ObtainEngine` und
  `cl_Class` liefern die Klasse, `MakeClass(…, "picture.datatype", …)` findet sie öffentlich.
  - Sie verwaltet BitMapHeader, ColorRegisters/CRegs/GRegs und die Quelle.
  - Sie nimmt `PDTM_WRITEPIXELARRAY` in allen V43-Formaten an (RGB, RGBA, ARGB, LUT8, GREY8).
  - Eine planare `PDTA_BitMap` mit bis zu 8 Ebenen wird über die Farbregister gewandelt.
- **Aufrufe der Unterklasse:** `GetDTAttrsA`, `SetDTAttrsA` und `DoDTMethodA` auf ihrem eigenen
  Objekt werden zu `OM_GET`, `OM_SET` bzw. zur Methode über die Klassenkette.
- **Ergebnis:** Fertige Bilder werden zu einem gewöhnlichen Bildobjekt von `qrx_os4_gfx.c` (ARGB),
  das 68k-Objekt wird verworfen. Alles Weitere (`PDTA_DestBitMap`, `PDTM_READPIXELARRAY`, Zeichnen)
  läuft deshalb wie bei PNG.

Mit einem 68k-Testprogramm (`NewDTObjectA` + `GetDTAttrsA(PDTA_BitMapHeader)`) auf dem Host
geprüft, die erste Pixelfarbe stimmt jeweils:

- **Lumi-Datatypes 47.x (Aminet util/dtype):** BMP, GIF, PCX, TGA, TIFF, WebP und SVG.
- **pdfpic.datatype (PDFDatatype 1.12):** eine PDF-Seite, die nur aus einem Flate-Bild besteht.
  Seiten mit JPEG-Bild (DCTDecode) lehnt pdfpics Erkennungscode ab.

`fetch-libs68.sh` legt die zwölf Lumi-Klassen (68020) und pdfpic nach `Classes68k/DataTypes`, ihre
Deskriptoren nach `DataTypes68k` (→ `SYS:Devs/DataTypes68k`) und die Readmes nach
`Libs68k/Licenses`.

Text-Datatypes (`text.datatype`-Unterklassen wie `pdf.datatype` und `markdown.datatype`) gehen
noch nicht.

**DTView2 1.7 im Gast:** zeigt WebP (LumiWebP bzw. webpdt 45.4), GIF (LumiGIF) und eine PDF-Bildseite
(pdfpic). Dafür kamen dazu:

- **ObtainDataTypeA:** liefert einen `struct DataType`. Zuerst werden die eingebauten Formate geprüft
  (PNG, JPEG, ILBM, 8SVX), dann die 68k-Deskriptoren mit Maske und Erkennungscode. Der Eintrag
  hat `dtn_Header` mit Name, Basisname, Gruppe und ID. `ReleaseDataType` gibt ihn frei.
- **AddDTObject:** zeichnet das Bild sofort in die Box des Gadgets. Die Box kommt aus GA_Left/Top/
  Width/Height bzw. GA_Rel…; die Tags werden bei `NewDTObjectA` und `SetDTAttrsA` gelesen. Danach
  schickt `AddDTObject` `IDCMP_IDCMPUPDATE` mit `DTA_Busy` 0 und `DTA_Sync` 1
  (`qrx_mos_gui_post`); DTView2 wartet auf diese Meldung.
- **RefreshDTObjectA, DrawDTObjectA, RemoveDTObject:** `RemoveDTObject` liegt auf demselben Vektor
  (-96) wie der h_Entry der Bildklasse. Unterschieden wird über A0: Steht dort die Klasse, ist es
  ein Methodenaufruf.
- **DTA_NominalVert:** ist `DTA_Dummy+124`, nicht +126. DTView2 teilte durch die falsche 0.
  `DTA_VisibleVert/Horiz` und `DTA_TotalVert/Horiz` liefern jetzt die Bildgröße.
- **Reihenfolge der Deskriptoren:** bei gleicher Priorität gilt die Lesereihenfolge.
  `PROGDIR:Devs/DataTypes` wird zuerst gelesen, ein Programm kann also eigene Datatypes
  mitbringen.

**Screen.FirstGadget:** Der Spiegel eines Bildschirms für 68k-Programme hat jetzt in
`FirstGadget` (Offset 326) eine Kopie des Tiefen-Gadgets (`GTYP_SDEPTH`, Größe vom echten
Gadget). DTView2 sucht in dieser Liste nach der Größe der Titelleiste und lief vorher in einer
Endlosschleife.

## Blits zwischen eigenen planaren Bitmaps und Truecolor-Bildschirmen: ATcadMax (2026-12-19)

ATcadMax 3.35 (gfx/edit, 2D-CAD) bittet um einen 8-Bit-Bildschirm (UAE 1280x720). QRXOS3 öffnet
dafür den eigenen 24-Bit-Modus des Displays. Seine Symbolleisten lädt das Programm aus `.bar`-Dateien in
eigene planare 3-Bit-Bitmaps (`InitBitMap`, Planes im Chip-RAM) und kopiert sie mit `ClipBlit` in
die Fenster. Den Hintergrund unter seinen Dialogen sichert es mit `ClipBlit` in eine solche Bitmap
und stellt ihn danach wieder her.

- **Pens über die Palette (`pl_blit`):** AROS nimmt beim Blit zwischen einer planaren Bitmap und
  einer Truecolor-Bitmap die Pen-Nummer als Pixelwert bzw. die unteren Bits des Pixelwerts als Pen.
  Unter AmigaOS sind beide Seiten Pens. `ClipBlit` und `BltBitMapRastPort` rechnen jetzt selbst um,
  wenn eine Seite eine planare Bitmap des Programms ist und die andere ein Bildschirm mit mehr als
  8 Bit: Pens werden über die Farbtabelle des Bildschirms zu Farben und Farben zum nächstgelegenen
  Pen. Der Minterm wird Bit für Bit auf die Pens angewendet. Gelesen und geschrieben wird über eine
  Hilfs-Bitmap mit graphics' eigenen Blits, damit auch verdeckte Teile von Smart-Refresh-Fenstern
  stimmen. Vorher blieb nach dem Schließen des Versionsdialogs ein rotes Rechteck stehen
  (Navy 0x000026 → Pen 6 = Rot).
- **Backfill der Bildschirme von Programmen:** Was ein geschlossenes Fenster auf dem Bildschirm
  selbst freilegt, füllt AROS jetzt mit Farbe 0 (`InstallLayerInfoHook(LAYERS_BACKFILL)`) statt mit
  der Akzentfarbe von QRX OS One.

Offen: Die Symbole der Leisten fehlen weiterhin, man sieht nur die Rahmen. Der Bildschirm ist ein
emulierter planarer Bildschirm (`planar_open`). Fenster an der Bildschirmecke zeichnen in die Planes,
Fenster mit Versatz (die Leisten bei y=12) direkt auf den Host. `planar_show` malt bei jeder Änderung
der Planes das ganze Bild über den Bildschirm-RastPort und überschreibt dabei die direkt gezeichneten
Fensterinhalte. Ein Versuch mit eigenen Layern pro Fenster auf den Planes hat das nicht gelöst; ohne
Planar-Emulation (`QRX_OS3_NOPLANAR`) bleibt ATcadMax nach `OpenScreen` stehen.

## FireFront: all Picasso96 BitMaps through graphics (2026-12-19)

The QRXOS3 bridge kept at most 64 BitMaps from `p96AllocBitMap` (8 bits, CLUT) as graphics
BitMaps. FireFront allocates about 190: a frame of each unit and of each explosion gets its own
(87x87, 111x111...). From the 65th on, a BitMap became an ARGB BitMap of `qrx_os4_gfx.c`.
`p96WritePixelArray` wrote grey into it, and ReadPixel then did not read back the pens the game
had written. The game's check after writing failed, so it set the picture again pixel by pixel
with `WritePixel` (tileset 28 s, explosions 20 s). The table now holds 1024 BitMaps
(`P96_MAXBM`). The QRXMorphOS session made the same change at the same time (d64d0fe5). Its
version also forgets the ARGB BitMaps of `qrx_os4_gfx.c` once they are freed.

In a traced run, all 192 BitMaps and 108 `p96WritePixelArray` calls go to graphics BitMaps, with
no `WritePixel` at all (before: about 255,000 calls). In QRX OS One 64 the game is on screen about
95 s after the start, boot included (before: about 160 s). The magenta loading phase and HUD
background came from the same limit (pen 0 of the ARGB BitMaps); the HUD now shows its dark colours.

## Verschachtelte PushMethod in Notifys: LumiSMB (2026-12-19)

LumiSMB meldet Zustandswechsel mit
`MUIM_Notify(attr, val, app, 6, MUIM_Application_PushMethod, app, 3, MUIM_CallHook, hook, arg)`.
`method_to_host` übersetzte nur die äußere Methode (PushMethod); der Hook der geschobenen
`MUIM_CallHook`-Nachricht blieb ein roher 68k-Zeiger. Feuerte der Notify, rief Zunes
`Notify__MUIM_CallHook` → `CallHookPkt` ein `h_Entry` aus Gastspeicher im Host-Layout auf
(Bus-Error an einer Müll-Adresse wie 0x436b06157c). Jetzt übersetzt `method_to_host` eine
PushMethod rekursiv: Ziel, Anzahl, dann die geschobene Methode mit ihren eigenen Regeln
(CallHook-Hook → `host_hook`). LumiSMB startet danach seinen Server (Port 445, WS-Discovery,
mDNS, NetBIOS).

Fehlersuche bei Host-Abstürzen von QRXOS3 (Software Failure mit Task „C:QRXOS3“): den Kernel
mit `faultdump` in der Kommandozeile starten (`--cmdline "econsole-startup faultdump"` statt der
von run.sh), dann stehen Register und der ganze Task-Stack auf der Debug-Konsole (stdout von
qrx_ec64_run). QRXOS3 mit `--heartbeat 60` schreibt `QRXBT anchor` und `[libmap]`-Zeilen ins
Log; mit `llvm-nm` des Binaries (Anker `qrx_bt_anchor`) bzw. der Bibliothek (Vektor 1 =
`*_1_*OpenLib`, Offset in `.text`) lassen sich die Rücksprungadressen auf dem Stack Funktionen
zuordnen.

## ixemul 80.1 und TeX Live 2025 (68k): Pakete an den Handler, USP (2026-12-19)

Die 68k-Programme von TeX Live 2025 (kpsewhich, pdftex, tex, bibtex ...) laufen mit der echten
ixemul.library 80.1 aus `TeX:Libs`. ixemul ruft für Dateien keine dos.library-Funktionen auf,
sondern schickt DOS-Pakete direkt an den Handler (`GetDeviceProc` → `dvp_Port`, dann
`PutMsg`). `qrx_mos_dos_packet` beantwortet jetzt:

| Paket | Bedeutung | Umsetzung |
|---|---|---|
| 8 LOCATE_OBJECT | Lock auf Name relativ zum Lock | `qrx_mos_dos_lock_path` auf den vollen Namen |
| 15, 19, 23, 24, 29 | FREE_LOCK, COPY_DIR, EXAMINE_OBJECT/NEXT, PARENT | UnLock, DupLock, Examine, ExNext, ParentDir |
| 16, 17, 21, 22 | DELETE, RENAME, SET_PROTECT, CREATE_DIR | die dos.library-Funktion mit vollen Namen |
| 28, 34 | SET_COMMENT, SET_DATE | DOSTRUE (nicht gespeichert) |
| 40, 1027 | SAME_LOCK, IS_FILESYSTEM | Hostpfad-Vergleich, DOSTRUE |
| 1004–1006 | FINDUPDATE/INPUT/OUTPUT | `Open`; die FileHandle des Programms übernimmt die Datei (`foreign`), END 1007 schließt sie |
| 1030, 1031, 1034 | COPY_DIR_FH, PARENT_FH, EXAMINE_FH | DupLockFromFH (neu, -372), ParentOfFH, ExamineFH |

Ein Name mit Gerät („TeXBin:share“) zählt ab der Wurzel des Locks, den `GetDeviceProc` lieferte.

ixemuls `longjmp` (auch das Ende von `vfork`) setzt den Stack über `Supervisor()` mit
`MOVE An,USP` und `RTE`. QRXOS3 merkt sich deshalb beim Eintritt in den Supervisor-Modus (Trap,
`Supervisor()`) den Rahmen und den USP; das RTE des äußersten Rahmens kehrt auf den (evtl.
geänderten) USP zurück, ein Trap innerhalb eines Supervisor-Abschnitts lässt den USP stehen.
Supervisor-Abschnitte laufen im lokalen Interpreter, weil die Tür (Board-Dienst 19) USP und das
S-Bit nicht überträgt. Vorher stand der Stack nach `longjmp` 16 Bytes daneben, und pdftex/kpsewhich
stürzten beim Beenden in `vfork_done` ab.

Programme mit vollem Pfad starten (`TeX:bin/m68k-amigaos/kpsewhich`, nicht `TeXBin:kpsewhich`):
kpathsea leitet `SELFAUTOPARENT` (`/TeX`) aus dem Programmpfad ab und findet so
`texmf-dist/web2c/texmf.cnf`.

Fehlersuche: `Set QRX_OS3_BREAK "=12bdde"` setzt einen Haltepunkt auf eine absolute Adresse (auch
in einer nachgeladenen Bibliothek; das Gleichheitszeichen in Anführungszeichen). Haltepunkte
brauchen 6 Bytes Abstand und dürfen nicht auf 2-Byte-Befehlen wie `jsr (a0)` liegen.

`GetDeviceProc(name, prev)` gibt wie bei AmigaOS das vorige DevProc frei, wenn kein weiterer
Eintrag folgt. Vorher blieb dabei ein Lock liegen; nach ~25 Minuten pdflatex-Formatbau war die
Lock-Tabelle (256) voll und `pdflatex.fmt` „could not be written“. Eine volle Tabelle steht jetzt
einmal im Log.

### Schnellere Bibliotheksaufrufe

Jeder HLE-Aufruf verlässt die Tür, und der Code danach läuft im emulierten QRX OS One 64.
Ein Aufruf kostete dort ~190 µs (nativ 0,6 µs). Ein malloc von ixemul braucht sechs davon,
TeX braucht Millionen. Drei Änderungen:

* exec-Fastpaths in 68k-Code (`exec_fast`, abschaltbar mit `QRX_OS3_NOFASTEXEC=1`):
  * Forbid/Permit zählen in ExecBase->TDNestCnt (-1 = frei). Der Scheduler liest den Zähler, und
    jeder Task behält seinen eigenen.
  * FindTask(0) liest ThisTask.
  * ObtainSemaphore nimmt eine freie Semaphore oder schachtelt in die eigene.
  * ReleaseSemaphore zählt geschachtelte Halter herunter.
  * Alles andere geht weiter an die HLE.
* VBL und Chipset-Ticks laufen bei dicht aufeinanderfolgenden Aufrufen nur noch bei jedem 16.
  Aufruf, nach normalen Zeitscheiben wie bisher.
* Das Reggae-Polling läuft nur, solange eine Ausgabe spielt.
* `blib_of` berechnet den Index jetzt aus der Adresse.

Messung im Gast:
* 400 000 Forbid/Permit brauchten 75 s, jetzt unter 1 s.
* SetSignal kostet 150 statt 190 µs pro Aufruf.
* Ein ixemul-malloc kostet jetzt 2 statt 6 HLE-Aufrufe.
