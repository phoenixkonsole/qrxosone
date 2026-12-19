# QRX OS One 64 Bit: Umstieg von qrx-win32, QRX86 und QRXPPC

Stand 2026-11-11.

## Entscheidung

Am 2026-11-11 hat der Nutzer entschieden: Classic jetzt, nativ später.

- **Keine HLE für 32-Bit-AROS-Programme**, also kein WoW64 für AmigaOS.
  - AmigaOS-Programme lesen Strukturen wie `Window`, `RastPort`, `IntuiMessage`, `Process` und `TagItem` direkt. Mit 8-Byte-Zeigern sind sie anders aufgebaut. Jede Bibliothek und jede Struktur müsste deshalb in beide Richtungen übersetzt werden, auch geteilte Strukturen und Hooks.
  - Der 68100EC64 kann außerdem bei einem Bibliotheksaufruf nicht zwischen 32-Bit- und Long-Mode wechseln.
- **Classic:** Das ganze 32-Bit-QRX-OS-One läuft als eigene Instanz weiter, mit dem 68100 im 32-Bit-Modus, dem M1-JIT und seinen eigenen Bibliotheken. Zwischen den Systemen werden nur Bildschirm, Eingabe, Dateien (HostFS) und Ton verbunden. Alle heutigen Spiele und Programme laufen dort unverändert.
- **Nativ später:** qrx-win32, der QRX86-Core und QRXPPC sind eigener C-Code. Sie werden für `m68k64` übersetzt, sobald drei Voraussetzungen erfüllt sind:
  - Der EC64 hat einen Long-Mode-JIT und eine FPU.
  - Das 64-Bit-AROS hat dos, graphics, CyberGraphics, AHI und die Doors.
  - Die JIT-Backends von QRX86 und QRXPPC erzeugen Long-Mode-Code.

Warum nicht jetzt nativ: Der EC64 ist ein Interpreter mit 41 bis 77 Millionen Befehlen pro Sekunde. Der 32-Bit-68100 läuft mit dem M1-JIT. Spiele wären auf 64 Bit heute um ein Vielfaches langsamer.

## Was der native Umstieg im eigenen Code braucht

| Teil | Bedarf |
| --- | --- |
| Gast-Adressen | Die Adressen von x86 und PPC bleiben 32 Bit (`uint32_t`), daran ändert sich nichts |
| Zeiger im Host-Code | Siehe die Prüfung unten: qrx-win32 und der Core sind schon LP64-sauber |
| x86-JIT (`core/qrx86jit.h`) | Er erzeugt 68040-Code. Im Long Mode arbeiten `JSR`, `RTS`, `PEA` und `LINK` mit 8 Byte, `.L` auf Adressregistern wird vorzeichenerweitert, und `.L`-Schreibzugriffe löschen die obere Hälfte. Er braucht ein eigenes Long-Mode-Backend oder wird anfangs abgeschaltet |
| PPC-JIT (`tools/qrxppc`) | Dasselbe. Dieser Teil gehört zur parallelen PPC-Arbeit und wird nur nach Absprache angefasst |
| x87 und PPC-FPU | Doubles. Soft-Float aus compiler-rt geht, wäre aber langsam. Besser ist eine FPU im EC64 |
| Backend | `backend_aros.c` nutzt CyberGraphics und Screens, AHI kommt hinzu. Auf dem 64-Bit-AROS fehlt beides noch |
| Threads | `threads.c` auf AROS wechselt den Stack von Hand und muss für 8-Byte-Frames geprüft werden |

## Prüfung: qrx-win32 als 64-Bit-Programm auf dem Mac (2026-11-11)

Gebaut wurde mit dem Host-Clang auf arm64 (LP64, Little Endian) aus `core/qrx86core.c` und `win32/*.c`, mit `backend_headless.c`. Ohne JIT, denn der gilt nur für 68k.

| Prüfung | Ergebnis |
| --- | --- |
| Übersetzen mit `-Wall -Wpointer-to-int-cast -Wint-to-pointer-cast` | Keine Fehler. 12 Warnungen, keine davon betrifft Zeigerbreiten |
| `-Wshorten-64-to-32` | Keine Kürzung von 64 auf 32 Bit. Nur 3 Hinweise auf veraltete `ucontext`-Funktionen |
| Fflush.exe (MS Puzzle Collection), 16 s | Fenster, Menü und Grafik richtig |
| Freddemo.w32 | Richtig, nach der Korrektur unten. Vorher schwarz, und das war kein 64-Bit-Fehler |

### Freddi beim ersten Start (2026-11-12)

Freddi blieb im 64-Bit-Build schwarz, im Gast dagegen nicht. Der Grund lag nicht an 64 Bit, sondern am Zustand:

- Der Gast hatte aus früheren Läufen eine `SYS:WINDOWS/hegames.ini`, der Mac-Lauf nicht.
- Ohne diese INI misst Freddi zuerst Ton, Laufwerk und Grafik und zeigt dazu einen Dialog.
- Wenn der Dialog aktiv wird, pausiert das Spiel den Ton mit `waveOutPause`.
- Unter Windows aktiviert das Schließen des Dialogs wieder das Hauptfenster. Das Hauptfenster bekommt dann `WM_ACTIVATE`, und das Spiel setzt den Ton mit `waveOutRestart` fort.
- `win_destroy` hatte dafür zwar ein neues aktives Fenster gewählt, ihm aber keine Nachricht geschickt. Der Ton blieb pausiert, und weil das Spiel seine Bilder am Ton ausrichtet, kam nie ein Bild.

Dasselbe galt im 32-Bit-Gast für jeden ersten Start, also für jede frische Installation. Jetzt aktiviert `win_destroy` den Besitzer, sonst das nächste sichtbare Hauptfenster, und schickt `WM_ACTIVATE` und `WM_SETFOCUS`. Danach zeigt Freddi beim ersten Start sowohl im 64-Bit-Build als auch im Gast die erste Szene.

Survey im Gast (67 Einträge, gegen den vorigen Lauf): keine Regression. Die Bildraten sind gleich oder etwas höher, das liegt im Rahmen der üblichen Schwankung. Freddi zeigt jetzt Bilder.

Für Tests mit dem Mac-Build heißt das: Den Zustand des Gastes, etwa INI-Dateien in `SYS:WINDOWS`, gleich herstellen, bevor man Unterschiede auf 64 Bit schiebt.

Grenzen: Der Mac-Build ist Little Endian, der m68k64 Big Endian. Ein Test, der beides zusammen prüft, braucht `m68k64-clang` und eine C-Bibliothek für das 64-Bit-AROS, und die gibt es noch nicht.

## Erster nativer Lauf auf dem 68100EC64 (2026-11-12)

qrx-win32 und der QRX86-Core laufen als native 64-Bit-Programme auf dem 64-Bit-AROS. Getestet wurde auf der Referenzmaschine mit zwei Kernen, Start von einer FFS-Platte, mit der C-Bibliothek des AROS 64.

| Teil | Stand |
| --- | --- |
| Build | `build-ec64.sh` mit dem m68k64-clang. Headless (`-DQRX_NO_AROS_BACKEND`), ohne x86-JIT. Am Quelltext war nur der Fiber-Wechsel in `threads.c` neu (`__m68k64__`: D2-D7/A2-A6 mit `movem.q`, keine FPU-Register) |
| Fflush.exe, Skript `wait 16000`, `snap` | Das Bild ist **Byte für Byte gleich** mit dem 64-Bit-Mac-Build (1.447.413 Byte). Das gilt mit dem korrigierten clang, ohne Umgehung im Quelltext. Damit sind 64 Bit und Big Endian zusammen für diesen Pfad geprüft |
| Der 32-Bit-Gast-Build | Unverändert, die HUNK-Datei hat denselben SHA-256 wie vorher |

Gefunden auf dem Weg:

