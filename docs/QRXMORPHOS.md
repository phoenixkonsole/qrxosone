# QRXMorphOS – MorphOS-PPC-Programme neben nativen Programmen

Stand: 2026-11-29
Ziel: QRX OS One 64 (64-Bit-AROS auf dem 68100EC64, SMP); läuft ebenso als Host-Programm unter Linux/macOS.
Code: `tools/qrxppc/qrx_mos*.c`, Front-End `tools/qrxppc/qrx-mos.c`, Tests `tools/qrxppc/mos-tests/`.

## Prinzip (wie Wine)

QRXMorphOS emuliert keinen MorphOS-Rechner und braucht keine MorphOS-Dateien. Es lädt ein
MorphOS-Programm in einen eigenen 32-Bit-Gastadressraum, führt den PowerPC-Code mit dem QRXPPC-Interpreter
aus und implementiert die Systembibliotheken selbst (High-Level-Emulation). Jedes MorphOS-Programm ist ein
gewöhnlicher AROS-Prozess: Es startet aus der Shell, läuft neben nativen Programmen und neben weiteren
MorphOS-Programmen, und der AROS-Scheduler verteilt die Prozesse auf die EC64-Kerne.

```text
MorphOS-ELF (PPC32 BE, ET_REL, __abox__)
        │  Lader: Sektionen, RELA-Relokationen, Einsprung
        ▼
QRXPPC-Interpreter (real_hw: unausgerichtete Zugriffe, G4-Semantik)
        │  Bibliotheksaufruf: EmulHandle->EmulCallDirectOS(-LVO), A6 = Basis
        ▼
reserviertes Adressfenster 0xF0000000+  →  Fehlzugriff  →  HLE-Dispatch
        ▼
exec / dos / utility / intuition / locale / timer.device  →  AROS-dos bzw. Host-libc
```

```sh
QRXMorphOS [--info] [--trace] [--stats] [--mem MiB] [--root dir] [--assign NAME=dir]... PROGRAMM [Argumente]
```

`--trace` protokolliert jeden Bibliotheksaufruf mit Registern. Nicht implementierte LVOs erscheinen immer mit
Bibliothek, Offset, Registern und Aufrufer. So wächst die Abdeckung entlang echter Programme, wie bei Wine.

## MorphOS-ABI, wie QRXMorphOS sie abbildet

| Punkt | Umsetzung |
| --- | --- |
| Programmformat | ELF32 big endian, `ET_REL`, `EM_PPC`, absolutes Symbol `__abox__`. Alle `SHF_ALLOC`-Sektionen werden geladen, Relokationen `ADDR32/16_LO/HI/HA`, `ADDR24/14`, `REL24/14/32`, `SDAREL16`, `EMB_SDA21`, `REL16_*` angewandt. Unaufgelöste Symbole lassen das Laden scheitern. |
| Einsprung | Anfang der ersten ausführbaren Sektion (bzw. `__startup`/`_start`); r1 = Stack (512 KiB), r2 = EmulHandle, r3/r4 = Argumentzeile und Länge, r5 = SysBase, LR = Exit-Adresse. |
| AbsExecBase | Adresse 4 (nur lesbar); die übrige erste Seite ist wie unter MorphOS ungemappt. |
| 68k-ABI-Aufrufe | D0–D7 und A0–A7 im EmulHandle (Offset 0–63), A6 = Bibliotheksbasis, `EmulCallDirectOS` (Offset 100) mit r3 = −LVO; Ergebnis in r3 und D0, zweite Ergebnisse (z. B. `UDivMod32`) in D1. |
| Sprungtabellen | Jeder Vektor ist `JMP abs.l` auf eine Adresse im reservierten Fenster. Direkte PPC-Aufrufe (SysV) landen dort ebenfalls und werden mit ihren Argumenten in r3… gemeldet. |
| Hooks, Callbacks | `struct EmulLibEntry` (`0xFF00`/`0xFF05` + PPC-Funktion): `CallHookPkt`, `RawDoFmt`-PutChProc und `EmulCallDirect68k` rufen die PPC-Funktion verschachtelt auf; die Register stehen wieder im EmulHandle. |
| Strukturen | Gastseitig wie unter AmigaOS/MorphOS: ExecBase (Listen, ThisTask, AttnFlags, Version 51), Process mit CLI, MsgPort und Signalen, FileHandle, FileLock, FileInfoBlock, RDArgs, IORequest. |

