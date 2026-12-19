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
| `tools/llama/aura/` | das Aura-Panel (`Aura.c`), Einstellungen und Modellverwaltung (`aura_prefs.c`), der Modellkatalog (`models.tsv`), das Logo (`art/`, daraus `aura_logo.h` und `aura_badge.h` für den Desktop) |
| `tools/llama/host/aura-models` | die Host-Seite der Modell-Downloads (Dienst 11, `/qrx/netctl aura-…`) |
| `tools/llama/cross/` | Compiler-Wrapper und CMake-Toolchain für m68k64 |
| `tools/llama/tests/` | Tests im EC64-Gast (`run-guest.sh`) und der Test der Host-Tür (`run-door-test.sh`) |
| `upstream/armithlon/2.6/engine/full68k/qrx_ggml_door.c` | die Host-Tür der Engine: ggmls Matrixprodukte nativ auf dem Host (Dienst 14) |

Vorhandene Ports wurden wiederverwendet statt neu geschrieben: der Compiler mit FPU (`tools/armithlon/ec64-llvm`),
AROS 64 (`tools/armithlon/aros-qrx`), `libqrxaroscompat` (`tools/armithlon/rust/compat`), libc++ mit Lokalisierung
(`build-runtimes-loc.sh`), die Host-Steuerung und der Download-Ablauf des QRX App Store (Dienst 11, Katalog mit
festen SHA-256), der Zeichenstil des App Store und die Pfade und Konventionen des GIMP- und VLC-Ports.

## Bauen

Am einfachsten mit den fertigen Compilern aus dem Zweig `prebuilt-toolchains` (ab 5684e57: LLVM mit Hardware-FPU
und den Korrekturen für Divisionen und Tail-Calls, AROS 64 mit den SMP-, pthread- und Speicherkorrekturen), so
gebaut und getestet am 18.12.2026:

```sh
P=/opt/qrx-os-one/pt                                   # ein Verzeichnis nach Wahl
../qrx-prebuilt/unpack.sh $P                           # oder nur LLVM und AROS 64 auspacken
mkdir -p /opt/qrx-build/work/tc && ln -sfn $P/ec64-llvm-22.1.2/bin /opt/qrx-build/work/tc/bin   # dort sucht collect-aros ld.lld
export PATH=$P/linux-x86_64/tools:$PATH
tools/armithlon/rust/compat/build-compat.sh $P/ec64-llvm-22.1.2 $P/native-m68k64/AROS/Development
# libc++ mit Lokalisierung (std::regex des Tokenizers); die vorgebaute ist ohne:
tools/armithlon/ec64-llvm/build-runtimes-loc.sh $P/ec64-llvm-22.1.2 <llvm-project-22.1.2.src mit den Patches> \
    $P/native-m68k64/AROS/Development <arbeitsverzeichnis> $P/cxxrt-loc
export QRX_LLVM=$P/ec64-llvm-22.1.2 QRX_CXXRT=$P/cxxrt-loc QRX_AROS64=$P/native-m68k64
tools/llama/fetch.sh          # Archiv aus upstream/llama.cpp prüfen, auspacken, Patch anwenden
tools/llama/build.sh          # ggml, libllama, aura-llm und Aura nach $LLAMA_OUT (SYS:Aura)
```

Ohne den Zweig: den FPU-Compiler mit `tools/armithlon/ec64-llvm/build.sh` und AROS 64 mit
`tools/armithlon/aros-qrx/build-linux.sh` (`QRX_BUILD_PTHREAD=1`) selbst bauen. Auf dem Bauhost: cmake, ninja,
Python 3. Aura muss gegen das `libpthread.a` mit dem Fix für statische Mutexe gelinkt sein (siehe „Bekannte
Probleme“).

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
   (AROS legt Thread-Stacks fest und klein an), der Zufalls-Seed aus `arc4random_buf` (libc++ hat hier kein
   `std::random_device`).
4. Eigene Header in `qrx/include`: `INFINITY` und `NAN` sind in AROS' `math.h` vom Typ `double` (C verlangt
   `float`), `dlfcn.h` fehlt, und `unistd.h` nimmt `_POSIX_MAPPED_FILES`/`_POSIX_MEMLOCK_RANGE` zurück, die AROS
   als −1 („nicht unterstützt“) definiert, llama.cpp aber nur auf „definiert“ prüft.