- **Fehler im m68k64-Backend:** Die Stack-Neuausrichtung im Prolog (`BuildStackAlignAND`) nahm immer D0 als Hilfsregister und zerstörte so ein Argument in D0. Ausgelöst wurde sie von `jmp_buf`, das im AROS-Header `aligned(16)` ist. Getroffen hat es `run_loop` mit `stop_eip`, und der verschachtelte Aufruf von `DllMain` lief deshalb über seinen Haltepunkt hinaus. Die Tor-Sitzung hat das im Backend behoben, mit Regressionstest. Programme müssen mit dem neuen clang gebaut werden. Die AROS-Bibliotheken waren zu dem Zeitpunkt noch mit dem alten gebaut.
- **Werkzeug:** Mit einer Befehls- und Aufrufspur, die man zwischen dem Mac-Build und dem EC64 vergleicht, findet man solche Fehler schnell. Der Mac-Build dient dabei als Referenz.

Nicht geprüft:

- Threads und der Ton-Dienst, also der neue Fiber-Wechsel. Fflush braucht beides in diesen 16 Sekunden nicht.
- Andere Spiele, DirectDraw und x87-lastiger Code. Gleitkomma läuft als Soft-Float.
- Die Geschwindigkeit: Das Bild lag innerhalb einer Laufzeit von 25 Minuten vor, für 16 Sekunden virtuelle Zeit. Wann genau, ist nicht gemessen. Der EC64 ist ein Interpreter, darin läuft der x86-Interpreter, und Gleitkomma wird in Software gerechnet.

## Stand 2026-11-16: 64-Bit-Bundle und Mac-Pfad

Geprüft in dieser Umgebung:

| Prüfung | Ergebnis |
| --- | --- |
| `launch64` (EC64, 2 Kerne, 2048 MB, `QRXOS64.img`) | Bootet bis `[EC64] 2 cores, ... disk in RAM` |
| `qrx_ec64_tests` (Interpreter, SMP/CAS über 4 GB) | `all checks passed` |
| `qrx_ec64_jit_tests 3000` | 71947 Instruktionen, 0 Abweichungen zum Interpreter |
| `qrx_ec64_board_tests`, `qrx_ec64_diff_tests` | 0 Fehler (nur Abdeckungshinweise) |

Der Mac-Pfad (`qrx_macho.c`, `qrx_dyld.c`, `qrx_ppc.c`) ist reiner C-Code ohne
68k-Abhängigkeit und damit für `m68k64` übersetzbar, liegt aber noch nicht im
64-Bit-Bundle. Dafür fehlen zwei Dinge, die hier nicht vorhanden sind:

1. Der `m68k64-clang`-Wrapper (`tc/bin/clang`, siehe
   `tools/armithlon/aros-qrx/README.md`) samt `libclang_rt.builtins-m68k64.a`.
2. Ein AROS-64-SDK-Baum (`bin/native-m68k64/AROS/Development`) als Sysroot.

Ohne beides lässt sich kein 64-Bit-`QRXPPC`/`QRXMach` erzeugen; ein Ersatz
wäre eine Behauptung. Der PPC-JIT (`qrx_ppc_jit.c`) erzeugt außerdem
68040-Code und braucht für Long Mode ein eigenes Backend; bis dahin läuft der
Mach-Pfad dort im Interpreter (`ppc->access` erzwingt das bereits).

## QRXDesktop auf 64-Bit (2026-11-16)

Geprüft auf dem 2-Kern-EC64-Gast (Headless, `econsole-startup`):

- Die vorhandene QRXDesktop ist 32-bit (HUNK/ELF32). Neu für m68k64 gebaut
  aus `.build/qrx-desktop/qrx_desktop.armithlon.c` (Build selbst fehlerfrei,
  nur Warnungen) → `C:QRXDesktop` (ELF64) im Bundle.
- Vorher: kein Start, stiller Abbruch. `main()` kehrt mit rc=20 zurück, wenn
  `intuition.library`/`graphics.library`/`dos.library` nicht öffnen.
  Probe im Gast: alle Desktop-Libraries fehlten.
- Nachgebaut für m68k64 (Tor-Build): `gmake kernel-graphics kernel-intuition
  kernel-oop` — bauen sauber. `icon`/`cybergraphics` scheitern am zlib-Port
  (implicit-int unter aktuellem clang); beide sind für QRXDesktop optional.
- Jetzt: `OpenLibrary("graphics.library")` faultet im Init mit Bus Fault
  (`Utility_66_SetMem`, Zieladresse im Kernel-Text). Gleiches für Intuition.
  Das ist ein AROS-64-Init-Bug in graphics, kein QRXDesktop-Bug.
  (Ein einzelner solcher Fault war nicht reproduzierbar; danach kehrt
  Graphics sauber mit MISSING zurück, solange gfx.hidd fehlt.)
- Nachgebaut für m68k64: `kernel-hidd kernel-hidd-gfx
  kernel-hidd-gfx-headlessgfx`. Ein Compile-Bug im Headless-Treiber
  (IPTR→Pointer-Return, `-Werror`) ist im Tor-AROS-Baum gefixt:
  `ReturnPtr(..., OOP_Object *, o)` in `headlessgfx_bitmapclass.c`.
  Die drei `.hidd` liegen in `System64/Devs/Drivers/`.
- Lade-Reihenfolge (Kettenfehler gefunden): `hiddclass.hidd` registriert
  `hwclass`; `gfx.hidd` braucht sie als Superklasse, sonst
  `METADBG no-superptr`. Korrekt: hiddclass → gfx → headless → graphics.
