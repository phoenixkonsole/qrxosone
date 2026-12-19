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
  The startup code of 2007's newlib instead calls a private exec interface (`ExecBase+670`, method
  +128) with start tags (3 &DOSBase, 4 &IDOS, 5 main); QRXOS4 runs the same start from there, with
  `.ctors`/`.dtors` taken from the ELF section headers. IsNative is true for the program's image.
- **Variable arguments**: AmigaOS 4's interfaces are compiled with `linearvarargs`: the variable
  part of OpenWindowTags, NewDTObject, IDoMethod, Printf... is always one array in the caller's
  parameter area (`8(r1)` on), whatever registers are free. QRXOS4 hands that array to the
  method's fixed-argument sibling (OpenWindowTagList, NewDTObjectA, IDoMethodA, VPrintf).
- **Windows**: intuition, graphics and cybergraphics go to QRXMorphOS' window bridge
  (`qrx_mos_gui.c`): real AROS windows on the QRX OS One 64 Workbench.
- **Picasso96 and pictures** (`qrx_os4_gfx.c`, `qrx_os4_png.c`): a Picasso96 bitmap is chunky
  memory in guest memory in the RGB format asked for (the program may lock it and write pixels
  itself); p96WritePixelArray, p96RectFill, BltBitMapRastPort... convert to ARGB and draw through
  cybergraphics WritePixelArray. datatypes pictures: NewDTObject decodes PNG (zlib), GetDTAttrs
  gives the BitMapHeader or a bitmap, PDTM_READPIXELARRAY copies the pixels. dos ExAll is there too.

## Build

```sh
cd tools/qrxppc
python3 gen_os4.py <SDK>/Include/interfaces <SDK newlib>/lib/libc.a os4gen/qrx_os4_gen.h <AROS source>
cc -O2 -I. qrx_os4.c qrx_os4_dos.c qrx_os4_newlib.c qrx_os4_gfx.c qrx_os4_png.c qrx_mos.c \
   qrx_mos_exec.c qrx_mos_dos.c qrx_mos_libs.c qrx_mos_gui.c qrx-os4.c qrx_ppc.c qrx_ppc_fpu.c -lz -lm -o qrx-os4
./qrx-os4 [--trace] [--stats] [--assign NAME=dir]... program [arguments]
```

## State (2026-11-29)

| Program (OS4Depot) | Built | Result |
| --- | --- | --- |
| Colors 1.0 | 2016, GCC 4.2.4 newlib | Runs, on the Linux host and in QRX OS One 64 (EC64, 2 cores): the whole ANSI colour table, 2421 interface calls, none missing |
| Fortune 1.0 | 2014 | Runs, on the host and in QRX OS One 64: reads its 700 KB file with FReadLine, prints a fortune; 77055 calls, none missing |
| D 2.2 | 2019 | Starts; needs reactive.library (a third-party AmigaOS 4 library: loading those is not done yet) |
| iTimeCalc 1.1 | 2006, pre-release SDK | Its IExec table differs from the released one: not supported |
| Animal Keeper 0.2 | 2007 newlib, Picasso96, datatypes | Runs in QRX OS One 64 as a window on the Workbench: its PNG graphics, the 8x8 board, score line and timer bar (`docs/qrxos4-animalkeeper.png`); no sound (8SVX sounds through datatypes are not done) |
| Hollywood Player 11.0 (hollywood-mal.com, 2026) | clib2, MUI, Picasso96, datatypes | Runs Hollywood applets in QRX OS One 64: its "Hollywood Startup" MUI dialog comes as a requester (Run/Cancel), then the applet's display opens as a Workbench window. **HollyMan.hwa** shows its title and menu (`docs/qrxos4-hollywood-hollyman.png`); AsyncFX.hwa stops at line 185 (DisplayBrushFX: "Unknown error code", under investigation); no sound (ahi.device) |
| 5inarow | clib2, ReAction | Starts; needs window.class/layout.gadget (ReAction is not done) |
| MineSweeper (2007) | LZMA-packed, MiniGL | The unpacked program needs minigl.library (OpenGL): not done |

## Quasar (WebKit) and Allegro (2026-11-30)

**Quasar 0.9.2** (quasar-browser.neocities.org: WebKit with Skia, clib4.library, a 180 MB
engine `wk.engine.g4` started by a small launcher) runs as far as its start page:

- clib4.library is loaded from its ELF file; a second process opening it (the engine) runs its
  `Open` again, where clib4 builds that process' C context (heap, stdio, `pr_UID`).
- `SetMem` returns its destination (clib4's `memset` returns it; libstdc++'s locale tables
  depend on that), `AllocVecPooled`/`FreeVecPooled`, `timer.device GetUpTime` (clib4's clock).
- dos: `GetDeviceProc` + `DoPkt(ACTION_LOCATE_OBJECT)` (clib4's `lstat`), `ExamineFH`, `Seek`,
  `DupFileHandle` (NIL:, clib4's `pthread_create` needs three), per-process `GetPID`;
  CreateNewProc copies `pr_UID` and sets `pr_EntryData`, so clib4's pthreads (WebKit's
  threads) start.
- graphics.library 4.1 `WritePixelArray`/`ReadPixelArray` (PIX_FMT) and `CompositeTagList`.

On the Linux host, `QRX_OS4_HEADLESS=file.ppm qrx-os4 --mem 1200 Quasar` draws into an
off-screen window and writes it to the file: the browser chrome and the start page
(`docs/qrxos4-quasar-host-headless.png`), about 1 billion PowerPC instructions, 8 s.
In QRX OS One 64 the launcher, its splash and the browser window open on the desktop, and the
start page appears in it (`docs/qrxos4-desktop-quasar.png`, 2 cores, 2 GB). That is about 0.8
billion PowerPC instructions. Since board service 18 (the PowerPC door, `qrx_ppc_door.h`) the
host runs them natively: the page stands less than 4 minutes after the start, of which loading
the 180 MB engine takes about 2 (before, interpreted in the guest at about 0.5 million
instructions a second, it took about 50 minutes). clib4's math functions run natively too (the
G4 has no fsqrt; clib4 takes square roots bit by bit and pixman one per gradient pixel).
On AArch64 hosts (Raspberry Pi 4, Mac) a PowerPC JIT runs behind the door, see below.
(The labels "Home" and "Search" above the window are the engine's tooltips drawn at screen
positions.)

**Allegro 4 (dynamically linked)**: Game of Life (OS4Depot) links `liballegro.so`, `libc.so`,
`libstdc++.so`, `libgcc.so` and `libz.so` with `qrx_os4_dyn.c` and runs in its window on the
desktop (menu, grid, cells placed with the mouse, `docs/qrxos4-desktop-allegro-life.png`); slow
for the same reason (mouse clicks take seconds to show).

Tools: `--sample N` logs the running task's pc/lr every N million instructions; on the host
`QRX_OS4_GFXDEBUG=1` logs pixel transfers, SIGTERM ends the program through `exit` (gprof).

### Started by name or icon (2026-12-09)

With the AROS patch `tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-foreign-programs.patch` (QRXMorphOS),
dos.library's LoadSeg() gives an AmigaOS 4 executable (PowerPC ELF32 big-endian, ET_EXEC or
ET_DYN) as C:QRXOS4. QRXOS4 then finds the program itself, as QRXMorphOS does:

- from a shell: PROGDIR: plus the command name;
- from the Workbench: the icon's WBArg, and the guest gets its own WBStartup (as with `--wb`).

All arguments then belong to the program. Without `--mem`, the guest memory follows the program's
size: 800 MB above 64 MB of file, 500 MB above 16 MB, 256 MB above 2 MB, at most three quarters
of the largest free block. `QRX_OS4_LOG` (an environment variable) does what `--log` does, for
such starts.