## Umfang der HLE (2026-11-29)

- **exec.library:** Speicher (AllocMem/FreeMem/AllocVec/FreeVec/AvailMem/TypeOfMem, Pools), Listen
  (Insert, AddHead, AddTail, Remove, RemHead, RemTail, Enqueue, FindName), Tasks und Signale (FindTask,
  SetSignal, Wait, Signal, AllocSignal, FreeSignal), Ports und Nachrichten, Bibliotheken (OpenLibrary,
  CloseLibrary, SetFunction), Semaphoren, Geräte (OpenDevice, DoIO, SendIO, CheckIO, WaitIO, AbortIO,
  CreateIORequest), RawDoFmt (16-Bit-Datenstrom wie im Original), CopyMem, Cache-Aufrufe,
  NewGetSystemAttrsA (liefert „unbekannt“), FindResident.
- **dos.library:** Dateien (Open, Close, Read, Write, Seek, FGetC/FPutC/UnGetC, FRead/FWrite, FGets/FPuts,
  Flush, SetFileSize), Locks (Lock, UnLock, DupLock, Examine, ExNext, ExamineFH, ParentDir, NameFromLock,
  SameLock, CurrentDir, CreateDir, DeleteFile, Rename), Ausgabe (PutStr, WriteChars, VPrintf, VFPrintf),
  ReadArgs/FreeArgs/FindArg (`/A /K /S /N /M /F /T`, Anführungszeichen, `?`), Fehler (IoErr, SetIoErr,
  Fault, PrintFault), Zeit (DateStamp, Delay, CompareDates), Programmdaten (GetProgramName, GetProgramDir,
  GetArgStr, Cli), Pfade (FilePart, PathPart, AddPart), Muster (MatchPattern[NoCase] mit `#?`, `?`, `*`),
  Variablen (GetVar/SetVar/DeleteVar über `QRXMOS_*` in der Umgebung), AllocDosObject.
- **utility.library:** Tags (FindTagItem, GetTagData, NextTagItem, PackBoolTags, Clone/Free/Filter),
  CallHookPkt, Datum (Amiga2Date, Date2Amiga, CheckDate), 32/64-Bit-Arithmetik, Stricmp/Strnicmp, ToUpper/ToLower.
- **intuition.library:** EasyRequestArgs als Konsolentext, DisplayBeep; Fenster und Screens schlagen noch
  sauber fehl (das Programm nimmt seinen Fehlerpfad).
- **locale.library:** Kataloge fehlen, GetCatalogStr liefert den eingebauten Text.
- **timer.device:** TR_ADDREQUEST, TR_GETSYSTIME, GetSysTime, ReadEClock, Add/Sub/CmpTime.
- **Multitasking:** `CreateNewProc` (NP_Entry, NP_Name, NP_StackSize, NP_Input/Output/Error,
  NP_CurrentDir, NP_Priority, NP_Arguments), `AddTask`/`RemTask`, `Exit` im Unterprozess. Jeder Task hat
  einen eigenen PPC-Kontext, einen EmulHandle, eine Process-Struktur und einen Stack im gemeinsamen
  Gastspeicher. Ein Scheduler im QRXMorphOS-Prozess wechselt an blockierenden Aufrufen (`Wait`,
  `WaitPort`, `ObtainSemaphore` bei fremdem Besitzer, `Delay`) und nach Zeitscheiben von 20 000 Befehlen,
  die über Bibliotheksaufrufe hinweg zählen. `Forbid`/`Permit` sperren den Wechsel. Wechsel finden nur auf
  oberster Ebene statt, nie in einem Rückruf aus dem Host (Hook, PutChProc). Ein blockierter Aufruf wird
  beim Aufwachen neu ausgeführt; `Delay` kehrt mit 0 zurück. Warten alle Tasks aufeinander, bekommt der
  Haupttask CTRL-C, falls er darauf wartet; sonst endet das Programm mit einer Verklemmungsmeldung.

Pfade: `PROGDIR:` ist das Verzeichnis des Programms; `--assign NAME=dir` legt einen Datenträger oder eine
Zuweisung auf ein Verzeichnis. Im QRX-OS-One-Gast gelten alle anderen Datenträgernamen unverändert (`SYS:`,
`T:` …); auf dem Host liegen unbekannte Datenträger unter `--root dir/NAME`.

