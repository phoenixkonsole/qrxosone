# qrx-win64: 64-Bit-Windows-Programme auf der QRX-Windows-HLE (Stand 2026-11-30)

Aktuelle Windows-Programme wie Spotify gibt es nur noch als x64. `qrx-win64` führt sie auf
derselben Windows-HLE aus wie `qrx-win32` (kernel32, user32, gdi32, msvcrt, DirectX, ... in
`x86-runtime-22.5.12/win32`). Wine und echte Windows-DLLs werden nicht verwendet.

```
qrx-win64 [-s SCRIPT] [-o OUTDIR] [-L LOGFILE] [-v] [-T] PROGRAMM.EXE [ARGUMENTE...]
```

## Aufbau (`x86-runtime-22.5.12/win64/qrx_win64.c`)

* **CPU:** Das Programm läuft auf dem x86-64-Kern `qrx64core` (derselbe wie für Linux-x64).
* **Ein Adressraum für beide Kerne:** Das 32-Bit-Seitenverzeichnis, über das die HLE liest
  und schreibt, zeigt in die x86-64-Seitentabelle. Jede Seite ist also dieselbe Seite.
  Programm, DLLs, Heap und HLE-Daten liegen unter 2 GB. Dort sind eine 32-Bit-Adresse der HLE
  und ein 64-Bit-Zeiger dieselbe Zahl.
* **Lader:** PE32+ mit Relocations (DIR64), Importen, Forwardern und eigenen DLLs des
  Programms (ohne Groß-/Kleinschreibung neben dem Programm), DllMain in Abhängigkeitsfolge.
  Ein Programm mit Basis über 2 GB (MinGW: 0x140000000) wird nach unten verschoben.
* **Aufrufe:** Jeder Import ist ein Stub `mov eax, n; int 2Eh; ret`. Der Hook nimmt die
  Microsoft-x64-Argumente (RCX, RDX, R8, R9, dann der Stack über dem 32-Byte-Home-Bereich) und
  ruft die HLE-Funktion damit als 32-Bit-Werte auf. `0xFFFFFFFF` kommt vorzeichenerweitert
  zurück (HANDLE -1, INVALID_FILE_ATTRIBUTES), alles andere nullerweitert.
* **Rückrufe:** Fensterprozeduren, Timer und Thread-Starts der HLE (`qw_call`) laufen über
  `w->call_hook` auf der x86-64-CPU, mit `CREATESTRUCT` im 64-Bit-Layout bei
  WM_NCCREATE/WM_CREATE.
* **Eigene x64-Versionen**, wo das 64-Bit-ABI eine Struktur oder Aufrufkonvention ändert:
  Threads (kooperativ, eigene 64-Bit-TEBs über GS), `WaitFor*`, `Sleep`, kritische Abschnitte
  (40-Byte-Layout), TLS (TEB+0x1480), `SYSTEM_INFO`, `VirtualQuery`, `STARTUPINFO`,
  `GetProcAddress`/`LoadLibrary`/`GetModuleHandle`, `WNDCLASS(EX)`, `MSG` (Get/Peek/Translate/
  Dispatch/IsDialogMessage/TranslateAccelerator), `PAINTSTRUCT`, `wsprintf`, msvcrt-Start
  (`__getmainargs`, `_initterm`, `_onexit`, `__iob_func`, Zeiger-Datenimporte als 8-Byte-Zellen)
  und die `printf`-Familie über 8-Byte-Argumentslots. `Get/SetWindowLongPtr` fällt auf die
  `Long`-Funktionen der HLE zurück.

## Getestet (`tests/run-host-tests.sh`)

| Programm (MinGW x86-64) | Ergebnis |
| --- | --- |
| Konsolenprogramm: zwei Threads, kritischer Abschnitt, `GetNativeSystemInfo`, `printf` mit `%f`/`%lld`, Argumente, Rückgabewert | Ausgabe und Exit-Code wie erwartet |
| QRXClock x64: Fensterklasse, Nachrichtenschleife, WM_PAINT/GDI, Menü, Timer, MessageBox | Snapshots wie die 32-Bit-Version (bis auf die angezeigte Uhrzeit) |
| x64-SEH (`tests/x64/seh.c`): `__try/__except` (AV, Division, `RaiseException`), `__finally`-Unwind, Cross-Frame, verschachtelt | wie unter Windows |
| `WaitOnAddress`/`WakeByAddress` (`tests/x64/woa.c`): Sofort-Rückgabe, Timeout (`ERROR_TIMEOUT`), threadübergreifendes Wecken | wie unter Windows |

