# Windows-Benchmarks bis 2001 unter QRX OS One 64 (qrx-win32)

Stand 2026-11-30, Branch `claude/qrx-22.5.11`.

Ziel: prüfen, wie weit die Windows-Schicht von QRX OS One 64 (`qrx-win32` mit dem QRX86-Core)
bekannte Windows-Benchmarks der Jahre 1997 bis 2001 ausführt, angefangen mit Final Reality.

## Kurzfassung

| Programm | Ergebnis |
| --- | --- |
| Final Reality 1.01 (Remedy/VNU, 1997), Installer | Das originale InstallShield-3-Setup läuft durch bis „Setup Complete“ und installiert alle 31 Dateien |
| Final Reality 1.01, Benchmark | **Läuft vollständig**: Lizenzdialog, Hauptmenü, alle 2D- und 3D-Tests, Bus-Transfer-Test, Abspann, Ergebnisseite mit Reality Marks |
| 3DMark99 MAX (Futuremark, 1999), registriert als Pro | **Läuft vollständig** (Stand 2026-12-02): Registrierung, alle Tests, Ergebnis 138 3DMarks / 171 CPU 3DMarks (keine Leistungsmessung, siehe unten) |
| 3DMark2000 (MadOnion.com, 2000), registriert als Pro | **Läuft vollständig** (Stand 2026-12-02): Registrierung, alle 22 Tests in 1024×768, Ergebnis 83 3DMarks |
| 3DMark2001 SE | **Läuft** (535 3DMarks in Echtzeit, siehe unten). Das originale InstallShield-6-Setup installiert über COM zwischen Prozessen vollständig, samt Texturkonvertierung. Den Download lehnt UL ab, wenn er nicht aus einem Browser kommt (HTTP 403); mit `--from` lässt er sich einspielen |
| Weitere (Quake II, Unreal, Expendable, SiSoft Sandra 2001, Super PI …) | Nicht getestet: Ihre Quellen (meist archive.org) sind aus dieser Umgebung gesperrt |

Fünf Fehler in `qrx-win32` wurden auf dem Weg gefunden und behoben. Zwei davon betreffen
QRX OS One 64 direkt, einer davon auch den 32-Bit-Gast (siehe unten).

## Testaufbau

Weder ein Mac mit ARMithlon noch die EC64-Maschine waren in dieser Umgebung verfügbar. Getestet
wurde deshalb mit dem **64-Bit-Referenzbuild** von `qrx-win32`, also demselben C-Code als
LP64-Programm auf Linux x86-64. `qrx64-umstieg.md` beschreibt diesen Build als Referenz für den EC64:
Fflush lief dort Byte für Byte gleich.

Direct3D, OpenGL und Glide gehen in QRX OS One an den Host (`full68k/qrx_hostapi_*.c` der Engine,
auf dem Mac Metal). Für den Host-Build gibt es dafür jetzt zwei neue Teile:

- `win32/hostapi_inproc.c` (nur mit `-DQRX_INPROC_HOSTAPI`): bindet die Host-APIs direkt in
  `qrx-win32` ein, so wie `full68k/qrx86_door.c` es über die Tür tut.
- `tools/qrx86/retrobench/qrx_hostgpu_soft.c`: ein Software-Renderer für `qrx_hostgpu.h`. Er braucht
  weder EGL noch Metal oder ein Fenster und kann Bilder mit `QRX_HG_CAPTURE` /
  `QRX_HG_CAPTURE_EVERY` speichern.

Gebaut wird beides mit `tools/qrx86/retrobench/build-host.sh OUTDIR`. Das ergibt `qrx-win32` (wie
bisher) und `qrx-win32-hg` (mit Direct3D 2-9, OpenGL und Glide in Software). Vulkan ist nicht
enthalten.

Final Reality wurde mit dem Headless-Backend und einem Skript bedient: Lizenz mit Enter
bestätigen, dann `clickid 1050` (Run benchmark). Danach lief es ohne Eingriff.

```
QRX_HG_CAPTURE=hg.ppm QRX_HG_CAPTURE_EVERY=50 qrx-win32-hg -v -s skript.txt -o . ./FR.exe
```

## Final Reality 1.01

![3D-Tests](screenshots/finalreality-qrxwin32-3d.png)

Oben: Flying Robots mit Texture Mapping, Environment Mapping, beidem zusammen und Transparenz.
Unten: City, das 3D-Logo, Robots auf dem Holzboden und der Abspann. Alle Bilder kommen aus
Direct3D (IDirect3D2, `DrawIndexedPrimitive`) über den Software-Renderer.

![Ergebnis](screenshots/finalreality-qrxwin32-results.png)

**Die Zahlen sind keine Leistungsmessung.** Der x86-Code läuft im Interpreter des Hosts, die Uhr
ist teils virtuell, und gerendert wird in Software. Final Reality erkennt die CPU deshalb als
„33 MHz Pentium II“. Der Bus-Transfer-Wert (185,57) ist ein Artefakt, weil Kopien in Surfaces hier
nur Speicherkopien sind, und er bestimmt die Gesamtpunktzahl (328,9). Aussagekräftig ist nur,
*dass* alles durchläuft.

**Wiederholung am 2026-12-02** (nach der zeitbasierten RDTSC, siehe 3DMark99): Final Reality erkennt
die CPU jetzt als **„200 MHz Intel Pentium II“**. Ergebnis: 2D 0,13, 3D 2,13, Bus-Transfer 442,35,
gesamt **67,56 Reality Marks** (Bild unten). Seit die virtuelle Uhr auch die Arbeit der GPU zählt
(`QRX_HG_MPIXELS`, siehe 3DMark2000), lauten die Werte: 2D 0,13, 3D 2,04, Bus-Transfer 855,03,
gesamt 129,42. Der Bus-Transfer-Wert bleibt ein Artefakt (Kopien in Surfaces sind hier
Speicherkopien und kosten keine GPU-Zeit). Der ganze Lauf dauert auf dem Host rund 3 Minuten.

![Ergebnis 200 MHz](screenshots/finalreality-qrxwin32-results-200mhz.png)

Laufzeit des ganzen Benchmarks auf dem Linux-Host (vor der Wiederholung): etwa 25 Minuten. Der Installer braucht etwa
19 Minuten. Er endet sauber (Exit 0). Vor den Korrekturen stürzte er am Ende ab (Exit 139).

Was Final Reality braucht und jetzt funktioniert:

- **InstallShield 3:** Der 16-Bit-Starter `SETUP.EXE` wird durch die 32-Bit-Engine ersetzt
  (`ne.c`). Dazu kommen Dialoge, Bitmaps und das Kopieren der Dateien.
- **Eigene Laufzeit-DLLs neben dem Programm:** MSVCRT, MSVCP50, MFC42 und MSVCIRT.
- **DirectDraw:** Moduswechsel auf 640×480×16 mit Flip-Kette und 16-Bit-Offscreen-Surfaces.
- **Direct3D 5 (IDirect3D2):** Geräteliste und Texturen über `IDirect3DTexture2::Load`, mit
  Mipmap-Ketten (neu, siehe unten). Dazu Z-Buffer, Blending, Gouraud und Environment Mapping.
- **Musik und Effekte:** Zwei XM-Module über einen Multimedia-Timer (`timeSetEvent`, siehe unten).
- **MFC-Property-Sheet** für die Ergebnisse.

Offen:

- ~~Raumschiff fehlt in „Double sided transparent dual texture with gouraud“~~: Es fehlt nicht. Das
  gläserne Schiff fliegt nur in den Bildern 280–288 durchs Bild, und die Aufnahmen alle 50 Bilder
  lagen daneben (Aufnahme alle 4 Bilder, 2026-11-30). Die Beschriftung bleibt danach über dem
  nächsten Demo-Teil stehen (im `verbose`-Protokoll: „radial deInit“, dann lädt „mech“). Bei der
  Suche gefunden und behoben:
  - `IDirect3DDevice2/3/7::GetRenderState` und `GetTransform` waren Platzhalter, die `D3D_OK`
    meldeten, aber keinen Wert schrieben. Final Reality fragt etwa 1200-mal pro Bild ab (State-Cache)
    und las Zufallswerte. Jetzt hält der Host die gesetzten Werte, mit den Standardwerten von D3D.
  - `IDirect3DDevice2::GetCaps` schrieb immer 252 Bytes (D3D6), auch in die 204 Byte große
    `D3DDEVICEDESC` eines DirectX-5-Programms, und zerstörte damit dessen Daten. Jetzt gilt `dwSize`.
    `IDirect3D2::EnumDevices` meldet 204 Bytes.
  - `TEXTUREMAPBLEND` COPY und DECALMASK zeichnen wie DECAL.
  - Diagnose: `QRX_D3D_TRACE=von:bis` gibt Render-States und Zeichenaufrufe dieser Bilder aus.
- Die Tab-Beschriftungen des Ergebnis-Property-Sheets werden abgeschnitten („erall performar“),
  weil die Breiten der AROS-Schriften nicht passen. Das ist nur kosmetisch.
- Der Ton-Mischer von Final Reality meldet „Timing screwed: Playing old buffer again“, weil der
  Interpreter zu langsam ist. Ausgegeben wird der Ton im Host-Build nicht.
- Nicht geprüft: der AGP-Test, „Advanced options“ und „Save results to file“.
- **Nicht im Gast geprüft:** Ein Lauf auf dem EC64 bzw. unter ARMithlon steht noch aus.
  Erwartet wird, dass der Gast sich gleich verhält, da es derselbe Code ist (Big Endian ist für
  Fflush belegt, für Final Reality nicht).

## Behobene Fehler

| Datei | Fehler | Betrifft |
| --- | --- | --- |
| `core/qrx86core.c`, `core/qrx86core.h` | Ohne ARMithlon-Tür bekamen andere Gast-Threads die CPU nur bei API-Aufrufen. Final Reality wartet in einer Schleife ohne API-Aufruf, bis sein `timeSetEvent`-Callback ein Flag löscht, und hing deshalb für immer. Jetzt läuft `yield_hook` alle 65536 Befehle (`X86_YIELD_INTERVAL`) | **QRX OS One 64 (EC64, ohne Tür)** und jeden Host-Build. Der 32-Bit-Gast mit Tür war nicht betroffen. Der experimentelle 68k-JIT-Loop (`run_loop_jit`) hat die Änderung noch nicht |
| `win32/user.c` | `LB_GETITEMDATA`/`LB_SETITEMDATA` mit Index −1 lasen bzw. schrieben vor dem Array (`(int)a[2] < l->n` ist für −1 wahr). Final Reality fragt so nach. Auf dem Host stürzte das Programm ab, im Gast kam ein falscher Wert zurück. Jetzt gibt es `LB_ERR` | alle |
| `win32/dx.c` | `DDSCAPS_MIPMAP | DDSCAPS_COMPLEX` legte nur eine Stufe an, und `GetAttachedSurface` antwortete mit `DDERR_NOTFOUND`. Final Reality bricht dann mit „texture:GetAttachedSurface DDERR_NOTFOUND“ ab. Jetzt entsteht die ganze Kette (oder `dwMipMapCount` Stufen); `Release` gibt sie frei, `GetSurfaceDesc` meldet die Anzahl | alle |
| `win32/pe.c` | Das eigene MSVCRT.DLL wurde nur erkannt, wenn der Programmpfad einen `/` enthielt. `DH0:FR.exe` (Volume-Wurzel) oder ein Aufruf ohne Pfad banden dann die eingebaute CRT, die z. B. `operator new` nicht hat. Jetzt gilt auch `:` | AROS (Volume-Wurzel), Host |
| `win32/files.c`, `win32/ne.c` | Host-Builds: `C:\WINDOWS` fehlte, und das Setup scheiterte mit „not enough space“, weil es `uninst.exe` dort anlegt. `opendir("")` heißt nur auf AROS „aktuelles Verzeichnis“ | nur Host-Builds (AROS unverändert, `#ifdef`) |

Regression: Der DirectX-3-Test (`dxtest.exe`, `RESULT PASS`) gibt mit dem alten Build, dem neuen
Build und `qrx-win32-hg` dasselbe Bild aus (gleicher MD5). Die QRXClock-Infoseite ist gleich. Die
Bilder der analogen und digitalen Uhr zeigen die Uhrzeit und unterscheiden sich daher.
Die 32-Bit-Differentialtests aus `run-host-tests.sh` liefen hier nicht, weil gcc-multilib fehlt.
Die Core-Änderung greift nur, wenn ein `yield_hook` gesetzt ist. Das tut nur `qrx-win32` mit
Threads, nicht `qrx-i386`.

## Benchmarks in QRX OS One einspielen

Die Programme gehören **nicht** in die Distribution und nicht in dieses Repository:

- Final Reality, `help/licence.html`: „a personal, non-transferable and non-exclusive licence … You will not copy, reproduce …“
- 3DMark (UL, Legacy-Seite): nur zur Unterhaltung, ohne Support, mit Freischaltschlüsseln von UL.

Wie bei der DirectX-Laufzeit (`install-directx.sh`) lädt deshalb ein Skript sie auf Wunsch des Nutzers:

```
tools/armithlon/install-retrobench.sh [--yes] [--from 3dmark2001.exe]... [Apps-Ordner]
```

- **Final Reality:** wird von scene.org geladen und per SHA-256 geprüft
  (`d27ac77087bc7757b881b993a2b19a87df8e8150022097dde0820e96e8526a4b`), dann nach
  `APPS:windows_games/finalreality-setup` entpackt. In QRX OS One: `Execute S:FinalReality-Setup`,
  danach `Execute S:FinalReality`. Die Skripte liegen in `tools/armithlon/FinalReality*`.
- **3DMark99/2000/2001 SE:** im Browser von https://benchmarks.ul.com/legacy-benchmarks laden und
  mit `--from` übergeben.

## Nachtrag: JIT auf QRX OS One 64

Die Tests oben liefen im Interpreter. Auf QRX OS One 64 läuft der x86-Code jetzt auf dem Host, über
Board-Dienst 17 (auf AArch64 mit JIT, siehe `qrx64-umstieg.md`, Stand 2026-11-30). Final Reality
braucht dort außerdem Direct3D über den Host, und das gibt es auf QRX OS One 64 noch nicht.

## 3D-Spieledemos 1996–1999: Glide, Direct3D/DirectDraw, OpenGL (Stand 2026-12-01)

Die Demos der Mac-Sammlung (`test-apps/windows_games`, siehe
`benchmarks/armithlon-m1-2026-11-03/windows-games-survey.txt`) lagen in dieser Umgebung nicht vor,
und archive.org ist gesperrt. Getestet wurden deshalb frei erhältliche Demos bekannter Reihen von id
Software, die alle drei APIs abdecken. Sie gehören nicht ins Repository.

| Spiel | API | Ergebnis (Host-Build `qrx-win32-hg`, virtuelle Uhr) |
| --- | --- | --- |
| GLQuake (GPL-Quelle, MinGW-Build) + Quake-Shareware | OpenGL 1.1 | `timedemo demo1`: 969 Frames, 32,7 fps. Bild korrekt |
| Quake II Demo 3.14 (`ref_soft`) | DirectDraw/GDI, Software-Renderer im Spiel | `timedemo` `q2demo1.dm2`: 633 Frames, 1,9 fps |
| Quake II Demo 3.14 (`ref_gl`, `opengl32`) | OpenGL 1.1 | 633 Frames, 9,6 fps. Bild korrekt |
| Quake II Demo 3.14 (`ref_gl`, `3dfxgl`) | **Glide 2** über 3Dfx' MiniGL | 633 Frames, 3,1 fps. Bild korrekt nach drei Glide-Fixes |
| Quake III Arena Demo (1999) | OpenGL 1.1 | Originales Setup (unter Wine entpackt), Menü, QVM-Compiler (selbstmodifizierender x86-Code), `timedemo demo001`: 1346 Frames, 2,2 fps. Bild korrekt |
| GLQuake in **QRX OS One 64** (EC64-Gast, x86 über die Host-Tür, OpenGL über EGL/Mesa) | OpenGL | Läuft durch (969 Frames, gleiche Werte); siehe EGL-Fix unten |

Die fps-Werte stammen aus der virtuellen Uhr des Headless-Backends (`-s`). Sie beschreiben, wie viele
Frames das Spiel in seiner Zeit zeichnet, nicht die Geschwindigkeit auf einem Pi.

### Behoben

| Datei | Fehler |
| --- | --- |
| `win32/kernel.c` | `QW_NKNOWN` war fest 27 und schnitt `wsock32`/`ws2_32` ab (GLQuakes WIPX_Init sprang nach 0). `___lc_codepage_func`, `setjmp`/`_setjmp3`/`longjmp` fehlten. `GetProcAddress` liefert jetzt auch Daten-Exporte |
| `win32/user.c` | `WindowFromDC` fehlte (3dfxgl) |
| `full68k/qrx_hostapi_gl.c` | `glColor3ubv`, `glReadPixels`, `glGetBooleanv`, `glGetDoublev`. Alle übrigen OpenGL-1.1-Funktionen binden jetzt als No-op mit der richtigen Stdcall-Größe (`qrx_hostapi_gl_all.inc`). Quake II/III holen die ganze Tabelle mit `GetProcAddress`, und ein NULL darin ist ein Absturz |
| `full68k/qrx_hostapi_glide.c` | Neu: `grTexCalcMemRequired`, `grTexDownloadMipMapLevelPartial`, `guFogGenerate*`, `grGlideGet/SetState`, `grDrawPoint`. `grBufferClear` löscht nur die Puffer mit offener Schreibmaske. Texturplätze gelten pro Adresse **und Größe**, weil 3dfxgl jede Mipmap-Stufe an dieselbe Adresse lädt. Mit `GR_ORIGIN_LOWER_LEFT` dreht sich die Cull-Richtung um, sonst wurde Quake IIs Welt komplett weggecullt |
| `linux/qrx_hostgpu_gl.c`, `full68k/qrx_ec64_x86door.c` | **QRX OS One 64 mit 2 Kernen:** Der x86-Thread des Gasts wechselt den Kern, also kommen Tür-Aufrufe aus verschiedenen Engine-Threads. Ein EGL-Kontext ist nur in einem Thread aktuell, und die GL-Aufrufe des anderen gingen ins Leere (GLQuakes Welttexturen blieben weiß). Die Tür gibt den Kontext jetzt beim Verlassen frei (`qrx_hg_release`). `current()` meldet ein gescheitertes `eglMakeCurrent` |
| `tools/qrx86/retrobench/qrx_hostgpu_soft.c` | Schneller: inkrementelle Kantenfunktionen mit Spans pro Zeile, Lookup-Tabellen, Zweierpotenz-Wrap per Maske, und Zeilenbänder auf `QRX_HG_THREADS` Threads. GLQuake 2,7-mal schneller, Bilder bitgleich zur Ein-Thread-Version |

Hilfen zur Fehlersuche: `QRX_API_TRACE=gr` (oder `gl`, `Direct3D`…) protokolliert die Host-API-Aufrufe
im Host-Build und in der EC64-Tür. `QRX_GL_TEXLOG=1` gibt jede OpenGL-Textur mit Prüfsumme aus.

### Wo die Zeit hingeht

Im Host-Build (x86-64, nur Interpreter, kein JIT) zeigt ein Stichproben-Profil:

- GLQuake: vor der Optimierung rund 80 % im Software-Renderer des Testbuilds, danach verteilt
  sich die Zeit auf 4 Threads; der x86-Interpreter ist rund 15–30 %.
