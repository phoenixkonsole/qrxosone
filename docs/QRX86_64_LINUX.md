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

## Prozesse, Signale, geteilter Speicher (2026-11-30)

* **Prozesse:** alle Gastprozesse einer Sitzung laufen im selben Host-Thread unter einem
  gemeinsamen Scheduler. `fork` kopiert den Adressraum (`x64_mem_clone`), `vfork`/
  `clone(CLONE_VM|CLONE_VFORK)` (posix_spawn) teilt ihn und lässt den Elternteil bis zum
  `execve`/Ende warten. `execve` mit Prüfung vor dem Punkt ohne Rückkehr, `#!`-Skripte (bis
  4 Stufen), CLOEXEC, zurückgesetzte Handler. `wait4`/`waitid` (WNOHANG, WNOWAIT), Zombies,
  Waisen, `getppid`/`setsid`/Gruppen-Aufrufe. Die Sitzung endet mit dem ersten Prozess.
* **Signale:** echte x86-64-`rt_sigframe` (ucontext, siginfo, FXSAVE-Abbild mit x87/MXCSR/
  XMM0–15) und `rt_sigreturn`; `sigaction` mit SA_SIGINFO/SA_RESTART/SA_NODEFER/
  SA_RESETHAND/SA_ONSTACK, `sigaltstack`, Masken je Thread, prozess- und threadgerichtete
  Signale (`kill`, `tgkill`, `pthread_kill`), `sigpending`, `sigsuspend`/`pause`, `alarm`,
  `setitimer(ITIMER_REAL)`. Wartende Aufrufe werden mit EINTR unterbrochen oder bei
  SA_RESTART neu gestartet. Standardaktionen (Ende mit Signalstatus, Ignorieren), SIGPIPE bei
  EPIPE, SIGCHLD an den Elternteil. CPU-Fehler werden Signale: Seitenfehler → SIGSEGV mit
  `si_addr`, #UD → SIGILL, #DE → SIGFPE, INT3 → SIGTRAP; mit Handler kehrt das Programm zurück.
* **Geteilter Speicher:** `MAP_SHARED` anonym (ein Host-Block, nach `fork` geteilt) und auf
  Dateien (eine Host-Seite je Datei/Offset für alle Prozesse, zurückgeschrieben bei msync,
  munmap und Prozessende); SysV-`shmget`/`shmat`/`shmdt`/`shmctl` auf echtem Host-SysV-Speicher
  – dadurch läuft **X11 MIT-SHM mit dem Host-X-Server** (glxgears benutzt es). futexe werden
  über die Host-Adresse des Wortes verschlüsselt, also auch zwischen Prozessen auf geteiltem
  Speicher (Python-Semaphore).
* Dazu: link/symlink(at), fchdir, chown/chmod-Familie, utimensat, set/getres[ug]id, die echte
  Host-UID (git prüft den Besitzer), `dirfd` als 32-Bit-Wert (dash übergibt AT_FDCWD so).

| Test | Ergebnis |
| --- | --- |
| `tests/x64/sig.c`: 15 Prüfungen (SA_SIGINFO, Masken/anstehend, SIGSEGV+siglongjmp mit si_addr, SIGFPE, sigaltstack, EINTR durch alarm, sigsuspend+setitimer, fork-Trennung, Exit-/Kill-/abort-/SIGPIPE-Status, SIGCHLD, Pipes zwischen Prozessen, pthread_kill, vfork+execl) | = nativ, auch mit `qrx-x64` für AArch64 und m68k |
| bash: Pipelines, `$(...)`, Subshells, Hintergrundjobs + `wait`, `xargs -P 4`, `find -exec`, `#!`-Skript mit Exit-Code | = nativ |
| `make` (posix_spawn von `/bin/sh`) | = nativ |
| Python: `subprocess.run`, `check_output(shell=True)`, `multiprocessing.Pool(3)` | = nativ |
| `git init/add/commit/log/status` | = nativ |

## Chromium (2026-11-30)

Unveränderte x86-64-Linux-Binärdateien von Chromium 158 (Chrome for Testing aus Playwright):