## Was für Spotify noch fehlt

Spotify für Windows ist ein CEF-Programm (Chromium) und braucht weit mehr:

* **COM:** In 64 Bit haben die Vtables 8-Byte-Einträge, und `this` liegt in RCX. DirectWrite
  und einige WinRT-Klassen sind als eigene x64-COM-Objekte umgesetzt; D3D11/DXGI und die Shell fehlen noch.
* **Weitere Strukturen:** Die Umsetzung muss Funktion für Funktion erweitert werden
  (Dateisuche, Registry, Prozesse, Sockets, Shell, Dialoge, Nachrichten mit Zeigern im
  `lParam`).
* **Ausnahmen:** SEH für x64 (Unwind-Tabellen, `RtlUnwindEx`, `__C_specific_handler`) ist umgesetzt
  und per Test abgesichert (`tests/x64/seh.c`): `__try/__except` fängt Access Violations, Division
  durch 0 und `RaiseException`, `__try/__finally` läuft beim Unwind, Cross-Frame-Unwind über mehrere
  Rahmen und verschachtelte Blöcke stimmen mit Windows überein. Chromium und CEF nutzen das intensiv.
* **Threads, Netz, Grafik:** Echte Parallelität, Named Pipes für Mojo, Netz über Winsock/TLS
  und Grafik über D3D11 oder ANGLE/SwiftShader.

## Spotify (Stand 2026-12-02)

![Spotify auf qrx-win64: die Login-Seite](qrx-win64-spotify-login.png)

Spotify zeigt seine Login-Seite vollständig (Text, QR-Code, Schaltflächen, der Player dahinter) und
erreicht `accounts.spotify.com`. Bewährt hat sich: GPU über ANGLE/SwiftShader initialisieren, aber
rastern und zusammensetzen in Software:

```
QRX_W64_TIME_SCALE=0.1 qrx-win64 users/qrx/AppData/Roaming/Spotify/Spotify.exe --no-sandbox --single-process \
    --use-gl=angle --use-angle=swiftshader --enable-unsafe-swiftshader \
    --disable-gpu-rasterization --disable-gpu-compositing \
    --ipc-connection-timeout=3600 --force-device-scale-factor=1 \
    --disable-gpu-process-for-dx12-info-collection
```

* `--disable-gpu-process-for-dx12-info-collection`: Chromium sammelt unter Windows einige Minuten nach dem
  Start DX12-/Vulkan-Angaben in einem eigenen Info-Prozess, der sich danach selbst beendet
  (`TerminateProcess(self, 0)` aus `Chrome_InProcUtilityThread`). Mit `--single-process` ist das der
  ganze Browser: Spotify schloss sich unter QRX OS One 64 ein paar Minuten nach dem Fenster.

* `--disable-gpu-rasterization --disable-gpu-compositing`: Skia rastert auf der CPU, Viz setzt in Software
  zusammen und gibt über GDI aus. Mit GPU-Rasterung bzw. -Compositing auf SwiftShader fehlen Texte und
  manche Ebenen zeigen nur ihre erste Zeile, senkrecht wiederholt (offen, siehe unten). Die Software-Wege
  sind hier außerdem schneller: der Prozess ist fast im Leerlauf, sobald die Seite steht.
* `--disable-gpu` geht nicht: Chromium 156 braucht dann trotzdem einen GPU-Kanal, `EstablishGpuChannel`
  scheitert ohne GL (`GpuChannel: Failed to create SharedImageStub`) und wird endlos wiederholt.

Was für das erste Bild nötig war (2026-12-01/02):

* `GetHandleInformation`: Mojo fragt sie für Handles, die mit einer Nachricht kommen, und schloss ohne
  sie den Kanal zum Renderer-Compositor gleich nach dem Aufbau; der Renderer bekam danach keine
  BeginFrames mehr (`requestAnimationFrame` lief nie, Viz drosselte ihn als "unresponsive client").
* `dwmapi`: `DWMWA_CLOAKED` wird beantwortet (vorher S_OK ohne Wert), `DwmGetCompositionTimingInfo`
  meldet keine Komposition (60 Hz).
* RDTSC ist eine Uhr für alle Threads (Perfettos Tracing prüft, dass sie nie zurückgeht).
* DirectWrite: `IDWriteFactory3` und `CreateCustomFontCollection` (Skias Weg zu Webfonts).
* Netz: `GetAdaptersAddresses` mit einem Adapter, `CoCreateInstance(NetworkListManager)` meldet
  Internet (sonst "No internet connection detected (accounts:4)").