- Aktueller Blocker: `hiddclass.hidd` faultet deterministisch im eigenen
  Init (Bus Fault, PC 0x266C6E, zweimal identisch) während OOP-
  Klassenaufbau/Method-Dispatch; D0 enthält String-Fragmente („etho“).

  **Debug-Befund 2026-11-16 (Tor-Worktree, EC64 SMP, m68k64):** Minimaler
  OOP-Test (`oophidd`: eigene HIDD-Klasse via HiddMeta, `my_get(0x1234)=4242`)
  PASS -> OOP/HIDD-Dispatch mit 64-bit-IPTR funktioniert; Pointer sind auf
  m68k64 64-bit (`sizeof IFMethod=16`, IPTR=8, ptr=8), die ABI-
  Mismatch-Hypothese ist damit widerlegt. Reine C-Mimikrys der
  Iterateifs-Schleife (1 TU, 3 Ebenen, getrennte TUs, -O1/-O2) laufen im
  Gast korrekt. Der Hang repro: `oophidd3` (Kette Hidd/HW/HWRoot wie
  `hiddclass`) hängt in `get_info_on_ifs` (inline in
  `hiddmeta_allocdisptabs`): `while (meta_iterateifs(...))` kehrt nie mit
  NULL zurück. Instrumentierung (Trap-Prints in `hiddmeta_iterateifs`) +
  DEBUG-Build funktionieren; Clean -O2/-O1 hängen, -O0 crasht, Fence/
  Clobber-Fence/Dummy-Call ändern nichts. Hand-verifizierter -O2-Codegen
  von `hiddmeta_iterateifs`, `HIDD_DoMethod`, `privatestubs` und
  `hiddmeta_allocdisptabs` ist korrekt (inkl. `movn`=flagloses Copy,
  Gast-Probe PASS, weite Branches PASS, exakte Loop-Backedge PASS);
  Interpreter==JIT. Schluss: kein AROS-ABI-Bug, sondern der bekannte
  m68k64-clang-Backend-Codegen-Fehler (wie `qrx_toolbox.c` -O2) bzw. eine
  EC64-Engine-Kante, die nur durch genau diese Instruktionsmischung
  getriggert wird.

  **Metaprobe-Befund (2026-11-16, vor MyHWRoot-Erzeugung):** `metaprobe2`
  gedruckt: `numinterfaces=1` (korrekt, kein Datenkorrupt), `mid_fresh=
  0x402 == cached_ob_M_meta_iterateifs` (Offset 1152 in IntOOPBase), aber
  der Direkt-Dispatch `OOP_DoMethod(MyHW, {mid=0x402})` erreicht im
  Clean-Build NICHT `hiddmeta_iterateifs`, sondern Meta::New
  (`basemeta_new`): METADBG no-instsize, NULL-Rückgabe, `iterval` unverändert.
  Im Debug/Instrumentierungs-Build erreicht derselbe Dispatch
  `hiddmeta_iterateifs` (ITER-Trace). Metaclass-Objekt: `mc+56 cl_DoMethod=
  0x2647d2`, `MyHW+56=0x263c86` (verschieden); `mc+40 InstOffset=112`.
  Der exakte mmake-Build-Befehl für `hiddmetaclass.o` (inkl. `-fno-common`,
  `__OOP_NOLIBBASE__`, `-include oop_deflibdefs.h`) reproduziert das
  Build-`.text` byteidentisch; mein handverifiziertes -S ist also das
  laufende Code. Isolation: exakte Loop-Backedge-Asm-Probe (movem/jsr/
  Stack-Args/cmpi/movn/beq-far) -> 99 PASS; `movn` flaglos PASS (11); weit
  `beq` PASS (5); Pattern/Chain (1 TU, 3 Ebenen, getrennte TUs, -O1/-O2)
  PASS; Interpreter==JIT. Schluss: Kein AROS-ABI/State-Bug (Werte exakt);
  der Dispatch in `hiddmetaclass.o`
  geht fehl (Clean -O2/-O1 Hang, -O0 Backend-Crash, nur echte Calls/Trap in
  `hiddmeta_iterateifs` maskieren; Fence/Clobber/Dummy-Call ändern nichts).
  Die EC64 führt isoliert alle Instruktionsmuster korrekt aus; der
  verbleibende Fehler sitzt im m68k64-clang-Codegen von `hiddmetaclass.o`
  (Backend), Engine nur insofern, als ihre Ausführung gegen dieses Codegen
  bei der Dispatch-Auflösung fehlschlägt.
  **IntCallMethod/Meta-Coerce Probe-Befund (2026-11-16, korrigierte
  Nachrichten-Struktur):** `metaprobe5` nutzt jetzt die echte
  `P_meta_iterateifs`-Struktur aus `private.h` (`OOP_MethodID` = 32-bit).
  Instrumentierte Build-Werte: `mid_fresh=0x402`, `cached=0x402`;
  `MCDBG *msg=0x402, mid=0x2, ifid=0x400, hashmask=0x2,
  directptr=0xcb150/0xd41e0, bucket=..., MCFNDBG fn=0x263be0` und
  `ITERDBG idx=0/1, numif=1` — d.h. der Bucket `InterfaceID=0x400`
  liefert als `MethodTable[2]` die echte `hiddmeta_iterateifs`.
  Clean -O2 mit derselben korrigierten Probe crasht bereits beim ersten
  `OOP_NewObject` in `NEWOBJDBG cl/o`: `classPtr=0xd89f8`,
  `o=0x265104` (Code-Bereich) statt instrumentiert `o=0xcb0a8`
  (Heap-Objekt). Die Gästetabellen-Readings (Meta-Bucket
  `MethodTable[2]`, `directptr`) sind in beiden Builds gleich
  (`fn2`= iterateifs-Adresse); der falsche Wert ist also kein
  Tabelleninhalt, sondern der kompilierte Dispatch/pRoot_New-Pfad liest/
  gibt in clean -O2 einen falschen Operanden/Return (`o=0x265104`).
  Damit ist der Fehler auf den m68k64-clang-Codegen im OOP-Dispatch-Pfad
  eingegrenzt; die EC64 führt die isolierten Instruktionsmuster korrekt
  aus, und nur die Clean-O2-Register/Stack-Allokation im Dispatch
  (IntCallMethod/Meta_Coerce/basemetaclass New) kippt.

- Danach fehlt ohnehin noch ein Framebuffer-Treiber (input/console)
  für m68k64, sonst kein Screen/Workbench.

## Stand 2026-11-17: Bild, Ton, Netz und 3D auf QRX OS One 64

Der Blocker vom 16.11. war der Compiler, nicht AROS: m68k64 gab Zeiger in A0 und Ganzzahlen in D0
zurück. AROS ruft OOP-Methoden und Bibliotheksvektoren aber über Prototypen mit der jeweils anderen
Art auf (auf x86-64 ist beides RAX). Das falsche `o=0x265104` war der Inhalt des anderen Registers.
Jetzt liefert m68k64-clang jeden einzelnen 64-Bit-Rückgabewert in D0 *und* A0 (ec64-llvm,
`-mllvm -m68k64-dual-return`, Standard an). Alle Toolchain-Tests laufen ohne Fehler, und AROS 64
ist damit komplett neu übersetzt.

Geprüft auf 2 Kernen, ohne Fenster, mit `--capture`/`--audio-wav`, und im Mac-Fenster:

- **Bild:** `ec64gfx.hidd` (vesagfx auf dem Framebuffer der Platine, 1024x768x24) mit graphics,
  layers, Intuition, input/keyboard/gameport, console, con-handler und cybergraphics im Kickstart.
  QRXDesktop startet aus der Startup-Sequence.
- **Eingabe:** Das Fenster meldet Maus und Modifier; `C:EC64Input` setzt das in Amiga-Rohtasten und
  Zeigerereignisse für input.device um.
- **Ton:** Ein Audio-Ring der Platine ($500, 48 kHz Stereo) geht über CoreAudio. qrx-win32 mischt
  DirectSound und waveOut selbst (`win32/sound_ec64.c`, ganzzahlig, die EC64 hat keine FPU).
  `wavetest.exe` ergibt 1,0 s Ton bei 439 Hz.
- **Netz:** `QRXHostSocket` (bsdsocket.library über HOST_CALL Dienst 4) wird beim Start geladen.
- **3D:** HOST_CALL Dienst 8 ist die GL-Tür (`qrx_gl68k.c`), mit einer Sperre für mehrere Kerne.
  `C:EC64GLDemo` zeigt einen beleuchteten Würfel, gerendert über Metal ("Apple M1, 2.1 Metal").
- **Mac:** QRX68KRun, QRXAppRun, QRXMach, QRXMachTest und QRXPPC (`tools/qrxppc/build64.sh`) liegen
  in C:.

Gefundene und behobene Fehler: Ohne Chip-RAM blockierte `AllocBitMap` für planare Bitmaps in einer
Spinlock-Selbstblockade; der Kernel markiert jetzt allen RAM zusätzlich als `MEMF_CHIP`. Kickstart-Module
mit `stdlib.library` (auf der Disk) starteten beim Kaltstart still nicht; sie linken jetzt `stdc.static`.
Ohne Skript stand die Uhr von qrx-win32, sobald ein Programm nur schlief; ohne `-s` gilt jetzt die
Echtzeit.

Offen:

- Der JIT-Fehler beim Fflush-Test (Abbruch bei 847872 Bytes) besteht weiter. Er tritt ohne JIT und
  mit `QRX_EC64_JIT_OFF=1` nicht auf, wohl aber mit `0x2` oder `0x20` allein. Der Zufallstest
  (200000 Programme) findet ihn nicht.
- qrx-win32 läuft auf 64 Bit noch ohne eigenes Fenster (headless). Der Ton und die Uhr funktionieren.
  Als Nächstes kommt `backend_aros.c` auf cybergraphics.
- `asl.library` braucht die Katalog-Erzeugung, zlib die `zconf.h`. Der Kernel-Test von ec64-llvm hängt
  etwa einmal in 300 Läufen in seinem eigenen Konsolen-Lock, auch ohne JIT.

