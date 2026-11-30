# Rust für QRX OS One 64 (m68k64-unknown-aros)

Voraussetzung für Gecko/SpiderMonkey, die Rust zwingend brauchen.

| Teil | Datei |
| --- | --- |
| rustc 1.100.0 gegen das gepatchte LLVM 22 (m68k64-Backend) | `build-rustc.sh`, `rustc-1.100.0-m68k64.patch` |
| Zielbeschreibung | `m68k64-unknown-aros.json` (LP64, Big Endian, keine FPU, Linken über clang/collect-aros) |
| std für AROS | `rustc-1.100.0-aros-std.patch` (`std::os::aros`, Plattformschicht), `libc-0.2.189-aros.patch` |
| POSIX-Funktionen, die AROS fehlen | `compat/qrxaroscompat.c` (Prozesse, Zufall, pread/pwrite, …), `compat/qrxnet.c` (Sockets, poll, Deskriptoren), `compat/build-compat.sh` → `libqrxaroscompat.a` |
| `PIPE:` für pipe() | `../aros-qrx/qrxpipe/qrxpipe-handler.c` (von `build-linux.sh` gebaut) |
| Tests | `tests/rhello` (ohne std), `tests/rstd` (std), `tests/runwind` (Panic-Abwicklung), `tests/rsys` (Netz, Prozesse, Pipes, Zufall), `tests/rcrates` (Geckos Crates), `tests/run-guest.sh` |

```sh
tools/armithlon/rust/build-rustc.sh /opt/qrx-os-one/ec64llvm/build /opt/qrx-os-one/rust
R=/opt/qrx-os-one/rust/rustc-1.100.0-src
cd tools/armithlon/rust/tests/rhello
RUSTC=$R/build/host/stage1/bin/rustc RUSTC_BOOTSTRAP=1 \
  $R/build/x86_64-unknown-linux-gnu/stage0/bin/cargo build --release -Zjson-target-spec \
  -Zbuild-std=core,alloc -Zbuild-std-features=compiler-builtins-mem -Zunstable-options \
  --target ../../m68k64-unknown-aros.json
```

Das LLVM braucht dafür zusätzlich das Host-Backend und `llvm-config` (`-DLLVM_TARGETS_TO_BUILD=X86`,
`ninja llvm-config llvm-libraries`). Die rustc-Patches: rustc_llvm kennt die Komponente `m68k64`; für
m68k mit 64-Bit-Zeigern schreibt rustc kein Metadaten-Objekt, weil das `object`-Crate m68k nur als ELF32
kennt (die Metadaten bleiben roh im rlib, lld meldet das nur als Warnung).

## Stand (24.11.2026)

Alles getestet im 64-Bit-AROS-Gast auf zwei EC64-Kernen (x86-64-Referenzmaschine `qrxboot`, `tests/run-guest.sh`).

- `core`/`alloc`: `tests/rhello` → `PASS: Rust core+alloc on m68k64`.
- **`std` läuft.** `tests/rstd` → `ALL PASS`: Argumente, Threads mit Mutex, `mpsc`, Condvar mit Timeout und
  Notify, Dateien schreiben/lesen/Metadaten/löschen, `read_dir`, `io::Error` mit AROS-Fehlertext, HashMap
  (Zufallsstartwert), f64 (Soft-Float), Umgebungsvariablen, Systemzeit.
- **Panics wickeln ab** (`panic = "unwind"`, die Vorgabe des Ziels). `tests/runwind` → `UNWIND ALL PASS`:
  `catch_unwind` durch sechs Frames mit Destruktoren, Payload, Panic im Thread → `join()` gibt `Err`,
  20 Panics hintereinander, bei 16 und bei 1 Codegen-Unit.

So wird gebaut (nach `build-rustc.sh` und `compat/build-compat.sh`):

```sh
cd tools/armithlon/rust/tests/rstd
RUSTC=$R/build/host/stage1/bin/rustc RUSTC_BOOTSTRAP=1 PATH=/opt/qrx-os-one/aros64/build-qrx/bin/linux-x86_64/tools:$PATH \
  $R/build/x86_64-unknown-linux-gnu/stage0/bin/cargo build --release -Zjson-target-spec \
  -Zbuild-std=std,panic_unwind -Zunstable-options --target ../../m68k64-unknown-aros.json
../run-guest.sh target/m68k64-unknown-aros/release/rstd
```

Was dafür nötig war:

- `libc`: Typen, Konstanten und Strukturen mit `gen-libc-aros.py` gegen die AROS-64-SDK-Header gemessen
  (Größen, Vorzeichen, Makrowerte, Feld-Offsets aus clangs Record-Layouts). pthread-Typen sind opak in
  AROS-Größe, die Initialisierer Nullbytes wie in AROS. `S_I*` als `mode_t` (u16), `addrinfo` mit `long`-Feldern.
  Bibliotheken linkt der AROS-Treiber von clang, nicht das Crate.