Offen: GPU-Rasterung/-Compositing auf SwiftShader (siehe oben); Proxy-Sperren einzelner Spotify-Hosts in
dieser Umgebung (`guc3-spclient`, `widget-content`); Webfonts von login.app.spotify.com scheitern noch an OTS
("Unable to instantiate font face"), die Seite nimmt dann die Ersatzschrift.

### QRX OS One 64 (AROS, QRXDesktop)

Unter QRX OS One 64 (`qrx-win64` für m68k64, im QRXDesktop) gilt dieselbe Befehlszeile, als `Run` aus
einem Skript mit `SetEnv QRX_W64_TIME_SCALE 0.1`. Was dafür nötig war:

* AROS-posixc erlaubte nur 128 offene Dateien je Programm; jedes `CreateFile` danach scheiterte
  (Preferences, leveldb-Sperren, SQLite-Journale) und Spotify gab nach 20 Minuten auf. Der AROS-64-Bau
  hebt das auf 4096 (`tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-posixc-fds.patch`, crt.library).
* Schriften: `QRX_W64_FONTS` (durch `;` getrennt, Vorgabe `FONTS:;SYS:Fonts/TrueType;SYS:FontsTTF`).
* Der Login-Knopf öffnet die Adresse mit `Run >NIL: <Befehl> "url"` (`QRX_WIN_OPEN_URL`).

Spotify für Linux läuft dort unter qrx-x64 mit eigenem X-Server, eigenem D-Bus und Pipes/Unix-Sockets im
Emulator (siehe `docs/QRX86_64_LINUX.md`).

### Stand 2026-12-01

![Spotify auf qrx-win64](qrx-win64-spotify.png)

Spotify für Windows x64 läuft auf qrx-win64 bis zu seinem Fenster: Chromium/CEF startet vollständig,
die Oberfläche wird über ANGLE und SwiftShader (Vulkan auf der CPU, von Spotify mitgeliefert) gerendert,
und Spotify zeigt sein Hauptfenster mit den eigenen Fenster-Schaltflächen. Chromiums Netzwerkdienst und
Spotifys eigener Kern (Boost.Asio auf Completion Ports) verbinden sich über Winsock der Brücke zu Spotifys
Servern (apresolve, clienttoken, spclient, open.spotifycdn.com): TCP über den Proxy-Tunnel, TLS mit
Chromiums normaler Zertifikatsprüfung gegen den `ROOT`-Speicher.

```
QRX_W64_TIME_SCALE=0.1 qrx-win64 users/qrx/AppData/Roaming/Spotify/Spotify.exe --no-sandbox --single-process \
    --use-gl=angle --use-angle=swiftshader --enable-unsafe-swiftshader --ipc-connection-timeout=3600 \
    --force-device-scale-factor=1
```

* `--single-process`: Renderer, GPU, Viz, Netzwerkdienst und Utility-Prozesse laufen als Threads im selben
  Prozess (rund 90 Threads); Kindprozesse über Prozessgrenzen gibt es noch nicht.
* `--use-angle=swiftshader`: ANGLE ist in libcef eingebaut; ohne D3D11 bleibt nur SwiftShader.
* `QRX_W64_TIME_SCALE`: Die Uhr des Programms (QPC, GetTickCount, alle Timeouts) läuft langsamer als die
  echte, damit Chromiums feste Zeitgrenzen auf der emulierten Maschine reichen. Die Wanduhr bleibt echt.
* `--ipc-connection-timeout`: Chromiums Frist für die Verbindung eines Kindthreads (Standard 15 s).
* `--force-device-scale-factor=1`: Skalierung fest (DPI-Funktionen melden 96 DPI).

Was dafür nötig war (Auswahl):

* **DirectWrite** (`win64/dwrite.inc`, FreeType, Build mit `-DQRX_FREETYPE -lfreetype`).
* **Warten wie unter Windows**: eine Sync-Implementierung (compat.c) mit W/Ex-Formen, Waitable Timern,
  Mutex-Besitzern und Handle-Referenzen; echtes Blockieren in `WaitFor*`, `MsgWaitForMultipleObjects(Ex)`,
  `WSAWaitForMultipleEvents`; blockierte Threads werden nur nach einem möglichen Signal erneut versucht;
  Nachrichten, Timer und WM_PAINT gehen an den Thread, dem das Fenster gehört.