| Lauf | Ergebnis |
| --- | --- |
| `chrome-headless-shell --no-sandbox --headless --disable-gpu --single-process --screenshot` | PNG **byte-identisch** zum nativen Lauf (12 s statt 0,5 s): `docs/qrx-x64-chromium-headless.png` |
| volles `chrome --no-sandbox --single-process --no-zygote --disable-gpu` auf X11 (Xvfb) | Browserfenster mit Tabs, Adresszeile, Infoleisten und der gerenderten Seite inklusive JavaScript: `docs/qrx-x64-chromium-window.png` |

| volles `chrome --no-sandbox --disable-gpu` **mit mehreren Prozessen** (Browser, Zygoten, Netzwerkdienst, Renderer, Crashpad) auf X11, dazu `--disable-extensions --disable-component-update --disable-background-networking` | Seite inklusive JavaScript nach rund 60 s im Fenster: `docs/qrx-x64-chromium-window-multiprocess.png` |

![Chromium im QRX-Interpreter](qrx-x64-chromium-window.png)

![Chromium mit mehreren Prozessen im QRX-Interpreter](qrx-x64-chromium-window-multiprocess.png)

Ohne die drei Schalter erscheint das Fenster mit Tabs und Adresszeile, die Seite bleibt aber auf
„Loading...“. Dann laufen Erweiterungs-Renderer, Komponenten-Updates und Downloads im
Hintergrund. Sie belegen den Interpreter, und der Netzwerkdienst beendet sich einmal und wird
neu gestartet. Das ist noch offen. `QRX64_FAULTS=1` schreibt jetzt bei jedem `execve` die
Kommandozeile ins Log, damit sich Prozessnummern ihren Rollen zuordnen lassen.

Was dafür nötig war (alles in `linux64/qrx64linux.c`):

* ein eigenes `/proc` für die Gastprozesse (`self`, `<pid>`, `thread-self`; `fd/N` öffnet die
  Datei des Gast-Deskriptors neu mit eigenem Zugriffsmodus, `fd/` und `task/` als Listen,
  `maps` aus der Seitentabelle, `status`, `stat`, `statm`, `cmdline`, `comm`, `environ`, `auxv`,
  `cpuinfo` passend zur emulierten CPU, `oom_score_adj` u. a.), der Rest vom Host;
* Zugriffsmodus und O_APPEND für `F_GETFL`, memfd-Seals, eine einzige tiefe Kopierfunktion für
  dup/fcntl/fork/neu öffnen (behob eine doppelte Freigabe), 1024 Deskriptoren je Prozess;
* kernelgenaue Prüfungen, auf die Chromium testet: Schreibzugriffe aus Systemaufrufen beachten
  den Seitenschutz (EFAULT; PartitionAlloc prüft das mit `getrlimit`), ungültige Flags bei
  memfd_create/eventfd2/epoll_create1/pipe2/inotify_init1 geben EINVAL (Mojo prüft das);
* `execve("/proc/self/exe")` startet das Programm selbst (Chromiums Kindprozesse);
* statfs/fstatfs, creat, capget/capset, sched_*, mincore, fadvise, fallocate, flock,
  rt_sigtimedwait, rt_tgsigqueueinfo, ein ruhendes inotify;
* Diagnose: `QRX64_FAULTS=1` meldet CPU-Fehler (auch abgefangene) mit den letzten 16
  Systemaufrufen des Threads, und das Ende jedes Kindprozesses.

Offen im **Mehrprozess-Modus** (ohne `--single-process`): Die Zygote braucht die echte PID
des Absenders über `SCM_CREDENTIALS`, die es in einer gemeinsamen Host-Prozess-Emulation so
nicht gibt (mit `--no-zygote` umgangen); der GPU-Prozess findet kein SwiftShader-Vulkan (mit
`--in-process-gpu` umgangen); der Netzwerk-Dienstprozess beendet sich nach der ersten
IPC-Nachricht selbst – noch nicht gefunden. Das volle Chromium lief einmal in einen
timingabhängigen CHECK, der mit Trace nicht auftritt.

## Noch nicht da (für Spotify nötig)