Odyssey starts this way by typing `Odyssey` in its drawer and through WBOpen (a Workbench start of
its icon), each to its start page. The file needs the e protection bit; a file on hostfs without
the Unix x bit cannot be run.

An AmigaOS 4 library (also ET_EXEC) opened by a native AROS program now comes to ramlib as
QRXOS4's segments: ramlib finds no library in them and OpenLibrary() returns 0, with no crash or
requester (tested with BoingDemo's webp.library).

### Network (2026-11-30)

AmigaOS 4 programs use bsdsocket.library through ISocket: QRXOS4 forwards the methods to
QRXMorphOS' bsdsocket (host sockets on Linux/macOS, AROS' bsdsocket = QRXHostSocket in QRX OS
One, which goes to the host through board service 4). Quasar loads pages over HTTP on the
desktop (`docs/qrxos4-desktop-quasar-network.png`: a page from a local web server). What it
took: ISocket's 68k vectors (a table, the SDK has none); `ASOIOR_Duplicate` keeping the new reply
port; dos `PIPE:` inside the process (clib4's pipe(), curl's wake-up pipe; AROS' PIPE: handler
blocks an empty NOBLOCK read and with it every task); AmigaOS' TCP_KEEPIDLE/INTVL/CNT numbers
(3/4/5 were TCP_CORK on Linux, TCP_NOPUSH on BSD); and WaitSelect's fd sets in bsdsocket's
format (words of a long, while AROS' posixc fd_set has 32-bit words). QRXHostSocket read AROS'
timeval as two longs (fixed in its source; QRXMorphOS passes 16 zero bytes for older builds).
HTTPS needs the site's certificates in Quasar's store; this environment only reaches the
internet through a proxy, so the test page came from a local server.

AmigaOS 4 dos.library additions done (`qrx_os4_dos.c`): AllocDosObject for DOS_FREADLINEDATA and
DOS_EXAMINEDATA, ExamineObject(Tags), ObtainDirContext(Tags)/ExamineDir/ReleaseDirContext,
FReadLine, GetFileSize, GetFilePosition, ChangeFilePosition.

In QRX OS One 64: `build64.sh` builds `QRXOS4`; run it like `QRXOS4 --assign S=dir program args`.

For Hollywood: exec AllocSysObject/GetCPUInfo, application.library and commodities stand-ins,
BOOPSI in guest memory (`qrx_os4_boopsi.c`: rootclass, imageclass, sysiclass, pointerclass,
gadgetclass, buttongclass and the program's own classes), a muimaster stand-in whose button
dialogs become requesters, JPEG pictures (libjpeg, `build_jpeg.sh`) and datatypes from memory.

Not yet at that stage: loading AmigaOS 4 libraries (ELF .library files), ReAction (window.class and
the gadget classes), sound datatypes and AHI, MiniGL, self-unpacking (LZMA) executables, Hollywood
Player. Since then (sections below): ELF .library files load (AmiSSL, elf.library plugins), ReAction
has a stand-in for its classes (`qrx_os4_reaction.c`) and the Hollywood Player runs applets;
ahi.device exists but is silent; MiniGL and LZMA-packed executables are still not done.

The classic vectors from AROS' `.conf` files start at vector 5 (-30) except for exec and dos,
which list their four standard vectors; locale.library has AmigaOS' private -30 in front.

### PowerPC JIT for AArch64 (2026-12-01)

`tools/qrxppc/qrx_ppc_a64.c` translates PowerPC blocks (up to 64 instructions) into AArch64 code:
integer arithmetic and logic with carry and record forms, compares, rotates and shifts, the
branches (b, bc, bclr, bcctr), loads and stores with their update forms, mfcr/mtcrf and
XER/LR/CTR. Every memory access is checked against the memory size and the access floor of
QRXMorphOS; a failing one, and every instruction not translated (floating point, AltiVec, sc,
lwarx/stwcx.), goes to the interpreter (`qrx_ppc.c`), so the results are the interpreter's.
Translations are dropped on icbi, when the program loads code (`qrx_mos_jit_flush`, sent through the
door as a generation number, `QRX_PPCD_FLUSH`), and when the 32 MB cache is full.
Where it runs: in the engine behind board service 18 (`qrx_ec64_ppcdoor.c`, `QRX_EC64_PPCJIT=0`
turns it off) and in the host builds of QRXOS4/QRXMorphOS on AArch64 (`QRX_PPC_NOJIT=1` turns it
off). On x86 hosts the jit64 (`jit64.cpp`) stays in charge.
Tested: `test_a64.sh` (random blocks, JIT against interpreter, register and memory state
compared; 100,000 sequences without a difference, a deliberate error in one instruction shows up
821 times); Colors gives the same output with and without the JIT; Quasar shows its start page
with the JIT (qemu-aarch64, Cortex-A72 like the Pi 4), the same picture as without it. Speed
cannot be judged under qemu: there the start page stood after 143 s with the JIT and 125 s
without (qemu translates the interpreter well, while the JIT's code keeps the PowerPC registers in
memory and checks every access). The real measurement belongs on a Pi 4.

### Games and demos from OS4Depot (2026-12-01)

| Program (OS4Depot) | Kind | Result |
| --- | --- | --- |
| plasma 1.0 (demo/misc) | SDL (ptc), Picasso96, layers hook | Runs in QRX OS One 64: the plasma effect animates in its window on the desktop (`docs/qrxos4-desktop-plasma.png`, about 5 pictures a second on one core) and on the host |
| BoingDemo (demo/intro) | SDL, TrueType scroller, PNG, IT module, ahi.device | Runs in QRX OS One 64 on the desktop (`docs/qrxos4-desktop-boingdemo.png`, 2 cores) and on the host (`docs/qrxos4-boingdemo-headless.png`); no sound |
| LBreakout2 2.5beta (game/action) | SDL 1.2, threads, ahi.device | Runs in QRX OS One 64 to its main menu on the desktop (`docs/qrxos4-desktop-lbreakout2.png`, 2 cores) and on the host (`docs/qrxos4-lbreakout2-headless.png`) |
| OpenTyrian (game/shmup) | SDL 1.2, 8-bit display, audio thread | Runs on the host to its title menu (Eclipse logo, then the menu, `docs/qrxos4-opentyrian-headless.png`) |
| MilkyTracker SDL2 (audio/tracker) | SDL 2 | Starts; its window needs minigl.library (OpenGL), not done |
| Hurrican (game/action) | dynamically linked, libboostyGfx (Warp3D) | Needs Warp3D, not done |

What it took: timer.device's units (UNIT_WAITUNTIL is 3), devices in ExecBase's DeviceList
(programs find timer.device there for ITimer), a silent ahi.device (CMD_WRITE is replied when the
samples would have played, so programs keep their timing) and its IAHI interface, layers
DoHookClipRects calling the PowerPC hook itself (with a chunky bitmap in guest memory when the
window's bitmap is the system's), intuition GetScreenAttr(s), newlib strlcpy/strlcat,
setjmp/longjmp, getcwd/chdir, dos GetEntryData and DOS_ANCHORPATH, exec item pools,
NP_NotifyOnDeathSigTask, icon.library default icons, and in QRXMorphOS' scheduler: a signal for
the current task while it waits wakes it, WaitIO uses up its port's signal. On the host, Amiga
names are found whatever their case ("data" is "Data").

QRX OS One 64 needs the AROS of 2026-11-30 or later (the SMP fix 87ebaa4, prebuilt in
`prebuilt-toolchains` f5fa148): with the kickstart of 2026-11-29 and two cores the system reports
"ReleaseSemaphore called in supervisor mode" and stops. With the new kickstart the desktop runs
these programs on two cores.

Two more things the games showed: `Seek` to OFFSET_BEGINNING (-1) went to AROS' dos as the mode
of the call before (the -1 was taken for "leave the register"), and every newlib call leaves the
PowerPC door in QRX OS One 64, so fgetc/getc/feof now read a 4 KB buffer in the FILE on the
PowerPC side (BoingDemo reads its 3.4 MB module a byte at a time). graphics WaitTOF lets the
program's other tasks run until the next frame: SDL's thread waits in a WaitTOF loop, and as the
host's WaitTOF holds every task of the program while the task keeps its time slice (counted in
instructions), LBreakout2's main task never ran again.

Testing on the host without a display: `QRX_OS4_HEADLESS=file.ppm` (the window as a picture),
`QRX_OS4_HEADLESS_SERIES=1` (also file.NNN.ppm every second), `QRX_OS4_KEYS="ms:k:rawkey,ms:c:x:y"`
(keys and mouse clicks for the window after it opened).


### The amiga-news.de releases of late November 2026 (2026-12-01)

The OS4Depot uploads listed by amiga-news.de (AN-2026-11-00174 and AN-2026-12-00001), tested on
the host and in QRX OS One 64 (2 cores):

| Release | Kind | Result |
| --- | --- | --- |
| AmiCommander 0.27.50 | ReAction, two file listers | Runs in QRX OS One 64 on the desktop with both directory listings, all buttons and the clock (`docs/qrxos4-desktop-amicommander.png`) |
| FjordSwarm | ReAction, BitTorrent client | Runs on the desktop: the whole window with its queue, buttons and gauge (`docs/qrxos4-desktop-fjordswarm-vfm.png`) |
| VagaFileManager | ReAction | Runs on the desktop (behind FjordSwarm in the same picture) |
| Formbrod | ReAction, video editor, pthreads, ARexx | Runs on the desktop (`docs/qrxos4-desktop-formbrod.png`). Its speedbar toolbar works (2026-12-09): speedbar.gadget draws its buttons and sends their number on a click ("Add file..." opens the "Add video file" requester), bitmap.image loads its `BITMAP_SourceFile` (PNG, JPEG, ILBM) and is drawn with alpha. The icons come from the AISS set in `TBImages:`, which is not part of QRX OS One; without it Formbrod shows text buttons. With an `Assign TBImages:` to test PNGs of the names it asks for (add, cut, delete, fadeupleft, fadeupright, play, save) it shows icons and labels, the disabled ones ghosted (`docs/qrxos4-formbrod-toolbar.png`, test icons drawn for this check) |
| WebKitty | clib4 2.5, ReAction, WebKit | Runs on the desktop to its browser window with the start page loaded (title "Start page", `docs/qrxos4-desktop-webkitty.png`); the page content is drawn now (retested 2026-12-09). It needed dos `RANDOM:` (WebKit seeds its generator from it: on AROS a temporary file of generated bytes) and TrueType fonts (`PROGDIR:Fonts` or `FONTS:_TrueType`, DejaVu here) |
| Amigram | gadtools, Workbench start | Runs on the desktop to its login page (QR code; the code from Telegram needs a direct connection, `docs/qrxos4-desktop-amigram.png`) |
| OpenD2K | SDL 3 | Runs on the desktop to its data page (`docs/qrxos4-desktop-opend2k.png`); the game needs Dune 2000 data (no demo support; intuition GetWindowAttrs and HideWindow/ShowWindow done for SDL) |
| LibreSprite | SDL, large C++ program | Runs in QRX OS One 64 with the PowerPC JIT behind the board door: its home screen after 10 minutes, the window as large as the screen (`docs/qrxos4-desktop-libresprite.png`) |
| 7-Zip 26.06 with UI | newlib, ReAction | Runs on the desktop and lists an archive (`docs/qrxos4-desktop-7zip.png`): its GUI starts itself as the worker through dos SystemTagList, which QRXOS4 now runs (an AmigaOS 4 program through QRXOS4, SYS_Output as the worker's output file, `qrx_os4_system.c`); newlib's wide characters (wmemcpy, wcstombs, mbstowcs...), isatty, sysconf; unknown volumes like T: are the system's own in QRX OS One |
| AmiArcadia 37.0 | ReAction, emulator | The Aminet archive (misc/emu/AmiArcadia-OS4.lha, with its data) runs on the desktop: main window and "Tip of the Day" (`docs/qrxos4-desktop-amiarcadia.png`); intuition GetDefaultPubScreen, exec GetHead/GetTail/GetSucc/GetPred and DeletePort, newlib strlwr/strupr added |
| The Battle for Wesnoth | SDL 3, C++ | In QRX OS One 64 (with `--nosound`; its SDL audio thread otherwise mixes without pause) it finds its data and gets to its window: SDL asks for a borderless 1024x768 window on its own screen (WA_CustomScreen); that was first refused, then fixed (graphics `GetBitMapAttr` V54 attributes answered 0, see the table of amiga-news fixes): it shows its title screen (`docs/qrxos4-desktop-wesnoth.png`, retested 2026-12-15). Its scaled redraw left the whole screen shrunk into each box until graphics `CompositeTagList` learnt vertex array mode (SDL's renderer draws every texture as two triangles; DestX/Y/Width/Height only clip). Wesnoth 1.19.28 never opens a window smaller than 1280x720 (its `prefs::resolution()` raises any smaller setting, `--resolution` included, to that minimum), which does not fit on the 1024x768 desk: the window was cut off at 1016 pixels and the main menu on the right was missing. QRXOS4 now opens a window that is larger than its screen scaled down in its proportions (here 1016x571); the program keeps seeing the size it asked for (GetWindowAttrs), its BltBitMapTagList blits into the window are scaled down bilinearly and the mouse positions of its IDCMP messages and of its struct Window are scaled up (`qrx_os4_gfx.c`, `scaled_open`); the whole main menu is shown (`docs/qrxos4-desktop-wesnoth.png`). A click on its buttons, at the right position (QRX_MOS_GUIDEBUG: window 879,451 becomes 1106,564 for the program), did not do anything: thousands of IDCMP_INTUITICKS waited at its port in front of the click (3316 at the first click), because the host's Intuition keeps its rule (no new tick while one waits) only for its own port, which QRXMorphOS answers at once. `qrx_mos_gui.c` now keeps Intuition's rules for the guest's port: no new INTUITICKS while one waits there, at most five MOUSEMOVEs (WA_MouseQueue); 4 to 8 messages wait at a click now. On the host (headless, `QRX_OS4_KEYS` with the new pointer move `ms:v:x:y`) Wesnoth then hovers its Quit button, takes the click (`--log-debug=gui/event`: left button down, up, click on [quit]) and ends with exit(0). Wesnoth itself drops the input that SDL queues together with a window-enter event (`events::pump`, "ignore user input events that occurred after the window was activated"): the first pointer move into the window and a click in the same poll are lost, so a test must move the pointer first. In QRX OS One 64 the Quit button was not hovered and not clicked (2026-12-15): SDL opens its windows with `WA_UserPort` set to one port it shares (videodata->userPort) and reads only that port, but `WA_UserPort` is WA_Dummy + 58 (0x8000009D) on AmigaOS 4, while the bridge only knew the MorphOS number WA_Dummy + 162 (0x80000105): the window got a port of its own, its IDCMP messages piled up there and SDL's GetMsg on the shared port always returned NULL (the first pointer move only reached SDL through the struct Window's MouseX/Y). `qrx_os4_gfx.c` (`os4_userport_open`) now turns the OS4 tag into the MorphOS one for the time of the OpenWindow call. In QRX OS One 64 Wesnoth then hovers its Quit button (tooltip shown), takes the click (left button down, up, click on [quit]) and ends with exit(0) (2026-12-16). It needed AmiSSL 5, iconv, random state, fstat, pixman-1/clib4 in LIBS: and "PROGDIR:/name" read as PROGDIR:name |
| Video Vortex 2.0 | Hollywood, MUI Royale, hURL | Runs on the desktop with its MUI Royale window (`docs/qrxos4-desktop-videovortex.png`): Hollywood's linked plugins load through elf.library from memory; it then reports no internet connection, because this environment resolves no host names (no DNS, DNS over HTTPS refused) |
| Installer LG | MUI | Runs on the desktop: its Zune window with the radio buttons and Proceed/Abort (`docs/qrxos4-desktop-installerlg.png`) |
| Accord 1.1.3 | MUI, Discord client, libcurl/OpenSSL built in | Runs on the desktop to its login window (`docs/qrxos4-desktop-accord.png`); logging in needs Discord's servers by name (no DNS here) |
| LumiGram 0.4 | MUI, Telegram client (MTProto) | Runs on the desktop to its splash and main window (`docs/qrxos4-desktop-lumigram.png`); since its network thread works it connects to Telegram (149.154.167.51:443) and sends its first request, which gets no answer in this environment, and then the program crashes on a NULL pointer (open; the same on the Aminet archive) |
| Vault 1.30 | Hollywood, RapaGUI (MUI), 17 linked plugins | All plugins load (elf.library from memory, 64 images), Zune's Listtree/NListtree/Busy are built; window builds; with network it loads the IntuitionBase.com catalogue over HTTPS and shows the category tree and the app lists with logos (see below) |
| Amelinium 1.9.0 | browser, AmiSSL | Runs in QRX OS One 64, draws its pages (`docs/qrxos4-desktop-amelinium-about.png`) and loads a page over HTTPS with AmiSSL 6.1 (see below); its JavaScript demo page is drawn too (`docs/qrxos4-desktop-amelinium-jsdemo.png`; it brought the system down until FreeGadgets and Text() were fixed, 2026-12-10); on the host it stops at the screen mode requester (no asl.library there) |
| webp.datatype, ODFileSystem | datatype, file system | Not programs; QRXOS4 loads neither datatypes nor file systems |
| clib4 2.5, pixman | shared libraries | Used for WebKitty and the tests (`LIBS:`) |

What it took: dos DateToStr, intuition DoGadgetMethodA for ReAction objects, listbrowser columns
in the SDK's packed `struct ColumnInfo` (10 bytes), LBNCA_CopyText before LBNCA_Text, list
entries drawn without key marks ('_' is a letter there), buttons showing the text of their
GA_Image label.image (AmiCommander builds its buttons that way when it finds AISS pictures), and
directory listings of a volume root under AROS ("SYS:/name" is the parent of SYS: there, so every
entry was skipped).

### AmiSSL 6.1 and window frames (2026-12-01)

AmiSSL 6.1 for AmigaOS 4 (OS4Depot `library/misc/amissl.lha`) loads: put `amisslmaster.library`
in `LIBS:` and `amissl_v41x.library` in `LIBS:AmiSSL/`. Amelinium 1.9.0 (the browser of the
amiga-news.de list) fetches a page over HTTPS with it in QRX OS One 64: the TLS connection to a
local test server with its own certificate (this environment reaches the internet only through a
proxy), the page and its favicon request arrive, the tab shows the page's title and the status
"Done" (`docs/qrxos4-desktop-amelinium-https.png`). The page is drawn now (retested 2026-12-09,
`docs/qrxos4-desktop-amelinium-about.png`: its start page `amelinium://about` with text, boxes,
links and buttons). Amelinium renders the page into a struct BitMap of its own (depth 32, Planes[0]
its ARGB pixels) and draws its bold and spaced-out headings there with Text(); QRXOS4 now takes
such a bitmap as one of its soft bitmaps (Text, TextLength, RectFill, pens, fonts draw into it),
before that the headings were blocks. Clicking "JavaScript demo" loads the local page (`file://PROGDIR:jsdemo.html`); it is laid out
and drawn completely (`docs/qrxos4-desktop-amelinium-jsdemo.png`, this Amelinium_OS4 build has
JavaScript off). Before the fixes of 2026-12-10, two of three runs stopped while it was laid out,
with a bus fault at varying places (intuition's WDM_DRAW_WINBORDER, gadtools' GT_FilterIMsg,
layers); a window's gadget list then ran on into foreign data (text "0000000C", pixel colours,
0/1 bytes). Two causes, found by checking the windows' gadget lists after every OS4 call:

- Amelinium removes its GadTools list from the window and frees it (RemoveGList, FreeGadgets).
  QRXOS4 answers RemoveGList itself, so the freed gadgets stayed linked in the AROS window, and
  the next allocation in their memory (a text mask, a raster) became "gadgets". FreeGadgets now
  takes a list out of any window that still holds it before it frees it.
- AROS' own Text() builds the glyphs into a raster sized by TextExtent() without bounds checks:
  italic lines reach before its start, glyphs wider than a fixed font's XSize past its end.
  The programs' Text() and PrintIText() now go through a bounds-checked copy of it
  (`qrx_mos_safe_text`, BltTemplate does the clipping).

Retest: four runs in a row with the JavaScript demo, no fault (2026-12-10; before: 2 of 3 crashed). Window titles given to
SetWindowTitles are now copied, as Intuition draws from them later. What AmiSSL needed:

- the AmigaOS base-relative relocations R_PPC_AMIGAOS_BREL* (210-213): relative to the data
  segment, so unchanged when the whole image moves;
- a library's own drawer for its files ("AmiSSL/amissl_v41x.library" is found in `LIBS:AmiSSL`);
- a seglist for CLT_InitFunc (amisslmaster skips its setup for a 0 one, which is what a
  CreateLibrary copy gets), struct ExtendedLibrary after every base (MainIFace at +32), and the
  interfaces' EnvironmentVector (r2 for `-mbaserel` code) at the start of the data segment;
- exec CreateLibrary(Tags): AmiSSL gives every opener its own library base, and OpenLibrary now
  returns what the library's Open returns (it was always the first base);
- elf.library OpenElf, CopyDataSegment and FreeDataSegmentCopy and dos GetSegListInfo(Tags) with
  GSLI_ElfHandle: each opener gets a copy of the data segment;
- exec IsNative for code in every loaded image (AmiSSL runs callbacks it takes for 68k code
  through Emulate), utility SNPrintf/VSNPrintf/ASPrintf/VASPrintf, dos FOpen/FClose/FOpenFromLock.

ReAction windows now have their frame: window.class kept the program's WA_ tags (title, drag
bar, close, depth and size gadgets) only as a pointer to the tag list, which was never set, so
OpenWindowTagList got none of them. The taskbar shows the windows' titles now
(`docs/qrxos4-desktop-frames.png`).