- Quake II `ref_soft`: rund 70 % x86-Interpreter (`run_loop`, `decode_modrm`), 15 % GDI-Blit.

Auf dem Pi 4 läuft der x86-Code über den AArch64-JIT der Tür und das Zeichnen auf V3D. Die
Interpreter-Zahlen hier sind deshalb eine Obergrenze für die CPU-Kosten, kein Pi-Ergebnis. Einen
x86-64-JIT gibt es nicht. Er würde nur Host-Builds und EC64 auf x86-PCs beschleunigen, nicht den Pi.

## Die Demo-Sammlung vom Mac (classicdosgames.com), Stand 2026-12-01

Die Demos aus `benchmarks/armithlon-m1-2026-11-03/windows-games-survey.txt` gibt es mit denselben
Dateinamen auf classicdosgames.com. Getestet wurden die 3D-Titel im Host-Build (`qrx-win32-hg`,
virtuelle Uhr, Survey-Skript: ohne Eingabe starten, Launcher per `menu`/`click` bedienen, Bilder nach
10/30/60/120/240 s und alle 100 Host-GPU-Frames). Die Programme gehören nicht ins Repository.

| Demo | API | Mac (11/2026) | Jetzt |
| --- | --- | --- | --- |
| Tomb Raider II (2 Demos) | Direct3D | Fenster, kein Bild | **Spielt** in 3D |
| Turok (D3D) `w95turokdemov101` | Direct3D | Absturz `004812e6` | **Spielt**: Intro, Menü, Level |
| Turok 3Dfx `turok3dfx` | Glide 2 | Datei fehlt | **Spielt** über Glide |
| Turok 2 | Glide 3 | – | **Spielt**: Intro, Level, Gegner, HUD, dunkle Schatten; beendet sich sauber |
| Need for Speed II SE | Glide 2 | Absturz bei `eip=0` | **Fährt**: Rennen mit Strecke, Himmel, Auto, HUD |
| MDK | DirectDraw (eigene 3D-Engine) | – | **Spielt**: Level 7, laufen, drehen, schießen, etwa 30 Bilder/s mit `QRX_HL_REALTIME=1` (Stand 2026-12-08) |
| Daytona USA, Virtua Fighter 2, Virtua Squad | DirectDraw | Titel/Attract | **Spielen** (Stand 2026-12-08): Daytona-Rennen mit Rolling Start, VF2-Kampf Runde 1, Virtua Squad Stage 1 |
| Monster Truck Madness 2 | Direct3D/DirectDraw (MFC-MDI) | Absturz `005d6dc1` | **Demo-Modus mit Rennen**, Menü in richtigen Farben (Stand 2026-12-08) |
| Monster Truck Madness, Hellbender | DISPDIB.DLL + VGA Mode X (MFC-MDI) | – | **Fahren bzw. fliegen**: MTM-Rennen mit Trucks, Strecke, Tacho; Hellbender-Cockpit mit Radar und Gelände |
| Shadows of the Empire | Direct3D **v1 (Execute Buffers)** | Absturz | **Rendert über Execute Buffers**: 3D-Logo, Lauftext, Levelauswahl, Level „Battle of Hoth“ (Himmel, Schnee, AT-AT) |
| Rogue Squadron | Direct3D 6 | schwarz | **Bis in die erste Mission spielbar**: Intro, Pilot anlegen, Levelauswahl, Ambush at Mos Eisley (Stand 2026-12-08, s. u.); früher: der Spiel-Thread dekodiert in Software (Intro), im Interpreter etwa 1 Bild/s; keine Verklemmung |
| Sega Rally | DirectDraw (Fenster) | weiß | **Fährt**: Logos, Menüs, Rennen Forest mit laufender Uhr (Stand 2026-12-08, s. u.) |
| Descent 3 Demo 2 | OpenGL, Glide 2.43 | Meldung | **Läuft über OpenGL und Glide** (ohne Launcher, s. u.): Logos, Pilot, Hauptmenü, neues Spiel, TelCom-Briefing |
| Fury3, Gex | DirectDraw | – | **Spielen** (Stand 2026-12-08): Fury3 über *Game › New Game* bis in den Flug; Gex im ersten Level (s. u.) |

### Behoben auf dem Weg

| Datei | Fehler |
| --- | --- |
| `win32/dx.c` | DirectInput zählt jetzt Tastatur, Maus und ein stehendes „QRX Gamepad“ auf (Turok 2 liest Joystick 0 beim Start). `GetDeviceIdentifier` schrieb 1072 Bytes in die 1064 von `DDDEVICEIDENTIFIER` und traf Turok 2s Rücksprungadresse. DirectDraw meldet mit der Host-GPU `DDCAPS_3D` |
| `full68k/qrx_hostapi_glide.c` | Glide 3: `grGet` mit den richtigen Konstanten (`GR_PENDING_BUFFERSWAPS` war 256, Turok 2 wartete ewig; `GR_ZDEPTH_MIN_MAX`), `grVertexLayout`-IDs (RGB 0x20, PARGB 0x30, ST0 0x40, Q0 0x50), Farbformat aus `grSstWinOpen`, `grGetString`, `grQueryResolutions`. Glide 2: echter LFB (`grLfbLock/Unlock`, `grLfbWriteRegion/ReadRegion`), `grSstStatus`. Texturplätze hashen die ganze Adresse (NFS verlor Auto und Himmel) |
| `full68k/qrx_hostapi.c` | Gleichnamige Funktionen mit anderer Argumentzahl (Glide 3 vs. 2): Die Suche wählt nach der Stdcall-Größe des Imports |
| `win32/user.c`, `win32/compat.c` | `DefFrameProc`/`DefMDIChildProc`, eingebaute `MDIClient`-Klasse mit `WM_MDICREATE`, `ShowCursor`-Zähler (MDK), Desktop-Rechteck, `WINNLSEnableIME`, Snapshot riesiger Fenster |
| `win32/kernel.c`, `win32/hle.c` | CPU-Fehler gehen an die SEH-Handler des Programms (VGA-Test bei `0xA0000` in Hellbender/MTM) |
| `win32/gdi.c` | `GetObject` einer DIB-Section mit 84 Bytes |

### Direct3D 3: Execute Buffers (`win32/dx.c`)

`IDirect3D`, `IDirect3DDevice` (über `QueryInterface` der Render-Oberfläche mit der HAL-/RGB-/MMX-/
Ramp-IID), `IDirect3DExecuteBuffer`, `IDirect3DMaterial`, `IDirect3DTexture` (v1), Matrix-Handles und
Lichter. `Execute` interpretiert den Puffer im Gast: `PROCESSVERTICES` transformiert (und beleuchtet:
Material, Umgebungslicht, gerichtete Lichter) mit den Matrizen *dieses* Moments, denn ein Puffer setzt
oft zwischen Objekten die Weltmatrix um und zeichnet alle Dreiecke am Ende. Die Ergebnisse sind
`D3DTLVERTEX`, die der Host wie bei DirectX 5 zeichnet (`D3DL_DrawIndexed2`). `STATERENDER` geht an
`SetRenderState`, `STATETRANSFORM`/`STATELIGHT`/`MATRIXLOAD`/`MATRIXMULTIPLY`/`TEXTURELOAD` werden
ausgeführt. Nicht umgesetzt: Clip-Status und Ausdehnungen (Verzweigungen werden nie genommen), Linien,
Punkte, Spans. Außerdem: Mit aktivem Direct3D wird ein `Blt` mit Farb- oder Tiefenfüllung auf die
Render-Oberfläche zum `Clear` auf der Host-GPU (Shadows löscht so).

### Die offenen Punkte, Stand 2026-12-01 abends

| Datei | Fehler |
| --- | --- |
| `full68k/qrx_hostapi_glide.c` | `grColorCombine`/`grAlphaCombine` werden je Ecke ausgewertet (Funktion, Faktor, lokal, „other“, Invertierung); ZERO zeichnete die Ecken-Farbe, daher Turok 2s weiße Schatten. Nimmt nur das Alpha die Textur, liefert sie die Form |
| `full68k/qrx_hostapi.c` | Glide 3 `_grSstWinClose@4` räumt sein Argument ab; die dekorierte Größe korrigiert jetzt auch Tabelleneinträge ohne Argumente (Turok 2 sprang beim Beenden nach 0) |
| `win32/user.c` | `PeekMessage(PM_NOREMOVE)` verlor Nachrichten (MTM-Warndialog). `EndDialog` versteckt nur modeless. `GetTopWindow` war ein Stub mit 0: MFC hängte die Formular-Controls nicht an, MTM sah nie einen Fahrernamen. `GetDlgItem` sucht direkte Kinder zuerst und nie das Fenster selbst (Stapelüberlauf in `GetDescendantWindow`). `DeferWindowPos` wirkt (MDI-Client und Views waren 0×0). Nach Skriptende höchstens 64 `WM_CLOSE` (Hellbender bekam Millionen) |
| `win32/backend_headless.c` | Skript: `settext ID TEXT`; `clickid` sucht in allen Fenstern und schickt direkt an das Control, wenn es verdeckt ist |
| Diagnose | `QRX_WAIT_LOG` (Waits mit Handle/Typ), `QRX_EIP_SAMPLE` (EIP je Zeitscheibe), `QRX_THREAD_SLICE_MS`, Namen nicht umgesetzter DirectX-Methoden, Ausnahmen mit `esp`/`[esp]` |

Descent 3 ohne Launcher: in `QRXREG.TXT` `DetailLevelConfigured` = 1 und `PreferredRenderer` = 2
(OpenGL) als DWORD eintragen und `main.exe -launched` starten. Glide (4) geht inzwischen auch
(siehe „Descent 3 über Glide“).

### DISPDIB.DLL und VGA Mode X (Monster Truck Madness, Hellbender)

Beide Spiele (Terminal-Reality-Engine, 1996) zeigen das Rennen nicht über GDI oder DirectDraw, sondern
über **DISPDIB.DLL**, die Vollbild-Schnittstelle aus Windows 3.x/95: `LoadModule("DISPDIB.DLL")`, ein
Fenster der Klasse `DisplayDibWindow`, das Format als `WM_COPYDATA` (`DDM_SETFMT`, BITMAPINFO mit
Palette), `DDM_BEGIN`/`DDM_END`. Das Bild schreibt das Spiel danach selbst nach `0xA0000`, im
**Mode X** (320×400, vier Ebenen über die Map Mask des Sequencers an Port `0x3C4/0x3C5`, Seitenwechsel
über die Startadresse des CRTC an `0x3D4/0x3D5`).

| Datei | Umsetzung |
| --- | --- |
| `core/qrx86core.c/.h` | `IN`/`OUT` (E4–E7, EC–EF) gehen an einen optionalen `io_hook`; ohne ihn bleibt es ein ungültiger Befehl |
| `win32/compat.c` | `LoadModule` lädt nur `DISPDIB.DLL` (Rückgabe 33), sonst „nicht gefunden“ |
| `win32/user.c` | Klasse `DisplayDibWindow`: Format und Palette aus `DDM_SETFMT`, `DDM_BEGIN` zeigt das Fenster. VGA: vier 64-KB-Ebenen, die Ebene der Map Mask liegt bei `0xA0000` (beim Programmstart eingeblendet, die Spiele prüfen die Adresse vorher), DAC-Palette, Retrace an `0x3DA`; jeder Schreibzugriff auf die CRTC-Startadresse zeichnet die Seite ins Fenster |

Der Weg dorthin: `GetTopWindow` war ein Stub, `GetDlgItem` lieferte das Fenster selbst (MFC-Rekursion),
`DeferWindowPos` tat nichts, die Views waren 0×0, `OnDraw` kehrte bei aktivem DisplayDib sofort zurück.

### Descent 3 über Glide

Descent 3 holt alle 118 Glide-Einsprünge mit `GetProcAddress` und bricht beim ersten fehlenden ab. Neu
in `full68k/qrx_hostapi_glide.c`: `ConvertAndDownloadRle` (Descent-RLE über eine 16-Bit-Farbtabelle),
`grTexDownloadMipMapLevel`, `grDrawPolygon`/`grDrawPlanarPolygon`, `grConstantColorValue4`, die
`grAA*`-Varianten, `gu*`-Hilfen und Stubs mit der richtigen Argumentzahl; Glide-2-`grTexNCCTable` hat
zwei Argumente. Ohne Launcher: in `QRXREG.TXT` `DetailLevelConfigured` = 1 und `PreferredRenderer`
= 4 (Glide) oder 2 (OpenGL) als DWORD, dann `main.exe -launched`.

Außerdem: `SetCursorPos` bewegt den Zeiger (Descent 3 und MTM zentrieren ihn jedes Bild), das
Skript kennt `rmove`/`rdown`/`rup` (relativ) und `peek` (Gastspeicher ins Log).

Turok 2: Die Schatten sind jetzt weiche, dunkle Flecken (die Form kommt aus dem Alpha der Textur).

### Tomb Raider II: zu dunkel – Display-Gamma

Die Direct3D-Ausgabe stimmt mit dem Spiel überein: TR2 rechnet die Eckenfarbe selbst als
`(0x1FFF − shade) >> 4` (in der Demo-EXE bei `0x40a164`), und die Lichtwerte der Räume stehen so dunkel in
den Leveldaten (Breakpoint im Raum-Licht bei `0x40215f`: Grundwerte um 0x1A00–0x1C00, kein Tiefennebel).
Der Software-Modus des Spiels ist genauso dunkel; TR2 hat keine Helligkeitsoption (die Gamma-Option ist im
Original eine leere Funktion). Auf den hell eingestellten Röhrenmonitoren der Zeit sah das anders aus.

Deshalb gibt es jetzt ein **Display-Gamma**, das nur das fertige Bild ändert: `QRX_GAMMA` (z. B. 1.6;
1.0 oder ungesetzt = unverändert) wirkt in der Host-GPU (Software-Renderer und GL/EGL für den Pi, beim
Auslesen des Bildes, `include/qrx_hg_gamma.h`) und auf die Palette von 8-Bit-DirectDraw. Für
`TOMB2.EXE` setzt qrx-win32 1.8, solange der Nutzer nichts anderes angibt.

Debug-Hilfe dafür: Builds mit `-DQRX86_DEBUG_BRK` loggen mit `QRX_BRK=adr[,adr2]` (und
`QRX_BRK_EVERY=n`) die Register an diesen Adressen; der normale Build prüft nichts.

### Weitere Korrekturen (Stand 2026-12-01 abends)

| Datei | Fehler |
| --- | --- |
| `win32/dx.c`, `win32/compat.c` | Ein Event aus `IDirectInputDevice::SetEventNotification` gilt in `WaitForSingleObject`/`WaitForMultipleObjects` als gesetzt, solange das Gerät ungelesene Eingaben hat. Descent 3 wartet darauf in einem Thread und fragt nie ab: vorher kam keine Maus an (jetzt klickt das Skript im Pilotenmenü OK) |
| `win32/dx.c`, `full68k/qrx_hostapi_d3d.c` | Sperrt ein Programm bei aktivem Direct3D den Render-Target-Puffer (`Lock` auf Primär-/Rückpuffer), bekommt es das bisher gezeichnete Bild (`D3DL_LockRT`), und was es ändert, kommt beim `Unlock` über das Bild (`D3DL_UnlockRT`, nur geänderte Pixel). Rogue Squadron zeichnet so seinen Mauszeiger |
| `include/qrx_hostgpu.h`, Backends | `qrx_hg_read_target()`: das aktuelle Render-Target ohne Display-Gamma, für Glide-LFB, glReadPixels und den D3D-Lock (`qrx_hg_read_frame()` bleibt das angezeigte Bild) |
| Diagnose | `QRX_WAIT_LOG=2` (nur Waits, die Zeit kosten, mit Dauer), `QRX_RT_DUMP=dir` (entsperrte Render-Targets als PPM), Cursor-Log mit `-vv` |

Rogue Squadron, Stand: Der Spiel-Thread rechnet (RLE-Entpacker, 2D-Blitter), die Hilfs-Threads warten
leer, das Frontend ruft keine einzige Zeichenfunktion auf (nur Clear/Present und den Mauszeiger per
Lock). Es wartet offenbar auf Daten, die nie fertig werden; die Ursache ist noch offen. Ein langsamerer
virtueller Takt (`QRX_HL_IPMS=200000`) ändert nichts.

Nachtrag 2026-12-08: Das Intro läuft (rund 400 Bilder über `Flip`), danach präsentiert das Menü
kein Bild mehr, auch nicht nach 20 Minuten. Das Menü ist ein Skript in einem eingebauten
Interpreter: Der Spiel-Thread sucht in jedem Durchlauf Skriptvariablen per Name in verketteten
Listen (`cur_time`, `newCurrent`, `joyStat`, `key`, `importantController`, gesehen mit
`QRX_BRK=0x512289` und `QRX_BRK_PEEK=0,0` im Debug-Build `-DQRX86_DEBUG_BRK`). Es wartet also
offenbar auf eine Zeit- oder Eingabebedingung. `IDirectInputDevice::GetDeviceInfo` fehlte und ist
jetzt da, war aber nicht die Ursache. Ältere Builds verhalten sich gleich; es ist kein Rückschritt.

Der Starter `ROGUE_DEMO.EXE` stürzte bisher bei 0x402997 ab: Er hängt an die Treiberbeschreibung aus
`DirectDrawEnumerate` den Text „ (D3D)“ an und überschrieb damit die Vtable des
DirectDraw-Objekts, das direkt hinter der zu kurzen Zeichenkette lag. Beschreibung und Name stehen
jetzt in eigenen 260-Byte-Puffern (`dd_enum_strs` in `win32/dx.c`). Der Starter läuft nun durch,
schreibt `VDEVICE`, `Driver=D3D`, Joystick und Soundkarte in die Registry und startet das Spiel.
Das Menü bleibt trotzdem schwarz, auch ohne Sound (`SoundCard=FALSE`). Nur `Source Dir` fragt das
Spiel noch ab und findet es nicht.

Gelöst (2026-12-08): Das Menü wurde die ganze Zeit gezeichnet, nur nie angezeigt. Der Weg dorthin:
Das Frontend ist ein Interpreter für C-artige Skripte, die im Klartext in `bundle.000` stehen
(`rogueTitle2.slb` mit Cover-Animation, dann `rogueLogin.slb`). Ein Haltepunkt auf den Ansichtswechsel
(0x4eb69a, mit dem neuen `QRX_BRK_STR=reg,offset` im Debug-Build, das Zeichenketten hinter Zeigern
ausgibt) zeigte, dass beide Ansichten erreicht werden. Der Status der SMUSH-Animationen
(`ANIM_GETVAL_stream_status`, Handler 0x4f3246) geht korrekt auf 0. Nach dem Intro ruft das
Frontend kein `Flip` mehr auf: Es zeichnet mit Direct3D, sperrt dann den **Primärpuffer** und malt
den Mauszeiger direkt hinein. Auf echter Hardware ist das sofort sichtbar. Hier landete es über
`D3DL_LockRT`/`D3DL_UnlockRT` im Bild der Host-GPU, das nie präsentiert wurde (mit
`QRX_RT_DUMP` sieht man das fertige Menü in den gesperrten Puffern). Jetzt präsentiert
`IDirectDrawSurface::Unlock` des Primärpuffers bei aktivem Direct3D das Bild (`win32/dx.c`).
Shadows of the Empire spielt danach unverändert.

![Rogue Squadron, Pilotenauswahl](screenshots/rogue-menu-qrxwin32.png)