## Stand 2026-11-17 (Nachmittag): Desktop-Shell, echtes SMP, Eingabe

- **SMP verteilt** (am Abend wieder zurückgenommen, siehe unten): Neue Tasks bekamen alle Kerne.
  Zwei Rechenschleifen brauchten zusammen 40 s statt 78 s.
- **Konsole verhungerte das System:** econsole wartete mit `Reschedule()` auf Tasten, über der Priorität
  normaler Programme. Solange eine Shell auf Eingabe wartete, liefen QRXDesktop und qrx-win32 nicht.
  Jetzt wartet sie 10 ms über timer.device.
- **Leerlauf messbar:** Der Leerlauf-Task schreibt das Platinen-Register IDLE ($318). Die Platine zählt daraus
  die Leerlaufzeit je Kern ($320+8n), dazu Kernzahl ($31C), RAM ($360), Laufzeit ($368) und Host-CPU ($380).
  Schlafen im Leerlauf (`QRX_EC64_IDLE_SLEEP=1`) spart Mac-CPU, zeigte aber Hänger und einmal eine
  Ausnahme in `core_Switch`. Es bleibt deshalb aus.
  **Nachtrag 2026-11-21:** Die Hänger kamen von der gleichzeitig eingeschalteten Verteilung der
  Tasks (siehe SMP-Befund am Abend), nicht vom Schlafen. Schlafen ist jetzt Standard
  (`QRX_EC64_IDLE_SLEEP=0` schaltet es ab), Messungen in `raspberry-pi-image.md`.
- **QRXInfo:** „Über QRX OS One“ mit OS, Prozessor, Host, Speicher, Display, Ton, Netz, 3D, Laufzeit
  und live der Last je Kern. `QRXInfo TEXT` gibt dasselbe in der Shell aus. Gibt es auch für Classic.
- **Desktop-Shell** (`tools/armithlon/desktop/qrx_shell.c`, über `build-desktop.py`):
  - Taskleiste im Stil von polybar: QRX-Home-Knopf, Übersicht-Knopf, ein Knopf je Fenster mit
    Live-Vorschau beim Zeigen, Module für CPU je Kern, RAM, Netz und Uhr. Sie kommt nach vorn, wenn der
    Zeiger den unteren Rand berührt.
  - Home-Menü wie in Windows 11: angeheftete Apps (nur vorhandene), Suche durch Tippen, Ein/Aus mit
    Herunterfahren und Neustart.
  - Übersicht wie Exposé: über den Knopf oder die Ecke oben links. Ein Klick holt das Fenster nach vorn.
  - Hintergrund per Rechtsklick auf ein Bild im QRX Drive. PNG, BMP und PPM liest die Shell selbst,
    JPEG, GIF und ILBM liest sie über Datatypes, wo es sie gibt (Classic).
  - Der Desktop ist jetzt immer ein Backdrop-Fenster, er verdeckt keine Programme mehr.
  - `C:OpenWB` öffnet den Workbench-Bildschirm vor QRXDesktop.
- **qrx-win32 auf 64 Bit mit Fenster** (AROS-Backend über cybergraphics), Ton auch dort.
- **Eingabe (Classic und 64 Bit):**
  - Solange ein ARMithlon-Fenster aktiv ist, sind die globalen Kurzbefehle von macOS aus. Ctrl+Pfeil öffnete
    Mission Control bzw. App-Exposé.
  - Cmd-Kombinationen und ihr keyUp gehen an den Gast, Cmd+Q bleibt beim Mac.
  - qrx-win32: DirectInput liefert eine echte Ereignis-Warteschlange; direkte Tastenabfragen holen
    wartende Eingaben vorher ab; ein Loslassen geht nicht mehr verloren.
- **JIT:** Der Prüfmodus `QRX_EC64_JIT_VERIFY=1` vergleicht jeden Block mit dem Interpreter. Damit lief
  Fflush bitgenau durch, ohne einen abweichenden Block. Der Fehler liegt also zwischen den Blöcken
  (Verkettung, Budget, Interrupt-Zeitpunkt), nicht in der Übersetzung.

Offen: der seltene Hänger mit mehreren Kernen (etwa einer von acht Läufen, auch ohne Schlafen im
Leerlauf), der JIT-Fehler zwischen den Blöcken, asl.library und zlib.

## Stand 2026-11-17 (Abend): Guest Tools, In-Place-Umschaltung, SMP-Befund

- **Die Auflösung folgt dem Mac-Fenster.**
  - Das EC64-Fenster meldet seine Innengröße und die Größe des Mac-Bildschirms (Platine $130, $134).
    In Classic meldet es die Fenstergröße über die Tür (+$14, Feature-Bit 4).
  - `ec64gfx.hidd` bietet zwölf gängige Modi plus die Mac-Bildschirmgröße an.
  - QRXDesktop wählt nach einer Sekunde Ruhe den größten passenden Modus. `C:OpenWB` startet gleich
    im passenden Modus.
- **Intuition schaltet an Ort und Stelle um** (`rom/intuition/qrxresizescreen.c`, über `SetIPrefs` mit
  `smp_Control` `0x8000`).
  - Die Layer werden versteckt, Bitmap und Root-Layer getauscht und die Layer wieder gezeigt.
  - Fenster und RastPorts bleiben dieselben Objekte, auch Fenster anderer Programme.
  - Die alte Bitmap wird erst beim nächsten Umschalten freigegeben, weil der Mauszeiger sie noch
    kurz nutzt.
  - Geprüft: 6 von 6 Läufen mit Uhr und QRXInfo offen, von 1024×768 auf 1440×900.
- **Classic:** Die Shell schaltet dort nur um, wenn keine fremden Fenster offen sind. Classic hat die
  alte Intuition und muss den Bildschirm schließen. Das ist nur gebaut, nicht getestet: Ohne Fenster
  bricht Classic an einem Fensterregister ab.
- **SMP-Befund:** `Forbid()` wirkt in AROS nur auf dem eigenen Kern. AROS hält Tasks deshalb auf dem
  Kern, der sie erzeugt hat. Verteilt man sie, brechen Bibliotheken, die sich mit `Forbid()` schützen.
  Daher kamen die seltenen Hänger und die Abstürze unter Last. Die Verteilung ist deshalb aus und nur
  noch mit `QRX_EC64_SMP_SPREAD=1` (Platine $3C0) einschaltbar.
  Für echtes SMP fehlt ein `Forbid()` über alle Kerne: Der Kern mit `Forbid` hält die anderen
  an, bis `Permit`.

## Stand 2026-11-30: x86 läuft auf dem Host (Board-Dienst 17)

Bisher interpretierte qrx-win32 auf QRX OS One 64 den x86-Code selbst, und dieser Interpreter lief
wiederum als m68k64-Code im EC64. Das sind zwei Schichten. Jetzt reicht qrx-win32 den x86-Code an
den Host weiter, wie der 32-Bit-Gast über die ARMithlon-Tür:

| Teil | Datei |
| --- | --- |
| Board-Dienst 17, Feature-Bit 128 (`QEC64_HOST_X86`) | `engine/full68k/qrx_ec64_x86door.c`, Offsets in `engine/include/qrx_ec64_x86door.h` |
| Gast-Seite (`__m68k64__`) | `x86-runtime-22.5.12/core/qrx86core.c` (`door_quantum`, `x86_door_enable`), Feld `hostrun` |
| Standard | An, sobald das Board den Dienst meldet. `SetEnv QRX86_HOST 0` schaltet ihn ab, `QRX_EC64_X86DOOR=0` auf dem Host ebenso |

- **Ablauf:** Der Gast schickt in einem Anfrageblock die Register, die Adresse seines
  Seitenverzeichnisses (64 Bit), `sizeof(x86page)` (16 Byte) und `offsetof(flags)` (8 Byte). Der Host
  führt das Programm direkt im Gast-RAM aus, bis er auf etwas stößt, das nur der Gast kann: einen
  API-Thunk, `INT n`, einen Fehler oder das Ende des Befehlsbudgets. Diesen einen Schritt macht dann
  der Gast.