5. **Mathe auf der FPU** (`qrx/compat/qrxmath.c`): AROS 64s `m.library` ist für Soft-Float gebaut. `expf`,
   `expm1f`, `logf`, `log2f`, `exp2f`, `sinf`, `cosf`, `tanhf`, `roundf`, `fmaxf`, `fminf` rechnen jetzt in
   `double` auf der FPU, innerhalb 1 ULP der Host-libm (`tests/mathtest.c`).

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
  Ab Version 2 nimmt die Tür für quantisierte Gewichte die Aktivierungszeile als F32 und quantisiert sie selbst,
  bitgleich zu ggmls `quantize_row_q8_0_ref`/`q8_1_ref` (gleiche Float-Operationen, ggmls fp16-Rundung).
  `tests/run-door-test.sh` prüft alle Kernels und beide Wege gegen ggml (48 Fälle, relative Abweichung unter
  1e-4 der Summandengröße: der Host-ggml summiert in anderer Reihenfolge).
  `Set GGML_QRX_DOOR 0` im Gast oder `QRX_GGML_DOOR_OFF=1` auf dem Host schalten die Tür ab,
  `Set GGML_QRX_DOOR_VERSION 1` lässt den Gast wieder selbst quantisieren.
- **Q4_0 und Q8_0:** die Formate des Katalogs, die einfachsten Kernels im Gast und an der Tür.
- **Gespräch im KV-Cache:** Aura liest bei jeder Frage nur den neuen Teil des Chat-Templates; der System-Prompt
  ist kurz gehalten, weil das Lesen eines Prompts auf dem Emulator teuer ist.

### Messungen

Auf der x86-64-Referenzmaschine dieser Umgebung (`qrx_ec64_run`, 2 EC64-Kerne, 2048 MB, Xeon mit 4 Kernen).
**Korrektur:** Frühere Fassungen dieser Seite nannten die Messungen „Interpreter ohne JIT“; das stimmte nicht. Die
Engine übersetzt auch auf x86-64 mit dem Long-Mode-JIT (sein AArch64-Code wird nach x86-64 übertragen). Ohne JIT
(`QRX_EC64_JIT=0`) schafft SmolLM2 135M nur 1,6 Token/s statt 9,9.

Der Weg dorthin (SmolLM2 135M Q8_0, `--temp 0`, 64 Tokens; bis zur vorletzten Zeile mit dem JIT vom November):

| Schritt | Prompt | Antwort |
| --- | --- | --- |
| nur Gast, Soft-Float-`m.library` (`GGML_QRX_DOOR=0`) | 0,46 Token/s | 0,34 Token/s |
| + Host-Tür (Matrixprodukte nativ) | 2,7 Token/s | 1,4 Token/s |
| + eigene FPU-`expf`/`sinf`/`cosf`/`logf` | 5,1 Token/s | 3,6 Token/s |
| + FPU-`roundf` (Quantisieren der Aktivierungen) | 15,5 Token/s | 6,9 Token/s |
| + Host quantisiert die Aktivierungen (Tür Version 2) | 15,5 Token/s | 7,5 Token/s |
| neuer JIT (01.12.2026), Toolchain `prebuilt-toolchains` 5684e57 (18.12.2026) | 19,3 Token/s | **9,9 Token/s** |

Stand 18.12.2026 (neue Toolchain mit den LLVM-Korrekturen für Divisionen und Tail-Calls, AROS 64 mit den SMP-,
pthread- und Speicherkorrekturen, neuer JIT), deutscher Prompt mit Wissen, `--temp 0.3`, je zwei Fragen:

| Modell | Prompt | Antwort vorher | Antwort |
| --- | --- | --- | --- |
| SmolLM2 135M Q8_0 | 19 Token/s | 7,5 Token/s | **9,9 Token/s** |
| Qwen2.5 0.5B Q4_0 | 6,3–7,2 Token/s | 3,2 Token/s | **4,0–4,3 Token/s** |
| Gemma 3 1B Q4_0 | 4,0 Token/s | 2,0 Token/s | **2,5–2,75 Token/s** |