Nachtrag 2026-12-08, Mission: Rogue Squadron ist jetzt bis in die erste Mission spielbar. Pilot
anlegen (Enter, Name tippen, Enter), Levelauswahl „Ambush at Mos Eisley“ als 3D-Szene mit Hologramm,
Lauftext „Chapter 1 – The Rebel Opposition“, dann fliegt der X-Wing über Tatooine. Zwei Fehler
standen im Weg:

- **Keine Eingaben im Menü.** Das Spiel fragt `IDirectInputDevice::GetDeviceInfo` mit
  `dwSize = 560` ab, der DirectX-3-Form von `DIDEVICEINSTANCEA` (4 + 16 + 16 + 4 + 260 + 260 Byte).
  Wir nahmen nur 580 und 324 an. Bei einem Fehler richtet Rogue Tastatur und Maus nie ein (kein
  `Acquire`, kein `GetDeviceState`), das Menü sah also nie eine Taste. Jetzt gelten 580 und 560
  (`win32/dx.c`).
- **Schwarze 3D-Szenen.** Rogue legt keinen Z-Puffer an, setzt aber `ZENABLE` und löscht die Tiefe nie.
  Unsere Geräte melden (wie PowerVR) `D3DPRASTERCAPS_ZBUFFERLESSHSR`: Verdeckung ohne Z-Puffer, mit
  jedem Bild frisch. Tomb Raider II verlässt sich genauso darauf. Der Host testete bisher gegen einen
  nie gelöschten Tiefenpuffer, in Rogue fiel so jedes Dreieck durch. Jetzt meldet `win32/dx.c`
  über `D3DL_ZBuf`, ob das Programm eine Z-Fläche angelegt hat. Ohne Z-Fläche löscht
  `full68k/qrx_hostapi_d3d.c` die Tiefe bei jedem `Present`. Ein erster Versuch, den Tiefentest
  ohne Z-Fläche ganz abzuschalten, brach Tomb Raider II (Wände vor Lara) und wurde verworfen.
  Shadows, 3DMark99/2000 und Final Reality legen Z-Flächen an und sind nicht betroffen.

Beim Testen per Skript zu beachten: `wait` zählt Programmzeit, die hier etwa fünfmal schneller als
Echtzeit läuft. Endet das Skript, bekommt das Fenster ein `WM_CLOSE` und das Spiel beendet sich
geordnet.

![Rogue Squadron, Levelauswahl](screenshots/rogue-levelselect-qrxwin32.png)

![Rogue Squadron, Ambush at Mos Eisley](screenshots/rogue-mission-qrxwin32.png)

Sega Rally, Stand 2026-12-08: Das „weiß“ war ein Fehler des Testwegs, nicht des Spiels. Im
Fenstermodus zeigt `present()` (`win32/dx.c`) den Teil der desktopgroßen Primärfläche unter dem
Fenster über `present_frame` des Backends. Das Headless-Backend hat keins, und dann kam gar nichts
ins Fensterbild (AROS hat eins). Jetzt kopiert der allgemeine Weg diesen Ausschnitt ins Fenster.
Mit Tasten (`keydown`/`keyup`, das Spiel fragt `GetAsyncKeyState`) geht es über Titel, Arcade,
Practice, Fahrzeug und Strecke ins Rennen. Enter bestätigt; Num 0 ist Gas und in Menüs „zurück“.
Mit der virtuellen 10-MIPS-CPU der Tests kommt das Rennen kaum vom Fleck (Sega Rally zeichnet in
Software). Mit `QRX_HL_REALTIME=1` fährt es mit 5 Bildern/s in diesem Container (x86-64-Host,
Interpreter): 116 MPH, Uhr und Restzeit laufen.

![Sega Rally, Forest](screenshots/segarally-race-qrxwin32.png)

MDK, Stand 2026-12-08: Ohne Codeänderung spielbar. Das Survey-Skript drückte nur Enter und
Leertaste. Nach dreimal Enter steht Kurt im Level, Pfeiltasten bewegen ihn, Strg schießt. In
Echtzeit (`QRX_HL_REALTIME=1`) laufen hier etwa 30 Bilder/s.

![MDK, Level 7](screenshots/mdk-level-qrxwin32.png)

Die übrigen Titel, Stand 2026-12-08: Mit Tasten über `keydown`/`keyup` und Echtzeit
(`QRX_HL_REALTIME=1`) kommen alle ins Spiel, ohne Codeänderung. Das alte Survey-Skript drückte nur
kurz Enter und Leertaste, mit der virtuellen 10-MIPS-CPU.

- **Daytona USA:** Mode Select, Circuit Select, Mission Select, „Gentlemen start your engines“,
  Rolling Start (Pfeil hoch ist hier Pause).
- **Virtua Fighter 2:** Arcade Mode, Player Select, Kampf Runde 1.
- **Virtua Squad:** Arcade, Stage Select, Stage 1 mit Zielvisier.
- **Fury3:** *Game › New Game* (Menü-ID 32784), Pilot Registration, Briefing, Flug mit HUD und Laser.
- **Gex:** Der Ordner `gextrial-inst` war nur das entpackte Archiv. Gex sucht seine Dateien in
  Unterordnern (`SFX\GEX.SFX` usw.), die erst die INF-Installation anlegt (`DestinationDirs` in
  `GEXTRIAL.INF`). Nach diesem Layout kopiert, gestartet wie vom Starter (`GEX.EXE` mit dessen
  Kennwort-Argument), läuft der Friedhofslevel. Das Intro-Video fehlt: MCI kennt nur `cdaudio`
  (siehe unten), Gex meldet „AVI ERROR: No MCI device“ und spielt nach OK weiter.
  Bis zum Titelbild vergehen etwa 50 s.

### CD-Audio über MCI (Stand 2026-12-08)

Viele Spiele dieser Zeit spielen ihre Musik als Audio-Tracks von der CD (`mciSendCommand`/
`mciSendString` mit dem Gerät `cdaudio`): Quake, Quake II, Tomb Raider II, Turok, Daytona,
Virtua Fighter 2, Sega Rally, MTM, Hellbender. qrx-win32 bildet die CD jetzt aus Dateien nach:

- `track02.wav`, `track03.wav` … (PCM-WAV, beliebige Rate, 8/16 Bit, mono/stereo) oder rohes
  CD-Audio (`.raw`, `.bin`, `.cdr`, 44,1 kHz 16 Bit stereo). Groß-/Kleinschreibung egal.
- Gesucht in `$QRX_CDAUDIO`, sonst in `cdaudio`, `music` oder `cd` neben dem Programm, sonst
  im Programmordner selbst. Eine Tracknummer ohne Datei gilt als Datentrack (Track 1 immer).
- Unterstützt: open/close (auch Alias), play from/to mit notify (`MM_MCINOTIFY`), stop, pause,
  resume, seek, set time format (ms, MSF, TMSF), status (length, position, number of tracks,
  mode, media present, ready, current track, type track), getdevcaps, info.
- Abgespielt wird als 44,1-kHz-Stereo-Stimme im Host-Mixer, gefüttert vom Service-Thread.
- Ohne Trackdateien bleibt alles wie bisher: Das Öffnen schlägt fehl, die Spiele laufen stumm.
- Rippen von der eigenen CD z. B. mit `cdparanoia -B` oder ffmpeg; die Tracks gehören zur
  eigenen Spielkopie und werden nicht mitgeliefert.
- `QRX_MCI_LOG=1` protokolliert alle MCI-Aufrufe.

Geprüft mit GLQuake: open, set time format, status, play Track 2 mit notify, pause, resume.
Der gespeiste Datenstrom (22-kHz-Mono-Testton) kam als 440 Hz bei 44,1 kHz stereo an.

![Daytona USA](screenshots/daytona-race-qrxwin32.png)

![Gex](screenshots/gex-level-qrxwin32.png)

Shadows of the Empire, Stand 2026-12-08: Das Level „Battle of Hoth“ läuft mit dem aktuellen Build
vollständig auf der Host-GPU (Direct3D v1, Execute Buffers): Snowspeeder, AT-ATs, Himmel und
Schneegelände, im Interpreter auf dem Linux-Host etwa 5 bis 10 Bilder pro Sekunde. Zwei Punkte:

- Das Spiel löscht seinen Z-Puffer mit `Blt` und `DDBLT_DEPTHFILL` (0x02000000). Das wurde bisher
  ignoriert (`without source: ignored`, rund 1800 Mal pro Minute). Jetzt wird es auf der Host-GPU
  zu einem `D3DL_Clear` für den Z-Puffer und füllt auch den Gastspeicher der Z-Oberfläche.
- Das Spiel liest die Tastatur aus dem DirectInput-Puffer und wertet nur aus, was beim nächsten
  Bild noch gedrückt ist. Ein Skript-`key` drückt und lässt sofort los, damit startet das Level
  nicht. Mit `keydown 0x0D`, `wait 600`, `keyup 0x0D` startet es.

![Shadows of the Empire, Battle of Hoth](screenshots/shadows-hoth-qrxwin32.png)

Monster Truck Madness 1 und 2, Stand 2026-12-08: Die Menübilder hatten falsche Farben.
Die Spiele bauen ihre Identitätspalette aus `GetDIBColorTable` der eigenen 8-Bit-DIB-Section,
und das war ein Stub mit 0 Einträgen. Jetzt liefert es die Farbtabelle der DIB-Section, die im DC
ausgewählt ist (`qw_dib_getcolortable` in `win32/gdi.c`). Der Absturz von MTM2 bei `005d6dc1` tritt
nicht mehr auf: Die Trial lädt die Strecke und zeigt den Demo-Modus mit Rennen. Hellbender fliegt
ebenfalls ohne Absturz.

![Monster Truck Madness 2, Menü](screenshots/mtm2-menu-qrxwin32.png)

Descent 3 Demo 2, Stand 2026-12-08: Der Launcher läuft. Seine „Meldung“ ist die Frage nach
Updates und danach „unable to contact the server“, ohne Netz also richtig. „Play“ startet
`main.exe -launched` über Glide (für das Kind ein eigenes Skript mit `QRX_CHILD_SCRIPT`). Über
Hauptmenü, „New Game“ und TelCom-Briefing geht es ins erste Level. Dort waren die Wände zuerst
verrauscht und danach glatt, ohne Textur. Zwei Fehler in `full68k/qrx_hostapi_glide.c`:

- Gemeldet wurden zwei TMUs. Descent 3 legte dann Wandtextur und Lightmap in einen Durchgang, aber
  der Renderer bindet nur eine Textur je Dreieck (`grTexCombine` ist nicht umgesetzt). Jetzt wird
  eine TMU gemeldet, und das Spiel zeichnet in zwei Durchgängen.
- `grAlphaBlendFunction`: Die Werte 2 und 6 bedeuten als Quellfaktor `DST_COLOR` bzw.
  `ONE_MINUS_DST_COLOR`, als Zielfaktor `SRC_COLOR`. Beide Seiten wurden als `SRC_COLOR`
  gelesen, deshalb überschrieb der Lightmap-Durchgang (`DST_COLOR`, `ZERO`) die Textur.

Turok 2 (Glide 3) spielt danach unverändert.

![Descent 3 über Glide, erstes Level](screenshots/descent3-glide-level-qrxwin32.png)

## 3DMark99 MAX (Stand 2026-12-02)

Das Setup (InstallShield 5 in einem WinZip-Selbstentpacker) wurde mit `unzip` und `unshield`
entpackt und nach `C:\Program Files\3DMark99 Max` gelegt. Die Programmdaten liegen im Archiv
`3dmark.ras`, ein `data`-Ordner fehlt mit Absicht. Registriert wurde über den Dialog
„Register 3DMark“ (Name und Schlüssel per `settext`). Das Programm meldet „Congratulations! You have
just registered 3DMark 99 Max Pro“ und speichert beides in `QRXREG.TXT`.

Skript für den Lauf: `clickid 1061` (New 3DMark Benchmark), `clickid 1059` (Benchmark),
`waitfor Overall Score`. Eingestellt sind 800×600 in 16 Bit, 16-Bit-Z-Buffer, dreifacher Puffer und
die Pentium-III-Optimierungen, die 3DMark selbst wählt. Laufzeit auf dem Linux-Host: etwa 6,5 Minuten.
Ergebnis zuerst 141 3DMarks, mit GPU-Zeit auf der virtuellen Uhr (siehe 3DMark2000) 138.

![Ergebnis](screenshots/3dmark99-qrxwin32-score.png)

![Tests](screenshots/3dmark99-qrxwin32-tests.jpg)

Erste Reihe: Game 1 (Race), Game 2 (First Person), zweimal Fill Rate. Zweite Reihe: Texture
Rendering Speed. Dritte Reihe: Texture Filtering. Vierte Reihe: Bump Mapping (Emboss und Environment).

![Systeminfo](screenshots/3dmark99-qrxwin32-sysinfo.png)

Die Systeminfo meldet die CPU mit **200 MHz** (SSE, MMX). Das kommt von der neuen RDTSC (siehe unten).
Die Grafikkarte heißt „QRX ARMithlon host GPU“ und hat 16-, 24- und 32-Bit-Z-Buffer.

**Auch das ist keine Leistungsmessung.** 138 3DMarks und 171 CPU 3DMarks sind Werte eines
Interpreters mit Software-Renderer und virtueller Uhr. Sie zeigen, dass alles durchläuft.