- **JIT:** Auf AArch64-Hosts (Mac M1, Raspberry Pi) übersetzt der x86-JIT der Tür
  (`qrx86_hostjit.c`) den Code, auf x86-64-Hosts läuft der native Interpreter.
- **Neu übersetzen nach Gast-Schreibzugriffen:** Schreibt der Gast (m68k64) in x86-Code, den der JIT
  übersetzt hat, muss die Übersetzung weg. Dazu markiert die Tür ihre Codeseiten in der Code-Map des
  EC64-JIT. Vor jedem Lauf liest sie aus dem Ring von `code_gen`, welche Granules seitdem
  beschrieben wurden, wie `jit_catch_up` des EC64-JIT. Ohne EC64-JIT (`QRX_EC64_JIT=0`) gibt es keine
  Code-Map, und die Tür interpretiert.
- **Nicht über die Tür:** Ton, Netz und MIDI erledigt qrx-win32 auf AROS 64 weiter selbst
  (`c->door` bleibt 0). Direct3D, OpenGL und Glide: siehe den nächsten Abschnitt.

Geprüft:

| Prüfung | Ergebnis |
| --- | --- |
| `tests/ec64_x86door_tests.c` auf x86-64 (Host-Interpreter) | 16 von 16: Schleife, Speicher über Seitengrenzen, Thunk-Stopp, x87 und SSE, umgezogene Seite, neues Programm, Fehlerfall |
| Derselbe Test für AArch64 unter `qemu-aarch64` (JIT) | 16 von 16, 22 übersetzte Blöcke, 2 verworfene Seiten |
| Gegenprobe ohne Meldung der Gast-Schreibzugriffe (`QRX_EC64_NO_HOSTWROTE=1`) | Der Test „Immediate vom Gast umgeschrieben“ schlägt fehl, wie er soll |
| `dxtest.exe` im QRX-OS-One-64-Gast (2 Kerne, x86-64-Host) | Bild Byte für Byte gleich mit der Host-Referenz. Boot plus Test: 20,3 s mit der Tür (113 Mio. x86-Befehle auf dem Host, 3145 Läufe), 178,6 s ohne sie (`Set QRX86_HOST 0`), etwa 8,8-mal so schnell. Auf AArch64 kommt der JIT dazu |
| `qrx_ec64_tests`, `qrx_ec64_board_tests` | Bestehen weiter |

In beiden Läufen meldet `dxtest` „sound play cursor advances“ als FAIL (Cursor bleibt bei 1881).
Ohne Ton-Ausgabe (headless, ohne `--audio-wav`) leert niemand den Audio-Ring der Platine. Das ist
unabhängig von der Tür.

Raspberry Pi 4 (Zielplattform): Cross-Build der ganzen Engine mit `toolchain-aarch64-linux.cmake` und QRX OS One 64
unter `qemu-aarch64 -cpu cortex-a72`. `dxtest.exe` läuft dort ganz über den JIT, mit gleichem Bild, 273 s statt 1026 s
ohne Tür. Einzelheiten in `raspberry-pi-image.md`. Auf echter Pi-Hardware lief es noch nicht. Mehrere Windows-Programme
gleichzeitig auf verschiedenen Kernen werden von einem Mutex hintereinander bedient.

## Stand 2026-12-19: x86-64 läuft auf dem Host (Board-Dienst 21)

Das Gegenstück zu Dienst 17 für 64-Bit-Programme: qrx-x64 (Linux) und qrx-win64 (Windows) reichen
ihren x86-64-Code an den Host weiter. Vorher interpretierte qrx64core den Code als m68k64-Programm,
das der EC64 seinerseits interpretierte oder übersetzte. Das waren zwei Schichten.

| Teil | Datei |
| --- | --- |
| Board-Dienst 21, Feature-Bit 8192 (`QEC64_HOST_X64`) | `engine/full68k/qrx_ec64_x64door.c`, `engine/include/qrx_ec64_x64door.h` |
| Anfrageblock (Wortindizes, gemeinsam für Gast und Host) | `x86-runtime-22.5.12/core/qrx64door.h` |
| Gast-Seite (`__m68k64__`) | `x86-runtime-22.5.12/core/qrx64core.c` (`door_quantum`, `door_on`) |
| Standard | An, sobald das Board den Dienst meldet. Abschalten: `SetEnv QRX_X64_DOOR 0` im Gast oder `QRX_EC64_X64DOOR=0` auf dem Host |

- **Ablauf:** Der Gast schickt Register, RIP, Flags, FS/GS-Basis, x87-, MMX- und SSE-Zustand sowie
  die Adresse seines `x64mem`. Der Host führt den Code mit demselben Kern (nativ gebaut) direkt im
  Gast-RAM aus. Zurück kommt der Code bei `SYSCALL`, `INT n`, `RDTSC` mit Uhr-Hook (qrx-win64), einem
  Fehler (z. B. eine bei Bedarf gemappte Seite oder ein Signal) und beim Budgetende. RIP steht dann auf
  diesem Befehl, und der Gast führt ihn selbst aus. `PAUSE` mit `yield_on_pause` (Linux) beendet den
  Lauf wie im Gast.
- **Seitentabellen:** Der Host liest bei jedem TLB-Fehlgriff die Tabellen des Gasts an Ort und Stelle
  (`l1[2048]` → 4096 Zeiger → 4096 `x86page` à 16 Byte, Big Endian). Es wird nichts kopiert. Eine
  zwischen zwei Aufrufen gemappte Seite ist also einfach da. Ändert sich `x64mem.serial` (unmap,
  protect), leert der Host seinen TLB.
- **Dekodierter Code:** Der Blockcache des Hosts markiert seine Seiten mit `X86_PG_BLK` im
  Seiteneintrag des Gasts und erhöht `x64mem.serial`, damit die Gast-Threads ihre Schreib-TLB-Einträge
  verwerfen. Schreibt der Gast auf eine solche Seite, läuft er durch sein `BLK_TOUCH` und erhöht seine
  Blockgeneration. Die Anfrage trägt diese Generation mit, und der Host verwirft seine Blöcke. Die
  Blöcke hängen an `x64mem.id`, die nie wiederverwendet wird. Ein verschwundener Adressraum braucht
  daher keine Nachricht.
- **Budget exakt:** Der Blockcache zieht einen Block vorab vom Budget ab. Verlässt ein Fehler, ein Hook
  oder ein genommener Sprung den Block mittendrin, gibt der Kern die nicht ausgeführten Befehle jetzt
  zurück (`blk_refund`). Damit stimmt die Befehlszahl, die der Host meldet, genau.

Geprüft:

| Prüfung | Ergebnis |
| --- | --- |
| `tests/ec64_x64door_tests.c` auf x86-64 | 19 von 19: Schleife, Speicher, Neudekodieren nach Gast-Schreibzugriff, SYSCALL-Rückgabe, x87 und SSE, ungemappte Seite, PAUSE, Budget, Fehlerfall |
| Derselbe Test für AArch64 unter `qemu-aarch64` | 19 von 19 |
| x86-64-Benchmark (CRC32, Sieb, Shellsort, 20 Runden, statisch ohne libc) mit qrx-x64 für m68k64 im QRX-OS-One-64-Gast (2 Kerne, x86-64-Host) | Gleiche Prüfsumme. **3 s mit der Tür, 88 s ohne** (`SetEnv QRX_X64_DOOR 0`), etwa 29-mal so schnell. Nativ braucht qrx-x64 auf demselben Host 2,7 s für den Benchmark |
| Host-Regression der Laufzeit (`tests/run-host-tests.sh`) | pass=52 fail=0 skip=3 |