* **Fibers** (`CreateFiber(Ex)`, `SwitchToFiber`, ...): SwiftShaders Scheduler (marl) läuft auf Fibers.
* **I/O Completion Ports**, **Named Pipes im Prozess** (`win64/pipes.inc`).
* **Sections** mit Zugriffsrechten pro Handle und eigenen Adressen je View; `VirtualAlloc2`.
* **Heap**: freigegebene Blöcke in Listen je Größenklasse (vorher kostete die Suche 94 % der Laufzeit);
  Blöcke ab 64 KB eines 64-Bit-Programms liegen über 4 GB.
* WinRT-Klassen (HttpClient, Uri, Bluetooth, Media-Transport-Controls), `SetEnvironmentVariableW` (ANGLE
  findet so SwiftShaders Vulkan-ICD), Bildschirm-DC mit Desktop-Fenster, DPI-Funktionen, SPI-Standardwerte.

**Netz** (`win64/net64.inc`): Winsock auf den Host-Sockets (nicht blockierend; ein blockierender Aufruf
blockiert nur seinen Thread), `WSAEventSelect`/`WSAEnumNetworkEvents`, `select`, Overlapped-`WSASend`/`WSARecv`
mit Event und Completion Port, `AcceptEx`/`ConnectEx`/`DisconnectEx` (auch über `WSAIoctl`), `getaddrinfo`,
`GetAddrInfoW/ExW`, `RegisterWaitForSingleObject`. Hinter einem HTTP-Proxy (`QRX_NET_PROXY`, sonst
`HTTPS_PROXY`; `QRX_NET_PROXY=0` schaltet ab) gibt es kein DNS: Namen bekommen Stellvertreter-Adressen aus
198.18.0.0/15, und ein TCP-`connect` öffnet `CONNECT name:port` beim Proxy. Der Zertifikatsspeicher `ROOT`
(`win64/certstore.inc`) enthält die Zertifikate, denen der Host vertraut (`QRX_WIN_ROOT_CERTS`, sonst
`SSL_CERT_FILE`, sonst `/etc/ssl/certs/ca-certificates.crt`). `QRX_W64_NETTRACE=1` protokolliert die Sockets.

Diagnose: `-v` (Fenster, Thread-Namen, Prozessende mit Stack, Heap-Stand), `QRX_W64_PROGRESS=1|2`
(Threads alle 30 s, mit 2 auch ihre Stacks), `QRX_W64_STACK_AT=api` und `QRX_W64_STACK_TID=tid` (mit `QRX_W64_STACK_SKIP=n` erst nach n Aufrufen, `QRX_W64_STACK_N=k` Stacks statt 5)
(Aufrufstacks einer API), `QRX_W64_BREAK=adresse`, `QRX_W64_PROF=1`, `QRX_W64_IOTRACE=1`,
`QRX_W64_WINRT_TRACE=Klasse`, `QRX_W64_EXIT_AFTER=s` (z. B. für gprof), `QRX_WIN_LOG_MAX` (MB).
Chromiums eigenes Log: `--log-severity=verbose`.

Nächste Schritte: Anmeldung und Wiedergabe über das Netz, Leistung (der x86-64-Kern ist ein Interpreter;

TODO (Leistung von qrx-win64, zurückgestellt):

* x86-64-Kern: ein JIT statt des Interpreters (V8 und SwiftShader brauchen ihn am meisten).
* Auf x86-64-Hosts: x86- und x86-64-Gastcode direkt auf der Host-CPU ausführen (eine x86-64-Door), statt
  ihn zu übersetzen; die HLE-Aufrufe bleiben Übergänge in die Brücke.
ein JIT würde SwiftShader und V8 am meisten helfen), echte Kindprozesse.

## Spotify: Login-Blocker (Stand 2026-12-15)

Spotify (Spotify.exe → Spotify.dll, CEF/libcef.dll) bootet unter qrx-win64 inzwischen weit:
`chrome_elf.dll` → `Spotify.dll` → CEF-Init → Hauptfenster (1024×740, `ShowWindow`) → öffnet
`Apps/login.spa` und legt die Browser-Caches/Preferences an. Nach ~8–27 s bricht der Browser-Prozess
dann ab.

**Absturzstelle:** `c0000005` in Spotify.dll bei RVA `0x109753` (Basis `0x402e0000`). Die Funktion ist

