# llama.cpp und Aura für QRX OS One 64 (m68k64-unknown-aros)

llama.cpp (Release b12843) als natives Programm für QRX OS One 64 (64-Bit-AROS auf dem 68100EC64, SMP), und
**Aura**, der KI-Assistent von QRX OS One 64: ein Chatfenster auf dem Desktop, das mit einem kleinen Sprachmodell
komplett lokal antwortet, mit den **AI Assistant Settings** (Modell, Modelle herunterladen, Antworten, Leistung,
Persönlichkeit). Aura ersetzt auf QRX OS One 64 den Wissens-Assistenten QRXAI des 32-Bit-Systems; der KI-Knopf
und das Home-Menü des Desktops starten Aura, sobald `SYS:Aura/Aura` da ist.

Quellen und Änderungen sind getrennt:

| Ort | Inhalt |
| --- | --- |
| `upstream/llama.cpp/` | das unveränderte Release-Archiv von llama.cpp b12843 und `SHA256SUMS` |
| `tools/llama/patches/` | die Änderungen an llama.cpp als ein Patch (`make-patches.sh` schreibt ihn) |
| `tools/llama/qrx/` | eigener Code: Aura-Engine (`aura_engine.cpp`, C-Schnittstelle auf libllama), `aura-llm` (Kommandozeile), POSIX-Ergänzungen (`compat/`, `include/`) |
| `tools/llama/aura/` | das Aura-Fenster (`Aura.c`), Einstellungen und Modellverwaltung (`aura_prefs.c`), der Modellkatalog (`models.tsv`) |
| `tools/llama/host/aura-models` | die Host-Seite der Modell-Downloads (Dienst 11, `/qrx/netctl aura-…`) |
| `tools/llama/cross/` | Compiler-Wrapper und CMake-Toolchain für m68k64 |
| `tools/llama/tests/` | Tests im EC64-Gast (`run-guest.sh`) und der Test der Host-Tür (`run-door-test.sh`) |
| `upstream/armithlon/2.6/engine/full68k/qrx_ggml_door.c` | die Host-Tür der Engine: ggmls Matrixprodukte nativ auf dem Host (Dienst 14) |

Vorhandene Ports wurden wiederverwendet statt neu geschrieben: der Compiler mit FPU (`tools/armithlon/ec64-llvm`),
AROS 64 (`tools/armithlon/aros-qrx`), `libqrxaroscompat` (`tools/armithlon/rust/compat`), libc++ mit Lokalisierung
(`build-runtimes-loc.sh`), die Host-Steuerung und der Download-Ablauf des QRX App Store (Dienst 11, Katalog mit
festen SHA-256), der Zeichenstil des App Store und die Pfade und Konventionen des GIMP- und VLC-Ports.

## Bauen

Voraussetzungen wie beim GIMP-Port ([docs/armithlon/gimp-qrx64.md](../../docs/armithlon/gimp-qrx64.md)):

- der m68k64-clang mit Hardware-FPU (`tools/armithlon/ec64-llvm/build.sh`), `QRX_LLVM` (Vorgabe `/opt/qrx-os-one/ec64llvm-fpu/build`)
- AROS 64 aus `tools/armithlon/aros-qrx/build-linux.sh` mit `QRX_BUILD_PTHREAD=1`, `QRX_AROS64`
- libc++ mit Lokalisierung (`std::regex` des Tokenizers), `QRX_CXXRT` (Vorgabe `/opt/qrx-os-one/cxxrt-loc`)
- `libqrxaroscompat` (`tools/armithlon/rust/compat/build-compat.sh`)
- auf dem Bauhost: cmake, ninja, Python 3

```sh
tools/llama/fetch.sh          # Archiv aus upstream/llama.cpp prüfen, auspacken, Patch anwenden
tools/llama/build.sh          # ggml, libllama, aura-llm und Aura nach $LLAMA_OUT (SYS:Aura)
```

`build.sh configure|libs|progs` macht einzelne Schritte. Zum Ändern von llama.cpp: im entpackten Baum
(`$LLAMA_WORK/src/llama.cpp-b12843`) ändern, `tools/llama/make-patches.sh` schreibt den Patch neu.

Im System liegt alles in `SYS:Aura`:

| Datei | |
| --- | --- |
| `SYS:Aura/Aura` | das Fenster (`Aura SETTINGS` öffnet gleich die Einstellungen) |
| `SYS:Aura/aura-llm` | dieselbe Engine in der Shell: `aura-llm -m MODELL -p FRAGE …` |
| `SYS:Aura/models.tsv` | der Modellkatalog (Anzeige ohne Host) |
| `SYS:Aura/Models/` | die Modelle (`.gguf`); eigene Dateien werden auch angeboten |
| `SYS:Aura/Aura.prefs` | die Einstellungen |

## Die Änderungen an llama.cpp