Ein Gast-Thread zur Zeit: Die Gast-Threads von qrx-x64 und qrx-win64 laufen ohnehin nacheinander in
einem AROS-Task. Mehrere x86-64-Programme gleichzeitig bedient ein Mutex hintereinander.

## Stand 2026-11-30 (Abend): Direct3D, OpenGL und Glide über die Host-GPU

Dienst 17 bindet jetzt auch die Grafik-APIs, wie die 32-Bit-Tür (Operation 3, Feature-Bit 256):

- `qrx-win32` bindet Funktionen aus `d3d8`, `d3d9`, `opengl32`, `glide2x`/`glide3x` sowie die
  Direct3D-5/6/7-Methoden aus `dx.c` (`D3DL_*`) an seine Thunks. Ab dann ruft die Tür sie auf dem
  Host auf (`qrx_hostapi*.c` der Engine).
- Gezeichnet wird mit `qrx_hostgpu`: unter Linux mit EGL/Mesa, auf dem Raspberry Pi mit V3D, auf dem
  Mac mit Metal. Braucht eine Funktion x86-Speicher, holt der Gast ihn mit `qw_alloc`, und der Host
  ruft sie erneut auf (wie in der 32-Bit-Tür).
- Die EC64-Fenster (`linux/qrx_ec64_window_kms.c` auf dem Pi, `…_sdl.c` auf dem Desktop) zeigen die
  Bilder der Host-GPU, solange ein Programm zeichnet. Danach zeigen sie wieder den Framebuffer der
  Platine.
- `QRX_EC64_HOSTAPI=0` (Host) schaltet die Grafik-APIs ab.
- Feature-Bit 256 gibt es nur, wenn der Host einen GL-Kontext anlegen kann (`qrx_gl68k_available`).

Nebenbei behoben in qrx-win32:

- Keine DOS-Requester mehr (`pr_WindowPtr = -1`). Ein Programm, das eine DLL in einem nicht
  zugewiesenen `APPS:` suchte, wartete sonst ewig auf „Bitte Datenträger einlegen“.
- Ein ohne Pfad gestartetes Programm (`qrx-win32 FR.exe` in seinem Ordner) findet seine eigene
  `MSVCRT.DLL`.

Geprüft im QRX-OS-One-64-Gast. Die Testprogramme sind `engine/guest/win32tests`, gebaut mit MinGW. Die
Referenz kommt vom Host-Build mit Software-Renderer (`tools/qrx86/retrobench`):

| Test | x86-64-Engine (Mesa llvmpipe) | Pi-4-Modell (`qemu-aarch64 -cpu cortex-a72`, x86-JIT) |
| --- | --- | --- |
| `d3d5test` (IDirect3D2) | 300 Bilder, Bild 200 pixelgleich | – |
| `d3d7test` | 300 Bilder, pixelgleich | 300 Bilder, pixelgleich, alle 677 Läufe übersetzt |
| `d3d8test` | 300 Bilder, pixelgleich | – |
| `d3d9test` | 300 Bilder, pixelgleich | pixelgleich |
| `gltest` (OpenGL) | 300 Bilder, pixelgleich | pixelgleich |
| `glidetest` | 300 Bilder, pixelgleich | pixelgleich |

Im ersten Pi-Durchgang waren die Bilder von Glide und D3D9 einmal schwarz. Damals lief gleichzeitig
ein zweiter Engine-Prozess, und beide nutzten denselben Mesa-Shader-Cache. Fünf Wiederholungen
(darunter voller JIT und JIT-Masken) waren alle pixelgleich. Mit dem Interpreter auf AArch64 war es
ebenfalls korrekt. Auf dem Pi zeichnet V3D und nicht llvmpipe unter qemu. Das bleibt zu beobachten.

Final Reality 1.01 (`retro-benchmarks-2026-11.md`) im QRX-OS-One-64-Gast auf der x86-64-Engine:

- Es startet mit seiner eigenen MSVCRT und kommt über Lizenz und Hauptmenü in den Benchmark.
- Es zeichnet über Direct3D und Mesa. Bild 1000 ist die Szene „Double sided transparent dual texture“,
  wie im Host-Build.
- Im 15 Minuten langen Testskript (virtuelle Zeit; 29 Minuten echt, 11 Mrd. x86-Befehle über die
  Tür, Host-Interpreter) kam es nicht mehr bis zur Ergebnisseite. Auf AArch64 mit JIT ist das
  schneller. Ein vollständiger Lauf auf dem Pi-Modell steht aus.

## Stand 2026-12-19: x86-64 → AArch64-JIT im Kern (Pi 4)

Bisher gab es einen JIT nur für 32-Bit-x86 (Dienst 17, `qrx86_hostjit.c`). 64-Bit-Code lief auf
AArch64 im Interpreter mit Blockcache. Jetzt übersetzt `core/qrx64jit_a64.h` heiße Blöcke des
Blockcaches direkt in AArch64-Code. Das gilt überall, wo der Kern als AArch64 gebaut wird: qrx-x64 und
qrx-win64 nativ auf dem Pi, und die Tür (Dienst 21) auf einem AArch64-Host.

| Teil | Inhalt |
| --- | --- |
| Datei | `x86-runtime-22.5.12/core/qrx64jit_a64.h`, eingebunden von `qrx64core.c` bei `__aarch64__` |
| Register | `x19` zeigt auf die CPU. `x20`–`x28` halten die 9 meistgenutzten Gastregister eines Blocks |
| Speicher | TLB-Prüfung inline, ohne die Flags anzufassen. Fehlgriffe und seitenübergreifende Zugriffe rufen einen gemeinsamen Pfad (`jit_slow`) auf. Hinter dem Aufruf stehen fünf Datenworte (RIP, Länge, Größe, geschriebene Register), den Rest macht `jh_slow` in C. Vorher stand an jedem Zugriff ein eigenes Stück mit etwa 45 Befehlen |
| Flags | Lebendigkeitsanalyse rückwärts, auch über das Blockende hinaus: Der JIT sieht im dekodierten Nachfolgeblock nach, ob dieser die Flags liest. Lazy Flags werden nur gespeichert, wo sie gelesen werden. Für `Jcc` nach `add`/`sub`/`and`/`inc`/`dec` gilt direkt NZCV |
| Schleifen | Springt ein Block an seinen eigenen Anfang, bleibt die Schleife im übersetzten Code. Die Gastregister bleiben in `x20`–`x28`, geprüft werden nur Budget und Abbruch |
| Spuren | Mehrere Blöcke hintereinander als eine Übersetzung (`QRX_X64_JIT_TRACE=n`, bis 8). Standardmäßig aus: unter qemu kein Gewinn gegenüber Einzelblöcken, aber 68 % mehr Code |
| Nativ übersetzt | mov (alle Größen), lea, movsxd, movzx, movsx, ALU in 8 bis 64 Bit einschließlich adc/sbb (32/64), test, inc/dec, not/neg, imul, mul/div/idiv (Sonderfälle wie Division durch 0 macht der Interpreter), cbw…cqo, leave, Shifts und Rotationen um imm oder CL, setcc, cmovcc, push/pop, call/ret/jmp/jcc, indirekte Sprünge, xchg, bswap, bt/bts/btr/btc (Register, imm8 und Speicher mit Register-Offset), bsf/bsr, cmpxchg auf Speicher, xadd, movnti. Mit FS/GS-Präfix (TLS) direkt. Das `lock`-Präfix braucht nichts: Die Gast-Threads laufen auf einem Host-Thread |
| SSE nativ (NEON) | Moves (movaps/movups/movdqa/movdqu, movss/movsd, movd/movq, movlps/movhps, movnt*), pand/pandn/por/pxor und die ps/pd-Formen, padd/psub, sättigende Addition und Subtraktion, pcmpeq/pcmpgt, pmullw, pmuludq, pmin/pmax, pavg, punpck*, pack*, pmovmskb, pshufd, shufps, pshufb, palignr, Shifts um imm8.  MMX auch. `QRX_X64_JIT_SIMD=0` schaltet es ab |
| SSE-Gleitkomma nativ | add/sub/mul/div/sqrt/min/max (ps, pd, ss, sd), cmpps/pd/ss/sd, (u)comiss/sd, cvtsi2ss/sd, cvt(t)ss/sd2si, cvtss2sd, cvtsd2ss, cvtps2pd, cvtdq2ps, cvt(t)ps2dq, cvtdq2pd, unpck*ps/pd, movmskps/pd, shufpd. Die Ergebnisse bleiben bitgleich zum Interpreter: Ist ein Ergebnis ein NaN oder verlässt eine Umwandlung den Wertebereich, rechnet der Interpreter den Befehl neu, bevor etwas gespeichert wird (x86 wählt andere NaN-Operanden und ein anderes Standard-NaN als AArch64). Eine Übersetzung mit rundenden Befehlen wird nur betreten, solange MXCSR auf „nächste Zahl“ rundet (`jit_rcbad`, am Ketteneingang zusammen mit `jit_break` gelesen). Ein Block, der MXCSR lädt, lässt diese Befehle beim Interpreter. Nach (u)comis stehen ZF, CF und PF in NZCV, `jcc`/`setcc`/`cmov` brauchen danach keine Flags im Speicher |
| Rest | Geht über `fc_exec` des Interpreters innerhalb des übersetzten Blocks, also ohne Abbruch |
| Verkettung | Statische Sprünge werden nach der ersten Ausführung direkt gepatcht. `ret` und indirekte Sprünge gehen über eine Tabelle mit 65536 Einträgen |
| Invalidierung | Über dieselbe Blockgeneration wie der Interpreter. Ein Arena-Überlauf (64 MiB) verwirft alles |
| Schalter | `QRX_X64_JIT=0` aus, `QRX_X64_JIT_HOT=n` setzt die Schwelle (Standard 256 Durchläufe), `QRX_X64_JIT_STATS=1` gibt einen Bericht aus. Ein Build mit `-DQRX_JIT_PROF` zählt dazu, welche Befehle noch über den Interpreter laufen |