OpenD2K and Dune 2000 data: OpenD2K has no support for the 1998 demo; it takes the "Dune 2000
Gruntmods Edition" installer, an installed "Dune 2000" folder or a PS1 disc image. The installer
is on gruntmods.com, which this environment's network does not reach.

### MUI on Zune (2026-12-01/02)

In QRX OS One 64 the MUI calls of AmigaOS 4 programs go to QRXMorphOS' MUI bridge
(`qrx_mos_mui.c`), which puts them on Zune, AROS' MUI (`qrx_os4_boopsi.c`, `#ifdef __AROS__`):

- IMUIMaster's slots (the AmigaOS 4 MUI SDK: Obtain, Release, Expunge, Clone, then muimaster's
  vectors in order, each with its varargs twin) call muimaster's vectors of QRXMorphOS.
- IDoMethod(A), IDoSuperMethod(A), ICoerceMethod(A), DoGadgetMethodA, SetAttrs(A),
  SetGadgetAttrs(A), GetAttr and NewObject(A) on Zune's proxies and on the program's MUI classes
  go to the bridge's dispatcher; NextObject walks guest lists. The program's classes keep their
  PowerPC dispatcher.
- MUIO_MenustripNM is built from the NewMenu array (separators too, now that the bridge passes
  NM_BARLABEL through).