- std: `std::os::aros` (nach NuttX), `errno` über `___geterrnoptr`, Condvar mit `CLOCK_REALTIME` (AROS hat
  kein `pthread_condattr_setclock`), `os_family = unix` mit den AROS-Lücken (kein `openat`, kein `linkat`).
- `libqrxaroscompat.a` (siehe unten: Netz, Prozesse, Pipes, Zufall), dazu `strerror_r`, `pread`/`pwrite` (über `lseek`,
  nicht atomar), `mkfifo`/`lchown`/`chroot` → `ENOSYS`.
- Abwickeln: libunwind baut für m68k64 jetzt die `_Unwind_Backtrace`-Familie (`config.h`), und
  `__register_frame`, das der AROS-Start libgcc-artig mit der ganzen `.eh_frame`-Sektion aufruft, macht dort
  nichts (die Bare-Metal-Suche findet die Sektion selbst).
- **Fehler im m68k64-Backend behoben:** In Funktionen mit neu ausgerichtetem Stapel (Objekte mit 16-Byte-
  Ausrichtung, etwa `i128`) lagen die Sicherungsplätze der callee-saved Register im ausgerichteten Bereich.
  Ihre CFI-Offsets stimmten daher nur zufällig, das Abwickeln stellte Register verschoben wieder her.
  Außerdem wurden feste Objekte (Stapelargumente) mit FP-Offset über `sp` adressiert. Jetzt sind die
  Sicherungsplätze feste Objekte unter dem gesicherten FP, und feste Objekte gehen in solchen Funktionen
  über den FP (wie im x86-Backend). Die Backend-, Builtins- und C++-Laufzeittests laufen danach weiter fehlerfrei.

### Netz, Prozesse, Pipes, Zufall (`tests/rsys` → `SYS ALL PASS`)

