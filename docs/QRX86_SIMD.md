# QRX86: MMX, SSE, SSE2, SSE3, SSSE3 (2026-11-29)

Ziel: Windows- und Linux-Programme von heute laufen lassen. Chromium/CEF (die Grundlage von
Spotify), aktuelle MSVC- und glibc-Laufzeiten, ffmpeg, Skia und jedes x86-64-Programm setzen
mindestens SSE2 voraus, Chromium prüft beim Start auf SSE3. Bisher meldete CPUID einen i686
ohne SIMD, und jeder SSE-Befehl war ein `#UD`.

## Was es jetzt gibt

* `x86-runtime-22.5.12/core/qrx86simd.h`, eingebunden in `qrx86core.c`, also für `qrx-i386`
  (Linux) und `qrx-win32` (Windows) gleichermaßen, auf dem 68k-Gast wie im Host-Interpreter
  der ARMithlon-Tür.
* Vollständig: MMX, SSE, SSE2, SSE3, SSSE3 (alle Befehle der 0F-, 0F 38- und 0F 3A 0F-Karten
  dieser Erweiterungen, FXSAVE/FXRSTOR, LDMXCSR/STMXCSR, Fences, MOVNT*, MASKMOV*).
* CPUID: Core-2-Klasse, Familie 6 Modell 15; EDX FPU TSC CX8 CMOV CLFSH MMX FXSR SSE SSE2,
  ECX SSE3 SSSE3; Markenname über 0x80000002–4 „QRX86 Virtual CPU (SSE3/SSSE3)“.
  Kein SSE4/AVX: das ist nicht implementiert und wird darum auch nicht gemeldet.
* `QRX86_CPU=i686` schaltet zurück auf den alten i686 ohne SIMD (für Programme, die sich
  auf dem SIMD-Pfad anders verhalten sollten).

## Genauigkeit

* Gleitkomma: x86-NaN-Regeln über Bitmuster (erster NaN-Operand, gequietet, sonst der
  zweite; ungültig → FFC00000 / FFF8000000000000), unabhängig von der Host-FPU (die 68k-FPU
  hat ein anderes Standard-NaN). Single wird in Double gerechnet und einmal gerundet – das
  ist für + − × ÷ √ exakt.
* MXCSR.RC gilt für Umwandlungen **und** Arithmetik: der seltene Pfad stellt die
  Rundungsart der Host-FPU für genau eine Operation um (68k: FPCR, sonst `fesetround`),
  √ über den Rest x − s·s. Im Normalfall (Runden zum Nächsten) kostet das nichts.
* RCPPS/RSQRTPS: exakter Wert statt Intels 12-Bit-Tabelle (innerhalb der dokumentierten
  Fehlergrenze 1,5·2⁻¹²), denormale Eingaben zählen wie bei Intel als 0, denormale
  Kehrwerte werden 0.
* Nicht nachgebildet: MXCSR-Ausnahmeflags (MXCSR liest zurück, was LDMXCSR schrieb),
  DAZ/FTZ, die Überlagerung der MMX-Register mit dem x87-Stapel (EMMS leert die x87-Tags,
  wie Programme es erwarten).

## Prüfung

| Test | Ergebnis |
| --- | --- |
| `tests/gen-simd-test.py` + `compare-simd.py`: zufällige Befehle mit zufälligen Registern, Speicher, MXCSR-Rundung, nativ gegen `qrx-i386` (x86-64-Host) | 12 Seeds × 2 264 Fälle bitgleich |
| dieselben Programme mit `qrx-i386` für m68k (68040, Big-Endian) unter qemu-m68k | 3 Seeds × 2 264 Fälle bitgleich |
| vektorisiertes glibc-Programm (`gcc -O3 -msse2 -mssse3 -mfpmath=sse`, glibc wählt seine SSE2/SSSE3-`memcpy`/`strlen`) | Ausgabe = nativ, auch auf m68k |
| dasselbe als Windows-PE (MinGW) in `qrx-win32` | Ausgabe = nativ |
| bestehende Host-Suite (Integer-/x87-Differential, glibc, QRXClock, DirectX) | unverändert grün |

`tests/run-host-tests.sh` führt die SIMD-Tests jetzt mit aus.

## ARMithlon-Tür und ARM64-JIT (Leistung)

* Die Tür (`engine/full68k/qrx86_door.c`) trägt XMM0–7, MM0–7 und MXCSR in einem
  angehängten Block (Magic `SIMD`) zwischen Gast und Host, aber nur, sobald ein Programm
  SIMD benutzt hat. Ältere Gäste ohne den Block funktionieren weiter.
* Der ARM64-JIT (`qrx86_hostjit.c`, neuer Befehlstyp `K_SSE`) übersetzt die häufigen
  SSE/SSE2-Formen direkt nach NEON – das XMM-Layout im CPU-Zustand ist auf einem
  Little-Endian-Host genau ein q-Register:
  128-Bit-Moves (movups/movaps/movdqu/movdqa/lddqu/movnt), movss/movsd/movlps/movq/movd,
  Bitlogik (pxor/por/pand/pandn und die ps/pd-Formen), gepackte Integer (padd/psub b/w/d/q,
  sättigend, pmin/pmax, pavg, pcmpeq/pcmpgt, pmullw, punpck*/unpck*) und
  Gleitkomma add/sub/mul/div/sqrt in ps/pd/ss/sd. Gleitkomma prüft zur Laufzeit
  MXCSR.RC und ein NaN-Ergebnis; dann rechnet der Interpreter den Befehl (x86-NaN-Regeln).
  Alles andere bleibt wie bisher im Interpreter innerhalb des Blocks.
* `tests/qrx86_jit_tests.c` mischt jetzt SSE-Befehle unter die Integer-Zufallsfolgen und
  vergleicht XMM/MMX/MXCSR: 200 000 Fälle, 0 Abweichungen (AArch64 unter qemu-user).
  Eine absichtlich falsche NEON-Kodierung (paddd → psubd) wird erkannt.
* Messung (AArch64 unter qemu-user, nur relativ aussagekräftig): eine SSE2-Kopierschleife
  mit Integer- und Float-Lanes, 32 752 Durchläufe: Interpreter 72 ms, JIT mit SSE im
  Interpreter 101 ms, JIT mit nativem SSE 37 ms. Auf echter Hardware (Pi 4, M1) noch nicht
  gemessen.

## Was für Spotify noch fehlt

SIMD war die Voraussetzung, nicht das Ende. Ehrlich der Stand:

* **Windows**: Spotify ist eine Chromium/CEF-Anwendung. Es braucht echte Threads
  (`win32/threads.c` hat bisher einen Gast-Thread), mehrere Prozesse mit Mojo-IPC über
  Named Pipes, sehr viele ntdll/kernel32-Funktionen, Winsock mit TLS, und aktuelle
  Spotify-Versionen gibt es nur noch für x64 und ARM64.
* **Linux**: Spotify für Linux gibt es nur als x86-64. Dafür braucht es einen
  x86-64-Kern (Long Mode: 16 64-Bit-Register, REX, RIP-relativ, 16 XMM-Register,
  `syscall`), die x86-64-Linux-Systemaufrufe, Threads (`clone` mit `CLONE_VM`, futex),
  Sockets, epoll/eventfd, und X11/GL.