- DoSuperNew (a dispatcher's OM_NEW with its own tags in front): Zune's OM_NEW goes on and the
  dispatcher's own tags follow as an OM_SET; a window's root object comes that way. Init-only
  attributes (MUIA_Listview_List) need the bridge to take the new message (asked).
- List hooks given as attributes (Display, Construct, Destruct, Compare...) are the bridge's
  (a767cc0).

What made the windows appear:

- The kickstart built with the m68k64 STACKED patch (BOOPSI messages with 8-byte method IDs):
  the prebuilt one of 2026-11-30 lacks it, and every Zune object failed or crashed with it.
- Zune's classes outside muimaster.library (`build-linux.sh`: Balance, Virtgroup, Dtpic,
  NList, NListtree, Listtree, Busy...), coolimages.library, LIBS: with SYS:Classes.
- An AmigaOS 4 program's main code runs at depth 1 below QRXOS4's newlib start: Wait,
  WaitPort and qrx_mos_can_block count that depth (otherwise Wait returned CTRL-C at once and
  a waiting socket call stopped every task).
- QRXOS4 runs on its own 8 MB stack under AROS (Zune, the bridge and the PowerPC dispatchers
  call each other many levels deep).

Network: newlib's socket functions (socket, connect, select, send/recv, getaddrinfo...) go to
the bsdsocket bridge; on QRX OS One 64 the bridge now sets sockets non-blocking with
bsdsocket's own FIONBIO (AROS m68k64's header makes it 0x8008667E, which QRXHostSocket refused,
and with a 64-bit long), polls a connect in progress with bsdsocket's fd set and time-out, and
reads with recv when no address is wanted (QRXHostSocket's recvfrom brought no TCP data).
`AmiSSL:` is assigned to SYS:AmiSSL (certificates) when it is there.

### mesa.library on the GL door; Mupen64Plus with homebrew ROMs (2026-12-02)

OS4Depot's mesa.library 1.2 only runs on a Radeon (ogles2.library, warp3dnova.library). In QRX
OS One 64 QRXOS4 answers `OpenLibrary("mesa.library")` itself when the board has its GL door
(`qrx_os4_mesa.c`): MesaIFace's drawable, context and swap slots are QRXOS4's, every GL slot goes
to the door's `qgl_*` function of the same name (`gen_os4_mesa.py` makes the table from the Mesa
SDK's `interfaces/mesa.h` and the door's prototypes: 1059 of 1315 slots; the SDK is not in the
repository, so `os4gen/qrx_os4_mesa_gen.h` is generated, not committed). A swap reads the frame
back and writes it into the window with WritePixelArray. `QRX_OS4_MESADEBUG` logs drawables,
contexts and every hundredth frame with the frames per second.