| Datei | Fehler |
| --- | --- |
| `win32/kernel.c` | `argv[0]` war nur der Dateiname. 3DMark schneidet am letzten `\` ab und suchte dann „3dmark.exe\3dmark.ras“. Jetzt steht wie unter Windows der volle Windows-Pfad dort |
| `win32/kernel.c`, `win32/user.c` | RDTSC zählt jetzt Zeit (200 MHz, `qw_tsc`) statt Befehle. Mit der alten Kopplung an den Befehlszähler maß Final Reality „<33 MHz“, Rogue Squadron 0 MHz |
| `win32/files.c` | Liegt ein Programm unter „Program Files“, fehlte im Windows-Pfad ein Buchstabe („C:\rogram Files“). Im Wurzelverzeichnis von C: scheitert 3DMark an seiner Verzeichnisprüfung („Directory C: not found“) |
| `win32/user.c` | Neu: `ToolbarWindow32` und `msctls_statusbar32` in dem Umfang, den MFCs `CToolBar`/`CStatusBar` brauchen (Knöpfe, Teile und Maße werden gespeichert, Bitmaps noch nicht gezeichnet) |
| `win32/dx.c` | `EnumZBufferFormats` bot nur 16 Bit an; jetzt auch 24 und 32. `DDCAPS` aus DirectX 6 trägt `ddsCaps` (ZBUFFER, 3DDEVICE …) am Ende; ohne das legte der 3DMark-Treiber kein Z-Format an und stürzte ab. Die Objekttabelle hat 4096 statt 1024 Plätze, weil 3DMark weit über 1000 Mipmap-Surfaces gleichzeitig hält |
| `win32/gdi.c` | `FillRgn` und `CreateRectRgnIndirect` (Titelbildschirm zwischen den Tests) |
| `full68k/qrx_hostapi_d3d.c`, Backends | Der Texturcache hing an der Adresse des Surface-Objekts. Ein freigegebenes Objekt kam als neue Surface mit gleicher Generation zurück, und die Fill-Rate- und Bump-Mapping-Tests zeichneten mit einer alten schwarzen 4×4-Textur. Jetzt zählen auch Größe und Speicher. Die 2048 Einträge werden reihum wiederverwendet, statt danach gar keine Textur mehr zu liefern, und die Backends vergeben freigegebene Textur-IDs neu |
| `win32/user.c` | Headless-Snapshots stapeln Fenster jetzt in Z-Reihenfolge (zuletzt gezeigt oder aktiviert oben, eigene Fenster über ihrem Besitzer). Final Realitys Ergebnisdialog lag vorher unter dem Hauptdialog |
| Diagnose | `-v` protokolliert C++-Ausnahmen mit Typname und Meldung („C++ throw .PAVR_FileException_DirectoryNotFound@@ … "Directory C: not found"“). `QRX_TEX_DUMP_FROM=n`, und `QRX_D3D_TRACE` nennt die Maße der gebundenen Surface |

Nachträglich behoben: Die Schrift der Titelbildschirme war ein Fall des Texturcache-Fehlers oben.
Die abgeschnittenen Beschriftungen der Systeminfo und die leere Toolbar sind ebenfalls behoben
(siehe 3DMark2000). „Windows 5Service Pack 3“ ist 3DMarks eigene Formatierung, die nur Windows 9x
kennt; unter einem echten Windows XP zeigt es dasselbe.

## 3DMark2000 (Stand 2026-12-02)

Das Setup ist ein InstallShield-Webpaket: ein Microsoft-Cabinet im Anhang der EXE. `cabextract`
holt `data1.cab` heraus, `unshield` die Programmdateien. Installiert wurde nach
`C:\Program Files\MadOnion.com\3DMark2000`. Die Registrierung läuft wie bei 3DMark99 (Menü
„Register 3DMark“, Name und Schlüssel per `settext`); das Programm meldet „You have just registered
3DMark2000 Pro“. Skript: `clickid 1064` (Run Default Benchmark), `waitfor Overall Score`.

![Ergebnis](screenshots/3dmark2000-qrxwin32-score.png)

![Tests](screenshots/3dmark2000-qrxwin32-tests.jpg)

Erste Reihe: Game 1 (Helicopter), Game 2 (Adventure) in zwei Detailstufen, Fill Rate. Zweite und
dritte Reihe: Fill Rate (Single- und Multi-Texturing). Vierte Reihe: High Polygon Count / Texture
Rendering Speed, Bump Mapping und der letzte Titel („Tests completed 21 of 22“). Alle 22 Tests laufen
in 1024×768 mit 16 Bit (die Voreinstellung; die 32-Bit-Modi werden angeboten, 3DMark wählt aber 16 Bit).
Ergebnis: **83 3DMarks**. Laufzeit auf dem Linux-Host mit vier Render-Threads: knapp 13 Minuten.

Der letzte Test („Image Quality – Game“) spult die Spielszene ohne Zeichnen bis zum Zielbild vor;
dabei entstehen gut 27 000 leere Bilder. Das ist so gewollt.

| Datei | Fehler |
| --- | --- |
| `win32/dx.c` | `EnumDisplayModes` kannte weder 32 Bit noch 1024×768. 3DMark2000 bricht ohne seine Voreinstellung ab („can not use the default display settings“). Die neuen Modi stehen hinter der alten Liste, damit deren Einträge (GTA zählt sie ab) ihre Plätze behalten |
| `win32/dx.c` | Die DirectX-Objekte wachsen in Blöcken von 1024 bis 32768. 3DMark2000 hält über 4000 Mipmap-Stufen gleichzeitig; die feste Tabelle mit 4096 lief über. Ungenutzt belegt das 6 MB weniger als vorher |
| `win32/backend_headless.c`, Renderer | Die virtuelle Uhr zählte nur x86-Befehle; der Renderer des Hosts war für das Programm unendlich schnell. Der Fill-Rate-Test zeichnete so in seinen paar Sekunden über 17 000 Bilder in 1024×768 und brauchte Stunden. Jetzt zählt der Software-Renderer seine Pixel, und die Uhr rechnet sie mit `QRX_HG_MPIXELS` Millionen pro Sekunde an (Vorgabe 200, eine Grafikkarte von 1999; 0 schaltet es ab). Die GL- und Metal-Backends melden 0 |
| `win32/hle.c` | Der Gast-Heap fügte freigegebene große Blöcke nie zusammen. Bei 94 MB belegtem Speicher fanden 1,4 MB keinen Platz mehr („abnormal program termination“). Löcher liegen jetzt nach Adressen sortiert, verschmelzen mit ihren Nachbarn, und eines am Ende senkt die Obergrenze |
| `win32/hle.c`, `win32/dx.c` | Große DirectDraw-Surfaces liegen jetzt bei 0x80000000–0xBFFFFFFF, wie der Videospeicher in Win9x' gemeinsamem Bereich, statt im 512-MB-Heap des Programms. 3DMark2000 hält rund 250 MB Texturen. qrx-win64 (eigene Heap-Grenze) bleibt unverändert |
| `win32/dx.c` | Das letzte `Release` gab bei Direct3D-Objekten nichts frei; jeder Vertex-Buffer behielt seine Vertices für immer. Jetzt geben Vertex-Buffer und Textur-Schnittstellen ihren Speicher zurück |
| `full68k/qrx_hostapi_d3d.c` | `D3DTSS_TEXCOORDINDEX` von Stufe 0 wird beachtet. Game 2 zeichnet seine Grundtexturen aus dem zweiten UV-Satz; mit dem ersten kam der magentafarbene Rand der Textur-Atlanten auf den Schirm |
| `win32/user.c` | Toolbars zeichnen ihre Knöpfe aus der Bitmap von `TB_ADDBITMAP`. `SetParent` war ein leerer Stub; MFC hängt seine Toolbars damit in die Dockleiste, die deshalb leer und weiß blieb |
| `win32/gdi.c` | Ist ein einzeiliger Text etwas breiter als sein einzeiliges Feld (die Vorlagen sind auf MS Sans Serif ausgelegt, unsere Schrift ist bei manchen Wörtern breiter), bleibt er auf einer Zeile mit etwas engerem Zeichenabstand. Vorher brach er um und verlor den Rest („Processor“ statt „Processor Speed:“) |

![Systeminfo und Toolbar](screenshots/3dmark99-qrxwin32-sysinfo.png)

Offen: Die Image-Quality-Tests vergleichen mit Bildern früherer Läufe aus `C:\Quality` und finden
keine; das ist beim ersten Lauf normal. Der Pentium-III-Pfad von 3DMark2000 lehnt die CPU ab
(„Processor has no capabilities“) und rechnet mit D3D-Software-T&L.

## Messen in Echtzeit, fps und Original-Installer (Stand 2026-12-02)

### Zwei Uhren

Ohne weitere Einstellung läuft qrx-win32 headless auf einer **virtuellen Uhr**: 10 000 x86-Befehle
sind eine Millisekunde (ein Rechner mit etwa 10 MIPS), und seit 3DMark2000 kostet jedes Pixel des
Software-Renderers Zeit (`QRX_HG_MPIXELS`, Vorgabe 200 Mpixel/s). Diese Uhr ist reproduzierbar,
auf jedem Host liefert sie dieselben Werte. Sie sagt aber nichts darüber, wie schnell der Host
wirklich ist. Ergebnisse auf der virtuellen Uhr sind deshalb Werte einer gedachten Maschine.

Mit **`QRX_HL_REALTIME=1`** zählen die Programme dagegen die echte Zeit des Hosts. `timeGetTime`,
`QueryPerformanceCounter` und RDTSC laufen mit der Wanduhr, Wartezeiten im Skript sind echte
Wartezeiten. Die Benchmarks messen dann, was Interpreter und Software-Renderer auf diesem Host
wirklich schaffen. Das ist der realistische Modus. Auf dem Pi 4 und unter ARMithlon mit GPU wird so
gemessen.

**`QRX_FPS=1`** (oder `-v`) schreibt alle zehn Sekunden Programmzeit eine Zeile ins Protokoll:

```
qrx-win32: fps: 594 frames in 10.0 s program time = 59.40 fps, in 10.0 s real time = 59.40 fps
```

Gezählt werden die Bilder, die beim Host-Renderer ankommen (Present/Flip). Auf der virtuellen Uhr
stehen zwei verschiedene Werte da; ihr Verhältnis zeigt, wie viel schneller oder langsamer der Host
als die gedachte 10-MIPS-Maschine ist. Bei 3DMark2001 auf der virtuellen Uhr lagen die fps in
Echtzeit zwei- bis siebenmal höher als in Programmzeit.

### Ergebnisse in Echtzeit

Host: Linux-Container, 4 Kerne, Software-Renderer mit vier Threads (`QRX_HG_THREADS=4`), kein JIT.
Jeder Lauf allein auf der Maschine.

| Benchmark | virtuelle Uhr | Echtzeit (-O2, erste Messung) | Echtzeit (-O3 + PGO, Stand jetzt) | fps-Median (10-s-Fenster) |
| --- | --- | --- | --- | --- |
| Final Reality 1.01 | 67,56 Reality Marks | 44,45 | **83,68 Reality Marks** (2D 1,70, 3D 5,29, Bus 535) | 36 (3–60) |
| 3DMark99 MAX (800×600×16) | 138 3DMarks | 1029 | **1146 3DMarks**, 1858 CPU 3DMarks | 15 |
| 3DMark2000 (1024×768×16) | 83 3DMarks | 504 | **639 3DMarks** | 3,5 |
| 3DMark2001 SE (1024×768×32, DXTC) | – | 398 (ohne DXTC, mit Fehlern) | **535 3DMarks** | 6 (0,1–18) |

Die Werte von 3DMark99 und 3DMark2000 in Echtzeit liegen sechs- bis achtmal über denen der virtuellen Uhr: Der Host
interpretiert schneller als 10 MIPS. Final Reality liegt darunter, weil seine 2D-Tests fast nur
CPU messen und die virtuelle Uhr dort großzügiger war. Zur Einordnung: 1029 3DMarks in 3DMark99
entsprechen etwa einem Pentium II mit einer Voodoo2 oder Riva TNT; 504 3DMarks in 3DMark2000
etwa einer Voodoo3 auf einem langsamen Pentium II. Im Spiel zeigen die Tests von 3DMark2001 ihre
eigene fps-Anzeige oben rechts (Car Chase 18, Dragothic 18, Lobby 18 fps im Bild unten).

![Final Reality in Echtzeit](screenshots/finalreality-qrxwin32-results-realtime.png)

![3DMark99 in Echtzeit](screenshots/3dmark99-qrxwin32-score-realtime.png)

![3DMark2000 in Echtzeit](screenshots/3dmark2000-qrxwin32-score-realtime.png)

### 3DMark2001 SE

Installiert aus dem offiziellen Setup (Schlüssel über „Register“, Version 330 Pro). Alle Spieltests
(Car Chase, Dragothic, Lobby, je Low und High Detail), Fill Rate, High Polygon Count, Vertex Shader
und Point Sprites laufen durch; Nature, Bump Mapping und die Pixel-Shader-Tests meldet 3DMark
richtig als „Not supported by hardware“, weil die Engine keine Pixel Shader anbietet.

![Tests](screenshots/3dmark2001-qrxwin32-tests.jpg)

Ergebnis in Echtzeit, mit den Standardeinstellungen (1024×768, 32 Bit, DXT-komprimierte Texturen):
**535 3DMarks** (Build mit -O3 und PGO).

![Ergebnis](screenshots/3dmark2001-qrxwin32-score-realtime.png)

| Test | Wert |
| --- | --- |
| Game 1 Car Chase, Low / High Detail | 8,3 / 0,5 fps |
| Game 2 Dragothic, Low / High Detail | 12,4 / 6,4 fps |
| Game 3 Lobby, Low / High Detail | 10,6 / 4,3 fps |
| Fill Rate Single / Multi-Texturing | 120,1 / 113,6 MTexel/s |
| High Polygon Count, 1 / 8 Lichter | 4,1 / 3,9 MTriangles/s |
| Vertex Shader | 8,9 fps |
| Point Sprites | 1,7 MSprites/s |

Der Weg dorthin:

1. **Kein Score („1.$ fps“).** So schreibt Microsofts C-Bibliothek unendlich mit einer
   Nachkommastelle. 3DMark2001 misst die Dauer jedes Tests ein zweites Mal über `GetSystemTime` und
   `SystemTimeToFileTime` (Schutz gegen verstellte Zeitgeber), und dieser Wert ersetzt die Zeit des
   Testtimers. `SystemTimeToFileTime` war ein Stub mit festem Datum, die Dauer also 0. Jetzt rechnen
   `SystemTimeToFileTime` und `FileTimeToSystemTime` richtig, und die Systemzeit läuft mit der
   Programmuhr (Startzeit des Hosts plus Programmzeit). Erster Score: 398.
2. **„Not run using default settings“.** Die Voreinstellung von 3DMark2001 sind DXT1- und
   DXT3-komprimierte Texturen. Die Engine kennt jetzt DXT1 bis DXT5 (`CheckDeviceFormat`, Blockgrößen
   beim Sperren und Kopieren, Dekodierung beim Hochladen). Die komprimierten Texturen erzeugt das
   Setup selbst: Es ruft `TextureCompressor.dll` auf, das `original-textures.ras` über Direct3D in ein
   46 MB großes `textures.ras` umwandelt. Weil das InstallShield-6-Setup noch nicht läuft (siehe unten),
   übernimmt das `tools/qrx86/retrobench/texconv-3dmark2001.c`, ein kleines Win32-Programm, das die
   DLL genauso aufruft. Dafür brauchte die DLL `IDirect3DResource8::GetDevice` und
   `d3d8!DebugSetMute`, 3DMarks D3DX danach `GetDirect3D`, `GetDisplayMode` und weitere Get-Methoden.
3. **Schwarze Bilder ab dem Point-Sprite-Test.** Punktlisten (und Linien) zeichnete die Engine gar
   nicht. Jetzt werden Punkte zu Quadraten (Größe, Skalierung, Sprite-Koordinaten), Linien zu ein Pixel
   breiten Vierecken, und 65 535 Sprites in einem Aufruf in Teilen. Vorher kamen 505 MSprites/s heraus.
4. **Render to Texture direkt.** Der Software-Renderer zeichnet bei `SetRenderTarget` auf eine Textur
   jetzt in deren Pixel (mit eigenem Tiefenpuffer), statt das ganze Bild beiseite und zurück zu
   kopieren (`qrx_hg_render_target`, optional; GL und Metal kopieren weiter).

Offen: Car Chase High Detail liegt bei 0,5 fps. Das Profil zeigt dort reine CPU-Last: 60 % Interpreter,
22 % x87-FPU (die Fahrphysik). Der Interpreter schafft auf diesem Host 20–70 MIPS, ein Pentium III
etwa 500; Feinarbeit an `fpu_exec` brächte höchstens 2 % und liegt unter der Messstreuung. Mehr bringt
hier nur ein x86-JIT für den Host (der vorhandene JIT erzeugt m68k-Code).

### Performance

Gemessen mit einem festen Ablauf auf der virtuellen Uhr (3DMark99 bis zum Score; der Score und das
letzte Bild sind bei allen Builds bitgleich, nur die Wanduhrzeit zählt):

| Build | Wanduhrzeit |
| --- | --- |
| -O2 (bisher) | 274–287 s |
| -O2, `decode_modrm` inline | 286–287 s (verworfen) |
| -O3 | 264 s |
| -O3 + PGO (trainiert mit 3DMark2000 und 2001) | 245 s |

`build-host.sh` baut jetzt mit -O3; PGO über `QRX_PGO=gen|use` und `QRX_PGO_DIR`. Dazu Render to
Texture ohne Kopien und DXT-Texturen; zusammen steigen die Echtzeitwerte um 13 bis 88 %.

| Datei | Fehler |
| --- | --- |
| `win32/compat.c` | Dienste (`OpenSCManagerA` …), `cfgmgr32`, `setupapi` als Stubs; Versionsressourcen der DirectX-DLLs (4.09.00.0904) in den Tabellen 040904E4 und 040904B0; NT-Registry mit CPU-Schlüsseln; `IsProcessorFeaturePresent` passend zur CPU. Ohne das meldete 3DMark „NoDirectX8“ oder „no MMX“ |
| `win32/hle.c` | BIOS-ROM bei 0xC0000–0xFFFFF, nur lesbar (die Systeminfo liest das BIOS-Datum) |
| `win32/dx.c` | Platzhalter für `CLSID_DirectMusic` (sonst hält 3DMark DirectX für Version 6), `DirectInput8Create` mit DirectInput-8-Geräten |
| `full68k/qrx_hostapi_d3d.c` | Direct3D 8: `GetType`, `CreateVertexShader` mit Deklaration als FVF, `SetRenderTarget` auf Texturen, Hardware-T&L-Caps (8 Lichter) |
| `full68k/qrx_hostapi_d3d.c` | DXT1–5, Punkt- und Linienlisten, `GetDevice`, `GetDirect3D`, `GetDisplayMode`, Render- und Texture-Stage-State-Caches, `GetTransform`, `MultiplyTransform`, `GetViewport`, State-Blocks, `CreateRenderTarget`, `CreateDepthStencilSurface`, `GetDesc` der Puffer, `GetContainer`; Render to Texture ohne Kopien |
| `win32/user.c` | `SysListView32` im Report-Stil: Spalten, Zeilen und Texte werden gehalten und als Tabelle gezeichnet, mit `-v` protokolliert |
| `win32/kernel.c`, `compat.c`, `extra.c` | `SystemTimeToFileTime`/`FileTimeToSystemTime` rechnen echt; `GetSystemTime`, `GetLocalTime` und `GetSystemTimeAsFileTime` folgen der Programmuhr. Vorher war jede Testdauer 0 und jedes Ergebnis unendlich |

### Original-Installer

Alle Benchmarks wurden jetzt auch mit ihrem unveränderten Setup installiert, statt die Archive mit
`unshield` und `cabextract` auszupacken. Installer brauchen die echte Uhr (`QRX_HL_REALTIME=1`):
Auf der virtuellen Uhr springt die Zeit beim Warten, und InstallShields Engine gibt auf, bevor ihr
Hilfsprogramm gestartet ist. Kindprozesse (Setup.exe startet die InstallShield-Engine als eigenen Prozess)
bekommen über `QRX_CHILD_SCRIPT="name=skript;…"` eigene Skripte.

| Setup | Ergebnis |
| --- | --- |
| Final Reality 1.01 (InstallShield 3) | installiert vollständig |
| 3DMark99 MAX (WinZip-Selbstentpacker + InstallShield 5) | installiert vollständig, auch mit der Dateisperre (148 Dateien, wie vorher; `_ISDEL` wartet jetzt, bis die Engine fertig ist); die Dateien gleichen der Handinstallation (plus `Uninst.isu`). Neu: Entpacker für WinZip-SFX (Deflate) in `win32/ne.c` |
| 3DMark2000 (InstallShield-Webpaket, IS5) | installiert vollständig bis „Setup Complete“ (Bild unten). Vorher stürzte die Engine nach der Registrierungsseite ab: `_ISDEL.EXE` hatte ihre `_WUTL951.DLL` gelöscht, während sie lief. Jetzt halten laufende Programme und geladene DLLs eine Sperre, und Löschen, Umbenennen oder Schreiben schlägt fehl wie unter Windows |
| 3DMark2001 SE (InstallShield 6) | Setup.exe und `IKernel.exe` reden über COM zwischen zwei Prozessen (Abschnitt unten). **installiert vollständig** bis „InstallShield Wizard Complete“, mit Texturkonvertierung über Direct3D 8. 105 der 106 Programmdateien sind bytegleich mit der Referenzinstallation, `textures.ras` (45 MB) gleich groß mit gleichen Texturdaten (siehe unten) |

![3DMark2000-Setup](screenshots/3dmark2000-qrxwin32-setup-complete.png)

Für die Installer neu: `LZCopy`, `VerInstallFileA` (legt den Zielordner an), `FindResourceExA/W`,
`EnumFontFamiliesExA`, `winspool` (`EnumPrintersA`, `EnumPortsA`, `OpenPrinterA`),
`CoFreeUnusedLibraries`; `LoadLibrary` mit vollem Pfad findet die Datei unabhängig von der
Schreibweise.

## x86-JIT im Host-Build und COM zwischen Prozessen (Stand 2026-12-02)

### x86-JIT für den Host (AArch64, Raspberry Pi 4/5)

`build-host.sh` übersetzt auf AArch64 mit `QRX86_HOST_JIT=1` und bindet den x86→AArch64-JIT von
ARMithlon ein (`full68k/qrx86_hostjit.c`). Bisher lief der nur hinter der Tür des 68k-Gasts.
`tools/qrx86/retrobench/qrx86core_hostjit.c` gibt ihm, was die Tür ihm sonst gibt: die CPU, leere
Schreibsperren des 68k-Speichers, API-Thunks über den Interpreter. Er läuft in Scheiben von
`X86_YIELD_INTERVAL` Befehlen, damit Timer-Rückrufe und Threads drankommen wie im Interpreter.
Selbstmodifizierender Code wird über die Seitenmarke `X86_PG_CODE` erkannt. `QRX86_NOJIT=1`
schaltet zurück auf den Interpreter.

Ein Fehler beim Zuschnitt der Scheiben ließ den Befehlszähler und damit die virtuelle Uhr springen
(Zeiten wie 429 496 ms, das Programm hing). Jetzt setzt `sa_slice` Zähler und Restbudget immer
zusammen.

Gemessen unter qemu-aarch64 (emuliert also auch den Host-Code; auf dem Pi ist der Abstand größer),
3DMark99 je 1500 s Wanduhrzeit:

| | Programmzeit | Bilder |
| --- | --- | --- |
| Interpreter (`QRX86_NOJIT=1`) | 81 s | 65 |
| JIT | 138 s | 800 |

Ein Rechen-Mikrotest (`jt.exe`) läuft mit JIT 3,8-mal so schnell.

### COM zwischen Prozessen: das InstallShield-6-Setup von 3DMark2001 SE

Setup.exe startet `IKernel.exe -Embedding` als lokalen COM-Server und steuert ihn über sechs
Schnittstellen. IKernel ruft über Objekte von Setup.exe zurück (Dialoge, Fortschritt). Beide EXEs
liegen fest bei 0x400000, also laufen sie als zwei qrx-win32-Prozesse. Neu in `win32/com.c` und
`win32/compat.c`:

- Aufrufe über eine Socket-Verbindung zwischen den Prozessen, mit Proxies und Stubs aus der
  Typbibliothek (Parameter, `[out]`, `[retval]`, BSTR, VARIANT, SAFEARRAY auch als Referenz,
  Schnittstellenzeiger in beide Richtungen).
- Echte `ITypeLib`/`ITypeInfo` aus den TYPELIB-Ressourcen des Programms und seiner DLLs, auch
  mehrere Bibliotheken: `GetTypeInfoOfGuid`, `GetFuncDesc`, `GetIDsOfNames`, `Invoke` (IDispatch
  über die Vtable) und weitere. `LoadTypeLib`/`LoadRegTypeLib` finden sie.
- `CoGetClassObject` mit In-Process-Servern (`InprocServer32` über `LoadLibrary` und
  `DllGetClassObject`) und `CoRegisterClassObject`; `rpcrt4`-Stubs für `objectps.dll`.
- `GetModuleFileName` für DLLs liefert ihren Windows-Pfad. Vorher registrierte `ctor.dll` die EXE
  statt sich selbst als `InprocServer32`.
- OLE-Automatisierung: `VariantChangeType` (Objekte, BYREF, NULL), `VariantCopy` kopiert Arrays,
  BSTRs und Objekte tief, `VariantClear` gibt sie frei, `VariantCopyInd`, `DispGetParam`,
  `SafeArrayRedim`. Zuvor kopierte `VariantCopy` ein Array nur flach, und IKernel kopierte später ein
  schon freigegebenes Array (Anforderung über 0xFAFAFB00 Bytes).
- Fürs Setup außerdem: Atome, Fenstereigenschaften (`SetProp`/`GetProp`), `SetWindowRgn`,
  `FlushInstructionCache` (ATL-Thunks), OLE-Streams, `CLSIDFromProgID`.
- Kindprozesse starten dieselbe Variante wie der Elternprozess (`qrx-win32-hg` startet
  `qrx-win32-hg`), damit sie Direct3D haben.

Ergebnis: Das Setup läuft durch Lizenz, Zielordner, Zusammenfassung, Kopieren und
Texturkonvertierung bis „InstallShield Wizard Complete“, in etwa 25 Minuten Echtzeit auf diesem
Host. 105 der 106 Programmdateien sind bytegleich mit der Referenzinstallation, dazu die
InstallShield-Engine unter `Common Files`.

![3DMark2001-SE-Setup: Lizenz](screenshots/3dmark2001-qrxwin32-is6-license.png)
![3DMark2001-SE-Setup: Zusammenfassung vor dem Kopieren](screenshots/3dmark2001-qrxwin32-is6-summary.png)

Der letzte Schritt ist die Texturkonvertierung: `texturecompressor.dll` aus dem Setup erzeugt mit
Direct3D 8 `textures.ras` (45 805 976 Bytes, DXT). Dafür musste IKernel als `qrx-win32-hg` laufen:
Kindprozesse starten jetzt dieselbe Variante wie der Elternprozess, vorher fehlte dort Direct3D
(„DirectX 8 or better not installed“). Die erzeugte Datei ist so groß wie die der Referenz; die
3 937 abweichenden Bytes liegen alle in den ersten 64 KB (Kopf und Verzeichnis), die Texturdaten sind
gleich.

Dabei fiel ein zweiter Fehler auf: Lebte im Prozess ein zweiter Guest-Thread, nahm `qw_be_wait`
Klicks und Tasten zwar an, wartete danach aber bis zum Ablauf seiner Frist weiter (bis 1000 s). Die
Mausnachrichten lagen so in der Schlange, und Seiten wie die Lizenzseite reagierten nicht. Jetzt
kehrt das Warten zurück, sobald eine Eingabe verarbeitet wurde (`win32/threads.c`). Das Setup
ist dadurch auch viel schneller.

![3DMark2001-SE-Setup: fertig](screenshots/3dmark2001-qrxwin32-is6-complete.png)

Die so installierte Fassung läuft den Standardlauf ohne Eingriff durch, ohne den Hinweis „Not run
using default settings“: Die Texturen aus dem Setup werden angenommen. Echtzeit, gleicher Build
(-O3, ohne PGO), gleicher Host:

| Installation | 3DMarks | Car Chase Low | Car Chase High | Dragothic Low | Dragothic High | Lobby Low | Lobby High |
| --- | --- | --- | --- | --- | --- | --- | --- |
| eigenes Setup (IS6, COM zwischen Prozessen) | 420 | 5,3 | 0,2 | 10,3 | 5,7 | 7,8 | 3,4 |
| Referenz (`unshield` + `texconv-3dmark2001.c`) | 434 | 6,0 | 0,2 | 10,7 | 5,6 | 7,9 | 3,5 |

Der Unterschied liegt in der Streuung von Echtzeitläufen (einzelne Tests schwanken in beide
Richtungen). Die 535 3DMarks weiter oben kamen mit PGO zustande.

![3DMark2001 SE nach eigenem Setup](screenshots/3dmark2001-qrxwin32-is6-score.png)

## Zehn Windows-Spieledemos 1995–2000 über ihre eigenen Installer (Stand 2026-12-09)

Zehn weitere Demos, jede über ihr eigenes Setup installiert (16-Bit-Installer über `win32/ne.c`,
InstallShield, CAB-Selbstentpacker, ARJ). FIFA 96 und die Need-for-Speed-SE-Demo waren als
Download nicht aufzutreiben; NFS II SE steht für die Reihe. Alles läuft im Interpreter
(`qrx-win32-hg`, Linux-Host, Software-Host-GPU).

| Demo (Jahr) | Installer | Spiel | Stand |
|---|---|---|---|
| Microsoft Soccer (1996) | läuft durch | startet, Menü | Menühintergrund schwarz (offen) |
| Diablo (1996) | läuft durch | spielbar | Dialoge grau statt Bitmap (offen) |
| NBA Jam Extreme (1996) | läuft durch | Spiel, ~28 fps | gut |
| Final Fantasy VII (1998) | läuft durch | Absturz im Spielcode bei `0x43079c` | offen |
| Blood II (1998) | läuft durch | Launcher und Level, ~2 fps | langsam, aber korrekt |
| Age of Empires Trial (1997) | läuft durch | Kampagne „Bronze Age Art of War“, ~120 fps | Klicks auf die untere Knopfleiste kommen nicht an (Tab/Enter geht) |
| Need for Speed II SE (1997) | 16-Bit-SFX über `ne.c` | Intro und Menü | „Race“ startet nicht (offen) |
| Earthworm Jim SE (1996) | zwei DOS-ARJ-Selbstentpacker (`ewjdemo.exe`, `EWJFILES.EXE`) über qrx-win32 | über `WORMLOAD.EXE` → „Play“ spielbar (DisplayDib 320×200) | gut |
| Road Rash (1996, deutsch) | Zip ohne Setup | Spritztour „Die Halbinsel“, ~28 fps | „MIDI Fehler“ ohne AWE32 (wie auf echter Hardware) |
| MS International Football 2000 (1999) | CAB-SFX, EULA, Ordner, Desktop-Icon | D3D-Treiberdialog, Hauptmenü, 60 fps | Menüauswahl reagiert noch nicht |

Korrekturen dafür:

- **16-Bit-Selbstentpacker** (NFS II SE) über den NE-Lader; Pfade in verschiedener
  Groß-/Kleinschreibung und Dateizeiten bei `FindFirstFile`.
- **DOS-ARJ-Selbstentpacker** in `win32/ne.c` (`qw_dos_sfx`): ein DOS-Programm mit ARJ-Archiv
  entpackt sich wie unter DOS in seinen Ordner (Methoden 0–3, CRC-32 je Datei), danach endet
  qrx-win32 mit 0. Earthworm Jim: `ewjdemo.exe` liefert `EWJFILES.EXE` und `README.WRI`,
  `EWJFILES.EXE` die 15 Spieldateien, byte-gleich mit `arj x`.
- **`GetTempPathA`** liefert wie Windows 95 `C:\WINDOWS\TEMP\` (vorher `C:\`, die W-Variante
  hatte es schon). Der Lader von Earthworm Jim kopiert das Spiel dorthin und startet es.
- **Dateizuordnungen**: Age of Empires schließt das Datei-Handle vor `MapViewOfFile`; die Ansicht
  liest jetzt über den Host-Pfad der Zuordnung. `VirtualFree(MEM_DECOMMIT)` auf eine Dateiansicht
  nullte die DRS-Daten (Mauszeiger) und wird jetzt abgelehnt. `UnmapViewOfFile` gibt die Ansicht
  frei, `CloseHandle` die Zuordnung.
- **MSVFW32** (`ICInfo`, `MCIWndCreate`) als Stubs, `IDirectDrawSurface::GetClipper`.
- **Nachrichten je Thread**: Fenster gehören dem Thread, der sie erzeugt hat; `GetMessage` eines
  zweiten Threads nimmt dem Hauptthread keine Fensternachrichten mehr weg (Road Rash).
  `PostThreadMessage` ist umgesetzt (vorher Stub, der Hauptthread wartete ewig auf den
  Musik-Thread), `WM_QUIT` gilt je Thread.
- **`GetWindowWord`/`SetWindowWord`** auf den Extra-Bytes (vorher immer 0: Road Rash wählte
  Strecke 0, die in der Demo fehlt).
- **RichEdit** (`RichEdit`, `RichEdit20A/W`) als Edit-Control mit `EM_STREAMIN`: RTF wird über
  den Callback des Programms gelesen und als Text angezeigt (EULA des MSIF-Setups).
- **`IDirectSound3DListener`** am primären Puffer (MSIF prüft das Ergebnis nicht).
- **`IDirectDrawGammaControl`** mit eigener Vtable statt der Surface selbst; vorher landete
  `SetGammaRamp` auf einer Surface-Methode mit anderer Argumentzahl und verschob den Stack.
- **`IDirect3DDevice2/3/7::GetDirect3D`** liefert das erzeugende Direct3D-Objekt (vorher Stub
  ohne Ausgabewert). **`GetRenderTarget`** zählt jetzt eine Referenz hoch; das `Release` des
  Spiels gab sonst den Backbuffer frei, und sein Platz wurde mit einem anderen Objekt belegt.
- Früher in dieser Reihe: gepuffertes `mmio`, `GetRegionData`, D3D-`QueryInterface`,
  Registry-Pfade, `CoGetMalloc`, kooperatives Fenster bei DirectDraw.

Hinweis zu den Bildern: Im Headless-Build zeigen die Fenster-Snapshots den DirectDraw-Speicher,
nicht das Bild der Host-GPU. Bei MSIF sind sie deshalb weiß. Das GPU-Bild kommt mit
`QRX_HG_CAPTURE`/`QRX_HG_CAPTURE_EVERY`; auf SDL/KMS sieht man es direkt.

![Age of Empires Trial](screenshots/aoe-trial-qrxwin32.png)

![Road Rash](screenshots/roadrash-qrxwin32.png)

![Earthworm Jim SE](screenshots/ewj-se-qrxwin32.png)

![MS International Football 2000, Hauptmenü](screenshots/msif2000-trial-qrxwin32.png)

Lizenz: Die Demos selbst liegen nicht im Repository. Ihre Lizenzen erlauben die eigene Kopie,
nicht die Weitergabe; für eine Distribution ist ein Ladeskript mit Quelle und SHA-256 vorgesehen.

## Windows-Spieledemos 2001–2005 über ihre eigenen Setups (Stand 2026-12-09)

Je fünf Demos pro Jahr, jede über ihr eigenes Setup installiert: InstallShield (16-Bit-IS3,
IS5/6, ExeBuilder-SFX), Inno Setup, NSIS, WinRAR-SFX, Gentee und Wise. Alles läuft im
Interpreter (`qrx-win32-hg`, Linux-Host, Software-Host-GPU), die Bilder unten kommen aus
`QRX_HG_CAPTURE`.

| Jahr | Demo | Installer | Spiel |
|---|---|---|---|
| 2001 | Red Faction | läuft durch | im Level |
| 2001 | Project Eden | läuft durch | im Level |
| 2001 | Out of the Park Baseball 3 | läuft durch | läuft |
| 2001 | Kohan | läuft durch | schwarzes Bild (Render-Thread, offen) |
| 2001 | Star Wars: Battle for Naboo | ExeBuilder-SFX + 16-Bit-IS3 | kopiert noch keine Dateien (offen) |
| 2002 | Tony Hawk's Pro Skater 3 | läuft durch | spielbar (Foundry), Schatten noch hell |
| 2002 | Hyperspace Delivery Boy | läuft durch | Hauptmenü |
| 2002 | Moonbase Commander | läuft durch | Titelbild |
| 2002 | Space Empires IV Gold | läuft durch | Menü, hängt danach (offen) |
| 2002 | Dungeon Siege | – | Ersatz gesucht (Archiv nicht erreichbar) |
| 2003 | Smugglers 3 | läuft durch | spielbar |
| 2003 | ThinkTanks | läuft durch | Signaturprüfung schlägt fehl (offen, kein Umgehen) |
| 2003 | Candy Crisis | läuft durch | Kopierschutz-Wrapper, wird nicht umgangen |
| 2003 | Herr der Ringe: Die Rückkehr des Königs, Live for Speed | – | noch nicht getestet |
| 2004 | Ford Racing 3 | WinRAR-SFX, Launcher, IS6 | spielbar (Rennen, Rundenzeit); Shader fehlen |
| 2004 | Jets'n'Guns 2 | läuft durch | spielbar (Intro, Shop, Level) |
| 2004 | Gish | Gentee | OpenGL-Menü, Spielerauswahl |
| 2004 | Crimsonland | läuft durch | Reflexive-Kopierschutz lehnt ab, wird nicht umgangen |
| 2004 | Street Hacker | Inno läuft durch | braucht .NET |
| 2005 | Geneforge 3 | läuft durch | spielbar (Tutorial) |
| 2005 | Lugaru | läuft durch | Menü, Benutzer, Karte; Absturz beim Laden des Tutorials (offen) |
| 2005 | Weird Worlds | läuft durch | spielbar (Launcher, Space Dock, Galaxiekarte, Handel) |
| 2005 | Coffee Tycoon | NSIS läuft durch | Packer (Stufe 5) bricht ab (offen) |
| 2005 | Cosmic Bugs | Inno läuft durch (Reflexive-Hülle, Inno, Assistent bis „Fertig“) | Reflexive-Signatur passt nicht zur Datei, wird nicht umgangen |

Korrekturen dafür (Auswahl):

- **Installer**: ExeBuilder-SFX mit einer ZIP je Datei, INI-Werte in Anführungszeichen,
  editierbare Comboboxen, Combobox-Klasse für Delphi-Superklassen (Inno 4), `SHFileOperation`,
  `ShellExecuteEx`, `SHBrowseForFolder`. NSIS-Dialoge: `WM_INITDIALOG` gibt das FALSE der
  Dialogprozedur weiter (sonst bekam „Zurück“ den Fokus), versteckte `DS_CONTROL`-Seiten
  nehmen keinen Fokus, Return/Escape gehen an den äußeren Dialog, `WM_NEXTDLGCTL`,
  `DM_SETDEFID`, Nachrichten an zerstörte Fenster werden verworfen. NT-Token mit
  Administratorgruppe für Setups, die Adminrechte prüfen.
- **OpenGL**: Display-Listen (`glGenLists` … `glCallLists`) werden an der Host-API-Tür
  aufgezeichnet; GLU (`gluPerspective`, `gluOrtho2D`, `gluBuild2DMipmaps`). Lugaru zeigt
  damit seine Schrift.
- **Direct3D 9**: Vertex-Deklarationen als FVF, Shader-Objekte, State-Blocks, Render-Targets
  (Ford Racing 3, THPS3 über D3D8/9).
- **DirectInput/DirectSound 8**: DI8-Gerätetypen, Mausknöpfe in einer Warteschlange,
  `DirectSoundCreate8`, Capture-Geräte melden „kein Gerät“ (FMOD).
- **Laufzeit**: CryptoAPI (MD5/SHA-1/RSA-Verify, echt geprüft), statisches TLS,
  `VirtualQuery` mit `AllocationBase`, MCI für WAV/MP3, Winsock ohne Netz, MSVC-RTTI,
  msvcrt-`ctype`, `_except_handler3`, `__CxxFrameHandler`.
- **Startumgebung wie Windows XP**: Der Einsprungpunkt kehrt in das Abbild von kernel32
  zurück (Packer suchen kernel32 von dieser Adresse aus), `RTL_USER_PROCESS_PARAMETERS` am
  PEB, CPU-Fehler werden zu SEH-Ausnahmen (Zugriffsfehler, Division, `INT3`, `UD2`,
  privilegierte Befehle), `SLDT/STR/VERR/VERW/SGDT/SIDT/SMSW` liefern XP-Werte.
  `QRX_FAULT_DUMP=datei` schreibt Register und Code an den ersten Ausnahmen.

Kopierschutz und Lizenzprüfungen (ThinkTanks, Candy Crisis, Crimsonland, Cosmic Bugs) werden
nicht umgangen. Wo sie scheitern, wird nur geprüft, ob ein Emulationsfehler die Ursache ist.
Bei Cosmic Bugs (Reflexive Arcade) zeigt `QRX_CRYPT_DUMP`: Das Programm hasht genau die ersten
970 752 Bytes von `ReflexiveArcade.dll` (die Datei ohne ihren 70-Byte-Signaturanhang), und das
MD5 darüber stimmt. Die RSA-Signatur entschlüsselt sauber (PKCS#1), enthält aber einen anderen
Digest. Die Datei passt also wirklich nicht zur Signatur; die Archivkopie ist vermutlich
verändert.

![Ford Racing 3](screenshots/fordracing3-race-qrxwin32.png)

![Tony Hawk's Pro Skater 3](screenshots/thps3-foundry-qrxwin32.png)

![Jets'n'Guns 2](screenshots/jetsnguns2-level-qrxwin32.png)

![Geneforge 3](screenshots/geneforge3-ingame-qrxwin32.png)

![Weird Worlds](screenshots/weirdworlds-ingame-qrxwin32.png)

Lizenz: Die Demos liegen nicht im Repository; ihre Lizenzen erlauben die eigene Kopie, nicht
die Weitergabe.

## Windows-Spieledemos 2006 und Windows Installer aus ReactOS (Stand 2026-12-09)

Jede Demo wurde mit ihrem eigenen Setup installiert, wie bei den Jahren davor.

| Demo (2006) | Setup | Installation | Spiel |
|---|---|---|---|
| Barrow Hill | NSIS 2.14 | vollständig (Lizenz, Zielordner, 125 MB entpackt, Finish) | noch nicht gestartet |
| Gunwing | Inno Setup (Kindprozess) | vollständig bis „Completing“ | noch nicht gestartet |
| Kudos | Inno Setup | vollständig | startet, Direct3D 7 mit D3DX, Menü wird gezeichnet; Texte und Hintergrund fehlen noch |
| Mad Tracks | NSIS | vollständig | läuft am Schutz vorbei bis in den D3D9-Start, bricht dann mit einer Ausnahme ab |
| ÜberPong | Spoon Installer | Administratorprüfung bestanden, hängt bei Datei 24 von 25 | – |
| MX vs ATV Unleashed | InstallShield 10.5 + MSI | Starter läuft mit ReactOS-`msi.dll` bis zum ersten Dialog | – |

Was dafür in qrx-win32 dazukam:

- **Windows Installer aus ReactOS.** Statt einer eigenen MSI-Engine lädt qrx-win32 `msiexec.exe`,
  `msi.dll`, `cabinet.dll`, `sxs.dll` und `mspatcha.dll` aus ReactOS 0.4.15 (Wines MSI, LGPL) als
  gewöhnliche PE-Dateien. Gesucht werden sie zuletzt in `QRX_REACTOS_DIR`, unter AROS in
  `SYS:WINDOWS/ReactOS`. Das ISO liegt in `upstream/reactos/0.4.15`, die Dateien stehen in
  `reactos/reactos.cab`. `msiexec /?` zeigt bereits seinen Hilfedialog.
- **`wbridge.c`:** etwa 90 Unicode-Funktionen, die `msi.dll` braucht. Die meisten laufen über die
  vorhandenen ANSI-Funktionen: Registry, INI-Dateien, Pfade, Laufwerke, Benutzer- und Rechnername.
  Damit nutzen W- und A-Aufrufe jetzt dieselbe Registry (`QRXREG.TXT`). Vorher führten die
  W-Funktionen in `kernel.c` eine zweite, nur im Speicher liegende Registry.
  Dazu kommen `IsWow64Process`, `RtlGetVersion`, `RtlComputeCrc32`, `RtlImageNtHeader`,
  `GlobalMemoryStatusEx`, `GetTickCount64`, die breiten msvcrt-Stringfunktionen und RPC-Stubs.
  Benutzerdefinierte Aktionen meldet der RPC-Stub als „kein Server“.
- **DirectDraw:** DXT1–DXT5 als FOURCC-Oberflächen. Das Programm sieht beim Lock die Blöcke, beim
  Unlock dekodiert qrx-win32 sie nach ARGB. `EnumTextureFormats` meldet DXT1/3/5.
  `IDirect3D7::QueryInterface` liefert das DirectDraw-Objekt, aus dem das Gerät kam, wie es D3DX 7
  erwartet. `QRX_DXT_DUMP=Verzeichnis` schreibt die ersten dekodierten Texturen als PPM.
- **Fenster:** Eine ANSI-Fensterprozedur bekommt in `WM_NCCREATE`/`WM_CREATE` eine CREATESTRUCTA.
  Der InstallShield-Starter liest den Namen seiner GIF-Ressource aus dem Text eines Dialogelements.
- **INI-Dateien:** `GetPrivateProfileSection` liefert `Schlüssel=Wert` ohne Leerzeichen um das `=`,
  wie Windows. Kudos liest so seine 96 Spielkonstanten.
- **Sonstiges:**
  - SEH: Der Exception-Record wird beim Rücksprung eines Handlers aus dem eigenen Schutzrahmen
    gelesen, nicht vom Stapel.
  - `SHFOLDER.dll` ist ein Alias von shell32.
  - WinINet meldet „offline“.
  - `C:\Program Files` existiert immer, das braucht der Spoon Installer für seinen Administratortest.
  - Neu sind außerdem `GetCharWidthI`, `FlashWindow` und das Protokoll „FindResource nicht gefunden“.

Offen sind Kudos (Texte/Hintergrund, Maus), Mad Tracks (Ausnahme nach dem D3D9-Start), ÜberPong
(letzte Datei) und MX vs ATV (Absturz im ersten Dialog, dann der eigentliche MSI-Lauf).

## Windows-Spieledemos 2007/2008 und MSI-Pakete (Stand 2026-12-10)

Kopiergeschützte Titel (Armadillo und ähnliche Wrapper) werden nicht umgangen und sind hier
weggelassen.

| Demo | Setup | Installation | Spiel |
|---|---|---|---|
| Sam & Max Season One (2007) | NSIS | vollständig | Büro und Figuren werden korrekt gezeichnet (D3D8, vs.1.1) |
| Delicious 2 Deluxe (2007) | eigenes Setup | vollständig | braucht ein eingebettetes IE-WebBrowser-Control (offen) |
| Dumbass Drivers! (2008) | Zip | – | spielbar, Fahren funktioniert |
| Noitu Love 2 (2008) | Zip | – | spielbar, Level 1 startet |
| World of Goo (2008) | NSIS | vollständig | Titelbild mit Maus-Hover; Einstieg in ein Level noch offen |
| BC Kings (2008) | Bootstrapper + MSI | vollständig über ReactOS-`msiexec` (Welcome, Lizenz, Zielordner, Kopieren, Fertig) | Profil anlegen, Hauptmenü, Kampagnenkarte mit etwa 40 fps |

Was dafür in qrx-win32 dazukam:

- **MSI-Pakete laufen durch.** `ShellExecute` auf eine `.msi` startet `msiexec /i` aus ReactOS.
  - `storage.c` liest OLE-Verbunddateien von der Platte (FAT, Mini-FAT, Verzeichnisbaum,
    `EnumElements`, `Stat` mit Namen und CLSID).
  - Alle msvcrt-Einträge in `wbridge.c` sind jetzt cdecl. Vorher räumten sie den Stapel des
    Aufrufers ab, und der Vergleich in `bsearch` sprang in den falschen Rahmen zurück.
  - `apphelp` ist HLE (keine Kompatibilitäts-Shims). Dazu kommen `RtlCreateHeap`, die
    `Rtl…UnicodeString`-Familie, Bitmaps, `CompareStringW`, `GetCurrentObject`,
    `ExtSelectClipRgn` und `EnumResourceLanguages`.
  - Im Skript sind Mauskoordinaten relativ zum Dialogfenster. Der Lizenzdialog (riched20)
    braucht etwa eine Minute.
- **Fensterklassen:** `cbClsExtra`-Bytes werden gespeichert, `GetClassLong`/`SetClassLong` mit
  positivem Index lesen und schreiben sie. BC Kings legt dort seinen Objektzeiger ab.
- **Direct3D 8:** `PrimitiveMiscCaps`, `ShadeCaps`, Mipmap-Bit in `TextureCaps` und das Format
  V8U8.

Offen bei BC Kings: Im Profilmenü zeigen zwei Vordergrund-Texturen ihre grüne Schlüsselfarbe,
und der Text der Dialoge ist sehr dunkel. Nach dem Start der ersten Mission lädt das Spiel die
Intro-Zwischensequenz und bleibt dann auf dem Ladebild stehen.

## Windows-Spieledemos 2009 (Stand 2026-12-10)

| Demo (2009) | Setup | Installation | Spiel |
|---|---|---|---|
| Space Quest 5.5 (AGS) | Zip | – | läuft: Intro, Dialoge, kyrillische Schrift |
| Time Gentlemen, Please! (AGS) | Inno Setup 5.2 | vollständig | Titel und Lade-Menü mit dem DirectDraw-Treiber von AGS; der D3D9-Treiber verlangt Pixel-Shader, die qrx-win32 noch nicht ausführt |
| Machinarium (Flash-Projektor) | NSIS 2.45 | vollständig | Fenster öffnet sich, Inhalt bleibt schwarz (offen) |
| Peggle World of Warcraft Edition | PopCap-Installer | vollständig | startet und zeigt den Ladebildschirm; das Laden (JPEG 2000 im Interpreter) dauert auf dem Testrechner über 15 Minuten (offen) |
| Emotigeddon | MSI | Dialoge laufen durch, dann Abbruch in `SxsInstallCA`: Custom Actions laufen bei ReactOS-`msi.dll` in einem zweiten Prozess über Named Pipes, die qrx-win32 noch nicht hat (offen) | – |

Fehler, die diese Demos aufgedeckt haben:

- `BeginPaint` löscht das Erase-Flag jetzt vor `WM_ERASEBKGND`, wie Windows. Machinariums Handler
  ruft dort selbst `BeginPaint`, das endete in einer Rekursion bis zum Stapelüberlauf.
- `GetLocaleInfo` antwortet für eine ausdrücklich genannte LCID (0x407, 0x409) mit deren Namen.
  `setlocale("English")` der msvcrt zählt die Locales auf und vergleicht die Namen. Vorher kam
  für 0x409 „German“ zurück, und Peggle brach mit `std::runtime_error` ab. `LOCALE_SENGCOUNTRY`
  liefert „Germany“ statt „Deutschland“.
- Neu sind `IsWindowUnicode`, `SetLayeredWindowAttributes`, `UpdateLayeredWindow` und
  `GetConsoleCP`.
- Bekannt: Im PopCap-Installer reagiert „I Agree“ nicht auf einen Mausklick des Testskripts, nur
  auf `clickid 1014`. Die Buttons sind im Dialog ohne `WS_VISIBLE` angelegt und werden später
  eingeblendet.

## Windows-Spieledemos 2010 (Stand 2026-12-15)

| Demo (2010) | Setup | Installation | Spiel |
|---|---|---|---|
| Kaptain Brawe: A Brawe New World | NSIS 2.46 | vollständig (56 MB, ~4 min) | Logos und Hauptmenü mit Direct3D 9, 12–18 Bilder/s; Spielstart noch nicht geprüft |
| King's Quest IX VGA Demo (AGS) | Zip | – | läuft: Intro, Titel, erste Szene |
| Indiana Jones and the Seven Cities of Gold (AGS) | Zip | – | läuft: Logo, Hauptmenü |
| The Way Back (Multimedia Fusion 2) | einzelne EXE, entpackt sich selbst | – | spielbar: Titel, Start mit E, Figur läuft |

![Kaptain Brawe](screenshots/kaptainbrawe-qrxwin32.png)
![The Way Back](screenshots/thewayback-qrxwin32.png)

Fehler, die diese Demos aufgedeckt haben:

- Direct3D 8/9: `D3DRS_ZENABLE` ist nach `CreateDevice` nur an, wenn `EnableAutoDepthStencil`
  gesetzt ist, und `D3DRS_ZFUNC` beginnt mit `LESSEQUAL`. Vorher war der Tiefentest immer an und
  stand auf `LESS`. Kaptain Brawe hat keinen Tiefenpuffer, löscht ihn nie und zeichnet alles bei
  z = 0: ab dem zweiten Bild blieb der Schirm schwarz.
- Der Lader findet DLLs einer privaten Side-by-Side-Assembly im Unterordner des Programms
  (`Microsoft.VC90.CRT\msvcr90.dll`).
- Prozesse haben jetzt die übliche Umgebung (`APPDATA`, `LOCALAPPDATA`, `USERPROFILE`, `TEMP`,
  `SystemRoot` …), und `GetEnvironmentStrings` liefert sie. Eine echte `msvcr90.dll` liest
  `getenv` aus diesem Block; Kaptain Brawe übergab das `NULL` an `std::string`.
- Neu in `shlwapi`: `PathCanonicalize`, `PathStripToRootA`, `PathIsRootA`, `PathSkipRootA`,
  `PathIsUNCA`, `PathIsFileSpecA`, `PathGetDriveNumberA`, `PathAddExtensionA`, `PathMatchSpecA`,
  `StrStrA`, `StrStrIA`, `StrChrA`, `StrRChrA`, `StrToIntA`, `StrCmpNA`, `StrCmpNIA`.
- Neu in `ole32`: `RegisterDragDrop`, `RevokeDragDrop` (Peggle). `QueryInterface(IID_IDirectDraw)`
  auf einem Objekt aus `DirectDrawCreateEx` liefert die v1-Schnittstelle (`SetDisplayMode` mit
  drei Argumenten).

## Windows-Spieledemos 2011 (Stand 2026-12-15)

| Demo (2011) | Setup | Installation | Spiel |
|---|---|---|---|
| ED2 (Strategie) | eigenes Setup | vollständig | spielbar: Hauptmenü, Szenario „Desert of Darkness“, Karte mit Spielregeln |
| Detective Rizal and the Jaded Ruby (AGS) | Zip, `winsetup.exe` | Einstellungen gespeichert, Spiel startet aus dem Setup | spielbar: Intro und erste Szene |
| Land of Zombies (Tomb Raider Level Editor, `tomb4.exe`) | Zip, eigener Setup-Dialog des Spiels | – | spielbar: Titel-Kameraflug, Level mit Lara und Zombies, Steuerung mit den Pfeiltasten |
| Distorted (Visual Basic 6) | Inno Setup 1.3 | vollständig (50 MB); die Registrierung von `msdxm6.ocx` schlägt fehl und wird mit „Ignorieren“ übergangen, wie es das Setup anbietet | startet nicht ganz: Laufzeit, Steuerelemente und Grafiken laden, die Spiellogik in VBScript bricht im VBScript von ReactOS/Wine ab („Wrong number of arguments“, „Object doesn't support this action“) |
| Limbo | eigenes Setup | vollständig | spielbar: Titel, Laden, erster Waldabschnitt, der Junge läuft mit den Pfeiltasten; Direct3D-9-Shader (Shader Model 3.0) mit Bloom, Nebel und Vignette. Braucht die Shader-Bibliotheken von Wine (`install-wine-d3dx.sh`, siehe unten). Im Interpreter des Testrechners etwa 1 Bild/s |

![ED2](screenshots/ed2-qrxwin32.png)
![Detective Rizal](screenshots/detectiverizal-qrxwin32.png)
![Land of Zombies](screenshots/landofzombies-qrxwin32.png)
![Limbo](screenshots/limbo-qrxwin32.png)

Fehler, die diese Demos aufgedeckt haben:

- `WaitMessage` verwarf fällige `WM_TIMER`-Nachrichten, statt den Timer neu aufzuziehen: ein
  Installer, der seinen Fortschritt nur über einen Timer weiterschaltet, blieb nach „Install“ stehen.
- Neu in `gdi32`: `MaskBlt` (pro Zeile die Läufe des Maskenbits, je mit dem Vorder- oder
  Hintergrund-ROP). ED2 zeichnet damit seine Karte. ROP `0x00AA0029` (Ziel bleibt) ist bekannt.
- `GetFileInformationByHandle` liefert Größe, Attribute und Indexnummer (Limbo: „Failed to obtain
  file size“).
- Direct3D 9 führt jetzt Shader aus (vs_1_1 bis vs_3_0, ps_2_0 bis ps_3_0,
  `include/qrx_d3dsh.h`):
  - Vertex-Shader laufen in der Direct3D-Schicht auf der CPU, Pixel-Shader im Renderer. Der
    GL-Renderer übersetzt sie nach GLSL 1.20 (`qrx_d3dsh_glsl.h`), auf dem Pi rechnet also die GPU.
    Der Software-Renderer übersetzt Pixel-Shader ohne Sprünge in eine Form mit festen Registern. Die
    übrigen laufen im Interpreter. Ein- und Ausgaben werden über ihre Semantik zugeordnet.
  - Vertex-Deklarationen mit allen `D3DDECLTYPE`s (auch Half-Float), 16 Streams, Shader-Konstanten
    (Float, Int, Bool), Sampler-Zustände pro Stufe (Filter, Wrap, Mirror).
  - Render-Targets: `StretchRect` (Bild in Textur, Textur in Ziel), `ColorFill`, freie
    Render-Targets aus `CreateRenderTarget`. Der GL-Renderer zeichnet in Texturen über ein
    Framebuffer-Objekt.
  - Den HLSL-Compiler bringt das Spiel nicht mit: `d3dx9_43.dll` und `d3dcompiler_43.dll` kommen aus
    Wine 12 und laufen als normale Gast-DLLs. Weil sie LGPL sind und nicht ins Repository gehören,
    lädt `tools/armithlon/install-wine-d3dx.sh [--yes] [--from paket.deb] [Ziel]` sie auf Wunsch aus
    dem i386-Paket von WineHQ. qrx-win32 sucht DLLs in `QRX_WINE_DIR` (unter AROS
    `SYS:WINDOWS/Wine`), und zwar vor den ReactOS-DLLs. Deren `d3dx9_43`/`d3dcompiler_43` stammen
    aus einem älteren Wine und lehnen Limbos Shader ab („unexpected KW_TEXTURE“).
- Threads: Beim Umschalten wurden XMM-Register und `MXCSR` nicht gesichert. Der HLSL-Compiler von
  Wine stürzte deshalb zufällig in `_hlsl_block_cleanup` ab.
- Texturen und Puffer aus Direct3D liegen jetzt im Videospeicher-Bereich statt im 512-MB-Heap
  (Limbo: „heap: 393216 bytes do not fit“).
- Installer prüfen Rechte und Token: `AccessCheck`, `InitializeAcl`, `AddAccessAllowedAce`,
  `DuplicateToken(Ex)`, `ImpersonateSelf`, `RevertToSelf`, `OpenProcess`, `FindWindowExW`,
  `GetDiskFreeSpaceW`; `GlobalReAlloc` auf Größe 0; `RegOpenKeyEx` mit leerem Unterschlüssel öffnet die
  Wurzel.
- Fenstertitel und Klassennamen in `CREATESTRUCTA` werden nach Windows-1252 umgesetzt statt zu `?`.
  Distorted hat einen Gedankenstrich (0x96) im Ordnernamen; Inno Setup 1.3 meldete daraus „Der
  Ordnername darf … nicht enthalten“.
- Neu in `oleaut32`: `VarI4FromStr`, `VarR8FromStr` (für `DllRegisterServer` von `msdxm6.ocx`).
- Direct3D (DirectX 6/7):
  - `EnumDevices` meldet vor dem HAL-Gerät „RGB Emulation“. Der Setup-Dialog von `tomb4.exe`
    wählt Eintrag 1 und stürzte mit nur einem Gerät ab.
  - `IDirect3DVertexBuffer::ProcessVertices` rechnet World·View·Projection und den Viewport auf
    die Ecken des Ziel-Puffers; Farben und Texturkoordinaten werden kopiert. Tomb Raider IV
    transformiert damit seine Räume und liest das Ergebnis selbst aus. Vorher tat die Methode nichts,
    und alle Räume blieben schwarz.
  - `IDirect3DViewport3::SetViewport2` speichert das Clip-Volumen von `D3DVIEWPORT2`
    (`dvClipX/Y/Width/Height`), `ProcessVertices` bildet darauf ab. `D3DVIEWPORT` und
    `D3DVIEWPORT2` sind beide 44 Bytes groß; vorher wurde das Clip-Volumen als `dvScaleX/Y`
    gelesen. Tomb Raider IV setzt ein Clip-Volumen in Bildschirmgröße und bekommt so Kamerakoordinaten
    zurück, die es selbst projiziert.
- DirectInput: `QueryInterface` auf IDirectInput2A/7A liefert dasselbe Objekt.
- DirectSound: `IDirectSoundNotify` (`SetNotificationPositions`). Die Ereignisse werden gesetzt,
  wenn die Abspielposition eine Marke überschreitet.
- ACM: `acmDriverEnum` meldet einen Treiber (Microsoft ADPCM), `acmDriverDetails`, `acmDriverOpen`,
  `acmDriverClose`. Ohne Treiber lud `tomb4.exe` keine Klänge („Non present sample“).

- Visual-Basic-6-Programme (Distorted):
  - Enthält die exe `msvbvm50/60.dll` und ist ein ReactOS-Ordner gesetzt, kommen `oleaut32` und
    `olepro32` aus ReactOS (`QRX_NATIVE_OLEAUT=0/1` erzwingt es). Der VB-Laufzeit fehlten sonst
    Ordinalzahlen, und `DispCallFunc` braucht die echten Modul-Handles (`GetModuleHandle`).
  - `ole32`: `CoRegisterMessageFilter`, `Set/Get/CreateErrorInfo`, `CoDisconnectObject`,
    `CoLockObjectExternal`, OLE-Menü- und Zwischenablage-Stubs. `CreateStreamOnHGlobal` übernimmt
    den Inhalt des HGLOBAL (sonst scheiterte `IPersistStream::Load` jeder OCX-Eigenschaft).
  - `CoGetClassObject` holt die WIC-Fabrik (GIF-Decoder) aus `windowscodecs.dll` und den ATL-Registrar
    aus `atl.dll`; `CLSIDFromProgID` registriert `vbscript.dll`, `jscript.dll` und `scrrun.dll` bei
    Bedarf.
  - Registry: bis zu 8192 Schlüssel statt 512 (der Überlauf ging vorher still verloren),
    `RegQueryValueA/W` lesen den Standardwert.
  - `EnumResourceNamesA/W` zählt wirklich auf. Wines Registrierung über `.rgs`-Ressourcen lief
    vorher nicht, und VBScript war nicht registriert (Laufzeitfehler 380).
  - `InitializeCriticalSection` setzt `DebugInfo` (Wines `windowscodecs` schreibt dort hinein).
  - `GetMenuItemInfoA/W`, `SetMenuItemInfoA/W`, `SetMenuDefaultItem`, `GetObjectType`,
    `GetTextFaceA/W`, `GdiGetCharDimensions`, `GetROP2`, `IsCharAlpha*`, `CharLower/UpperBuffW`,
    `ImageList_Remove`.
  - `QRX_DBGPRINT=1` zeigt die Debug-Ausgaben der ReactOS/Wine-DLLs.

Offen: Iconoclasts (Testversion) brauchte `SearchPathA`; das liefert inzwischen die Arbeit an
`files.c` in der anderen Sitzung, der Test folgt nach deren Merge.

## Windows-Spieledemos 2012 (Stand 2026-12-15)

| Demo (2012) | Setup | Installation | Spiel |
|---|---|---|---|
| Wretcher (Adventure Game Studio 3.21) | Zip, `configuration.exe` | Filter „3x nearest“ gespeichert, „Save and Run“ startet das Spiel | spielbar: neues Spiel, erster Raum, die Figur läuft mit den Pfeiltasten. Im Interpreter langsam (etwa 3 Bilder/s): das Spiel skaliert und färbt sein Bild mit eigenen, nicht optimierten Schleifen. Mit dem JIT auf dem Zielgerät läuft es schneller |
| Freedom Planet (Demo 1.3, Multimedia Fusion 2, Direct3D 9) | Zip, `Settings.exe` | „Window 1x“ gewählt, „Apply“ schreibt das Profil | spielbar: Logo, Titel, Figurenwahl (Lilac), Stufenwahl, Dragon Valley mit Steuerung |
| Emerald Ties (Multimedia Fusion 2) | Zip ohne Setup; die exe entpackt ihre Laufzeit selbst und startet sie als Kindprozess | – | spielbar: Titel, Spielstandwahl, Sparkling Seaside Zone Act 1 |
| A Mystery Snowing Valley (Tomb Raider Level Editor, `tomb4.exe`) | Zip, eigener Setup-Dialog des Spiels | Einstellungen gespeichert | Titel mit Kameraflug, Musik und Menü; „New Game“ lädt das Schneetal: Lara rutscht den Hang hinab, eine Felskugel folgt ihr; mit einem Sprung (Alt) entkommt sie und steht im Tal. Spielbar (siehe Stand 2026-12-19) |
| Cloudface (Unity 4.3, Mono) | Zip | – | Einstellungsdialog, „Play!“, Mono lädt Skripte und die erste Szene; das Spielbild erscheint in 1024×768 mit Herzen, HUD, Plattformen und Spielfigur. Mit Software-Renderer auf dem Testrechner nur etwa 0,3 Bilder/s (siehe Stand 2026-12-19) |

![Wretcher](screenshots/wretcher-qrxwin32.png)
![Freedom Planet](screenshots/freedomplanet-qrxwin32.png)
![Freedom Planet, Einstellungen](screenshots/freedomplanet-settings-qrxwin32.png)
![Emerald Ties](screenshots/emeraldties-qrxwin32.png)

Fehler, die diese Demos aufgedeckt haben:

- Atome in Unicode: `GlobalAddAtomW`, `GlobalFindAtomW`, `GlobalGetAtomNameW`, `AddAtomW`,
  `FindAtomW`, `GetAtomNameW` (Freedom Planet `Settings.exe`).
- `ntdll`: Handle-Tabellen `RtlInitializeHandleTable`, `RtlAllocateHandle`, `RtlFreeHandle`,
  `RtlIsValidHandle` u. a. Die braucht `uxtheme.dll` aus ReactOS.
- `InterlockedExchangeAdd`, vektorielle Ausnahmebehandlung (`AddVectoredExceptionHandler`,
  `RemoveVectoredExceptionHandler`). Die Handler laufen vor den SEH-Rahmen, sowohl bei
  `RaiseException` als auch bei CPU-Fehlern (Mono).
- `FormatMessageA/W`: Systemmeldungen für die häufigen Fehlercodes, Formatstrings mit `%1`…`%9`,
  `%n`, `%%`, `FORMAT_MESSAGE_ALLOCATE_BUFFER`. Mono brach vorher mit einer Assertion in
  `w32_dlerror` ab.
- Fenster ohne `WS_CHILD`/`WS_POPUP` bekommen `WM_SIZE` und `WM_MOVE` wie unter Windows erst beim
  ersten `ShowWindow`, nicht schon in `CreateWindowEx`. Unity stürzte im `WM_SIZE`-Handler ab, weil
  sein Grafikgerät zu diesem Zeitpunkt noch nicht existiert.
- `MoveWindow` auf eine Combobox setzt nur die Höhe der Liste; die Box selbst bleibt eine Zeile
  hoch. Der Einstellungsdialog von Freedom Planet zeigte sonst lauter aufgeklappte Boxen über
  den Schaltflächen.
- DirectDraw/Direct3D: Wartefunktionen prüfen nur noch eine Liste der beobachteten Objekte statt
  aller Objekt-Slots.
- `QRX_MSG_LOG=1` protokolliert jede gesendete Nachricht, `QRX_THREAD_DUMP` zeigt die Threads.

Hinweis zum Testen: Ein Skript, das endet, schließt das Spiel mit `WM_CLOSE`. Spiele aus dieser
Zeit brauchen `QRX_HL_REALTIME=1`, sonst läuft ihre Uhr mit dem virtuellen Takt von 10 MIPS.

## Windows-Spieledemos 2013 (Stand 2026-12-16)

| Demo (2013) | Setup | Installation | Spiel |
|---|---|---|---|
| Richard & Alice (Adventure Game Studio 3.21) | Inno Setup 5.5 | Willkommen, Lizenz, Ziel, Startmenü, Aufgaben, Installation, Abschluss; danach `winsetup.exe`, „Save and Run“ | spielbar: Titel, Steuerungshilfe, erste Szene im Schnee mit Figuren und Dialogen. Im Interpreter langsam (etwa 2 Bilder/s) |
| Factorio 0.2.10 (Demo, Allegro 5 mit OpenGL) | Inno Setup 5.5 (Unicode) | alle Seiten bis „Fertig“ | lädt (im Interpreter etwa 15 Minuten, vor allem PNG-Dekodierung über WIC), Hauptmenü, Spielmenü und „Start new campaign“ mit Kampagnenbild; Bedienung mit der Maus. die Kampagne startet, die Karte bleibt schwarz (siehe unten) |
| Troll Song, Verse One (Adventure Game Studio) | Zip, `Troll Song Setup.exe` (startet das Spiel mit `--setup`) | Einstellungen gespeichert, „Save and Run“ | läuft: Logos, Intro mit Zwischensequenz, Titel (Filter „4x nearest“, 1280×800) |
| Space Trash (Adventure Game Studio) | Zip, `winsetup.exe` | „Save and Run“ | spielbar: Menü, Figurenwahl, erster Raum mit Verbleiste; die Figur läuft |
| You Still Won't Make It (Demo, GameMaker Studio, Direct3D 9) | Selbstentpacker (IExpress) | entpackt sich nach `%TEMP%` und startet das Spiel | Titel, Weltauswahl, Levelauswahl und das erste Level mit Wänden, Plattformen, Stacheln, Lichtschacht und Partikeln (12–15 Bilder/s). Die Spielfigur ist auf den Testbildern noch nicht eindeutig zu sehen |

Eine sechste Demo, Undertale (Demo vom Mai 2013, GameMaker 8.1, Zip ohne Installer), läuft jetzt
bis zur Namenseingabe: Ladebild, Intro mit Bildern und Text, Titel, Anleitung und „Name the fallen
human“ mit Eingabe über Z. Beim Start meldet sie „No sound device detected“ (ihre Audio-Erweiterung
Caster findet über OpenAL kein Gerät); nach OK geht es weiter, Soundeffekte laufen über DirectSound.
Ob die Pfeiltasten im Spiel wirken, ist noch nicht geprüft. Nachtrag 2026-12-18: Die Meldung ist
weg, Musik und Klänge laufen, die Pfeiltasten wirken (siehe unten).

Factorio startet die Kampagne: Die Oberfläche (Schnellleiste, Inventarplätze, Lebensbalken) ist zu
sehen, die Karte bleibt aber auch nach zehn Minuten schwarz, bei unter einem Bild pro Sekunde. Das
ist noch offen. Nachtrag 2026-12-18: Ursache gefunden und behoben (siehe unten).

![Richard & Alice](screenshots/richardalice-qrxwin32.png)
![Factorio, Ladebild](screenshots/factorio-loading-qrxwin32.png)
![Factorio, Hauptmenü](screenshots/factorio-menu-qrxwin32.png)
![Factorio, neue Kampagne](screenshots/factorio-campaign-qrxwin32.png)
![Troll Song](screenshots/trollsong-qrxwin32.png)
![Space Trash](screenshots/spacetrash-qrxwin32.png)
![You Still Won't Make It](screenshots/yswmi-qrxwin32.png)
![You Still Won't Make It, erstes Level](screenshots/yswmi-level-qrxwin32.png)
![Undertale, Intro](screenshots/undertale-intro-qrxwin32.png)
![Undertale, Namenseingabe](screenshots/undertale-name-qrxwin32.png)

Fehler, die diese Demos aufgedeckt haben:

- `SendNotifyMessageA/W` (Inno Setup).
- Flache Bildlaufleisten (`FlatSB_*`, `InitializeFlatSB`): werden wie unter Wine als normale
  Bildlaufleisten behandelt.
- `EnumFontsW`, `EnumFontFamiliesW` (Inno Setup, Unicode-Version).
- `GetTextExtentExPointW` rechnet fette Schrift so breit wie `GetTextExtentPoint32W`. Vorher
  brach das RichEdit aus ReactOS auf der Lizenzseite mit einer Assertion in `wrap.c` ab.
- `GetConsoleWindow`; `EnumDisplaySettingsW/ExA/ExW` mit 32-Bit- und 1024×768-Modi und dem
  richtigen `DEVMODEW`-Aufbau (Bits pro Pixel an Offset 168); `ChangeDisplaySettingsW/ExA/ExW`;
  `EnumDisplayDevicesA/W` (ein Adapter, ein Monitor).
- `NtQueryInformationProcess` (Grundinformationen, Debug-Port/-Flags) sowie
  `ReadProcessMemory`/`WriteProcessMemory` im eigenen Prozess (psapi aus ReactOS).
- `PathFindOnPathA/W`; `LoadLibrary` mit einem Pfad nach `C:\WINDOWS\SYSTEM` findet die
  eingebauten DLLs (Allegro lädt `dsound.dll` so).
- `PropVariantCopy`, `PropVariantClear` (WIC).
- `GetProcessTimes`, `GetThreadTimes` (Factorio fragt sie in jedem Bild ab).
- OpenGL: `DescribePixelFormat` liefert die Kanalbreiten; `GL_VERSION` meldet 1.2, weil
  Allegro 5 mindestens 1.2 verlangt (mit `QRX_GL_VERSION` überschreibbar); Texturen in den
  gepackten Formaten 8888/REV, 565, 4444 und 5551/1555_REV in RGBA- und BGRA-Reihenfolge.
  Vorher blieben die Texturen von Factorio weiß.
- Image-Listen (`ImageList_*`) merken sich Bildgröße und Anzahl; `ImageList_Read` liest den
  Kopf aus dem Stream (Delphi-Formulare von GameMaker 8).
- Fensterprozeduren in ANSI (ein RichEdit-1.0-Feld aus `riched32.dll`) bekommen den Text von
  `EM_REPLACESEL` als ANSI, und `WM_GETTEXT` wird für sie in Unicode zurückgewandelt. Vorher
  kam nur das erste Zeichen an.
- `CoGetClassObject`: der WebBrowser (CLSID `8856F961-…`) kommt aus `ieframe.dll` von ReactOS.
  Dabei wurde ein Fehler sichtbar: Der Puffer für den Namen „DllGetClassObject“ war nur so lang
  wie der DLL-Name.
- DirectDraw meldet zusätzlich 32-Bit-Modi für 320×200, 320×240 und 640×400 sowie 1280×720,
  1280×800, 1280×960 und 1280×1024. AGS verlangt mit dem Filter „4x“ 1280×800 bei 32 Bit.
- `ShellExecute` entfernt Anführungszeichen aus dem Arbeitsverzeichnis und übergeht ein
  Verzeichnis, das es nicht gibt. AGS' `winsetup.exe` schneidet seine eigene Kommandozeile mit
  Anführungszeichen ab und übergibt `"C:\SPIEL` als Verzeichnis.
