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

## Was für Spotify noch fehlt

Spotify für Windows ist ein CEF-Programm (Chromium) und braucht weit mehr:

* **COM:** In 64 Bit haben die Vtables 8-Byte-Einträge, und `this` liegt in RCX. DirectWrite
  und einige WinRT-Klassen sind als eigene x64-COM-Objekte umgesetzt; D3D11/DXGI und die Shell fehlen noch.
* **Weitere Strukturen:** Die Umsetzung muss Funktion für Funktion erweitert werden
  (Dateisuche, Registry, Prozesse, Sockets, Shell, Dialoge, Nachrichten mit Zeigern im
  `lParam`).
* **Ausnahmen:** SEH für x64 (Unwind-Tabellen, `RtlUnwindEx`, `__C_specific_handler`).
  Chromium und CEF nutzen das.
* **Threads, Netz, Grafik:** Echte Parallelität, Named Pipes für Mojo, Netz über Winsock/TLS
  und Grafik über D3D11 oder ANGLE/SwiftShader.

## Spotify (Stand 2026-12-01)

Der Spotify-Installer (`SpotifyFullSetupX64.exe`) läuft vollständig durch. Spotify selbst läuft so:

```
QRX_W64_TIME_SCALE=0.1 qrx-win64 users/qrx/AppData/Roaming/Spotify/Spotify.exe \
    --no-sandbox --single-process --use-gl=angle --use-angle=swiftshader --enable-unsafe-swiftshader \
    --disable-gpu-compositing --ipc-connection-timeout=3600
```

* `--single-process`: Renderer, GPU, Viz, Netzwerkdienst und Utility-Prozesse laufen als Threads im selben
  Prozess (rund 85 Threads); Kindprozesse über Prozessgrenzen gibt es noch nicht.
* ANGLE ist in libcef eingebaut; `--use-angle=swiftshader` rendert über `vk_swiftshader.dll`, das Spotify
  mitliefert (Vulkan auf der CPU), ohne D3D11.
* `QRX_W64_TIME_SCALE`: Die Uhr des Programms (QPC, GetTickCount, alle Timeouts) läuft langsamer als die
  echte, damit feste Zeitgrenzen (Chromium: 15 s bis ein Kindthread verbunden ist) auf der emulierten
  Maschine reichen. Die Wanduhr bleibt echt.

Stand: Chromium startet vollständig (Profil, SQLite-Datenbanken, Caches, Mojo), Spotify lädt seine
Oberfläche (`Apps/login.spa`), der Renderer führt das JavaScript aus (Milliarden Instruktionen). Das
Hauptfenster wird angelegt, aber noch nicht gezeigt: Spotify wartet danach auf etwas, das noch fehlt.
Netzwerk gibt es in der Sandbox nicht (Winsock der HLE läuft über die ARMithlon-Door); HTTP über WinRT
wird mit 503 beantwortet.

Neu in der Brücke und der HLE dafür:

* **DirectWrite** (`win64/dwrite.inc`, mit FreeType, Build mit `-DQRX_FREETYPE -lfreetype`): Factory,
  Systemschriften des Hosts unter Windows-Namen, Font/FontFace, Glyph-Run-Analyse, Outlines, Fallback,
  GDI-Interop, eigene Font-Loader (Webfonts), Number Substitution.
* **Warten wie unter Windows**: eine Sync-Implementierung (compat.c) mit W/Ex-Formen, Waitable Timern,
  Mutex-Besitzern und Handle-Referenzen; echtes Blockieren in `WaitFor*`, `MsgWaitForMultipleObjects(Ex)`,
  `WSAWaitForMultipleEvents` über den kooperativen Scheduler; Fensternachrichten, Timer und WM_PAINT gehen an
  den Thread, dem das Fenster gehört.
* **I/O Completion Ports** und **Named Pipes im Prozess** (`win64/pipes.inc`) mit overlapped I/O.
* **Sections** mit Zugriffsrechten pro Handle und eigenen Adressen je View (Alias-Seiten), Referenzzählung;
  `VirtualAlloc2` (Ausrichtung, Platzhalter); `VirtualQuery` für Thread-Stacks und Images.
* **WinRT**: `HttpClient`/`Uri`/`HttpStringContent`, `BluetoothAdapter`, Media-Transport-Controls und
  Timeline-Properties als „akzeptierende“ Klassen (`win64/winrt_accept.inc`), `CoGetObjectContext`.
* 256 Threads mit Wiederverwendung, 64-Bit-`Get/SetWindowLongPtr`, ACLs, SDDL-SIDs, Known Folders,
  `ReadFile`/`WriteFile` an OVERLAPPED-Offsets (SQLite), Versionsressourcen im Windows-Layout, Laufwerk C:
  aus dem Installationsort, Log-Grenze (`QRX_WIN_LOG_MAX`).

Diagnose: `-v` protokolliert Fenster, Thread-Namen, Prozessende mit Stack; `QRX_W64_PROGRESS=1` zeigt alle
30 s, wo jeder Thread steht; `QRX_W64_IOTRACE=1` die Pipe- und IOCP-Abläufe; `QRX_W64_WINRT_TRACE=Klasse`
ein Spurobjekt für fehlende WinRT-Klassen.

Nächste Schritte: herausfinden, worauf Spotify vor dem Zeigen des Fensters wartet; Leistung (x86-64-JIT,
die Emulation ist für Chromium noch sehr langsam).