Mupen64Plus 2.6 (OS4Depot, the AmigaOS 4 port, plugins linked in) with PeterLemon's N64 test
ROMs (github.com/PeterLemon/N64):

- `Mandelbrot32BPP320X240`: the CPU computes the fractal with the FPU into the frame buffer.
  With Glide64mk2 it is drawn (docs/qrxos4-desktop-mupen64plus-mandelbrot.png, the same picture
  as the ROM's reference PNG): during the computation the N64 runs at 24.6 vertical interrupts a
  second (41 % of real time) with the dynarec on the PowerPC door's JIT, then at the 60 of the
  speed limiter. Rice shows only its "Started" message: it does not show what the CPU writes into
  the frame buffer.
- The ROM writes its frame buffer address as `$A0100000` (KSEG1) into VI_ORIGIN. Mupen64Plus'
  core keeps that, and Glide64mk2's drawViRegBG reads RDRAM + 0xA0100000: a memory fault
  (in Mupen64Plus itself, on any system). The test copy `MandelbrotVI.n64` writes `$00100000`
  (the same frame buffer on the hardware) and has its header CRC computed again (CIC 6102):
  without that the boot code's checksum loop runs for ever, which looks like a hung core.
- `Cube`: the ROM gives the RDP its command lists with KSEG1 addresses in DPC_START/END too;
  Glide64mk2's ProcessRDPList (and Rice's RDP_DLParser_Process) add them to RDRAM unmasked and
  fault, again in Mupen64Plus itself.
- The start sometimes stopped at "Initializing SDL audio subsystem": SDL's audio thread waited in
  WaitIO for an ahi.device request. In a headless run (`qrx_ec64_run` without `--audio-wav`) no
  one emptied the board's sound ring, so once it was full no request was replied. The headless
  engine now drains the ring at 48 kHz into nothing, as a sound card would.

Tools that found it: `QRX_MOS_FAULTDUMP` (registers and code around a memory fault),
`QRX_MOS_SAMPLEDUMP="A[/o...]:N,..."` with `--sample` (registers and guest memory at each sample;
`rN` is a register, each `/o` follows a pointer), and `QRX_MOS_SCHEDDEBUG` (now also the tasks'
pc and lr, and every 500000 runs the state of all tasks).

### Mupen64Plus with a 3D homebrew game: goose64, 5 to 27 frames a second (2026-12-02)

goose64 (github.com/jsdf/goose64: a demake of Untitled Goose Game, libultra and NuSystem, the
F3DEX2 microcode, so the HLE plugins draw it) runs in Mupen64Plus (AmigaOS 4) on QRX OS One 64
with Glide64mk2 on QRXOS4's mesa.library (docs/qrxos4-desktop-mupen64plus-goose64.png). It began
at 5.3 frames a second; the 68100EC64 profile (`qrx_ec64_run --profile`) showed only a quarter of
the time in the PowerPC code, the rest in the way calls left it. Step by step (frames a second as
`QRX_OS4_MESADEBUG` counts them):

