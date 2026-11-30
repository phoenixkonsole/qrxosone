# QRX86-64: Linux-x86-64-Programme (`qrx-x64`, 2026-11-30)

Spotify für Linux gibt es nur als x86-64. Bisher konnte QRX nur 32-Bit-x86 (i386/Win32)
ausführen. Jetzt gibt es einen eigenen Long-Mode-Kern und eine x86-64-Linux-Persönlichkeit.

## Bausteine

* `x86-runtime-22.5.12/core/qrx64core.[ch]` – x86-64-Interpreter, eigene Übersetzungseinheit,
  damit der 32-Bit-Kern auf dem 68k seine 32-Bit-Pfade behält:
  16 × 64-Bit-Register, REX (auch SPL/BPL/SIL/DIL und R8B–R15B), RIP-relative Adressen,
  64-Bit-Operanden mit vorzeichenerweiterten imm32, `movabs`/moffs64, MOVSXD, CQO/CDQE,
  64×64→128-MUL/IMUL und 128/64-DIV/IDIV ohne `__int128` (m68k hat keins), CMPXCHG16B,
  SYSCALL (RCX/R11 wie die Hardware), ENDBR64, FS/GS-Basis, dreistufige Seitentabelle
  über den 47-Bit-Adressraum.
* Gemeinsam mit dem 32-Bit-Kern: die x87-Einheit (`core/qrx86x87.h`, aus `qrx86core.c`
  herausgelöst, unverändert) und die SIMD-Einheit (`core/qrx86simd.h`, hier mit XMM0–15),
  dazu die REX.W-Formen (`movq r64↔xmm/mm`, `cvtsi2ss/sd r64` mit exakter
  Ganzzahl-Rundung, `cvt(t)ss2si/sd2si r64`, `movnti m64`). CPUID: Core-2-Klasse mit LM,
  SYSCALL, NX, LAHF, CX16, SSE3/SSSE3; Markenname „QRX86-64 Virtual CPU (SSE3/SSSE3)“.
* `x86-runtime-22.5.12/linux64/` – `qrx-x64 [-r ROOT] [-t] [-b BUDGET] [-e VAR=WERT]… PROGRAMM`:
  ELF64 statisch, PIE und dynamisch (PT_INTERP, `ld-linux-x86-64.so.2` unter ROOT), Auxv,
  rund 80 Systemaufrufe der x86-64-ABI (Dateien und `*at()` mit Verzeichnis-fd, getdents64,
  stat/newfstatat/statx, mmap mit PROT_NONE-Reservierungen, brk, arch_prctl, futex,
  Pipes, Uhren, prlimit, getrandom …) auf portablen POSIX-Aufrufen (Linux-Host, AROS posixc).
* Gebaut von `build-target.sh` (AROS m68k, HUNK) und `build-ec64.sh` (68100EC64).

## Prüfung

| Test | Ergebnis |
| --- | --- |
| `tests/gen-diff-test64.py`: Integer-ISA, alle Größen, REX-Register, RIP-relativ, gegen die echte CPU | 6 Seeds, 2 153–3 233 Fälle je Seed, alle bitgleich; ein absichtlich falscher ADC wird erkannt |
| `tests/gen-simd-test64.py`: SIMD mit XMM0–15 und REX.W-Formen | 5 Seeds × 1 752–2 336 Fälle bitgleich |
| x87-Differential (`fpu-diff.c` als x86-64) | 11 205/11 205 |
| dieselben Tests mit `qrx-x64` für **m68k (68040, Big-Endian)** unter qemu-m68k | alle bitgleich |
| dieselben mit `qrx-x64` für **AArch64 (Pi 4)** unter qemu-aarch64 | alle bitgleich (nach der FMA-Korrektur unten) |
| unveränderte Ubuntu-24.04-Programme, dynamisch gelinkt: `ls`, `sort`, `grep`, `sed`, `find`, `gzip`, `xz`, `tar`, `md5sum`, `sha256sum`, `awk`, `bash`, `perl`, `python3` (json, hashlib, re) | Ausgabe = nativ; `python3` auch mit `qrx-x64` als AArch64-Programm |
| vektorisiertes glibc-Programm (`-O3 -mssse3`) | = nativ, auch auf m68k |

Alles davon läuft in `tests/run-host-tests.sh` mit.

Gefunden und behoben dabei (betrifft auch den 32-Bit-Kern im Host der Pi-Tür): auf AArch64
fasst GCC `a*b - p` im Dekker-Produkt zu einer FMA zusammen, wodurch `sqrtps/pd` bei
gerichteter MXCSR-Rundung um 1 ulp danebenlag. Jetzt: exakte Host-FMA, wo es eine gibt,
sonst Dekker ohne Kontraktion.

## Ziele: Pi 4 und ARMithlon x86-64

* **Pi 4 (AArch64-Host):** `qrx-x64` läuft als Host-Programm (geprüft unter qemu-aarch64).
  Der x86-JIT der ARMithlon-Tür ist bisher 32-Bit (IA-32 → AArch64, mit SSE→NEON aus
  `docs/QRX86_SIMD.md`); ein Long-Mode-Frontend für diesen JIT ist der nächste große
  Leistungsschritt für x86-64-Programme auf dem Pi.
* **ARMithlon auf x86-64-Host:** Hier ist der Gastcode dieselbe Architektur wie der Host. Der
  Türen-Interpreter rechnet heute alles nach; der schnellste Weg wäre, x86-64-Gastcode in
  einem abgeschotteten Host-Prozess (seccomp/ptrace-Systemaufruf-Umleitung) direkt laufen zu
  lassen – das steht noch aus.