Der größte Gewinn für Gemma und Qwen kam zuletzt nicht vom JIT, sondern vom Sampling: Die Wiederholungsstrafe sah
bei jedem Token alle Einträge des Vokabulars in ihrer Tabelle nach, bei Gemma 262 144, und brauchte damit über die
Hälfte der Zeit (Profil). Sie senkt aber nur die Werte von höchstens `repeat_last_n` verschiedenen Tokens; die
besten K danach liegen immer unter den besten K + `repeat_last_n` davor. Aura schneidet deshalb erst auf diese
Menge, straft dann und schneidet auf K (`make_sampler`). Das Ergebnis ist bitgleich (auf dem Host mit Gemma
geprüft, gierig und mit `--temp 0.7`), Gemma antwortet damit fast dreimal so schnell (0,95 → 2,75 Token/s).

Das Lesen des Prompts kostet bei den größeren Modellen am meisten Wartezeit: Gemma liest etwa 4 Token/s, eine
erste Frage mit System-Prompt und Wissen (gut 200 Tokens) braucht also knapp eine Minute, jede weitere Frage nur
ihren eigenen Teil.

Die Ausgabe ist mit und ohne Tür und mit beiden Tür-Versionen dieselbe; gegen natives llama.cpp auf dem Host
stimmt sie über die ersten ~45 Tokens wortgleich überein (danach kleine Abweichungen durch die SIMD-Summierung des
Hosts). Mehr EC64-Kerne als freie Host-Kerne machen es langsamer (Qwen2.5 mit 4 EC64-Kernen auf 4 Host-Kernen:
0,5 Token/s): höchstens Host-Kerne − 1 (auf dem Pi `cores64=2`, die Vorgabe). Auf ARMithlon (Mac M1,
Raspberry Pi 4) ist noch nicht gemessen.

Profile: `qrx_ec64_run --profile`, `tools/armithlon/ec64prof.py`; `run-guest.sh` mit `PROFILE=datei` und
`Set QRX_PROFILE_ANCHOR 1` vor `aura-llm`.

## Aura

**Der kleine Assistent unten rechts:** Im QRXDesktop ist Aura der runde Knopf in der Ecke über der Taskleiste;
er zeigt das AURA-Logo (die Katze aus `aura/art/aura-logo.png`, als 48-px-Abzeichen, `aura_badge.h`; auf
Bildschirmen mit 8 Bit oder weniger der rote Knopf wie bisher). Ein Klick öffnet Aura als rahmenloses Panel
direkt darüber (420 × 540, kleiner auf kleinen Bildschirmen), am Kopf verschiebbar, mit Knöpfen für neuen Chat,
Einstellungen und Schließen. Ein weiterer Klick holt das laufende Aura nach vorn oder schickt es zurück: Der
Desktop fragt dafür den öffentlichen Port `AURA` (ein zweiter Start von Aura ebenso), statt das Programm neu zu
laden; das Modell bleibt geladen. Für die Einstellungen wächst das Panel nach links oben. Avatar und
Begrüßung zeigen das Logo (`aura/aura_logo.h`, erzeugt mit `aura/art/make-logo-headers.py`).

| ![Desktop mit Aura unten rechts](../../docs/armithlon/screenshots/aura-desktop-corner.png) | ![Aura-Panel mit Antwort](../../docs/armithlon/screenshots/aura-panel-chat.png) | ![AI Assistant Settings](../../docs/armithlon/screenshots/aura-settings.png) |
| --- | --- | --- |
| QRXDesktop: Aura unten rechts | das Panel mit Gemma 3 1B | die AI Assistant Settings |

(QRX OS One 64 im EC64-Gast, 800 × 600, 29.11.2026, `tests/run-guest.sh` mit `--capture`.)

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
Blender-Port für das **32-Bit**-QRX OS One (`tools/blender`). Auf QRX OS One 64 läuft seit dem PawCAD-Port
Python 3.13 (`tools/freecad`), aber als Teil des PawCAD-Pakets aus dem App Store, nicht als Systemteil, auf das
Aura sich verlassen könnte. Und Hugging Face liefert nur über HTTPS, das der Gast selbst nicht spricht. Der
Download läuft deshalb wie beim App Store auf dem Host (BusyBox-sh, `wget`, `sha256sum`), gesteuert aus Aura (C).
llama.cpp ist vom `SSIZE_MAX`-Fehler des AROS-64-SDK, den der PawCAD-Port gefunden hat, nicht betroffen (es
benutzt `SSIZE_MAX` nicht).

