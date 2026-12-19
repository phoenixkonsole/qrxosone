# QRX OS One

Native 68K desktop operating environment on Deadwood AROS (Motorola 68K).

| path | content |
|------|---------|
| `qrx-os-one/qrx-amiga68k-live-v0.20.3.7.4.6.6.22.5.11-amiga-launcher-jit-selftest/` | current cumulative source **22.5.11** (start with `README-22.5.11.txt`) |
| `qrx-os-one/handoff-input/` | the unchanged 22.5.10 handoff ZIP this release is based on |
| `dist/` | `QRX-OS-One-22.5.11-CUMULATIVE-SOURCE.zip`, prebuilt 22.5.11 m68k HUNK tools, `SHA256SUMS` |
| `upstream/` | archived bases: Deadwood AROS sources (latest master + pinned commit), our Deadwood amiga-m68k build (ROMs, LiveCD ISO, ADF, SDK), ReactOS 0.4.15, port prefetch script - see `upstream/README.md` |

Experimental QRX86 m68k JIT work (default **off**):
[audit](docs/QRX86_JIT_AUDIT.md), [measurements](docs/QRX86_PERFORMANCE.md),
[compatibility](docs/QRX86_COMPATIBILITY_MATRIX.md),
[cross-build and FS-UAE](docs/QRX86_BUILD.md).
PrBoom currently runs slower with this experimental QRX86 backend.
On ARMithlon the [QRX86 host door](docs/armithlon/performance-2026-11-03.md) replaces it.
FS-UAE’s separate host m68k JIT now works using the
[patched emulator and validated profile](tools/qrx86/fsuae/README.md).