| change | fps |
|---|---|
| start | 5.3 |
| newlib.library calls: the name from a table by slot (not a search of 907), `IS()` compares two characters before a strcmp (about 200 strcmps into AROS' C library a call before) | 6.1 |
| the door's host answers memcpy, memmove, memset, memcmp, strlen, strcmp, strncmp, strchr, strrchr, strcpy, sqrt(f), floor(f), ceil(f) itself (`qrx_mos_fast.h`, `QRX_OS4_NOFASTNL` off) | 8.3 |
| the door's host writes the GL calls that only put scalars into the GL stream itself, big-endian at `qgl_cur` (466 of 1315 slots, the table from `gen_os4_mesa.py`; `QRX_OS4_NOFASTGL` off) | 11 |
| `qrx_mos_now_ms` from the board's microsecond clock (gettimeofday went through timer.device); glGetUniformLocation answers kept until the program is linked again or deleted | 13.7 |
| WaitIO/DoIO on ahi.device use up the port's signal, as WaitIO on the timer did: a signal left from an earlier reply woke SDL's audio thread at once, again and again (a million task switches) | 19.5 |
| a time slice behind the door is 200000 instructions, not 20000 (a tenth of a millisecond there; every slice end ran the scheduler, the timers and the window pump) | 22 |
| Glide64mk2's software depth buffer off (`--set "Video-Glide64mk2[fb_render]=0"`, a setting of the plugin: half of the PowerPC time was its Rasterize, which only games that read the depth buffer need) | 27 |

`QRX_OS4_CALLSTAT` logs the most frequent interface calls every 2 million; `test_mos_fast.c` checks
the newlib and GL answers of the host. The request block of the door grew (QRX_PPCD_SIZE 728,
`QRX_MOS_FAST_MAGIC2`); an engine without it does no fast calls for such a guest at all.

## amiga-news apps, second round (2026-12-08)

Fixed in QRXOS4 for the OS4 releases of amiga-news.de (state per app in
`docs/AMIGANEWS_2026-12-02.md`):

| App | What stopped it | Now |
|---|---|---|
| V-MPlayer | `isel` missing in the PowerPC interpreter | plays video with `-vo wpa` (`qrxos4-desktop-vmplayer.png`) |
| Battle for Wesnoth | graphics `GetBitMapAttr` V54 attributes (16..23) answered 0: width 0; `CompositeTagList` without vertex array mode (2026-12-15); its 1280x720 window did not fit on the 1024x768 desk: windows larger than the screen are shown scaled down (2026-12-15) | title screen (`qrxos4-desktop-wesnoth.png`) |
| Sandra's Game, Aveterna | GfxBase NULL in the display functions, a fake display mode, CyberGfx soft attributes off by one, a non-public `WA_PubScreen` | menu / game window (`qrxos4-desktop-sandrasgame.png`, `-aveterna.png`) |
| PuTTY | `REQ_VarArgs` formatting, `AllocTaskMemEntry`, `strtoll` and more newlib; diskfont's `OpenOutlineFont`, `ISetSuperAttrsA`, space.gadget's `SPACE_RenderBox`, timer.device `TR_READENTROPY`, `_get_osfhandle`; `Text()` into its own bitmaps, keys as RAWKEY, menuclass `MA_Parent`, `iswprint` | SSH session in QRX OS One 64 (`qrxos4-desktop-putty.png`): host key requester, `login as:`, the server's banner, ANSI colours, bold and reverse, keys typed reach the server |
| Craft suite | asks mesa.library for an OpenGL ES 3.1 context (wgpu); the launchers start the real program with `SystemTagList("C:QRXOS4 ...")`, which got the 96 MB default | an OpenGL ES 3.1 context of the host on the GL3 door (below); all eleven (CADCraft, DeckCraft, DesignCraft, EffectCraft, GridCraft, PdfCraft, PhotoCraft, SolidCraft, SoundCraft, VectorCraft, WordCraft) show their UI (the launched ones after some minutes) (`qrxos4-desktop-crafts.png`, `qrxos4-desktop-deckcraft.png`); a program QRXOS4 starts gets the same `--mem` and a log of its own (`<log>.1`) |
| Vault | MUI's `MUIV_Font_*` (-1..-8) taken for host strings; TextEditor.mcc missing; Listtree nodes from the host; Listtree hooks set by OM_SET; no network; PNG alpha not reported by the picture datatype | Vault now fetches its catalogue from IntuitionBase.com over HTTPS (libcurl with the real AmiSSL 5 for OS4, ISRG root from AmiSSL:Certs), downloads the logos of the highlighted apps, and opens its main window with the category tree; clicking a category switches to its app list. The picture datatype now sets mskHasAlpha/depth 32 and PDTA_AlphaChannel for PNGs with alpha or tRNS (Hollywood's LoadBrush checks it). OM_GET MUIA_Scrollgroup_Contents on RapaGUI's Scrollgroup subclass now works (Zune's Scrollgroup.mui lacked OM_GET). A category's app list now shows each app's logo (a `\33A[addr,len]` MUI_AlphaData in guest memory), title and description (MUIM_List_Display arrays and `\33A` translated by the MUI bridge). The list format `HIDDEN,,SORTABLE,SORTABLE` works with Zune's MUI 4/5 format patch (aros-5b5fd4c-qrx-zune-list-format.patch, in muimaster.library): the UUID column is hidden, a click on the Title column's title sorts the other way round (docs/qrxos4-vault.png, docs/qrxos4-vault-sorted.png). In a sandbox whose only way out is an HTTPS proxy: `QRX_MOS_RESOLVE=127.0.0.1` (every name resolves there) plus `tools/qrxppc/os4-tests/netbridge.py` (127.0.0.1:443/80 to the proxy by SNI/Host) |
| Pragtical | LuaJIT's machine code must be within a branch (±32 MB, LuaJIT keeps it in 14 MB) of its VM; clib4's mmap probes with AllocVecTags/FreeVec and got memory far above the program | runs (`qrxos4-desktop-pragtical.png`): 8 MB of code memory right behind the program's image, a block of 32 KB or more asked for again right after it was freed comes from there |
| Odyssey | more than 64 MUI custom classes; Calltips/Lamp/Aboutbox.mcc missing; Process.mui; Wait in a nested call; time slices at depth 1; `NameFromLock(0)` | 256 classes, Process.mui and nested Wait (QRXMorphOS); Process.mui's tasks inherit pr_UID (clib4's C context: without it malloc failed and fontconfig's FcConfigEnsure looped forever); Delay in a nested call lets the other tasks run. The abort ("Abnormal program termination") was WebCore's `FontCache::lastResortFallbackFont`: fontconfig had found no font for "serif" (link 0x0398ab2c). There were two causes. First, Odyssey's fonts.conf names `FONTS:_TrueType` and `FONTS:_ttf` (the AmigaOS 4 layout), which now lead to AROS's `FONTS:TrueType`. Second, `ParentDir()` built "dir/.." on AROS, so clib4's `opendir()` failed. The MUI bridge no longer passes `MUIA_Dataspace_Pool` (the program's own pool crashed Zune in `MUIM_Application_Load`), and IMUIMaster's `MUI_Layout` goes to muimaster. Now WebKit renders the start page and the status bar says "Ready" ([screenshot](qrxos4-odyssey.png)); `Dtpic.mui` (no picture datatypes in QRX OS One 64) becomes a `Text.mui` with the picture decoded by QRXOS4, so the toolbar shows its images. The gray area between the toolbar and the address bar is gone: Odyssey's separator layout hook reads `_maxheight` of its child to pick a horizontal or vertical bar, and the MUI bridge's child lists now carry the children's MinMax and box (QRXMorphOS). HTTPS works (`qrxos4-odyssey-https.png`, www.amiga-news.de), and a click on a link loads the article (`qrxos4-odyssey-link.png`); the back button returns to the main page. Odyssey's fonts.conf names FONTS:_TrueType and FONTS:_ttf: each leads to AROS' FONTS:TrueType only when it is missing, so a system with its own FONTS:_ttf (DejaVu) keeps it (tested). The small box after each emoji on the start page is the space drawn with Odyssey's own emoji font (Conf/font/_TrueType), inside its WebKit. Odyssey's own curl and OpenSSL look for the CA bundle in `ENV:SYS/Certificates/ca-bundle.crt` and `DEVS:curl-ca-bundle.crt`. QRX OS One has neither, so the program's own `PROGDIR:curl-ca-bundle.crt` is used (curl error 77 before). Odyssey's network thread shares the main task's bsdsocket errno variable, as threads sharing a library base do. Before, EWOULDBLOCK never reached clib4, and OpenSSL broke off the handshake whenever the server's answer was not there yet (curl error 35). In this sandbox: `QRX_MOS_RESOLVE=127.0.0.1` plus `netbridge.py`, with the proxy's CA added to the test copy of Odyssey's bundle. `QRX_OS4_CALLRING` and `--heartbeat` show such ends |

### OpenGL ES 3.1 for wgpu programs, also on a Raspberry Pi 4 (2026-12-08)

The Craft programs (wgpu's GL backend) ask MesaCreateContext for GLES 3.1. The GL 3.3 door (service
13, `qrx_gl3.c`) now also makes OpenGL ES 3.1 (else 3.0) contexts of the host: `OP_CREATE` takes a
second word of flags (`QGL3_CREATE_ES`, `QGL3_CREATE_BE`). A Raspberry Pi 4 (V3D) has ES 3.1 but
desktop OpenGL 2.1/3.1 only; the board then reports the new feature bit `QEC64_FEATURE_GLES` (4096)
without `QEC64_FEATURE_GL3`, so WebRender and OBS see no change there. What the door does for ES:

- no swap-bytes pixel store in ES: texels from guest memory are swapped by the door per element
  (16- and 32-bit types, packed types), over all bytes the pixel store says the transfer touches;
- `QGL3_CREATE_BE`: a PowerPC program writes buffers in its own byte order and the door cannot know
  their layout when they are given. It keeps every buffer's bytes (a shadow) and gives the host each
  4-byte word swapped (floats, 32-bit integers, uniform and storage blocks, indirect commands). What
  a draw or a pixel transfer reads as bytes or 2-byte values (8-bit colours, 16-bit indices, half
  floats, 16-bit normalized attributes, 8-bit texels from a pixel buffer) is marked byte by byte and
  given again in that form; vertex binding points of ES 3.1 are read too. The conversion is its own
  inverse, so what the host wrote (pack buffers, compute shaders) comes back through `OP_BUFREAD`;
- framebuffer 0 is read as RGBA bytes and turned into ARGB.

`tests/gles_tests.c` checks all of this against the host (llvmpipe ES 3.2, and with
`MESA_GL_VERSION_OVERRIDE=3.1 MESA_GLES_VERSION_OVERRIDE=3.1` as on a Pi 4: then the core test skips
and the ES test passes). On QRXOS4's side (`qrx_os4_mesa.c`) a GLES 3.0/3.1 request gets such a
context; `gen_os4_gles.py` makes `qrx_os4_gles_gen.h` from the guest library: all 423 functions of
the door, reached through the SDK's slots by name and through MesaGetProcAddress (also those the SDK
has no slot for: glDispatchCompute, glBindVertexBuffer, ...). Mapped buffers are guest memory filled
with `OP_BUFREAD` and given back with glBufferSubData. The host's fast GL calls are off while an ES
context is current (they write the GL 2.1 stream).

MesaGetProcAddress' stubs moved r3..r9 up for Self and lost r10, the 8th argument, and 64-bit
arguments were then decoded at the wrong register pair: glBlitFramebuffer (10 arguments) got its
filter as mask and copied nothing, so DeckCraft's window stayed black. A stub now keeps r10 and calls
an alias slot that is decoded as the program made the call; stubs of the fast GL calls (at most 7
register arguments) stay as they were.

Two of these were in QRXMorphOS' MUI layer (`qrx_mos_mui.c`), fixed by that session: MT_MIXED values
near -1 stay numbers, 256 custom-class slots.

Memory: `--mem` takes the guest's memory out of the 2 GB of QRX OS One 64 in one block. Odyssey (a
145 MB program) and Vault crash with `--mem 1200`: a program error then goes into AROS' Alert, whose
AllocMem faults in TLSF at the top of the RAM (bus fault at 0x80000008 in the kernel). With `--mem
800` (Odyssey) or `--mem 500` (Vault) the real error shows. `QRX_MOS_FAULTDUMP` logs where the guest
memory lies and how much AROS memory is left after it.

Debug aids: `QRX_OS4_MUIDEBUG` logs every IMUIMaster call before it runs (a call that never returns
still shows), the engine's `QRX_EC64_FAULTLOG` the registers of a bus fault, and
`QRX_EC64_DUMP_AT_END=sp:LEN:FILE` (or `ADDR:LEN:FILE`) the stack of core 0 at the end.
`--sample N` logs pc, lr and callers every N million PowerPC instructions (a busy loop);
`--heartbeat MS` the tasks with their signals and return chains (a wait, also in nested calls);
`QRX_OS4_CALLRING` the last 1500 library calls (no allocation, mutex and time calls) once a
task polls with Delay 200 times in a row, and the tasks when a program writes clib4's
"Abnormal program termination".

### Outline fonts, code memory near the program, programs started by programs (2026-12-08)

- **Outline fonts** (`qrx_os4_font.c`): `OpenOutlineFont(name, list, flags)` gives a struct
  OutlineFont whose `olf_EEngine` takes `ESetInfo` (OT_DeviceDPI, OT_PointHeight, OT_GlyphCode),
  `EObtainInfo(OT_GlyphMap)` and `EReleaseInfo`. The glyphs are drawn once each with `Text()` of the
  host's font of that name and height (AROS scales a bitmap font, else topaz) into a one-plane
  bitmap and kept as a one-bit `struct GlyphMap` in guest memory until `CloseOutlineFont`. Code
  points beyond Latin-1: the box-drawing ones as `- | + #`, else `?`.
- **Text() into the program's own bitmaps** (PuTTY's terminal lines): `Move`, `SetFont`,
  `SetSoftStyle`/`AskSoftStyle`, `SetRPAttrs(RPTAG_Font)` and `Text` on a RastPort of a bitmap of
  QRXOS4's draw with the host's font behind the RastPort's (else topaz 8) in its pens, colours and
  draw mode. QRXMorphOS' graphics does not know these bitmaps; before, the line was garbage.
- **Keys**: a ReAction window whose program asks for `IDCMP_RAWKEY` without `IDCMP_VANILLAKEY`
  gets every key as `WMHI_RAWKEY` (PuTTY ignored `WMHI_VANILLAKEY`).
- **menuclass `MA_Parent`**: the object a menu item was added to (`OM_ADDMEMBER`, `MA_AddChild`).
  PuTTY walks up its menu with it; without it, it copied a label from 0xff000000, and the host's
  `strcpy` on that address took QRX OS One 64 down. `strcpy` now copies an empty string from an
  address outside the program's memory (logged).
- **diskfont `OpenDiskFont`** asks for the designed size first, else the nearest font in memory:
  diskfont's scaling of a bitmap font (topaz 8 to PuTTY's 11) is avoided.
- newlib's `isw*` classes and `towupper`/`towlower` (PuTTY prints a server's banner through
  `iswprint`; it was all `?`).
- **space.gadget's box**: `SPACE_AreaBox` / `SPACE_RenderBox` give the space's box in the window;
  ReAction's picture of the window then leaves that box alone, the program draws there itself.