**Deutsch:** Kleine Modelle schreiben deutlich besseres Deutsch, wenn sie auf Deutsch angewiesen werden. Mit der
Sprache „Deutsch“ (die Vorgabe) bekommt das Modell deshalb einen deutschen System-Prompt (`aura_default_system`,
solange der Prompt nicht selbst geändert ist; `aura-llm --de`), und die Vorgabe-Temperatur ist 0,4. Verglichen
auf dem Host mit denselben drei Fragen und dem deutschen Prompt: Qwen2.5 0.5B macht Grammatikfehler
(„ein KI-Assistentin“, „kompatiert“), Qwen2.5 1.5B und Llama 3.2 1B erfinden mehr Fakten und schreiben holprig,
**Gemma 3 1B** schreibt korrektes, natürliches Deutsch und ist mit 688 MB kleiner als die beiden. Im Gast mit
Gemma 3 1B: „Ein Prozessor (CPU) ist das ‚Gehirn‘ deines Computers. Er führt Anweisungen aus, die dein System
steuern …“, heute 2,5–2,75 Tokens/s Antwort und 4 Tokens/s Prompt (2 Kerne; alle Gewichte Q4_0/Q4_1/Q8_0
über die Host-Tür). Emojis, die Gemma gern anhängt, kann die Schrift nicht zeigen; Aura lässt sie weg.

**Wissen über Amiga, AROS und QRX OS One** (`aura/knowledge.tsv`, `SYS:Aura/knowledge.tsv`): 42 kurze Einträge auf
Deutsch und Englisch, von Amiga-Modellen, Spezialchips, Chip- und Fast-RAM, AmigaOS, Exec, Shell-Befehlen,
Pfaden, Assigns und Startup-Sequence über AROS, Wanderer, Deadwood, AmigaOS 4 und MorphOS bis zu QRX OS One:
QRX OS One 64 und 68100EC64, ARMithlon, QRXDesktop, Looks, Apps, QRX Drive, App Store, Windows- und
Mac-Programme, IPFS, HOST:, Einstellungen und Aura selbst. Die Einträge von QRXAIs Wissensbasis (`qrxai.kb`)
sind übernommen und mit Umlauten neu geschrieben. Ein Modell neu zu trainieren ist auf diesem System nicht
möglich; stattdessen sucht die Engine zu jeder Frage die passenden Einträge (Schlüsselwörter an Wortgrenzen, mit
ä→ae gefaltet, deutsche Wortformen über Wortanfänge, allgemeine Einträge mit `~` zählen halb) und gibt die bis
zu zwei besten als „Nutze diese Fakten für deine Antwort:“ vor der Frage mit. Das Fenster zeigt nur die Frage;
`aura-llm -k datei` nennt die benutzten Einträge. Abschaltbar unter Persönlichkeit („Wissen über Amiga, AROS und
QRX“); die Datei ist eine Textdatei und lässt sich erweitern. Kosten: etwa 60 bis 90 Prompt-Tokens je Frage
(im Gast rund 20 Sekunden). Mit Gemma 3 1B getestet: App Store, Shell-Befehle, QRX OS One 64, Windows-
Programme und AROS werden jetzt richtig beantwortet; ein 1B-Modell vertauscht aber noch Details (etwa welcher
Spezialchip den Ton liefert).

**Speicher:** Aura lädt kein Modell, das nicht in den freien Arbeitsspeicher passt (Schätzung: Datei, KV-Cache
für den eingestellten Kontext, 96 MB Arbeitspuffer). Die Engine prüft das nach dem Freigeben eines vorher
geladenen Modells, für das Fenster wie für `aura-llm`; das Fenster zeigt den Grund und rät zu einem kleineren
Modell oder Kontext. Modelle, die den Speicher des ganzen Systems übersteigen, werden gar nicht erst
heruntergeladen (den früheren Knopf „Trotzdem laden“ gibt es nicht mehr). Getestet mit 512 MB und Gemma 3 1B
(braucht etwa 914 MB): Ablehnung mit Meldung, die Maschine läuft weiter.

