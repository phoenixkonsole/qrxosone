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

Der Spotify-Installer (`SpotifyFullSetupX64.exe`) läuft vollständig durch. `Spotify.exe --no-sandbox`
läuft auf qrx-win64 durch den CEF-Start und Chromiums Browser-Initialisierung (Fenster,
DirectWrite-Schriften, Netzwerkdienst-Setup, Profil unter `C:\users\qrx\AppData\Local\Spotify`) bis in
Spotifys eigenen Code (Spotify.dll). Neu dafür:

* **DirectWrite** (`win64/dwrite.inc`, mit FreeType, Build mit `-DQRX_FREETYPE -lfreetype`):
  Factory, Systemschriften des Hosts unter Windows-Familiennamen (Segoe UI, Arial, Times New Roman,
  Consolas, ... auf Noto/Liberation/DejaVu), Font/FontFace (Metriken, Glyph-Indizes, Tabellen,
  Outlines an `ID2D1SimplifiedGeometrySink`), Glyph-Run-Analyse mit FreeType-Rasterung,
  Font-Fallback, GDI-Interop, eigene Font-Loader des Programms (Webfonts).
* **I/O Completion Ports** (`CreateIoCompletionPort`, `Post/GetQueuedCompletionStatus(Ex)`) und
  **Named Pipes im Prozess** (`win64/pipes.inc`): overlapped `ReadFile`/`WriteFile`,
  `ConnectNamedPipe`, `GetOverlappedResult`, `CancelIo(Ex)` für Chromiums Mojo.
* 64-Bit-`Get/SetWindowLongPtr`, Fenster-Thread- und Prozess-IDs passend zur Brücke, Zeiger aus
  Alias-Fenstern in Rückrufen zurück auf die Originaladresse.
* ACLs (`InitializeAcl`, `AddAccessAllowedAce(Ex)`, `AddMandatoryAce`, `GetAce`, ...),
  `SHGetKnownFolderPath`, `CoTaskMem*`, `EnumDisplayMonitors`, `CoGetObjectContext`,
  `CoGetApartmentType`, WinRT-`BluetoothAdapter` (kein Adapter, als sofort fertige
  `IAsyncOperation`), Versionsressourcen im echten Layout (Kern-DLLs melden 10.0.19041),
  `GetTempPath2W`, 1024 Sync-Handles.
* Laufwerk C: wird erkannt, wenn ein Programm unter `users\<name>`, `Program Files` oder
  `ProgramData` liegt (oder per `QRX_WIN_DRIVE_C=<ordner>`).

Nächster Schritt: `Windows.Web.Http.HttpClient` (WinRT), über das Spotify Anfragen stellt.