- `PeekMessage` mit `PM_NOREMOVE`, das eine fällige `WM_TIMER`-Nachricht liefert, lässt den Timer
  fällig. Delphis Nachrichtenschleife schaut erst nach und holt die Nachricht dann ab; fand sie beim
  zweiten Aufruf nichts, kam der `TTimer` nie an, und GameMaker 8 blieb nach dem Ladebild stehen.
- RichEdit 1.0 (`riched32.dll`) kommt wieder aus ReactOS, wenn es dort liegt, und mit ihm
  `riched20.dll`. Das eingebaute RichEdit auf Edit-Basis (für Programme, die nur `riched20` laden,
  oder ohne ReactOS-DLLs) führt keine Auswahl nach `EM_REPLACESEL`; Delphis `TRichEdit` meldete
  „RichEdit line insertion error“.
- Direct3D 8/9: Beim Zeichnen in eine Textur scheitert ein Viewport, der größer als die Textur ist,
  wie unter Direct3D, und der Viewport über die ganze Textur bleibt. GameMaker 8 setzt 640×480,
  während es den Raum in eine 320×240-Textur zeichnet; vorher war nur ein vergrößerter Ausschnitt
  zu sehen.
- Direct3D 9: `GetRenderTarget` gibt das zuletzt gesetzte Render-Target zurück und nicht immer
  den Bildschirm. GameMaker: Studio merkt sich so das Ziel, zeichnet in eine eigene Fläche und
  setzt danach das alte Ziel zurück. Vorher landeten Wände und Plattformen auf dem Bildschirm und
  wurden am Ende vom Bild der Fläche überdeckt.