## Korrekturen am QRXPPC-Kern

Echter Compiler-Code (gcc für MorphOS, clang) brachte Fehler im gemeinsamen PPC-Kern zutage, die die
bisherigen, selbst kodierten Tests nicht sahen:

- **X-Form-Logik vertauschte Register:** `and/or/xor/nor/andc/orc/nand/eqv`, `slw/srw/sraw/srawi` und
  `extsb/extsh` schrieben nach rS statt nach rA und lasen rA statt rS. Schon `mr r21,r4` (= `or r21,r4,r4`)
  ging damit ins falsche Register. Behoben in Interpreter und JIT; der Test `logical_cr`, die
  Fuzz-Kodierung von `and.`/`xor.` und der Argument-Schiebestub in `qrx_apprun.c` kodierten den Fehler mit
  und sind korrigiert.
- **sraw/srawi:** CA ist jetzt „negativ und 1-Bits hinausgeschoben“, Schiebeweiten ab 32 werden behandelt.
- **BO-Feld von bc/bclr/bcctr:** 0x10 heißt „CR ignorieren“, 0x04 „CTR nicht verringern“ (vorher
  vertauscht; die üblichen Formen waren zufällig gleich, `bdnzf`/`bdnzt` und die übrigen Immer-Formen nicht).
- **Neu:** CR-Logik (`crxor` steht vor jedem Varargs-Aufruf, `cror`, `mcrf`, `isync`), indizierte und
  byte-vertauschte Loads/Stores mit Update, `lswi/lswx/stswi/stswx`, `lwarx/stwcx.`, `dcbz` und die
  Cache-Hinweise, `mfmsr/mtmsr`, `mcrxr`, FP-Indexformen, `stfiwx`, doppelt genaue A-Form-Arithmetik
  (`fadd` … `fnmadd`, `fsqrt`, `fsel`, `fres`, `frsqrte`), `mtfsb0/1`, `mtfsfi`, `mcrfs`. `fmul(s)` nutzt
  frC, `fsel` vergleicht frA ≥ 0.
- **`real_hw`-Modus** (nur QRXMorphOS): unausgerichtete Zugriffe erlaubt (Amiga-Strukturen haben 2-Byte-
  Ausrichtung), Division durch null ohne Abbruch, `mftb` zählt, Einfachgenauigkeit wird gerundet, Rc setzt
  CR1. Ohne den Schalter bleibt der strenge Referenzmodus der Mac-Pfade.

Die bestehenden Suiten sind danach grün: QRXPPC (alle Tests) und QRXMachTest auf dem Host und im
EC64-Gast (m68k64-Build).

## Tests

| Test | Prüft | Ergebnis |
| --- | --- | --- |
| `tools/qrxppc/test_mos.sh` (Host) | `hello`, `apitest` (38 Prüfungen exec/dos/utility/timer), `ReadArgs` inkl. Fehlerpfad, CPU-Differentialtest, Ablehnung von Nicht-ELF; mit `WAYFARER=…` das echte Wayfarer-Startprogramm | 0 Fehler |
| `tools/qrxppc/test_mos_guest.sh` (QRX OS One 64) | dieselben Programme im EC64-Gast auf 2 Kernen, dann vier MorphOS-Programme (eines davon mit vier Tasks) gleichzeitig neben der nativen Shell auf 4 Kernen (`QRX_EC64_SMP_SPREAD=1`) | 0 Fehler |
| `mos-tests/threads.c` | vier Prozesse über `CreateNewProc`, ein gemeinsamer Zähler unter einer Semaphore (Lesen-Ändern-Schreiben über mehrere Zeitscheiben), `Delay`, Ergebnisse per `PutMsg` an den Port des Haupttasks | Zähler 800/800, nie zwei Halter, Host und Gast |
| `mos-tests/compute.c` | gleicher C-Quelltext nativ und als MorphOS-Programm: CRC32, Sortieren, Rekursion, Sprungtabellen, Bitoperationen, 64-Bit, float/double, `fmadd`/`fmadds`, gepackte (unausgerichtete) Strukturen | bitgleich, Host und Gast |