**Raspberry Pi 4 SD card image** (QRX OS One 64 by default, with Aura, ARES AV, users with encrypted homes,
fail-safe updates from the App Store, remote control from a Mac, the jack and a mixer in the taskbar; the App
Store ports ThunderCat, ThunderRaven, GIMP, PawOffice, PawCAD, PawSlic3, QRXCode, KittyPlay, PawHub, ARES AV, PawCast and Blender installed, 273 tested programs of all platforms in the start menu's "All Apps"): `dist/pi4/QRX-ARMithlon-Pi4-2026-12-18.img.xz.part*` (snapshot 2026-12-18, release text `dist/snapshot-2026-12-18.md`, 32 GB card, on the base of `pi4-2026.12.14-pre1`; QRX OS One 64 for Linux x86-64: `dist/qrx64/`; with QRXOS4, Windows programs installed by their setup listed under "Windows Software" in the QRX start menu, signed App Store catalog for app updates),
what changed against the black screen of the 21d image, the boot logs on the card and how to build it:
[docs/armithlon/raspberry-pi-image.md](docs/armithlon/raspberry-pi-image.md).

ARMithlon 1.1 cumulative source and native host integration:
[build and M1 validation](docs/ARMITHLON_INTEGRATION.md).

ARMithlon on Apple Silicon (68k JIT, Metal RTG, HostFS, AHI, QRX86 host door):
[measurements, changes and open work](docs/armithlon/performance-2026-11-03.md).
FPU in the 68k JIT and two FPU faults fixed: [docs/armithlon/fpu-jit-2026-11-07.md](docs/armithlon/fpu-jit-2026-11-07.md).
Amiga, PC and Mac volumes side by side, and the road to historical Mac
filesystems (MFS/HFS/HFS+, DiskCopy/NDIF, AppleDouble):
[docs/armithlon/roadmap-volumes-2026-11.md](docs/armithlon/roadmap-volumes-2026-11.md).
Read-only Mac image containers (raw, DiskCopy 4.2, NDIF data forks, Apple
Partition Map) plus MFS, HFS and HFS+/HFSX readers (resource forks, Finder
info, HFS wrapper) and AppleSingle/AppleDouble/MacBinary II/BinHex 4.0 fork
containers, all with synthetic guest tests:
[tools/armithlon/macimage](tools/armithlon/macimage).

QRX OS One 64 runs the x86 code of Windows programs on the host (board service 17, with the door's
JIT on AArch64), 8.8x faster than qrx-win32's own interpreter in the EC64 for `dxtest.exe`:
[docs/armithlon/qrx64-umstieg.md](docs/armithlon/qrx64-umstieg.md).

Windows benchmarks up to 2001 under qrx-win32: **Final Reality 1.01** installs with its own
InstallShield setup and runs its whole benchmark (2D, Direct3D, results) in the 64-bit reference
build with a software host GPU; five qrx-win32 fixes, an on-request installer (no proprietary files
in this repository) and the open points:
[docs/armithlon/retro-benchmarks-2026-11.md](docs/armithlon/retro-benchmarks-2026-11.md).

Linux i386 GUI work: [embedded X11 subset and AROS windows](docs/QRX_X11.md).

MMX/SSE/SSE2/SSE3/SSSE3 for Windows and Linux x86 programs (CPUID now reports them), checked
bit for bit against a real CPU and on big-endian m68k, carried through the ARMithlon door and
partly translated to NEON by the ARM64 x86 JIT: [docs/QRX86_SIMD.md](docs/QRX86_SIMD.md).

Linux x86-64 programs: a long-mode interpreter (`qrx64core`, sharing the x87 and SIMD units)
and `qrx-x64`, which runs unmodified dynamically linked Ubuntu binaries (bash, python3, perl,
tar, xz, git, make …) bit for bit like a real CPU, with processes (fork, vfork, execve, wait),
real signal delivery, shared memory (MAP_SHARED, SysV, MIT-SHM), threads, sockets (TCP, AF_UNIX
with SCM_RIGHTS, epoll, eventfd) and X11 to the host – unmodified Chromium 158 runs in it and
renders pages (headless screenshot byte-identical to native, and the full browser window on X11) (Mesa OpenGL 4.5 / Vulkan 1.4 in software), also built for
m68k and AArch64:
[docs/QRX86_64_LINUX.md](docs/QRX86_64_LINUX.md).

PawOffice, based on LibreOffice 26.8.3.1, for QRX OS One 64 (m68k64-unknown-aros): Writer runs in its own
window on QRXDesktop with a German user interface and opens documents (2026-12-01,
[screenshot](docs/screenshots/pawoffice-writer-qrxdesktop.png)); headless conversion to PDF works too. m68k64 UNO
bridge, an Intuition VCL plugin (svp/cairo, damage-only blits), its own branding and an App Store entry. Sources in
`upstream/libreoffice`, patches and scripts in [tools/pawoffice](tools/pawoffice/README.md) (the name: LibreOffice is
a trademark of The Document Foundation).

Blender 2.79b as a 68k AROS program, headless stage with the second 68100 core:
[plan, state and measurements](docs/BLENDER_AROS68K.md), [build](tools/blender/README.md).

ThunderRaven for AROS, Thunderbird 153.8.0's source for QRX OS One 64 on ThunderCat's Gecko port, starts to its
mail window in the guest, with an App Store package: [port, patches, naming](tools/armithlon/thunderraven/README.md).

GIMP 3.2.8 with its GUI (GTK 3 with an Intuition GDK backend) for QRX OS One 64, with an App Store package;
upstream archives in `upstream/gimp`, patches and the QRX code separately in `tools/gimp`:
[port, build, tests](docs/armithlon/gimp-qrx64.md).

KittyPlay, the media player of QRX OS One 64: VLC media player 3.0.24 (with FFmpeg 7.1.1) with its own
player window, video and board sound output, FPU build and an App Store package; upstream archives in `upstream/vlc`,
patches, the QRX modules and the KittyPlay branding separately in [tools/vlc](tools/vlc/README.md).

PawCast, the streaming and recording studio of QRX OS One 64: OBS Studio 32.2.2 with its Qt GUI (scenes, sources,
preview on the host's GPU through the GL 3.3 door, recording, RTMP/RTMPS streaming, screen capture of the Workbench
screen, x264 on all cores) and an App Store package; upstream archives in `upstream/obs-studio`, patches, the AROS
parts and the PawCast branding (own name, as OBS's trademark policy asks) separately in [tools/obs](tools/obs/README.md).

Code - OSS 1.148.0 (the open-source base of VS Code) for QRX OS One 64: the web workbench in ThunderCat,
with the native `qrxcode-server` for files, search on all cores and AROS shells, syntax highlighting
without WebAssembly, and an App Store package; upstream source in `upstream/code-oss`, patches and the
QRX code separately in [tools/code-oss](tools/code-oss/README.md).

**PawHub**, the git client of QRX OS One 64: GitHub Desktop 3.7.1's interface in ThunderCat, with git itself
running natively in `pawhub-server` (libgit2 1.9.7, mbedTLS 3.6.8; the git command lines Desktop issues,
byte-identical to git, tested against git and in the EC64 guest), token sign-in to GitHub and an App Store
package; upstream archives in `upstream/pawhub`, patches and the QRX code separately in
[tools/pawhub](tools/pawhub/README.md).

**PawSlic3**, the 3D printing slicer of QRX OS One 64: PrusaSlicer 2.9.7 with its GUI on wxWidgets 3.3 (Qt toolkit,
on PawCAD's Qt 6 port), slicing on all cores with the FPU (3DBenchy to G-code in the EC64 guest), the 3D view on the
host GPU and an App Store package; unchanged archives in `upstream/pawslic3`, Debian's and our patches and the QRX
code separately in [tools/pawslic3](tools/pawslic3/README.md) (also: name and trademark, USB). IPv6 in the guest's
socket layer (address parser fix, multicast groups, IP options): [tools/armithlon/rust/README.md](tools/armithlon/rust/README.md).

llama.cpp (b12843) for QRX OS One 64 and **Aura**, the AI assistant on its desktop: a chat window that answers
with a small language model running locally, the AI Assistant Settings (model, downloads of small chat models with
a free-space check, answers, performance, personality), big endian GGUF loading, FPU math and ggml's matrix
products on the host (board service 14); unchanged source in `upstream/llama.cpp`, patches and Aura separately
in [tools/llama](tools/llama/README.md).

**ARES AV**, the antivirus of QRX OS One 64: the ClamAV 1.5.4 engine (libclamav, C and Rust, with OpenSSL 3.5.5)
with a light window of its own (start menu "ARES AV"), shell commands, quarantine, signature updates through the
host and an App Store package; scanner threads on all cores, MD5/SHA hashing on the host (board service 15);
unchanged sources in `upstream/clamav`, patches and the ARES code separately in [tools/aresav](tools/aresav/README.md).

QRXPPC PPC32 integer/FPU reference interpreter, Tier-1 PPC→68k-JIT with
lazy CR0, CR0…CR7 compare forms, block chaining for direct, conditional and
indirect branches, byte/halfword JIT accesses, guarded boundary checks,
deterministic differential fuzzing
(valid and fault paths, full 32-bit and boundary addresses), guest tests and a
byte/halfword-check [mutation test](tools/qrxppc/mutation_test.sh):
[specification](docs/QRXPPC_SPEC.md), [build](tools/qrxppc/build.sh).

**QRXOS3**: AmigaOS 3.x 68k programs (HUNK executables) unchanged in QRX OS One 64, on the 68100EC64's
own 32-bit mode with QRXMorphOS' HLE libraries (plus regions and a layers.library), the 68k code run on
the host through board service 19. Velox, the 68k assembler web browser from Aminet, shows a page on
QRXDesktop with 4 cores and 4096 MB (AROS 64 with RAM above 2 GB):
[docs/QRXOS3.md](docs/QRXOS3.md), [screenshot](docs/screenshots/qrxos3-velox-qrxdesktop.png),
[tests](tools/qrxppc/test_os3.sh).

**QRXMorphOS**: MorphOS PowerPC programs side by side with native ones in QRX OS One 64, like Wine:
the MorphOS ELF is relocated into its own 32-bit guest space, run by QRXPPC, and exec, dos, utility,
intuition (windows, own screens, gadgets), graphics (bitmaps, blits, palette), cybergraphics, gadtools,
diskfont, locale and timer.device are implemented by the host (no MorphOS files needed); MUI programs,
custom classes with PPC dispatchers included, run on Zune (needs the AROS 64 STACKED patch). Native MorphOS
PPC libraries load from files (PROGDIR:, MOSLIBS:), like Wine's native DLLs. Each MorphOS
program is an ordinary AROS process, so several run at once over the EC64's cores. Checked on the host and
in the EC64 guest (2 and 4 cores): API suite, ReadArgs, a CPU differential test against native code, and
Wayfarer's real loader stub (its payload is an encrypted container that only MorphOS' objdata.library opens):
[docs/QRXMORPHOS.md](docs/QRXMORPHOS.md), [tests](tools/qrxppc/test_mos.sh).

IPFS client with a complete guest-side CLI (`QRXIPFSPub`: add, ls, get,
pin/unpin, version, repo), native local 68K node (`QRXIPFSD`), native
libp2p peer (`QRXIPFSP2P`: Noise, Yamux, Bitswap 1.2, Kademlia), public
`IPFS:` drive (assign) with revisions, and encrypted volume images for
QRX Drive: [docs/QRX_IPFS.md](docs/QRX_IPFS.md).