- Ein nicht behandelter Delphi-Fehler (`0EEDFADE`) schreibt jetzt seinen Meldungstext ins Log.
  `QRX_MSG_LOG=1` zeigt zu jeder gesendeten Nachricht auch das Ergebnis.

Hinweis zum Testen: AGS-Spiele mit DirectInput-Maus bekommen ihre Klicks relativ. Das Skript
schiebt die Maus erst mit `move -2000 -2000` in die Ecke und dann um den gewünschten Abstand.

## Offene Demos 2012/2013 nachgearbeitet (Stand 2026-12-18)

| Demo | vorher | jetzt |
|---|---|---|
| Undertale (GameMaker 8.1) | „No sound device detected“, Pfeiltasten ungeprüft | ohne Meldung; Musik und Klänge (OpenAL über DirectSound, dazu MCI-WAV), Pfeiltasten im Spiel geprüft |
| Factorio 0.2.10 (Allegro 5, OpenGL) | Karte schwarz, unter 1 Bild/s | spielbar: Laden, Hauptmenü und Spielmenü mit 41 Bildern/s (Programmzeit), die Kampagne zeigt die Karte mit Wasser, Erz, Bäumen, Wrack und Spielfigur (6–9 Bilder/s) sowie den Einführungstext. Rechts und unten liegt der Rand der Demo-Karte |
| A Mystery Snowing Valley (TRLE/TRNG) | Thread wartet ewig auf ein Signal | spielbar: Titel mit Kameraflug, Musik und Menü; „New Game“ lädt `Valley.TR4`. Lara rutscht den Hang hinab, eine Felskugel rollt hinterher; mit einem Sprung (Alt) entkommt sie (siehe Nachtrag 2026-12-19) |
| Cloudface (Unity 4.3) | `NullReferenceException`, dann „Thread … is not registered with the GC“ | spielbar: Einstellungsdialog, „Play!“, das Spielbild mit HUD, Plattformen und Spielfigur in 1024×768 (nach `IDirect3DDevice9::Reset`, siehe unten). Langsam: etwa 0,3 Bilder/s mit dem Software-Renderer des Testrechners |
| You Still Won't Make It | Spielfigur nicht zu sehen | unverändert offen: Die Textur der Figur (512×1024) wird angelegt, in den aufgezeichneten Bildern aber nie gezeichnet |