| Teil | Wie | Geprüft |
| --- | --- | --- |
| `std::net` | Die Sockets gehen über den Netzdienst 4 des Boards an den Host (`qrx_hostnet.c` der Engine, wie `QRXHostSocket`). Socket-Deskriptoren liegen ab `0xF000` (unter 65536: Firefox 153 bricht bei größeren Deskriptoren ab); `read`/`write`/`close`/`fcntl`/`ioctl` der Bibliothek nehmen Sockets und geben alles andere an AROS weiter. Blockieren = Warten auf den Poll des Hosts. Timeouts (`SO_RCVTIMEO`/`SO_SNDTIMEO`) werden hier verwaltet. | TCP-Listener und -Client im Gast, Echo, Lese-Timeout, nicht blockierendes `accept`, `connect_timeout`, abgelehnte Verbindung, UDP, `localhost` |
| Namensauflösung | `getaddrinfo` über den Host, IPv4 und IPv6 (`NET_RESOLVE6`, Ports nur als Zahl) | `localhost:80`, numerisch `2001:db8::7` |
| `std::process` | `qrx_spawn`: `LoadSeg` + `CreateNewProc`, Argumente nach AROS-Regeln gequotet, Rückgabewert über `NP_ExitCode`; eigene `waitpid`/`kill` für diese Kinder. AROS' `vfork` gibt auf dem 68100EC64 die PID 1 zurück und startet das Kind nie, deshalb nicht `vfork`. `Stdio::null()` ist `NIL:`. | `C:Echo` mit `output()`, das eigene Programm als Kind mit stdin/stdout/stderr über Pipes und Exitcode 3, fehlendes Programm → `NotFound`, `try_wait` |
| Pipes | `qrxpipe-handler` (neu, 64-Bit-sauber; AROS' alter `pipe-handler` startet hier nicht). Für das Kind wird ein Pipe-Ende über seinen Namen neu geöffnet, die Eltern dürfen ihres sofort schließen, der Leser sieht das Ende, wenn das Kind fertig ist. | über die Prozesstests |
| `poll` | Sockets über den Host, Pipes über das private Paket `ACTION_QRX_PIPE_AVAIL` des Handlers, Konsolen über `WaitForChar`, Dateien sind immer bereit | Pipe: 0 vor dem Schreiben, 1 nach 20 ms |
| Zufall | `arc4random_buf`/`getentropy` holen Bytes vom `getentropy()` des Hosts (Op 19), **kryptografisch**. Ohne Host-Tür bricht das Programm ab, statt mit erratbaren Zahlen weiterzulaufen. | zwei HashMap-Startwerte verschieden |

Grenzen: höchstens 64 Sockets für das ganze System (Tabelle des Hosts), kein `sendmsg`/`recvmsg`;
Puffer über 4 GB gehen über einen Zwischenpuffer (der Dienst nimmt 32-Bit-Adressen). Ein Kindprozess bekommt keine
eigene Umgebung (AROS-Prozesse teilen ihre Variablen); `pre_exec` und Prozessgruppen gibt es nicht; `kill` schickt
Ctrl-C. Im Tor-Modus der Engine gehen TCP-Verbindungen über `qrxnetd`, UDP verlässt den Rechner dann nicht.

### IPv6 (30.11.2026)

`AF_INET6`-Sockets laufen über `NET_SOCKET6` als Dual-Stack-Sockets des Hosts (`IPV6_V6ONLY` aus), v4-gemappte
Adressen (`::ffff:a.b.c.d`) erreichen IPv4-Ziele. Hat der Host kein IPv6, legt die Engine einen IPv4-Socket an;
v4-gemappte Ziele gehen dann weiter, IPv6-Optionen antworten `ENOPROTOOPT`.

- `inet_pton(AF_INET6)` lehnte jede Adresse ab, in der vor `::` eine Gruppe steht (`fe80::1`, `2001:db8::1`,
  `ff02::fb`): Vom `::` wurde nur ein Doppelpunkt verbraucht, der zweite galt als zweite Lücke. Behoben.
  Boost.Asio warf deshalb bei `make_address_v6("ff02::fb")` (PawSlic3s Bonjour, beim Programmstart).
- Optionen der IP-Schichten gehen jetzt zum Host (Gast `setsockopt`, Engine `set_ip_option` in
  `full68k/qrx_hostnet.c`): `IP_TOS`, `IP_TTL`, `IP_MULTICAST_IF/TTL/LOOP`, `IP_ADD/DROP_MEMBERSHIP`,
  `IPV6_UNICAST_HOPS`, `IPV6_MULTICAST_IF/HOPS/LOOP`, `IPV6_JOIN/LEAVE_GROUP`, `IPV6_V6ONLY`, `IPV6_TCLASS`.
  Strukturen (`ip_mreq`, `ipv6_mreq`) liest der Host aus dem Gastspeicher. Eine IPv6-Interfacenummer des Gasts
  wird 0 (der Host wählt), weil die Nummern des Gasts nicht die des Hosts sind. Vorher kam nur ein `int` an und
  der Host kannte nur `SOL_SOCKET` und `TCP_NODELAY`: Multicast (mDNS, Bonjour) ging nicht.
- `ENOPROTOOPT` und `EAFNOSUPPORT` kommen beim Gast als solche an (vorher `EIO`).

Tests: `compat/tests/test-inet6-host.sh` vergleicht `inet_pton`/`inet_ntop` mit der C-Bibliothek des
Bau-Rechners (0 Abweichungen; der alte Parser: 7). `compat/tests/run-inet6test.sh` läuft im EC64-Gast: Parser
auf dem 68k, `getaddrinfo` numerisch, Multicast-Beitritt 224.0.0.251 und ff02::fb, `IPV6_V6ONLY`, ein
TCP-Austausch über einen `AF_INET6`-Socket mit einem Server auf dem Host (27 von 27 bestanden; der Bau-Rechner
hatte kein IPv6, deshalb über `::ffff:127.0.0.1`; mit IPv6 prüft der Test zusätzlich `::1`). Nicht getestet:
echtes IPv6 ins Netz und mDNS-Antworten aus einem Netz mit Druckern.

### Geckos Crates (`tests/rcrates` → `CRATES ALL PASS`, 25.11.2026)

Die Crates, die Gecko mitbringt, laufen gegen das `libc`-AROS-Modul im Gecko-Baum
(`third_party/rust/libc/src/unix/aros/mod.rs`, im Gecko-Patch). Gebaut mit `tests/rcrates/build.sh`,
gelaufen im AROS-64-Gast auf zwei EC64-Kernen. Das Programm läuft im Unix-Pfadmodus von AROS, weil es
mit `nixmain.o` gelinkt ist: `/T/x` ist dann `T:x`. Rust hält nur Pfade mit führendem `/` für absolut.
In AmigaDOS bedeutet dagegen `T:/x` das Elternverzeichnis von `T:`. Mit AROS-Pfaden gehen `Path::join`
und `tempfile` deshalb fehl; Gecko läuft ebenfalls im Unix-Pfadmodus.

| Crate | Ergebnis |
|---|---|
| `rustix` 1.1.4 | open/write/fstat/seek/read, getpid, clock_gettime: PASS |
| `memmap2` 0.9.11 | anonym 64 KB, Datei nur lesen, Datei geteilt beschreibbar mit `flush` (msync): PASS |
| `socket2` 0.6.3 | TCP über Loopback (bind, listen, connect, accept, TCP_NODELAY): PASS |
| `rand` 0.8.6, `tempfile` 3.27.0 | Zufall vom Host; Temporärdatei in `$TMPDIR` (`/T`): PASS |
| `libloading` 0.8.6 | `dlopen` meldet den Fehler „AROS has no dynamic linker for ELF shared objects“: PASS (erwartet) |
| `mtu` 0.4.1 | „nicht unterstützt“ wie auf iOS/Redox; neqo nimmt dann die Standard-MTU: PASS (erwartet) |

Was dafür geändert ist:

- **libc AROS-Modul:**
  - Neu: flock, cmsghdr, siginfo_t (mit `si_status()` usw.), CMSG_*, die W*-Makros, die mmap-, flock-, access-, AT_-, UTIME-, MSG-, SO-, RLIMIT-, PRIO- und P_-Konstanten sowie Deklarationen für mmap, readv, utimensat, getrlimit, waitid, pthread_atfork usw.
  - `gen-libc-aros.py` hat jede Konstante gegen die SDK-Header geprüft; nur `_SC_CLK_TCK` war falsch.
  - Ohne AROS-Header sind nur ein paar IPv6-/Multicast-Optionen mit FreeBSD-Werten (der Host ignoriert unbekannte Optionen), dazu EHOSTDOWN, EPFNOSUPPORT und ESHUTDOWN (errno.h nur mit `__BSD_VISIBLE`).
  - `errno` geht über `___geterrnoptr`, `recvfrom` gibt `ssize_t` zurück, und FIONBIO ist als `i32` dargestellt.
- **rustix:**
  - AROS ist wie Haiku eingeordnet, aber mit eigenen Abweichungen:
    - ioctl-Opcode `c_int`;
    - BSD-Größen für `sun_path`, `sa_data` und `sin_zero`;
    - `mode_t` als `c_uint` durch die Varargs von `open`;
    - `flock.l_pid` wird umgewandelt: `pid_t` ist zeigergroß, die Werte sind ETask-IDs (ULONG);
    - kein TIOCSCTTY, kein AF_NOTIFY.
- **socket2:** `msg_iovlen` ist `c_int`.
- **mtu:** wie Redox als „nicht unterstützt“ eingeordnet.
- **libloading:** RTLD_* wie bei glibc.
- **errno:** `___geterrnoptr`.
- **AROS-Header:**
  - `AT_*`, `O_DIRECTORY`, `O_NOFOLLOW`;
  - `UTIME_*`, `utimensat`, `futimens`, `mknodat`;
  - `SIGWINCH` (wird nie ausgelöst);
  - `WNOWAIT`, `idtype_t`, `waitid`;
  - `PRIO_*`, `get/setpriority`;
  - `ENOATTR` (97).
  - **`sys/cdefs.h` korrigiert:** Mit dem POSIX-2008-Standard aus `features.h` waren die BSD-Teile von `sys/socket.h` verschwunden (CMSG_*, MSG_NOSIGNAL), sobald `sys/types.h` zuerst eingebunden war. `_BSD_SOURCE`/`_DEFAULT_SOURCE` setzt jetzt `__BSD_VISIBLE`, und `_XOPEN_SOURCE 700` ergibt `__POSIX_VISIBLE 200809`.
- **libqrxaroscompat:**
  - Die ganze `*at`-Familie (openat, fstatat, mkdirat, unlinkat, renameat, linkat, symlinkat, readlinkat, fchmodat, fchownat) arbeitet mit AT_FDCWD oder absolutem Pfad, sonst ENOSYS.
  - `dlopen`/`dlsym` geben NULL mit einem `dlerror`-Text zurück.
  - **Datei-mmap:** AROS hat keine MMU-Seiten, also liest `pread` den Inhalt in einen Block. MAP_SHARED mit PROT_WRITE schreibt bei `msync` und `munmap` zurück; dazwischen sieht `write()` die Änderungen nicht.
  - **Behobener Fehler in `munmap`:** Eine Länge, die kein Vielfaches von 4 KB war, gab das Mapping nie frei (Speicherleck; bei Datei-Mappings blieb der Deskriptor offen).

Mit der neuen Compat-Bibliothek gelaufen: `rsys` → `SYS ALL PASS`, SHM- und socketpair-Test → PASS.

Das AROS-64-System ist mit dem korrigierten Backend neu gebaut (alle Objekte neu übersetzt, `build-linux.sh`), darauf
laufen `rstd`, `runwind`, `rsys`, GeckoRuntime und die C++-Registertests wieder fehlerfrei.

Noch nicht:

- Ein Lauf mit dem ARM64-JIT auf dem Pi (bisher nur die x86-64-Referenzmaschine).