1. **Big Endian.** Der 68100EC64 ist Big Endian, GGUF-Dateien von Hugging Face sind Little Endian, und llama.cpp
   lehnte sie bisher ab („mismatch between the host and model endianness“). `gguf.cpp` erkennt jetzt eine Datei der
   anderen Byte-Reihenfolge an ihrer Version, liest alle Werte des Kopfes getauscht und meldet das
   (`gguf_get_byteswapped`); der Lader von libllama tauscht die Tensordaten beim Lesen
   (`gguf_bswap_tensor_data`, die Felder je Blocktyp wie in gguf-pys `gguf_convert_endian.py`: fp16-Skalen,
   Q5s 32-Bit-Hochbits, nicht die gepackten Quants). Normale Modelle laufen damit unverändert, ohne Umwandeln
   vorher. Geprüft auf dem x86-Host: ein mit `gguf_convert_endian.py` nach Big Endian gewandeltes Modell
   (Q8_0 und Q4_0) gibt Byte für Byte dieselbe Ausgabe wie das Original.
2. **Host-Tür** (`ggml-cpu.c`, nur `__AROS__ && __m68k64__`): Matrix·Vektor-Produkte gehen über Dienst 14 der
   Platine an den Host (siehe unten); ohne Tür rechnet der Gast selbst wie bisher.
3. **AROS:** Speichergröße über `AvailMem` (statt `sysconf(_SC_PHYS_PAGES)`), 1 MB Stack für ggmls Threads
   (AROS legt Thread-Stacks fest und klein an), drei Quantisierungsfunktionen mit Stack-Rahmen über 32 KB holen
   ihren Zwischenspeicher vom Heap (das m68k64-Backend übersetzt solche Rahmen falsch, siehe `tools/vlc/README.md`).
4. Eigene Header in `qrx/include`: `INFINITY` und `NAN` sind in AROS' `math.h` vom Typ `double` (C verlangt
   `float`), `dlfcn.h` fehlt.

## Leistung

- **FPU:** `-mhard-float -fno-math-errno`: `float` in der FPU des 68100EC64, `sqrtf` als ein Befehl.
  `-O3`, ohne Frame-Pointer, ohne Stack-Protector, `-ffp-contract=off` (es gibt kein FMA).
- **Alle Kerne:** ein fester ggml-Thread-Pool pro Sitzung (`ggml_threadpool_new`), so viele Threads wie die
  Maschine Programmen gibt (`qrx_usable_cores`: Board-Register `$31C`, nur wenn AROS Tasks verteilt, `$3C0`).
  Ein Pool statt neuer Threads pro Token, weil AROS für jeden Thread einen Task anlegt. Zwischen den Schritten
  warten die Threads kurz aktiv (`poll`, Einstellung „Thread-Pool: aktives Warten“).
- **Host-Tür (Dienst 14):** der größte Gewinn. Der EC64 ist ein Emulator; ein 0,5B-Modell braucht pro Token
  Milliarden emulierter Befehle. ggml gibt deshalb jede Spalte eines Matrixprodukts — die Skalarprodukte einer
  Zeilenfolge der Gewichte mit einer quantisierten Aktivierungszeile — an die Engine, die sie nativ auf dem Host
  rechnet, auf dem Host-Thread des aufrufenden EC64-Kerns (die Kerne bleiben parallel). Die Daten bleiben im
  Gast-RAM in Gast-Byte-Reihenfolge; die Host-Kernels lesen fp16-Skalen und Floats getauscht. Typen: Q4_0, Q4_1,
  Q5_0, Q5_1, Q8_0 (mit Q8_0/Q8_1), F16 und F32 (mit F32). Andere Typen (K-Quants, IQ) rechnet der Gast.
  `tests/run-door-test.sh` prüft alle Kernels gegen ggml (relative Abweichung unter 1e-4, die Summierreihenfolge).
  `GGML_QRX_DOOR=0` im Gast oder `QRX_GGML_DOOR_OFF=1` auf dem Host schalten die Tür ab.
- **Q4_0 und Q8_0:** die Formate des Katalogs, die einfachsten Kernels im Gast und an der Tür.
- **Gespräch im KV-Cache:** Aura liest bei jeder Frage nur den neuen Teil des Chat-Templates; der System-Prompt
  ist kurz gehalten, weil das Lesen eines Prompts auf dem Emulator teuer ist.

(Messungen siehe unten.)

## Aura

**Chat:** Sprechblasen, die Antwort erscheint Wort für Wort; „Stopp“ bricht ab, „Neuer Chat“ vergisst das
Gespräch. Aura stellt sich als Aura vor (Name und System-Prompt in den Einstellungen) und antwortet in der Sprache
der Frage oder fest auf Deutsch/Englisch. Denkabschnitte (`<think>…</think>`, Qwen3) werden ausgeblendet.