![A Mystery Snowing Valley, Titel](screenshots/snowingvalley-title-qrxwin32.png)
![Factorio, Karte](screenshots/factorio-map-qrxwin32.png)

Behobene Fehler:

- DirectMusic: `CLSID_DirectMusicPerformance` und `CLSID_DirectMusicLoader` liefern schlichte
  Objekte (`InitAudio` gelingt, der Loader findet nichts). Der GameMaker-Runner von Undertale
  zeigte sonst „No sound device detected“. `IDirectSound8::GetDeviceID` ist dazugekommen.
- Threads:
  - `DllMain` bekommt `DLL_THREAD_ATTACH`/`DLL_THREAD_DETACH`, außer nach
    `DisableThreadLibraryCalls`. Mono meldet neue Threads so bei seinem GC an.
  - `GetExitCodeThread` meldet für den Hauptthread `STILL_ACTIVE` (259). Monos GC hielt ihn
    sonst für beendet und brach mit „Collecting from unknown thread“ ab.
  - `OpenThread`, `GetThreadContext`, `SetThreadContext`.
  - TLS-Slots von `TlsAlloc` liegen wie unter Windows bei TEB+0xE10.
- Alertable Waits (`WaitForSingleObjectEx`, `WaitForMultipleObjectsEx`, `SleepEx`): APCs, die
  während des Wartens mit `QueueUserAPC` ankommen, laufen sofort, und der Wait endet mit
  `WAIT_IO_COMPLETION`. Vorher liefen sie nur beim Eintritt; `bass.dll` in Snowing Valley wartete
  so endlos.
- Raw Input (`RegisterRawInputDevices`, `GetRawInputData`, `WM_INPUT`) für Tastatur und Maus
  (Unity 4).
- OpenGL:
  - `GL_EXT_framebuffer_object` über das Render-Target des Host-Renderers. Allegro 5 zeichnet
    seine Bitmaps in Texturen; ohne FBO sperrte es sie und las sie mit `glGetTexImage`
    zurück, das nichts tat. Daher war die Karte von Factorio schwarz.
  - `glGetTexImage`, `glGetTexLevelParameteriv`, `glCopyTexSubImage2D`, `glRasterPos`/`glDrawPixels`,
    `glPushClientAttrib`/`glPopClientAttrib`.
  - `wglGetProcAddress` gibt Funktionen zurück, die der Host-GL kennt. `QRX_GL_EXTENSIONS`
    überschreibt die Liste der Erweiterungen.
  - `glScissor` begrenzt `glClear` (Allegro löscht mit `al_clear_to_color` nur den Clip-Bereich).
    `QRX_GL_FBLOG=1` protokolliert Framebuffer-Wechsel; `QRX_GL_FBDUMP=<Verzeichnis>` schreibt die
    Framebuffer-Texturen einmal als PPM.
  - `glGetIntegerv` meldet `GL_UNPACK_ALIGNMENT`/`GL_PACK_ALIGNMENT`. Das `glu32.dll` aus
    ReactOS teilt durch diesen Wert, und Lugaru stürzte beim Laden seiner Schrift mit einer
    Division durch null ab.
- msvcrt `__p__environ`.
- `EnumDisplaySettings(ENUM_CURRENT_SETTINGS)` meldet den Desktop mit 1024×768 bei 32 Bit, wie
  `GetSystemMetrics`. Allegro 5 zentriert sein Fenster daran; mit 640×480 lag das 1000×650-Fenster
  von Factorio bei −180,−85.