**Markdown:** Kleine Modelle formatieren gern mit `**fett**` und `*`-Aufzählungen; das Fenster zeigt Text ohne
Auszeichnungen, also nimmt es die Sternchen heraus und macht Aufzählungen zu „- “.

**Der Katalog** (`aura/models.tsv`, Größen und Hashes von der Hugging-Face-API, 29.11.2026):

| Modell | Datei | Größe | Lizenz | |
| --- | --- | --- | --- | --- |
| SmolLM2 135M Instruct | Q8_0 | 138 MB | Apache-2.0 | winzig, Englisch |
| SmolLM2 360M Instruct | Q4_0 | 219 MB | Apache-2.0 | klein, Englisch |
| Gemma 3 270M IT | Q8_0 | 278 MB | Gemma Terms of Use | mehrsprachig |
| Gemma 3 1B IT | Q4_0 | 688 MB | Gemma Terms of Use | **empfohlen für Deutsch**, etwa 1 GB RAM |
| Qwen2.5 0.5B Instruct | Q4_0 | 409 MB | Apache-2.0 | für wenig Speicher; einfaches Deutsch |
| Qwen3 0.6B | Q4_0 | 364 MB | Apache-2.0 | denkt vor der Antwort |
| Qwen2.5 0.5B Instruct | Q8_0 | 644 MB | Apache-2.0 | genauer, mehr RAM |
| TinyLlama 1.1B Chat | Q4_0 | 608 MB | Apache-2.0 | Englisch |
| Llama 3.2 1B Instruct | Q4_0 | 737 MB | Llama 3.2 Community License | mehrsprachig, 1,5 GB RAM |

## Tests

```sh
tools/llama/tests/run-door-test.sh                                 # Host-Tür gegen ggml (auf dem Host)
cc -O2 -DQRXM_PREFIX tools/llama/tests/mathtest.c tools/llama/qrx/compat/qrxmath.c -lm && ./a.out   # FPU-Mathe
tools/llama/tests/run-guest.sh MODELL.gguf 1800 "SYS:Aura/aura-llm -m SYS:Aura/Models/MODELL.gguf -n 16 --temp 0 -p Hallo"
QRX_GUI=1 OUT=/tmp/aura tools/llama/tests/run-guest.sh MODELL.gguf 150 "SYS:Aura/Aura ASK Hallo"   # Fenster, /tmp/aura.ppm
AURA_HOST=1 QRX_AURA_MIRROR=http://127.0.0.1:8765 QRX_GUI=1 OUT=/tmp/dl tools/llama/tests/run-guest.sh "" 60 \
  "SYS:Aura/Aura SETTINGS TAB 1 GET qwen2.5-0.5b-q4"    # Download über Dienst 11 (netctl, aura-models) im Gast
```

Mit dem Desktop: `EXTRA_C=<Ordner mit QRXDesktop> QRX_GUI=1 … run-guest.sh … "Run >NIL: C:QRXDesktop\nWait 25\nRun >NIL: SYS:Aura/Aura ASK Hallo"`
zeigt den Eckknopf mit dem Logo und das Panel darüber mit der Antwort.

Geprüft (29.11.2026, zwei EC64-Kerne): `aura-llm` mit SmolLM2 135M Q8_0 und Q4_0 und Qwen2.5 0.5B Q4_0 (deutsch);
das Fenster mit Frage und gestreamter Antwort; alle Einstellungsseiten; der Download über Dienst 11 mit
Prüfsumme, die Platzprüfung (Host lehnt ab, Aura zeigt „Nicht genug Speicherplatz“), das automatische Laden des
ersten Modells; `bigframe` (40-KB-Rahmen). Nicht im Gast geprüft: Eingaben über Tastatur und Maus (die Tests haben
keine), der echte HTTPS-Download vom Pi (hier ein lokaler Spiegel; die Hashes sind gegen Hugging Face geprüft).

```sh
```

## Bekannte Probleme