```
mov rax, [rip+0x276effd]   ; globaler Zeiger 0x182878750  (= NULL)
mov dword ptr [rax], 0x4711 ; Schreibzugriff auf NULL
ret
```

Das `0x4711` und der Aufrufer, der zuvor die Crashpad-Crash-Keys `main_frame_url` und
`renderer_crash_other_frame_urls` (RVA `0x1a66f00`) aufbaut, identifizieren die Funktion als Spotifys
**Renderer-Crash-Handler**: Der Browser-Prozess hat erkannt, dass der CEF-**Renderer** fehlgeschlagen ist,
protokolliert die Crash-Keys und erzwingt dann über den NULL-Schreibzugriff (Magic `0x4711`) einen
Crash-Dump. Der NULL-Deref ist also **Folge, nicht Ursache**.

**Ursache:** das CEF-Mehrprozess-Modell. Die Login-UI (`login.spa`) wird vom CEF-Renderer gerendert. Im
Log taucht kein `CreateProcess`/`--type=renderer` auf — Spotify läuft im **Single-Process-Modus**, der
Renderer ist also ein Thread im selben Prozess. Dieser In-Process-Renderer-Thread schlägt fehl (eine
Exception, die CEF als Renderer-Absturz wertet), was den Handler oben auslöst. Das verweist auf
**SEH/Unwind im Renderer-Thread** (siehe offener Punkt x64-SEH) bzw. eine noch fehlende Renderer-API.

**Section-Handle-Modell verifiziert korrekt:** Die `DuplicateHandle`-Verweigerung „denied (read-only)"
direkt vor dem Abbruch ist **kein** Fehler, sondern Chromiums gewollter Sicherheitstest
(`CheckPlatformHandlePermissionsCorrespondToMode`): Für eine read-only Shared-Memory-Region prüft
Chromium bewusst, dass sich aus dem read-only Handle **kein** schreibbares duplizieren lässt. Windows
begrenzt den `DuplicateHandle`-Zugriff auf das Quell-Handle; unser Modell (Schreibrecht pro Handle, nicht
pro Objekt) bildet das richtig ab. Ein Versuch, die Verweigerung über die Objekt-Schreibbarkeit zu
lockern, löst stattdessen Chromiums `IMMEDIATE_CRASH` (`INT3`/`UD2`) aus und ist daher falsch.