**AI Assistant Settings** (Knopf „Einstellungen“):

| Seite | |
| --- | --- |
| Modell | installierte Modelle und eigene `.gguf`-Dateien in `SYS:Aura/Models`, mit RAM-Bedarf; „Verwenden“ lädt; neu laden, entladen |
| Modelle laden | der Katalog kleiner Chat-Modelle mit Größe, RAM-Bedarf, Lizenz und Beschreibung; Laden, Fortschritt, Löschen; freier Platz |
| Antworten | Temperatur, längste Antwort, Top-K, Top-P, Min-P, Wiederholungsstrafe und -fenster, Seed |
| Leistung | Threads (Auto = alle Kerne), Kontext, Batch, KV-Cache f16/f32, aktives Warten, Flash Attention |
| Persönlichkeit | Name, Sprache, Modell beim Start laden, System-Prompt |

**Modelle herunterladen** läuft wie der App Store über die Host-Steuerung (Dienst 11, `/qrx/netctl aura-…` →
`/qrx/aura/models`, auf dem Raspberry-Pi-Image): Der Host hält den Katalog (`models.tsv`, jede Datei mit festem
SHA-256), lädt über HTTPS, behält nur eine Datei mit dem richtigen Hash und legt sie in den Modellordner des
Systems (`/data/qrx64/Aura/Models` = `SYS:Aura/Models`). **Vor dem Download** wird geprüft, ob genug Platz
da ist — im Gast (`Info()` des Laufwerks) und auf dem Host (`df`), jeweils für die Datei und 64 MB Reserve; sonst
meldet Aura „Nicht genug Speicherplatz: gebraucht …, frei …“ und lädt nichts. Außerdem warnt Aura, wenn ein Modell
mehr RAM braucht, als das System hat („Trotzdem laden“). Der Gast nennt nur die ID aus dem Katalog, nie eine
Adresse oder einen Pfad. Ohne den Host (QRX OS One 64 auf dem Mac) zeigt Aura den Katalog und bittet, `.gguf`-
Dateien selbst nach `SYS:Aura/Models` zu kopieren.

Python: Der Wunsch war, den Download über Python 3.5 zu machen. Python 3.5 gibt es in diesem Repository nur im
Blender-Port für das **32-Bit**-QRX OS One (`tools/blender`); auf QRX OS One 64 gibt es kein Python
(`docs/armithlon/gimp-qrx64.md`, „Ohne“). Der Download ist deshalb in C (Gast) und BusyBox-sh (Host) gebaut, nach
dem Vorbild des App Store. Für QRX OS One 64 wäre Python ein eigener Port.

**Der Katalog** (`aura/models.tsv`, Größen und Hashes von der Hugging-Face-API, 29.11.2026):

| Modell | Datei | Größe | Lizenz | |
| --- | --- | --- | --- | --- |
| SmolLM2 135M Instruct | Q8_0 | 138 MB | Apache-2.0 | winzig, Englisch |
| SmolLM2 360M Instruct | Q4_0 | 219 MB | Apache-2.0 | klein, Englisch |
| Gemma 3 270M IT | Q8_0 | 278 MB | Gemma Terms of Use | mehrsprachig |
| Qwen2.5 0.5B Instruct | Q4_0 | 409 MB | Apache-2.0 | **empfohlen**: Deutsch und Englisch |
| Qwen3 0.6B | Q4_0 | 364 MB | Apache-2.0 | denkt vor der Antwort |
| Qwen2.5 0.5B Instruct | Q8_0 | 644 MB | Apache-2.0 | genauer, mehr RAM |
| TinyLlama 1.1B Chat | Q4_0 | 608 MB | Apache-2.0 | Englisch |
| Llama 3.2 1B Instruct | Q4_0 | 737 MB | Llama 3.2 Community License | mehrsprachig, 1,5 GB RAM |

## Tests

```sh
tools/llama/tests/run-door-test.sh                                 # Host-Tür gegen ggml (auf dem Host)
tools/llama/tests/run-guest.sh MODELL.gguf 1800 "SYS:Aura/aura-llm -m SYS:Aura/Models/MODELL.gguf -n 16 --temp 0 -p Hallo"
QRX_GUI=1 OUT=/tmp/aura tools/llama/tests/run-guest.sh MODELL.gguf 1800 "SYS:Aura/Aura ASK Hallo QUIT"   # Fenster, /tmp/aura.ppm
```

## Lizenzen

llama.cpp und ggml: MIT. Aura und die Änderungen: GPL-2.0-or-later wie der übrige eigene Code von QRX OS One
(die Patches an llama.cpp zusätzlich unter MIT, damit sie upstream gehen können). Die Modelle haben ihre eigenen
Lizenzen (Spalte im Katalog); Aura lädt sie erst auf Wunsch des Nutzers, und sie werden nicht mit dem System verteilt.