## Threads und Netzwerk (2026-11-30)

* **Threads:** `clone` mit `CLONE_VM` (SETTLS, PARENT/CHILD_SETTID, CHILD_CLEARTID), futex
  WAIT/WAKE/BITSET/REQUEUE/CMP_REQUEUE/WAKE_OP mit relativen und absoluten Timeouts,
  `gettid`, `tgkill`, `sched_yield`. Alle Threads eines Prozesses laufen kooperativ in einem
  Host-Thread mit Zeitscheiben (1 Mio. Befehle); dadurch bleiben LOCK-Befehle atomar, ohne
  dass der Interpreter etwas dafür tun muss. Der Adressraum (`x64mem`) ist geteilt, jeder
  Thread hat seinen TLB, ein Zähler macht veraltete Einträge nach unmap/mprotect ungültig.
* **Warten:** ein Systemaufruf, der warten muss, spult RIP auf das `SYSCALL` zurück und läuft
  wieder, wenn sein Thread an der Reihe ist (futex, Lesen/Schreiben auf Socket/Pipe/eventfd,
  poll/ppoll/select/pselect6, epoll_wait/pwait/pwait2, nanosleep/clock_nanosleep, connect).
  Warten alle Threads, schläft der Emulator in einem einzigen Host-`poll()` bis zum ersten
  Deskriptor oder Termin. Wirkliche Verklemmungen werden gemeldet.
* **Sockets:** echte Host-Sockets AF_INET/AF_INET6/AF_UNIX (stream, dgram, seqpacket),
  sockaddr übersetzt (auch für das macOS-Layout), AF_UNIX-Pfade durch die ROOT-Abbildung,
  abstrakte Namen als Dateien; accept4, sendto/recvfrom, sendmsg/recvmsg mit **SCM_RIGHTS**
  (Deskriptoren zwischen Prozessen), Socket-Optionen, nicht-blockierendes connect.
  Dazu epoll (level-getriggert, ONESHOT), eventfd (auch Semaphor), memfd, Pipes.
  Auf AROS (posixc ohne BSD-Sockets) liefern Sockets vorerst `EAFNOSUPPORT`.

| Test | Ergebnis |
| --- | --- |
| `tests/x64/thr.c`: 8 pthreads, Mutex, Condvar, Barrier, `__thread`, Atomics, Join, `pthread_cond_timedwait` | = nativ, auch mit `qrx-x64` für AArch64 und m68k |
| `tests/x64/net.c`: TCP-Echo 100 KB zwischen Threads, nicht-blockierendes connect + poll, socketpair + SCM_RIGHTS, epoll + eventfd | = nativ, auch auf AArch64 und m68k |
| `tests/x64/web.py`: Ubuntu-`python3` mit `ThreadingTCPServer`/`http.server` und 4 parallelen `urllib`-Clients | = nativ |
| Ubuntu-`python3` holt `https://pypi.org/simple/pip/` (TLS im emulierten OpenSSL 3.0) | Status 200, 109 293 Bytes |

## Grafik für x86-64-Linux-Programme

`qrx-x64` läuft auf dem Host (Pi 4, x86-64). Mit den AF_UNIX-Sockets sprechen x86-64-Programme
direkt mit dem X-Server des Hosts; Mesa des Gastes rendert in Software:

| Test (Xvfb, Ubuntu-x86-64-Binärdateien unverändert) | Ergebnis |
| --- | --- |
| `xdpyinfo` | läuft |
| `glxinfo -B` | OpenGL 4.5 Core, llvmpipe (LLVM 20) – LLVM erzeugt zur Laufzeit x86-64-Code, den der Interpreter ausführt |
| `glxgears` | rendert richtig, ~13 Bilder/s auf diesem Server (Bild: `docs/qrx-x64-glxgears.png`) |
| `vulkaninfo --summary` | Vulkan 1.4.318, lavapipe |

Nicht da: GPU-Beschleunigung für x86-64-Linux-Programme (dafür bräuchte es die DRM-ioctls
von `/dev/dri` oder einen GL-Weiterleitungsweg wie die GL-Tür der 68k-Seite) und MIT-SHM
(SysV-`shmget`; X-Programme nehmen dann `XPutImage`).

Für **Windows-Programme** gibt es Direct3D, Glide, OpenGL und Vulkan als Host-API-Wrapper in
der ARMithlon-Engine (`engine/full68k/qrx_hostapi_{d3d,glide,gl,vk}.c` mit der Host-GPU);
DirectDraw ist mit `dxtest.exe` geprüft, die vier 3D-Schnittstellen mit einem echten
Windows-Programm unter Linux noch nicht (siehe `docs/armithlon/raspberry-pi-image.md`).

## Noch nicht da (für Spotify/Chromium nötig)

`fork`/`execve` und mehrere Prozesse (Chromium startet Renderer-, GPU- und Netzwerkprozesse),
Signalzustellung (Handler werden angenommen, aber nie aufgerufen), `/proc/self/*` außer `exe`,
SysV-Shared-Memory, MAP_SHARED zwischen Prozessen, timerfd/signalfd/inotify, AVX (Chromium
läuft mit SSE3, manche Bibliotheken bevorzugen AVX2, wenn CPUID es meldet – wir melden es nicht).