**Start→Login-Vergleich (Task #10):** Die Linux-Variante (qrx-x64) erreicht die Login-Seite
(`docs/qrx-x64-spotify-linux-login.png`). Die Windows-Variante erreicht `login.spa` + Hauptfenster, bricht
aber vor dem gerenderten Login ab. Ein belastbarer Zeitvergleich ist erst möglich, wenn der
CEF-Renderer (Single-Process-Thread, SEH/Unwind) trägt.

## x64-SEH: `__C_specific_handler` (Stand 2026-12-15)

Die SEH-Maschinerie (`.pdata`/UNWIND_INFO, `RtlVirtualUnwind`, `RtlUnwindEx`, Suche über die Rahmen,
`g_seh_ctx`/`W64_CALLRET`-Brücke zwischen Host-Dispatch und dem auslösenden Rahmen) war vorhanden, aber
der **Sprach-Handler `__C_specific_handler` war ein No-op-Stub** (`m_one`, liefert
`ExceptionContinueSearch`). Statisch gelinkte CRTs (wie bei Chromium) tragen ihre eigene Kopie, die als
Gastcode läuft; Programme, die den Handler aber aus `msvcrt`/`vcruntime*`/`ntdll` **importieren** (mingw,
viele MSVC-Programme), liefen auf den Stub und fingen damit **kein** `__try/__except` — jede geschützte
Exception lief unbehandelt durch.

Behoben durch eine echte Umsetzung `k___C_specific_handler` (`win64/qrx_win64.c`): sie liest die Scope-
Tabelle hinter dem UNWIND_INFO, wertet in der Suchphase den passenden `__except`-Filter aus
(`EXCEPTION_EXECUTE_HANDLER` → `RtlUnwindEx` zum Handler, `EXCEPTION_CONTINUE_EXECUTION` → Fortsetzen an
der Fault-Stelle) und ruft in der Unwind-Phase die `__finally`-Blöcke auf dem Weg. Registriert unter
`msvcrt` und `kernel32` (Letzteres deckt `ntdll`-Importe ab), plus `vcruntime*` → `msvcrt` in
`find_x64_api`.

Abgesichert durch `tests/x64/seh.c` (in `run-host-tests.sh`): Access Violation, Division durch 0 und
`RaiseException` werden gefangen, `__try/__finally` läuft beim Unwind, ein Cross-Frame-Unwind über drei
Rahmen ruft die `__finally`-Blöcke in der richtigen Reihenfolge, und ein verschachteltes
`__except (… CONTINUE_SEARCH)` reicht an den äußeren Block weiter — alles wie unter Windows.

## Spotify-Voll-Boot & Renderer-Crash (Stand 2026-12-15)

**Früher Abbruch war das Headless-Backend, kein Spotify-Crash.** Ohne Script liefert das Headless-
Backend (`win32/backend_headless.c`, `hl_wait`) sofort `-1` („Fenstersystem weg"); der Nachrichten-Pump
(`win32/user.c`) deutet das als „Programm schließen". Ein einfacher `-v`-Lauf endet deshalb nach wenigen
hundert Zeilen am ersten `MsgWaitForMultipleObjectsEx`, bevor überhaupt ein Top-Fenster existiert. Mit
einem Keep-Alive-Script (`-s`, `wait …`) bleibt das Fenstersystem am Leben.

**Mit Keep-Alive bootet Spotify durch** bis libcef geladen, **Hauptfenster erstellt**, `Apps/login.spa`
geöffnet und die **GPU/Dawn-Initialisierung** (`GPUPersistentCache\DawnGraphiteCache\…`) begonnen ist.
Spotify läuft **single-process** (keine `CreateProcess`/`--type=`-Kindprozesse) — Renderer und GPU sind
Threads. Dann stürzt es ab: `c0000005` bei Spotify.dll **RVA 0x109753** (`mov [rax],0x4711`, rax=0).

Diese Stelle ist **Spotifys eigener Renderer-Crash-Reporter** (`OnRenderProcessTerminated`-Pfad): die
aufrufende Funktion sammelt die Frame-URLs für den Crash-Dump (Annotation-Key
`renderer_crash_other_frame_urls`) und löst dann bewusst den Fault aus. Der Crash ist also die **Folge**
des Renderer-Abbruchs, nicht die Ursache; der SEH-Fix verdeckt ihn korrekterweise nicht.

**Sackgasse geprüft — `DuplicateHandle`-Deny ist Windows-korrekt.** Der Renderer-Tod korreliert mit einem
Section-Handle-Dup im GPU-Pfad: Chromium konvertiert eine PAGE_READWRITE-Region zu read-only (schließt das
beschreibbare Handle) und sondiert später mit einem Schreib-Dup aus dem read-only-Handle. Ein Versuch,
diesen Dup objektbasiert zuzulassen, ließ zwar den Crash bei 0x109753 verschwinden, erzeugte aber sofort
ein `IMMEDIATE_CRASH()` (`int3; ud2`) in Chromiums `CheckPlatformHandlePermissionsCorrespondToMode`, das
genau **erwartet**, dass dieser Schreib-Dup **scheitert**. Damit ist belegt: Windows bindet die Dup-Rechte
ans Quell-Handle, und die vorhandene Verweigerung (`s->ro && !ro` → `w->last_error = 5`) ist korrekt.
Die Ursache des Renderer-Abbruchs liegt tiefer im GPU/Dawn-Pfad (SwiftShader/Graphite) — offen.

**`WaitOnAddress`/`WakeByAddress` nachgerüstet.** Diese Futex-artigen Primitive (Win8+) fehlten und waren
ein Stub, der 0 (Fehler) lieferte — im Spotify-Lauf **~15 000** Aufrufe, d. h. jedes blockierende Warten
wurde zum Busy-Spin. Umgesetzt in `win64/qrx_win64.c` nach dem kooperativen Blockiermodell
(`block_again` + `wake_ms`): `WaitOnAddress` blockiert, solange `*Address == *CompareAddress` (1/2/4/8
Byte), bis die Werte sich unterscheiden oder der Timeout abläuft (`ERROR_TIMEOUT`); da alle Threads einen
Adressraum teilen und den Live-Wert bei jedem Reschedule neu prüfen, sind `WakeByAddressSingle/All`
No-ops. Abgesichert durch `tests/x64/woa.c` (in `run-host-tests.sh`): Sofort-Rückgabe, Timeout und
threadübergreifendes Wecken. Behebt den 0x109753-Crash **nicht** (er liegt vor diesem Punkt), schließt aber
eine echte, stark genutzte Lücke.