- `QRX_D3D_TEXLOG=1` protokolliert jede angelegte Direct3D-Textur, `QRX_NO_THREAD_ATTACH=1`
  schaltet die Thread-Benachrichtigungen ab.

Gegengeprüft: Land of Zombies (`tomb4.exe`), World of Goo, Lugaru und Gish laufen wie vorher.

## Nachtrag (Stand 2026-12-19)

- Cloudface: Unity legt das Direct3D-9-Gerät im kleinen ersten Fenster an (314×215) und ruft
  dann `IDirect3DDevice9::Reset` mit 1024×768 auf. `Reset` war bisher ein leerer Stub, deshalb
  war nur die linke obere Ecke des Spielbilds zu sehen (vorher wirkte das Bild schwarz, weil
  nur die Einstellungsphase aufgezeichnet wurde). `Reset` (Direct3D 8 und 9) übernimmt jetzt die
  neue Backbuffer-Größe, setzt Viewport und Render-Target zurück und liest
  `EnableAutoDepthStencil` neu.
- A Mystery Snowing Valley: Lara starb bisher gleich nach der Landung im Schnee. Der Grund ist
  die erste Falle des Levels: Unter Laras Startpunkt liegt ein Trigger, der eine Felskugel
  oben am Hang loslässt. Lara rutscht den Hang hinab, springt über die Kante am Ende
  (die Leveldatei zeigt dort eine Stufe von etwa 1000 Einheiten), und die Kugel fällt auf sie
  (`RollingBallCollision`, Lebenspunkte bis dahin unverändert 1000). Entkommen lässt sich nur
  mit einem Sprung während der Rutschpartie. Die gespeicherte Tastenbelegung legt Springen auf
  die rechte Alt-Taste (`DIK_RMENU`). Das Amiga-Backend und die Testskripte kennen aber nur
  `VK_MENU` ohne Seite, und DirectInput meldete daraus nur die linke Alt-Taste. Jetzt meldet
  DirectInput bei `VK_SHIFT`, `VK_CONTROL` und `VK_MENU` beide Tasten, `VK_RMENU` wird zu
  `DIK_RMENU`, und der Ziffernblock (`VK_NUMPAD0`–`9`, `*`, `+`, `-`, `,`, `/`) hat seine
  DirectInput-Codes. Mit Alt springt Lara, entkommt der Kugel und steht im Tal.
- You Still Won't Make It: Der Selbstentpacker entpackt und startet das Spiel weiterhin. Im
  Testlauf beendete aber das Testskript den Entpacker (und damit das Spiel), weil die
  Programmzeit des wartenden Prozesses schneller ablief; mit direkt gestartetem Spiel
  laufen Vorspann, Titel, Weltauswahl und Levelauswahl. Die Maskottchen-Figur ist in der
  Levelauswahl zu sehen. Ins erste Level kam das Skript diesmal nicht; ob die Spielfigur dort
  gezeichnet wird, ist weiter offen.

![Cloudface, Spielbild](screenshots/cloudface-game-qrxwin32.png)
![A Mystery Snowing Valley, im Level](screenshots/snowingvalley-level-qrxwin32.png)

## Windows-Spieledemos 2014 (Stand 2026-12-19)

| Demo (2014) | Setup | Installation | Spiel |
|---|---|---|---|
| Mini Metro alpha 12 (Unity) | Zip, Unity-Konfigurationsdialog „MiniMetro Configuration“ | Auflösung gewählt, „Play!“ | spielbar: Hinweis „Warning: Prerelease!“, Karte mit Fluss und Stationen, Fahrgäste, die Wochentage laufen, am Ende „Game Over“ wegen überfüllter Station. Die Registerkarten im Konfigurationsdialog bleiben leer (nur Darstellung) |
| Five Nights at Freddy's (Demo 1.13, Clickteam Fusion 2.5, Direct3D 9) | Clickteam Install Creator | Willkommen, Ziel (Verzeichnis anlegen), Bestätigung, Installation (221 MB), „successfully installed“ | spielbar: Menü mit Rauschen, Zeitungsintro, Nacht 1 im Büro mit Türen, Licht, Stromanzeige und Uhr (12 → 1 AM); die Ansicht folgt der Maus |
| Liberation '71 (Unity, frei) | Zip ohne Installer | – | Hauptmenü; „Start Game“ lädt das erste Level (im Interpreter sehr langsam) |
| Rocket Club (Demo) | WISE-artiger Selbstentpacker, dazu das Visual-C++-2005-Redistributable von Microsoft (`vcredist_x86.exe`, IExpress + Windows Installer) | Spiel: alle Seiten, 15 MB nach `C:\games\RocketClub`; Redistributable: Lizenz „Yes“, msiexec installiert MFC80, CRT, ATL und OpenMP nach `C:\WINDOWS\winsxs` | spielbar: MFC-Hauptfenster mit Menü, „Blast Off“ → „Pick Your Galaxy“ → „Solo“. Im Spiel stimmen HUD, Radar, Knopfleiste und die D3DX-Schrift (Bobs Begrüßung „Welcome to Rocket Club!“). „ok“ schließt den Dialog, danach fliegt man im Sternsystem (rund 22–27 Bilder/s laut Spielanzeige) |
| 決闘弾幕 (Kettou Danmaku, C86-Probeversion, DX Library) | von der CD-ISO | – | startet ohne Absturz, lädt aber im Interpreter zu langsam: das Dekodieren der PNG-Bilder aus `Img.dat` (61 MB) dauert länger als der Testlauf |

![Mini Metro, Spiel](screenshots/minimetro-game-qrxwin32.png)
![Five Nights at Freddy's, Setup](screenshots/fnaf-setup-qrxwin32.png)
![Five Nights at Freddy's, Menü](screenshots/fnaf-menu-qrxwin32.png)
![Five Nights at Freddy's, Nacht 1](screenshots/fnaf-office-qrxwin32.png)
![Liberation '71, Hauptmenü](screenshots/liberation71-menu-qrxwin32.png)
![Rocket Club, Setup](screenshots/rocketclub-setup-qrxwin32.png)
![Rocket Club, Hauptfenster (MFC 8)](screenshots/rocketclub-window-qrxwin32.png)
![Rocket Club, Direct3D-Szene](screenshots/rocketclub-game-qrxwin32.png)
![Rocket Club, Begrüßung im Spiel (D3DX-Schrift)](screenshots/rocketclub-welcome-qrxwin32.png)
![Rocket Club, im Sternsystem](screenshots/rocketclub-ingame-qrxwin32.png)

Fehler, die diese Demos aufgedeckt haben:

- `getaddrinfo`/`freeaddrinfo` (Mini Metro, Unity): nur IPv4, Namen über denselben Resolver wie
  `gethostbyname`.
- `AddFontMemResourceEx`, `AddFontResourceExA/W` und die Remove-Gegenstücke (DX Library).
- Bis zu 64 Threads statt 32: DX Library startet 32 Lade-Threads neben dem Hauptthread.
- `CoCreateInstance` mit `CLSID_DirectDraw7`.
- `GetModuleHandleExA`, `GetGlyphOutlineA/W` (Metriken, 1-Bit- und Graustufen-Glyphen).
- msvcrt `wcsncat`, `_wchdir`, `_wmkdir` (Clickteam-Runtime).
- Große Blöcke, die nicht mehr in den 512-MB-Heap des Programms passen, kommen in den
  Oberflächenbereich über 2 GB statt zu scheitern: Five Nights at Freddy's hält rund 700 MB
  Bilder des Büros (je 1600×720 Pixel) im Speicher.
- Rocket Club, D3DX-Schrift: `GetFontUnicodeRanges` fehlte, deshalb scheiterte das erste
  `D3DXCreateFont`. Uniscribe (usp10) braucht `GetObjectW/A` für Schriften (LOGFONT). Außerdem
  malt `ExtTextOutW` mit `ETO_OPAQUE` ohne Rechteck jetzt den Hintergrund der Zelle. Vorher
  blieb die vorige Glyphe in der DIB-Section stehen.
- Z-Reihenfolge der Kindfenster wie unter Windows: neue Kinder kommen nach unten,
  `SetWindowPos`/`BringWindowToTop` ordnen um, und das Hit-Testing folgt dieser Reihenfolge.
  Vorher bekam eine zweite, später angelegte MFC-Ansicht die Mausklicks.
- Direct3D 8/9 im Fenstermodus mit Backbuffer 0×0: Die Größe kommt jetzt wie unter Windows aus
  dem Client-Bereich des Fensters (Rocket Club: 758×528 statt 640×480). Rocket Club prüft die
  Klicks in Backbuffer-Pixeln.
- `CW_USEDEFAULT` ergibt jetzt 3/4 des Bildschirms.

Noch offen: Five Nights at Freddy's skaliert sein 1280×720-Bild auf das 1024×768-Fenster, am
linken Rand fehlen dabei etwa 64 Pixel. Kettou Danmaku und das Laden der Unity-Level sind
im Interpreter (x86-64-Host) langsam; auf AArch64 übernimmt das der 32-Bit-Host-JIT (Abschnitt
„32-Bit-JIT im Host-Build“). Rocket Club: Der Fenster-Schnappschuss zeigt die Direct3D-Ausgabe
nicht im Fenster (die Bilder oben stammen aus der Direct3D-Aufnahme), und Dialogtitel werden auf
einen Buchstaben gekürzt.

### Windows Installer: DLL-Custom-Actions (Stand 2026-12-20)

Das Visual-C++-2005-Redistributable installiert seine Assemblies mit der DLL-Custom-Action
`SxsInstallCA`. Windows Installer (hier msi.dll und msiexec.exe von ReactOS) führt solche Aktionen
in einem zweiten Prozess `msiexec -Embedding <pid>` aus. Der Kindprozess ruft den Installer über
RPC (`ncalrpc`, also Named Pipes `\\.\pipe\lrpc\msi<pid>`) zurück, um Eigenschaften zu lesen und
Meldungen ins Protokoll zu schreiben. Damit das läuft, hat qrx-win32 jetzt:

- Named Pipes mit mehreren Instanzen eines Namens (ein gemeinsamer AF_UNIX-Socket); Warten,
  Lesen und Schreiben blockieren nicht mehr den ganzen Prozess, die anderen Gast-Threads laufen
  weiter. Dazu `NtReadFile`, `NtWriteFile`, `NtFsControlFile` (`FSCTL_PIPE_LISTEN` asynchron mit
  Event, `FSCTL_PIPE_DISCONNECT`), `NtCancelIoFile(Ex)` und `CancelIo`.
- Thread-Handles über Prozessgrenzen: `DuplicateHandle` mit dem Thread des Kindprozesses;
  `WaitForSingleObject` und `GetExitCodeThread` darauf sehen das Ende des Threads im Kind.
- `CreateProcessAsUserW` (msi startet den Kindprozess so), `C:\WINDOWS\SYSTEM32\msiexec.exe`
  findet das ReactOS-Programm.
- ReactOS' rpcrt4 statt der HLE-Fassung, sobald msi.dll geladen wird (`QRX_NATIVE_RPCRT4=1`
  erzwingt, `=0` verbietet es), und was es braucht: `RtlLengthSid`, `RtlNtStatusToDosError`,
  die `RtlResource`-Funktionen, `SystemFunction036`, `GetThreadId`, `QueueUserWorkItem`,
  `MakeSelfRelativeSD` u. a.
- Beendete Threads, deren Handle geschlossen ist, geben ihren Platz frei, wenn alle 64 belegt
  sind: rpcrt4 startet für jeden Aufruf einen Arbeits-Thread.
- Wenn das Testskript zu Ende ist, laufen die anderen Threads in `MsgWaitForMultipleObjects`
  weiter (vorher drehte sich der Hauptthread dort, ohne sie dranzulassen).

Was die Installation ablegt, findet der Lader: DLLs aus `C:\WINDOWS\winsxs\x86_*` (die
höchste Version), auch `msvcr80.dll` (`QRX_NATIVE_MSVCR80=0` behält dafür die eigene msvcrt).
Für MFC 8 gibt es jetzt `CreateActCtxA/W`, `ActivateActCtx`, `DeactivateActCtx` und
`GetCurrentActCtx`; MFC verlangt die ganze Gruppe oder keine. Dazu `ImageList_LoadImageA/W`
und aus msvcrt `_fpclass`, `_strdate`, `_strtime`, `iswalpha`, `iswpunct`, `isleadbyte`, `wctomb`.

Das ganze Setup `vcredist_x86.exe` läuft auf einem leeren Laufwerk C: durch: IExpress entpackt,
msiexec installiert (Exit-Code 0, „INSTALL. Return value 1“), die Custom Action `SxsInstallCA`
endet mit 1, und in `winsxs` liegen MFC, MFCLOC, CRT, ATL und OpenMP 8.0.50727.6195.

## 32-Bit-JIT im Host-Build: Messung und Ergänzung (Stand 2026-12-19)

Für die 32-Bit-Titel (PE32, `qrx-win32`) gibt es keinen zweiten JIT: Der x86→AArch64-JIT aus
`full68k/qrx86_hostjit.c` (siehe oben, „x86-JIT für den Host“) deckt Ganzzahl, x87 und SSE bereits
nativ ab. Er ist nur im AArch64-Build aktiv. Auf einem x86-64-Rechner läuft immer der Interpreter;
dort bekommt man den JIT nur als AArch64-Build unter qemu:

```
CC=aarch64-linux-gnu-gcc QRX_OPT="-O3 -static" bash tools/qrx86/retrobench/build-host.sh OUT
qemu-aarch64 OUT/qrx-win32-hg spiel.exe            # JIT
QRX86_NOJIT=1 qemu-aarch64 OUT/qrx-win32-hg ...    # Interpreter
QRX86_JIT_STATS=1 ...                              # am Ende: Blöcke und interpretierte Opcodes
```

`QRX86_JIT_STATS=1` gibt die Statistik jetzt auch im Host-Build aus (vorher nur hinter der Tür).

Neu nativ: `FILD m16`, `FIST/FISTP m16` und `FISTP m64` (Audio-Mixer, `_ftol` alter Compiler), in
jedem Rundungsmodus; NaN, Überlauf und ein von `FILD m64` exakt gefülltes Register gehen weiter an
den Interpreter. `fist-test.c` vergleicht 22 Werte × 4 Rundungsmodi, JIT = Interpreter.

**Fehler behoben: später angeforderter Speicher lief nie nativ.** Der JIT füllt seine flachen
Seitentabellen beim Start. Hinter der Tür hält die Schatten-Seitentabelle sie aktuell, im Host-Build
tat das niemand: Jeder Zugriff auf Heap, `VirtualAlloc`-Speicher oder Bildpuffer, die erst nach dem
Start entstanden, ging Befehl für Befehl an den Interpreter (FNaF-Demo: 632 Mio. interpretierte
Befehle, vorn `movzx`, `mov`; Kettou Danmaku: 460 Mio.). Eine freigegebene Seite behielt außerdem
ihren alten Eintrag. Jetzt meldet der Kern jede Änderung (`x86_map`, `x86_map_ext`, `x86_protect`,
`x86_unmap` → `x86_host_map_changed`, nur in diesem Build). `heap-test.c` (Schleife über 4 MB aus
`VirtualAlloc` und `malloc`, 20 Runden): vorher 95 s (Interpreter 99 s), jetzt 1,0 s, gleiche Ausgabe.

Nach dieser Korrektur blieben in den Läufen der Spiele einfache Befehle im Interpreter (Kettou
Danmaku 65 Mio., FNaF 322 Mio.). Jetzt nativ: `INC`/`DEC`, wenn das Carry danach noch gelesen wird
(das Carry von vorher geht in den Lazy-Zustand; vorher fiel der Befehl an den Interpreter, sobald
ein `ret` oder indirekter Sprung folgte), `LOOP`, `LODS`/`STOS`/`MOVS` ohne `REP` (Bytes und
Doppelworte, vorwärts), `CLD`/`STD`, und `RCL`/`RCR` sowie Rotationen mit später gelesenen Flags
auf Registern (über `shift()` des Interpreters als leichter Aufruf). `ops-test.c` prüft das gegen
den Interpreter.

Gemessen von der Retro-Demo-Session mit echten Titeln (AArch64-Build unter qemu, interpretierte
Befehle): FNaF-Demo 633 Mio. → 0,59 Mio., bis Bild 600 jetzt 329 s (Interpreter 725 s), Bilder 200,
400 und 600 pixelgleich mit dem Interpreter. Kettou Danmaku 460 Mio. → 6,7 Mio., übrig fast nur
`rep movsb` mit kurzen Längen (läuft über `xj_rep_fast`).

Der Zufallstest des JIT (`engine/tests/qrx86_jit_tests.c`, JIT gegen Interpreter) brauchte bisher
den ganzen Engine-Build mit Musashi und GL. `tools/qrx86/retrobench/jit-tests.sh` baut ihn allein
(`CC=aarch64-linux-gnu-gcc RUN=qemu-aarch64` für den Cross-Lauf). Stand jetzt: 200 000 Fälle,
0 Abweichungen, dazu selbstmodifizierender Code, Budget, API-Thunks und große `REP`-Befehle.

`tools/qrx86/retrobench/bench32.sh` baut alles, prüft JIT gegen Interpreter und misst. Unter
qemu-aarch64 (beide Seiten emuliert; auf dem Pi sind die absoluten Zeiten andere):

| Test (`bench32.c`) | JIT | Interpreter | Faktor |
| --- | --- | --- | --- |
| Paeth-Filter (libpng, 4 Bytes/Pixel) | 0,72 s | 51,2 s | 71 |
| N-Body (x87 double) | 0,98 s | 12,6 s | 13 |
| Mandelbrot (x87) | 0,36 s | 5,3 s | 15 |
| Ganzzahl-Mix | 0,13 s | 5,3 s | 42 |
| Float-Mixer (x87 + `fistp m16`) | 0,52 s (vorher 1,94 s) | 11,0 s | 21 |
| memcpy/strlen/memcmp | 2,86 s | 2,98 s | 1 (läuft in msvcrt des Hosts) |

Die Ausgaben sind in allen Fällen gleich. Auf dem Pi 4:
`sudo apt install -y gcc gcc-mingw-w64-i686 && bash tools/qrx86/retrobench/bench32.sh`.

## Nächste Schritte

1. Final Reality im EC64-Gast (QRX OS One 64) und unter ARMithlon (Metal) laufen lassen und die
   Bilder mit dem Software-Renderer vergleichen.
2. Für weitere Programme der Zeit (Quake II, Unreal, Expendable, Incoming, Forsaken,
   SiSoft Sandra 2001, Super PI) braucht diese Umgebung Zugang zu ihren Quellen, oder der Nutzer
   legt die Setups bereit.
3. Den `yield_hook` auch in `run_loop_jit` aufrufen, wenn der 68k-JIT wieder eingeschaltet wird.
4. Die Direct3D-Spiele der Mac-Sammlung (Turok, Tomb Raider II, MDK, Rogue Squadron, Descent 3,
   Shadows of the Empire, NFS II SE, Hellbender, Motocross Madness) mit denselben Werkzeugen prüfen,
   sobald der Ordner freigegeben ist.
5. Quake II/III und GLQuake auf dem Pi 4 (V3D, JIT) messen.
6. Den x86-JIT auf einem echten Pi 4 messen (bisher nur unter qemu).