Spotify ist eine CEF-Anwendung (Chromium); die Bausteine dafür laufen jetzt. Es fehlen noch:
der Mehrprozess-Modus (siehe oben), echte Parallelität über mehrere Host-Kerne (alles läuft
kooperativ auf einem), Audio (PulseAudio/ALSA-Gerät), GPU-Beschleunigung, AVX (wird nicht
gemeldet), seccomp/Namespaces (Sandbox: `--no-sandbox`), auf AROS Sockets und SysV-Speicher.
Leistung: Chromium braucht hier etwa das 25-fache der nativen Zeit; der nächste große Schritt
ist ein x86-64-JIT (AArch64 für den Pi, und Direktausführung auf dem x86-64-ARMithlon-Host).

## Spotify für Linux (Stand 2026-11-30)

Getestet mit dem offiziellen Paket `spotify-client 1.3.8.620` (amd64, CEF/Chromium) aus
`repository.spotify.com`, entpackt, Aufruf:
`qrx-x64 -e HOME=… -e DISPLAY=:99 …/usr/share/spotify/spotify --no-zygote --disable-gpu`.

**Ergebnis: Im Interpreter kommt Spotify genau so weit wie nativ auf demselben Rechner.**
Beide starten CEF, den GPU- und die Utility-Prozesse und kommen durch `cef_init`,
`browser_init`, `core_init` und `autologin` bis `main_view_init`/`cef_context_init`. Dort warten
beide auf das Client-Token von `clienttoken.spotify.com`. In der Cloud-Testumgebung gibt es
kein DNS und nur einen HTTPS-Proxy, den Spotifys eigener Netzwerk-Stack nicht nutzt (auch nicht
über `network.proxy.*` in `prefs`). Ohne Token zeigt Spotify kein Fenster an, nativ ebenso.
Auf einem Rechner mit normalem Internet (Pi 4, ARMithlon-x64) entfällt diese Hürde. Der
nächste Test gehört dorthin; zum Abspielen braucht es außerdem ein Spotify-Konto.

Was Spotify in qrx-x64 aufgedeckt hat (behoben):

* `readlink` lieferte für echte Symlinks EINVAL statt des Ziels. `/proc/<pid>/exe` eines
  unbekannten Prozesses gibt jetzt ENOENT wie Linux. Daran hängt die Instanzsperre
  (`SingletonLock`) von Chromium und CEF.
* `uname` meldet den Rechnernamen des Hosts, nicht „qrx“. Eine Sperre mit fremdem Namen gilt
  als Sperre eines anderen Computers, das Programm bricht dann ab.
* Prozessnummern sind je Lauf verschieden (`QRX64_PID_BASE` setzt sie fest). Sonst zeigte eine
  liegengebliebene Sperre „host-1000“ auf den neuen Prozess selbst.
* `fd`, `prot` und `flags` sind C-`int`s: Die obere Registerhälfte wird ignoriert wie im
  Kernel. Spotifys `mmap` auf `/dev/shm` übergab den Deskriptor mit Müll oben und bekam
  EBADF, danach ein CHECK.
* `qrx-x64 -e VAR=…` ersetzt jetzt die Vorgabe (vorher blieb `HOME=/` aktiv).
* `-t` zeigt bei Datei-Systemaufrufen den Pfad, `QRX64_FAULTS=1` bei jedem `execve` die
  Kommandozeile.

Host-Testsuite danach: 42 bestanden, 0 fehlgeschlagen (3 übersprungen: BusyBox/ReactOS nicht angegeben).

## Spotify für Linux: Login-Seite, eigener X-Server und QRX OS One 64 (Stand 2026-12-02)

![Spotify für Linux auf qrx-x64: die Login-Seite](qrx-x64-spotify-linux-login.png)

Spotify für Linux erreicht seine Login-Seite vollständig (QR-Code vom Server, keine Fehlermeldung), aus einem
eigenen Wurzelverzeichnis, ohne Xvfb und ohne D-Bus-Daemon des Hosts:

```
QRX64_X11=1 QRX64_DBUS=1 QRX64_LOOPBACK=1 qrx-x64 -r ROOT -e DISPLAY=:0 -e HOME=/home/qrx \
    -e XDG_RUNTIME_DIR=/home/qrx -e DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/qrx-dbus-session \
    /usr/share/spotify/spotify --no-sandbox --show-console --no-zygote --single-process \
    --disable-gpu-rasterization --disable-gpu-compositing --use-gl=angle --use-angle=swiftshader \
    --enable-unsafe-swiftshader
```