- **Seltener Absturz beim Laden im Fenster:** Einmal in fünf Läufen von „Herunterladen und gleich laden“ starb der
  Engine-Thread mit „Privilege violation“ in `exec.library/ReleaseSemaphore` (Kernel, zwei Kerne). Wiederholt
  (mehrmals) trat es nicht wieder auf; die Kommandozeile lief in allen Messungen durch. Die wahrscheinliche Ursache
  ist inzwischen im AROS-64-Kernel behoben (Commit 87ebaa4, „SMP: per-core data in one instruction“ in
  `tools/armithlon/aros-qrx/README.md`): Eine Task, die zwischen dem Lesen von A8 und dem Zugriff auf einen anderen
  Kern wechselte, las dessen Supervisor-Tiefe, und `Obtain/ReleaseSemaphore` hielten sich für im Supervisor-Modus.
  Nachgeprüft am 30.11.2026 mit einem neu gebauten AROS 64 (Patch-Stand mit dem Fix) gegen das alte, jeweils paarweise
  gleichzeitig: Aura starten, Qwen2.5 0.5B über Dienst 11 laden, sofort laden, eine Frage beantworten. Neues AROS
  9 von 9 Läufen fehlerfrei, altes AROS 8 von 8. Der Absturz ließ sich also auch mit dem alten Kernel nicht wieder
  auslösen; dass der Fix ihn beseitigt, ist damit plausibel, aber nicht bewiesen. Aura läuft auf dem neuen Kernel
  ohne Rückschritt.
  Ein zweiter Kandidat kam am 01.12.2026 dazu: AROS 64s `libpthread` richtete statisch initialisierte Mutexe
  (jedes C++-`std::mutex`, also auch die zwischen Auras Fenster und Engine-Thread) beim ersten Gebrauch ohne
  Sperre ein; greifen zwei Kerne gleichzeitig zu, ist der Semaphor zerstört und `ReleaseSemaphore` schlägt Alarm
  (behoben in Commit 4f568b4, `tools/armithlon/aros-qrx/build-pthread.sh`). Aura muss deshalb gegen das neue
  `libpthread.a` gelinkt werden (`build.sh progs` genügt). So gebaut: 6 von 6 Läufen fehlerfrei.
- **m68k64-Backend:** Ein Array variabler Länge mit `aligned(8)` in `ggml_compute_forward_mul_mat_one_chunk` ließ
  das Programm abstürzen, auch wenn sein Zweig nie lief (der Gast startete in einer Schleife neu). Der Port
  benutzt dort `malloc`; vermutlich ein Fehler beim dynamischen Stack-Rahmen des Backends, nicht weiter
  eingegrenzt.
- **Stack-Rahmen über 32 KB** übersetzt der aktuelle Compiler richtig (`LEA64far`, `tests/bigframe.c` im Gast
  geprüft); die Regel `-Werror=frame-larger-than=32000` aus dem VLC-Port ist mit ihm nicht mehr nötig.
- `tools/armithlon/aros-qrx/build-linux.sh` (Stand 30.11.2026): Ein Parallel-Rennen beim ersten Einlesen kann den
  mmake-Cache beschädigen („readcachedir … No such file“); danach überspringt mmake viele Ziele still („Nothing known
  about target kernel-aros-quick“) und das Skript endet trotzdem mit Erfolg, aber ohne aros.library, graphics und
  Intuition. Abhilfe: `mmake.cache` im Bauverzeichnis löschen und das Skript erneut starten. `commodities.library` baute
  nicht (`invertkeymap.c` gab `GetSysTime()` das `struct timeval32`-Feld `ie_TimeStamp` statt einer `struct timeval`;
  auf AROS 64 haben beide dasselbe Layout, clang 22 lehnt den fremden Zeigertyp aber ab). Behoben im AROS-Patch
  (`aros-5b5fd4c-qrx-m68k64.patch`, Commit 6c8af51 einer anderen Session, zeitgleich): eine lokale `timeval`,
  feldweise kopiert. Danach baut `build-linux.sh`
  vollständig durch.
- `tools/armithlon/ec64-llvm/build-runtimes-loc.sh` scheiterte, weil `llvm-22.1.2-core.patch` inzwischen einen
  Teil des Locale-Patches enthält; das Skript wendet jetzt nur noch den Rest an.

## Lizenzen

llama.cpp und ggml: MIT. Aura und die Änderungen: GPL-2.0-or-later wie der übrige eigene Code von QRX OS One
(die Patches an llama.cpp zusätzlich unter MIT, damit sie upstream gehen können). Die Modelle haben ihre eigenen
Lizenzen (Spalte im Katalog); Aura lädt sie erst auf Wunsch des Nutzers, und sie werden nicht mit dem System verteilt.