Der gemeinsame Block-Decoder wurde dafür breiter. Das hilft auch dem Interpreter:

- ein 16-Byte-Fenster statt 8 Byte
- 16-Bit-Formen (`66`-Präfix)
- FS/GS-Segmentpräfixe
- `mov r64, imm64`
- lange NOPs (`66 2E 0F 1F …`)
- `endbr64` und die anderen Hinweis-NOPs (`0F 18`–`0F 1F`) sind NOPs im Block. Vorher lief `endbr64` an jedem Funktionsanfang über `exec_one`
- `rep movs`/`rep stos` kopieren und füllen seitenweise
- Jeder andere Befehl mit bekannter Länge wird innerhalb des Blocks über `exec_one` ausgeführt (`FC_REPLAY`), statt den Block zu beenden. Eine falsch geschätzte Länge beendet nur den Block: Die Schleife vergleicht, wo `exec_one` RIP hinterlassen hat.

Geprüft (AArch64-Build unter `qemu-aarch64`, gegen native x86-64-Ergebnisse):

| Prüfung | Ergebnis |
| --- | --- |
| Integer-Diff (Seeds 64/65), SIMD-Diff, x87-Diff, ls, sort, gzip, bash, python3, perl, pthreads, Signale, mit Schwelle 1 (jeder Block übersetzt) | 13 von 13 |
| Dasselbe mit Standardschwelle | 13 von 13 |
| Tür-Tests auf x86-64 und AArch64 | 19 von 19 und 19 von 19 |
| Host-Regression (`tests/run-host-tests.sh`, x86-64, Interpreter mit neuem Decoder) | pass=57 fail=0 skip=3 |
| m68k64-Build (`cc64`) | übersetzt |
| Gezielter Test (leave, `%fs:`-Zugriffe, 8/16-Bit-Speichern, neg/not/imul auf Speicher, movsx, cqo/cltq/cwtl, `ah`) | gleiche Prüfsumme nativ, mit JIT (Schwelle 16 und 1), im Interpreter auf AArch64 und im x86-64-Build |
| Interpreter auf AArch64 (`QRX_X64_JIT=0`) mit derselben Suite | 13 von 13 |
| Dieselbe Suite mit Spuren (`QRX_X64_JIT_TRACE=4`, Schwelle 2) | 13 von 13 |
| Ablauf-Zufallstest (`tests/gen-flow-test64.py`: Flags über setcc/cmovcc/jcc/adc/sbb, 8 bis 64 Bit, mul/div, Shifts, Rotationen, bt/bsf/bsr, xchg, cmpxchg, xadd, bswap, `lock`-Formen), 46 Seeds × 3000 Befehle | gleiche Prüfsumme wie nativ, in vier JIT-Einstellungen, im Interpreter und im x86-64-Build |
| SSE-Zufallstest (`tests/gen-sse-test64.py`: xmm0–15, Puffer über zwei Seiten, ausgerichtet, unausgerichtet, über die Seitengrenze), 12 Seeds × 3000 Befehle | gleiche Prüfsumme wie nativ, mit JIT (auch mit Spuren und mit `QRX_X64_JIT_SIMD=0`), im Interpreter und im x86-64-Build |
| SSE-Gleitkomma-Zufallstest (`tests/gen-sse-test64.py SEED N fp`: Rechnen, Vergleiche, Umwandlungen und (u)comis über Zahlen, Unendlich, NaNs, Denormale und wechselnde MXCSR-Rundung), 46 Seeds × 1500 bis 3000 Befehle | gleiche Prüfsumme wie nativ, mit JIT (auch mit Spuren und mit `QRX_X64_JIT_SIMD=0`), im Interpreter und im x86-64-Build. In einem Lauf gehen dabei etwa 200 Befehle über den NaN-Rückweg |
| Selbstverändernder Code (`tests/x64/smc.c`, 300 Umschreibungen) | gleiche Prüfsumme. Der Test fand einen Fehler: Nach dem Leeren der Arena überschrieb die erste Übersetzung den Verteiler für indirekte Sprünge. Behoben |
| `rep movs`/`rep stos` (`tests/x64/repstr.c`: Überlappungen, Seitengrenzen, rückwärts) | gleiche Prüfsumme |

Zeiten unter `qemu-aarch64`. Das ist nur ein grober Ersatz für echte Pi-4-Zahlen, weil qemu jeden
erzeugten Code selbst noch einmal übersetzt:

| Programm | Interpreter | JIT |
| --- | --- | --- |
| Benchmark (CRC32, Sieb, Shellsort, 3 Runden) | 3,8 s | 0,24 s |
| gzip, 3 MB | 33,1 s | 2,6 s |
| perl, Schleife mit 300 000 Durchläufen | 8,5 s | 1,7 s |
| python3, Schleife mit 200 000 Durchläufen | 18,3 s | 5,4 s |
| python3, nur Start und Import (viel kalter Code) | 4,9 s | 4,7 s |
| Spotify für Linux, Start bis Login-Seite (zwei Paare: ruhige Maschine, und mit anderer Last daneben) | 500 s, 528 s | 399 s, 413 s |
| n-body, double, 1,5 Mio. Schritte (`tests/x64/fpbench.c 1`) | – | 4,9 s (vor dem nativen Gleitkomma: 86,9 s) |
| Mandelbrot 640×400, double (`fpbench 2`) | – | 1,36 s (vorher 34,1 s) |
| Mischer und Filter, float (`fpbench 3`) | – | 0,79 s (vorher 14,1 s) |

Das native SSE-Gleitkomma macht Rechenprogramme 17- bis 25-mal schneller. Der Spotify-Start blieb
damit unter qemu aber bei 399 s. Ein Profil-Lauf (`-DQRX_JIT_PROF`) zeigt, warum:

- Über den Interpreter laufen im übersetzten Code nur noch 12 Mio. Befehle (vorher ein Vielfaches). Daran
  hängt der Start nicht mehr.
- In den ersten zwei Minuten werden 4,9 Mio. Blöcke neu dekodiert, obwohl sich der Code nur 286-mal
  ändert. Der Blockcache hat 65 536 Plätze, Chromiums Code hat viel mehr heiße Blöcke. Ein verdrängter
  Block verliert auch seine Übersetzung und muss erst wieder 256-mal laufen. Die Größe ist jetzt
  einstellbar (`QRX_X64_BLK_BITS=n`, 14 bis 22, Standard 16). Auf dem x86-64-Host ändert ein größerer Cache
  die Startzeit nicht (80,4 / 86,6 s mit 2^16, 83,5 s mit 2^18, 82,4 / 84,0 s mit 2^20). Mit dem JIT
  unter qemu sind es mit 2^20 Plätzen 383,5 s statt 399 s (ein Lauf).
- Der Rest ist kalter Code, die Systemaufrufe und der X11-Ersatz von qrx-x64. qemu übersetzt außerdem
  jeden erzeugten und jeden nachträglich verketteten Code selbst noch einmal. Wie viel davon auf einem
  echten Pi übrig bleibt, zeigt erst die Messung dort (`tests/pi4-jit-test.sh`, siehe unten).

Der erste Stand des JIT (nur 32/64-Bit-Befehle, Schwelle 16) brauchte 0,6 s, 10,8 s, 3,8 s, 13,5 s und
14,2 s. Was davon woher kommt:

- 8/16-Bit-Befehle, adc/sbb, mul/div, Rotationen, setcc/cmovcc nativ: gzip 10,8 s → 3,5 s, Benchmark 0,6 s → 0,28 s.
- `endbr64` als NOP und `movzx` aus `ah`…`bh` nativ: perl 2,8 s → 1,9 s, python 11,5 s → 9,1 s. Im
  Python-Test liefen vorher 10,9 Mio. Befehle über den Interpreter, danach 1,8 Mio.
- Gemeinsamer Fehlgriff-Pfad: 8,7 MiB → 6,7 MiB erzeugter Code im Python-Test.
- Schwelle 256 statt 16 (gemessen mit 128 und 512): python 8,1 s → 6,1 s und 5,1 s, Python-Start 11,6 s → 6,9 s und 5,2 s.
- SSE nativ: gzip 3,4 s → 2,6 s.

Auf dem x86-64-Host läuft der JIT nicht. Dort wirken nur der breitere Decoder, `endbr64` und `rep movs`.
Spotify vom Start bis zur Login-Seite, alte und neue Binaries abwechselnd, je drei Läufe:

| Programm | vor dem JIT-Umbau | jetzt |
| --- | --- | --- |
| Spotify für Linux (qrx-x64) | 81,4 / 79,9 / 84,5 s | 79,2 / 76,4 / 80,1 s |
| Spotify für Windows (qrx-win64) | 64,5 / 72,1 / 75,5 s | 70,6 / 70,3 / 67,4 s |

Linux ist damit etwa 4 % schneller, Windows liegt innerhalb der Streuung gleich. Die exakte
Budget-Buchführung der Tür hatte die Blockschleife des Interpreters zwischenzeitlich gebremst (Benchmark
0,36 s → 0,40 s Rechenzeit). Das ist behoben: Die Buchführung steht jetzt außerhalb der heißen Schleife
(0,377 s; gzip 3,00 s statt 3,09 s; Python-Schleife 15,5–16,6 s statt 18,0–18,2 s).

### Auf dem echten Pi 4 testen

Auf einem 64-Bit-System (`uname -m` sagt `aarch64`):

```
sudo apt install -y gcc python3 gcc-x86-64-linux-gnu libc6-dev-amd64-cross
cd qrx-os-one/qrx-amiga68k-live-v0.20.3.7.4.6.6.22.5.11-amiga-launcher-jit-selftest/x86-runtime-22.5.12
bash tests/pi4-jit-test.sh
```

Das Skript baut `qrx-x64` mit dem gcc des Pi, lässt die Zufallstests durch JIT und Interpreter laufen
(beide müssen den Wert liefern, den eine echte x86-64-CPU geliefert hat) und misst einen
Integer-Benchmark und drei Gleitkomma-Benchmarks: Interpreter gegen JIT mit den Schwellen 16, 64, 256
und 1024, ohne natives SSE und mit Spuren. Das Ergebnis steht in `pi4-test/results.txt`.

Für eigene Programme gelten dieselben Schalter:

| Schalter | Wirkung |
| --- | --- |
| `QRX_X64_JIT=0` | Interpreter, zum Vergleich |
| `QRX_X64_JIT_HOT=n` | Schwelle, ab wie vielen Durchläufen ein Block übersetzt wird (Standard 256) |
| `QRX_X64_JIT_SIMD=0` | SSE wieder über den Interpreter |
| `QRX_X64_JIT_TRACE=4` | Spuren aus bis zu 4 Blöcken |
| `QRX_X64_BLK_BITS=20` | Blockcache mit 2^20 statt 2^16 Plätzen (48 MB) |
| `QRX_X64_JIT_STATS=1` | Bericht am Programmende: Blöcke, Einsprünge, Verkettungen, Codegröße |

Offen:

- Zahlen von echter Pi-4-Hardware. qemu übersetzt jeden erzeugten Code selbst noch einmal und macht das
  Übersetzen damit teurer, als es auf dem Pi ist. Die Schwelle 256 ist mit qemu-Zahlen gewählt.
- Nativ fehlen noch: 8/16-Bit-Shifts, rcl/rcr, 8/16-Bit-cmpxchg/xadd, cmpxchg auf Register, `mov` mit
  `ah`…`bh`, rcpps/rsqrtps, cvtpd2ps, cvt(t)pd2dq.
- Die xmm-Register liegen im Speicher: Jeder SSE-Befehl lädt und speichert seine Operanden. Feste
  NEON-Register für die meistgenutzten xmm-Register eines Blocks wären der nächste Schritt für
  Rechenprogramme.
- Ein verdrängter Block verliert seine Übersetzung. Besser wäre, die Übersetzung über ihre Adresse
  wiederzufinden (die Tabelle für indirekte Sprünge kennt sie noch).
- Befehle, die über den Interpreter laufen, kosten im übersetzten Block noch etwa 24 Befehle Rahmen.
  Ein gemeinsamer Pfad wie bei den Speicher-Fehlgriffen würde den Code weiter verkleinern.

## Reihenfolge

1. **Classic:** Das 32-Bit-System als eigene Instanz in der 64-Bit-Maschine starten, mit gemeinsamem HostFS und Fenster auf dem Mac. Setzt voraus, dass der EC64 im Emulator läuft. Das ist Sache der AROS-64-Arbeit auf `claude/tor-browser-aros68k-343c56`.
2. **Vorarbeit:**
   - Freddi im 64-Bit-Mac-Build klären.
   - Die Host-Tests als 64-Bit-Lauf in die Regressionsprüfung aufnehmen.
3. **Übersetzen:** qrx-win32 und den QRX86-Core mit `m68k64-clang` übersetzen, sobald die C-Bibliothek des 64-Bit-AROS steht. Zuerst ohne JIT und headless auf der EC64-Referenzmaschine.
4. ~~**Long-Mode-JIT** für QRX86~~: erledigt anders herum, der x86-Code läuft auf dem Host (Dienst 17, 2026-11-30). QRXPPC folgt in Absprache.
5. **Backend:** CyberGraphics und AHI auf AROS 64. Danach läuft die Spieleliste nativ und wird mit der Survey gegen Classic verglichen.