- **Code memory near the program** (Pragtical's LuaJIT): behind a program of 1 MB or more QRXOS4
  keeps an 8 MB pool (4 KB pages). A block of 32 KB or more asked for with `AllocVecTags` again
  right after the same size was freed (a JIT probing for memory within branch range) comes from
  there; `FreeVec` gives its pages back. `QRX_OS4_NONEAR` turns it off.
- **Programs started by programs**: `SystemTagList` of an AmigaOS 4 program runs
  `C:QRXOS4 --mem <this one's> --log <this log>.<n>`; the Craft launchers' 100 MB programs did not
  fit the 96 MB default.

### Several layers at once (2026-12-15)

![Native AROS, OpenGL, MorphOS and AmigaOS 4 programs side by side](qrxos4-desktop-layers.png)

`docs/qrxos4-desktop-layers.png`, in QRX OS One 64 at the same time: the QRX Terminal and an AROS
shell (native m68k64 AROS), EC64GLDemo (OpenGL on the GL door), the MorphOS MUI test program
`mos-tests/mui` under QRXMorphOS (on Zune) and Formbrod (AmigaOS 4, ReAction) under QRXOS4. The
QRXMorphOS used for it is built from the current sources; the one in the bundle (2026-11-29) still
starts Amelinium_MOS without a window, the current one gets it to its start screen
("Initializing network...", where it then stays). The x86 runtimes and QRXMach have no program
running on the 64-bit desk yet, so they are not in the picture.

## Shipped with the system (2026-12-15)

The AmigaOS 4 programs tested here that run are part of QRX OS One 64 (`distfiles/QRXOS4`,
`docs/compat/DISTFILES.md`): 43 original OS4Depot archives with their readme (licence field and
distribute field), V-MPlayer unpacked (lha and lhasa skip its program files). Not shipped: The
Battle for Wesnoth (634 MB) and Quasar (184 MB), too large for the repository, Accord (distribute:
no), and the programs that did not run. The build puts them into APPS:AmigaOS 4, and the start
menu's "All Apps" tab starts them with QRXOS4; AmiCommander started that way in QRX OS One 64:

![Start menu, All Apps, AmigaOS 4](compat/screenshots/startmenu-all-apps-amigaos4-qrxdesktop.png)
![AmiCommander started from the start menu](compat/screenshots/amicommander-1.2-os4-startmenu-qrxdesktop.png)

## amiga-news list 13.11.–10.12., OS4 part (2026-12-16)

State per app in `docs/compat/apps.tsv`. Newer versions: Quasar 0.9.3 Beta runs (start page,
`compat/screenshots/quasar-0.9.3-os4-host-qrxos4.png`; a stale `T:quasar.load` from an earlier run
makes its launcher stop with "start-busy"). The Abbey of Crime OS4 0.6 runs to its title screen
(the package of 2 December lacked `AbadiaExtensum.dat`). AmiSSL 6.2 (installed in the test system):
Vault loads its catalogue over HTTPS with it, and OS4 wget fetches aminet.net over HTTPS. LumiGram
0.5 opens its main window in QRX OS One 64, but its contents stay incomplete (IMUIMaster slots
30/34/35). Odyssey is 4.1.0. Not testable here: Neon Blast (itch.io), Kyvos (ko-fi), YAM nightly
(GitHub release page 403); libegl_wrap is a set of link libraries.

Fixed in the loader (`qrx_os4.c`) for the OS4Depot uploads:

- A program stripped after `ld -q` (cabextract 1.12) keeps its relocations, but their symbol
  table is gone (`sh_link` 0). Such an image is now placed at the same offset within 64 KiB as its
  link address, and only the absolute words and high halves move by the distance. cabextract
  extracts a CAB file.
- A load segment with only bss (FileSiz 0) may name an offset past the end of the file (Hollywood
  plugins such as `pcx.hwp`). It is no longer refused.

Freeciv 3.2.7 (SDL3 client, OS4Depot `game/strategy/freeciv.zip`) shows its main menu in QRX OS
One 64 (`compat/screenshots/freeciv-3.2.7-os4-qrxdesktop.png`, about 20 minutes after the start)
when started as `SetEnv SDL_RENDER_DRIVER software` and `freeciv-sdl3 -P none`. It needs
`libc.so` and `libgcc.so` in its `SObjs/` (copied from another OS4 program). What was fixed for it:

- minigl.library opens as a library whose calls answer 0 (libauto otherwise aborts at start).
- newlib `ldexp`, `ldexpf`, `scalbn`, `scalbnf` and `strcoll` were missing.
- newlib `ungetc` gives the byte back by seeking. AROS' `ungetc` followed by `fread` set the
  stream error, so bzip2 could not read the compressed data files ("No usable default tileset").
- dos `ScanVars` calls its hook for each environment variable. SDL3 fills its hint table that way,
  so `SDL_RENDER_DRIVER` now reaches it.

Its own SDL3 compositing renderer cannot show anything. Freeciv draws into an RGBA8888 texture,
and that renderer only takes ARGB8888, so SDL converts by locking an ARGB8888 texture. This
build's `OS4_LockTexture` refuses that format with "Unsupported pixel format" (its check is the
reverse of the SDL source; the SDL3 of Wesnoth and Mupen64Plus has it the right way round), so
the window stays black. The software renderer draws through the window framebuffer. The sound
plugin hangs the program, hence `-P none`. A new game (it starts `freeciv-server`) was not tried.

Still open: Hollywood programs that load their plugins with LoadSeg (Image2PDF, SilkRAW) reject
them after loading. MegaZoid needs minigl.library, XmasLights the Workbench compositing, and
KickstartStudio camd.library.

## amiga-news releases up to 18.12. (2026-12-18)

State per app in `docs/compat/apps.tsv`. Run in QRX OS One 64:

- MCAmiga 1.0 shows both of its file lists (`compat/screenshots/mcamiga-1.0-os4-qrxdesktop.png`).
- Amelinium 2.0.3 (OS4Depot) and 2.0.4 (Aminet) show the language choice on the first start
  and then the browser window (`compat/screenshots/amelinium-2.0.4-os4-qrxdesktop.png`).
- iGame 3.0.0 shows its main window with the filter, the games list, the genres and the menus
  (`compat/screenshots/igame-3.0.0-os4-qrxdesktop.png`).
- TeX Live 2025: `pdftex -ini` builds `pdflatex.fmt`, then pdfLaTeX sets a one-page PDF
  (`compat/screenshots/texlive-2025-os4-hello-pdf.png`, the page it wrote).
- irssi 1.4.5 opens its own terminal window when started from a shell
  (`compat/screenshots/irssi-1.4.5-os4-qrxdesktop.png`).

markdown.datatype 1.3.1 is a PPC datatype class, which QRXOS4 does not load. Its MarkdownPrefs
program opens its ReAction window on the host.

Urltext.mcc, render.library and guigfx are missing for iGame, but it does without them. The
Blackflow full version is sold on itch.io, which cannot be reached from here.

Fixed for these programs:

- A MUI custom class that a program opens as a library (`mui/TextEditor.mcc`,
  `mui/NListview.mcc` ...) is now a library base when Zune has the class in
  `SYS:Classes/Zune`. MUI here is the host's Zune, which creates these objects itself.
- intuition `GadgetBox` gives a gadget's box. irssi's terminal gadget, a class of its own in a
  ReAction layout, reads its size from it; before that it stayed empty.
- utility `Strlen` was missing.
- A `--mem` larger than the largest free block less 256 MB is cut down, with a message.
  Earlier, iGame and LumiGram stopped without a window after `--mem 1200`, because the
  `muimaster.library` opened after that could no longer be loaded. A program that names
  muimaster.library now gets Zune opened before its guest memory is taken.
- When two DOS handles share one host `FILE` (both ends of a `PIPE:`, irssi), it is closed only
  once at exit (the host aborted with a double free).

## Faster library calls: mutexes, CopyMem, MoveMem/SetMem on the host (2026-12-19)

A call from the PowerPC code into a QRXOS4 interface normally costs a round trip into the guest
(about 17 µs). The call statistics now measure the time as well as the count:

- `QRX_OS4_CALLSTAT=1`: per interface method, the top 15 by calls and by time, every 20 s and at exit.
- `QRX_MOS_CALLSTATS=1` (QRXMorphOS): the same per library function (top 30).

TeX Live (`pdflatex hello.tex`) spent most of its time in clib4's stdio locks: 114,000
`MutexObtain`/`MutexRelease` and 84,000 `AttemptSemaphore` for one page, plus 48,000 `MoveMem`,
40,000 `CopyMem` and 27,000 `SetMem`. The door's host (`qrx_mos_fast.h`) now answers these itself:

- exec: `MutexObtain`, `MutexRelease`, `MutexAttempt`, `AttemptSemaphore` (uncontended: the
  semaphore is free or this task's; otherwise the guest does it), `CopyMem`, `CopyMemQuick`.
- utility: `MoveMem`, `SetMem` (a call window of its own, `QRX_PPCD_UTPC`).

The door block says so with `"FAS3"` in `QRX_PPCD_HLE` (slots in `QRX_PPCD_EXSLOT2`, the
utility window in `QRX_PPCD_UTPC`/`UTSLOT`); an engine that reads `"FAS1"`/`"FAS2"` leaves those
calls to the guest, as before. `QRX_OS4_NOFASTEXEC=1` switches all of it off.

| pdflatex hello.tex (guest) | first run | second run |
|---|---|---|
| before | 19 s | 10 s |
| after | 4 s | 4 s |

4.2 million library calls of that run are answered on the host. What is left is the guest's file
system (ExamineDir and Lock cost about 2 ms each through AROS' DOS).