Die Testprogramme baut `mos-tests/build.sh` mit `clang --target=powerpc-unknown-elf -mcpu=750` und
`ld.lld -r` (dasselbe Format wie MorphOS' gcc); `mos-tests/mos.h` ist ein kleiner, SDK-freier
ABI-Header. Vorgebaute Binaries liegen in `mos-tests/bin` (für Gäste ohne Cross-Compiler).

Gast-Test nachstellen:

```sh
git fetch origin prebuilt-toolchains        # LLVM mit m68k64 und AROS 64, siehe docs/armithlon/prebuilt-toolchains.md
upstream/armithlon/2.6/tools/fetch-musashi.sh
cmake -G Ninja -DQRX_ENABLE_MUSASHI=ON upstream/armithlon/2.6/engine -B /tmp/eng && ninja -C /tmp/eng qrxboot
tools/qrxppc/build64.sh <tc/bin> <aros bin> <out>
QRXBOOT=/tmp/eng/qrxboot tools/qrxppc/test_mos_guest.sh <out>/QRXMorphOS <aros bin>
```

## Wayfarer

Die Wayfarer-Datei (Wayfarer 13.1, `wayfarer.lha`) besteht aus zwei Teilen: einem 27-KB-Startprogramm
(normales MorphOS-ELF) und einem angehängten, verschlüsselten Container (`\x7fMOS`, Version 3, 1446 Byte
Kopf mit Schlüssel- und Signaturblock), dahinter ein ELF mit 27 Sektionen, deren Inhalte verschlüsselt sind
(Entropie 8,0, auch die Namenstabellen). Das Startprogramm öffnet diesen Container mit `objdata.library`
aus MorphOS 3.21+.

Unter QRXMorphOS läuft das Startprogramm vollständig. Es fragt FindTask, NewGetSystemAttrsA und
FindResident("MorphOS") ab, öffnet dos- und intuition.library, sucht die ICU-Daten (`MOSSYS:Data/ICU`,
`PROGDIR:ICU`), meldet „Wayfarer requires ICU files in PROGDIR:“ und beim fehlenden `objdata.library`
„Wayfarer requires MorphOS 3.21+ to run“ und endet sauber, auf dem Host wie im Gast. Den Container zu
entschlüsseln hieße, einen Kopierschutz zu umgehen. Das macht QRX nicht (siehe Roadmap 3.4). Damit
Wayfarer selbst läuft, müsste MorphOS' eigene `objdata.library` den Container öffnen, aus einer legal
vorhandenen MorphOS-Installation (Ladepfad für native Bibliotheken, siehe unten). Danach bräuchte es
WebKit-Umfang: MUI, graphics, cybergraphics, bsdsocket, Threads.

## Grenzen und nächste Schritte

1. **Fenster:** intuition/graphics/cybergraphics auf echte AROS-Fenster abbilden (32-Bit-Gaststrukturen ↔
   AROS-64-Strukturen, Bitmaps über WritePixelArray), danach MUI-Klassen auf Zune. Dann erscheinen
   MorphOS-Fenster neben den nativen auf der Workbench.
2. **Threads auf mehreren Kernen:** Die Tasks eines MorphOS-Programms laufen heute nacheinander in einem
   AROS-Prozess (mehrere Programme verteilen sich schon über die Kerne). Echte Parallelität innerhalb
   eines Programms bräuchte einen PPC-Kontext pro AROS-Task und atomare Reservierungen (`lwarx`/`stwcx.`)
   über Kerne hinweg. `timer.device`-Anfragen mit SendIO laufen noch synchron.
3. **Netz:** bsdsocket.library auf die QRX-Sockets.
4. **Native MorphOS-Bibliotheken laden** (`LIBS:`-Pfad für PPC-ELF-Bibliotheken des Anwenders, wie
   „native DLLs“ bei Wine), dazu SysV-PPC-Bibliotheksfunktionen (Varargs-Varianten wie NewRawDoFmt).
5. **68k-Code** in MorphOS-Programmen über den vorhandenen Musashi-Kern (`qrx_m68k.c`).
6. **Tempo:** Der PPC→68k-JIT ist abgeschaltet, solange die Zugriffsprüfung aktiv ist; für QRXMorphOS
   lohnt eine geprüfte Variante.
7. **Start ohne Präfix:** MorphOS-ELFs am `__abox__`-Marker erkennen und aus der Shell direkt starten
   (wie `binfmt_misc` für Wine).