* `QRX64_X11=1`: der X-Server im Prozess (`linux64/qrx_xsrv.c`); unter AROS ist jedes Top-Level-Fenster ein
  Intuition-Fenster im QRXDesktop (`qrx_xsrv_aros.h`). `QRX_XSRV_SNAP=datei.ppm` schreibt ein Bild.
* `QRX64_DBUS=1`: ein Session-Bus im Prozess (`qrx_dbus.c`); Spotify kommt ohne Bus nicht über `cef_context_init`.
* `QRX64_LOOPBACK=1`: Pipes und Unix-Sockets im Emulator (`loop.inc`): socketpair, bind/connect/accept,
  SCM_RIGHTS, SO_PASSCRED/SCM_CREDENTIALS (Chromiums Zygote), poll/epoll. Unter AROS immer an.
* TLS: Chromium vertraut zusätzlich den Zertifikaten der NSS-Datenbank `~/.pki/nssdb` des Gasts
  (`certutil -N -d sql:… --empty-password`, dann `certutil -A -t "C,,"` je CA).

Was dafür in qrx-x64 behoben wurde: MAP_SHARED-Dateiseiten waren eine Momentaufnahme (SQLite las
veraltete Seiten über seine Abbildung, hielt History/Cookies für kaputt: "Something went wrong when opening
your profile"); `poll(-1)` lieferte bei Pipes im Emulator 0; `fstat` auf Pipes/Sockets im Emulator; TCGETS
schrieb 60 statt 36 Bytes; `open(O_DIRECTORY)` meldete ENOTDIR statt ENOENT.

Unter **QRX OS One 64** (AROS, QRXDesktop) kommen dazu: Symlinks als kleine Dateien (AROS-hostfs hat keine,
Chromiums Einzelinstanz-Sperre braucht einen), offene gelöschte Dateien bleiben bis zum letzten `close`
(AROS macht ihre Deskriptoren sonst ungültig), ein eigenes `mkstemp`, keine DOS-Requester, 4096 statt 128
Dateien je Programm (AROS-Patch `aros-5b5fd4c-qrx-posixc-fds.patch`). Mit `-L DATEI` gehen qrx-x64s
Meldungen in eine Datei, `QRX64_WATCH=Sekunden` schreibt so oft die Thread-Tabelle (AROS hat kein SIGUSR1).

Zeiten auf dem Host (x86-64, Interpreter, Start bis Login-Seite mit grünem Knopf): Spotify für Windows
(qrx-win64, `QRX_W64_TIME_SCALE=0.1`) 42–52 s, ohne Zeitskalierung 64–69 s; Spotify für Linux (qrx-x64)
76–82 s, mit `QRX64_TIME_SCALE` 2/3/10 nicht schneller (76/80/101 s).
Neumessung 2026-12-18 (andere, langsamere VM, beide auf derselben Maschine): Linux 81,0–82,1 s
(5 Läufe, rein CPU-gebunden), Windows 62,4–75,1 s (10 Läufe, nach dem Fix der Warte-Handles in
qrx-win64, siehe `QRX_WIN64.md`). Unter QRX OS One 64 auf dem
68100EC64 läuft beides etwa 70-mal langsamer als auf dem Host.
Neumessung 2026-12-19 nach dem JIT-Umbau (x86-64-Host, alte und neue Binaries abwechselnd, je 3 Läufe):
Linux 79,2 / 76,4 / 80,1 s (vorher 81,4 / 79,9 / 84,5 s), Windows 70,6 / 70,3 / 67,4 s (vorher 64,5 / 72,1 /
75,5 s). Auf dem AArch64-Build unter `qemu-aarch64` braucht Spotify für Linux bis zur Login-Seite 399 s mit
JIT und 500 s im Interpreter.

## Block-Cache des x86-64-Kerns: jetzt überall an und schneller (Stand 2026-12-19)

Der Block-Cache von `core/qrx64core.c` (gilt für qrx-x64 **und** qrx-win64) dekodiert eine gerade Befehlsfolge
einmal in ein kompaktes Array und spielt sie danach ab. Er war auf x86-64-Hosts aus, weil er dort Zeit
kostete, auf dem Pi und dem 68100EC64 war er an. Eine Zählung im Spotify-Start (Linux, bis zur Login-Seite)
zeigte, wo er Arbeit verschenkte:

| Problem | gemessen | Behebung |
|---|---|---|
| kein Gedächtnis für „hier beginnt kein Block“ | 603 M von 673 M Aufbauten scheiterten, jedes Mal neu dekodiert | Negativ-Eintrag (`nop = 0`) |
| globale Invalidierung bei jedem TLB-Flush | 378 000-mal alle Blöcke weg: jeder der ~40 Threads beim Nachziehen nach einem `mmap`, jede bei Bedarf gemappte Linux-Seite, jeder `after_hle`-Flush in qrx-win64 | Generation steigt nur noch, wenn eine Seite mit Blöcken beschrieben, entfernt oder ersetzt wird (`BLK_TOUCH`): **595**-mal |
| häufige Formen fehlten im schnellen Pfad | Shift imm (160 M), `ff` inc/dec/call/jmp/push (113 M), `test r/m,imm` (66 M), `mov r/m,imm` (51 M) … | neue Arten `FC_SHIFT`, `FC_MOV_RM_IMM`, `FC_TEST_I`, `FC_TEST_ACC`, `FC_INCDEC`, `FC_PUSH_RM`, `FC_CALL_IND`, `FC_JMP_IND`, `FC_NOP` |
| nach Sprung auf eine andere Seite lief ein Befehl einzeln | 231 M | `blk_step` schiebt das Fetch-Fenster selbst nach |
| ein gemeinsamer `switch`-Sprung für alle Ops | auf dem x86-Host die Ursache der Mehrzeit | direkt gefädelter Dispatch (computed goto) der heißen Arten |
| 16 384 Tabellenplätze | 4× so viele Neuaufbauten wie nötig | 65 536 |

Ergebnis: Nur noch **2,4 %** der Gastbefehle laufen über `exec_one` (vorher 14 %), Blöcke sind im Mittel 5,1
statt 3,6 Befehle lang. Host-Befehle (callgrind, gleicher Haltepunkt `-b 1500000000`): Block-Cache aus
282,5 Mrd., alter Block-Cache 203,9 Mrd., neuer Stand ohne gefädelten Dispatch 178,5 Mrd., endgültiger Stand
**167,1 Mrd.** (**−18 %** gegen den alten Block-Cache, −41 % gegen den Interpreter allein; das ist das Maß für den
Pi und den 68100EC64). Wall-Zeit auf dem x86-64-Host, Spotify für
Linux bis Login, im Wechsel gemessen: mit Block-Cache 73,3/79,7/75,1/74,4 s, ohne 79,8/82,3/81,9/80,6 s
(**−8 %**); Spotify für Windows neutral (Median 69,3 gegen 69,7 s; dort streuen Spotifys eigene Timer stärker).
Deshalb ist der Block-Cache jetzt auf allen Hosts an; `QRX_X64_BLK=0` schaltet ihn ab.

Korrektheit: Die Integer-Differentialtests (8 Seeds × ~10 760 Fälle, Shifts/inc/dec/test auch auf Speicher)
sind mit und ohne Block-Cache identisch zum echten Prozessor; `run-host-tests.sh` prüft jetzt beide Wege
(52/0/3). Seiten, die erstmals Blöcke tragen, lassen auch die anderen Threads ihre Schreib-TLB-Einträge
verwerfen, Schreibzugriffe des Emulators selbst (`x64_write_mem`, `x64_host_ptr`, das 32-Bit-HLE-Fenster
von qrx-win64 über `x64_blk_touch`) invalidieren gezielt. Spotify für Linux und Windows erreichen ihre
Login-Seite.

## x86-64 → AArch64-JIT (Stand 2026-12-19)

Auf AArch64 (Pi 4) übersetzt der Kern heiße Blöcke direkt in AArch64-Code (`core/qrx64jit_a64.h`). Abschalten mit `QRX_X64_JIT=0`, die Schwelle setzt `QRX_X64_JIT_HOT=n` (Standard 256). SSE-Moves, Integer-SIMD und SSE-Gleitkomma übersetzt er nach NEON (`QRX_X64_JIT_SIMD=0` schaltet das ab). Auf einem echten Pi 4 baut, prüft und misst `tests/pi4-jit-test.sh` den JIT. Aufbau, Prüfungen und Zeiten stehen in `docs/armithlon/qrx64-umstieg.md` unter „x86-64 → AArch64-JIT im Kern“.
