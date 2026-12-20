# QRXDarwin: Mac-OS-X-PowerPC-Programme auf QRX OS One (Raspberry Pi 4)

Ziel: Mac-OS-X-Programme für PowerPC bis zur letzten PowerPC-Version (10.5.8 Leopard) auf QRX OS One, auch auf dem
Raspberry Pi 4. Vorgabe (2026-12-08): **nur freie Nachbauten**, keine Systemdateien von Apple.

## Entscheidung: Benutzermodus-Emulation mit nativen Bibliotheken

| Weg | Leistung auf dem Pi 4 | Kompatibilität | Frei verteilbar |
| --- | --- | --- | --- |
| Ganzes System (G4-Mac emulieren, echtes Mac OS X booten) | sehr langsam (MMU, Kernel, Treiber, alles emuliert) | hoch | **nein** (braucht Apples Mac OS X) |
| Benutzermodus, Apples Frameworks als PowerPC-Code | mittel | hoch | **nein** |
| **Benutzermodus, Frameworks nativ nachgebaut (QRXDarwin)** | **am höchsten**: nur der Code des Programms läuft im JIT, alles andere nativ | wächst mit den Nachbauten | **ja** |

QRXDarwin ist ein Host-Programm (`tools/qrxdarwin`, `qrx-darwin`), eines je Mac-OS-X-Prozess:

- **Adressraum:** 4 GB Reservierung auf dem Host (Seiten entstehen beim ersten Zugriff), PowerPC-Adresse = Versatz.
  `__PAGEZERO` (0–0xFFF) ist gesperrt: Nullzeiger enden als sauberer Fehler.
- **Laden wie dyld:** Mach-O (dünn oder universell; der G4-/Generic-Teil vor dem G5-Teil), die eigenen
  PowerPC-Dylibs des Programms (`@executable_path`, `@loader_path`, auch in `.app`-Bundles), Lazy- und
  Non-Lazy-Zeiger über die indirekte Symboltabelle, zweistufiger Namensraum (Bibliotheks-Ordinal), externe
  Relokationen auch in vorgebundenen (prebound) Programmen, `__dyld`-Abschnitt (`dyld_func_lookup`),
  Initialisierer (`LC_ROUTINES`, `__mod_init_func`) in Abhängigkeitsreihenfolge.
- **Ausführung:** QRXPPC mit dem JIT (AArch64 auf dem Pi 4, x86-64 zum Entwickeln), Interpreter als Rückfall
  (`QRX_DARWIN_JIT=0`).
- **Systembibliotheken nativ:** Jedes importierte Systemsymbol (libSystem, Carbon, CoreFoundation, OpenGL, …) wird an
  eine native Implementierung gebunden (12-Byte-Stub `li r0,N / sc / blr`), Daten-Symbole (`errno`, `__sF`,
  `_DefaultRuneLocale` …) an Speicher im HLE-Bereich mit Darwins Layout. Rückrufe (qsort, `atexit`, später
  Carbon-Events, Objective-C-Methoden) laufen über `qd_call` zurück in den PowerPC-Code.
- **Darwin-ABI:** Argumente wortweise (r3–r10, dann Parameterbereich ab r1+24), Gleitkomma in f1–f13, Strukturen
  big-endian mit Darwins Layouts (`struct stat` 96 Bytes, `FILE` 88 Bytes, `FSCatalogInfo` 144 Bytes …),
  Darwin-errno-Nummern.

### Adressraum

| Bereich | Inhalt |
| --- | --- |
| 0x00000000–0x00000FFF | `__PAGEZERO` (gesperrt) |
| ab 0x00001000 | Programm, eigene Dylibs an ihren bevorzugten Adressen |
| 0x20000000–0x8EFFFFFF | `vm_allocate`, `mmap`, Heap (`malloc` mit Größenklassen, Verwaltung auf dem Host) |
| 0x8F000000–0x8F3FFFFF | Stubs der nativen Funktionen |
| 0x8F400000–0x8FDFFFFF | Daten der nativen Bibliotheken |
| 0xBF800000–0xBFFFFFFF | Stapel des Hauptthreads |

## Stand 2026-12-08 (M1)

- `qrx-darwin` lädt und startet echte Programme: **Firefox 2 `xpicleanup`** (PowerPC, vorgebunden) läuft vollständig
  durch: crt1, dyld- und keymgr-Einstiege, Carbon File Manager (`FSFindFolder`, `FSMakeFSRefUnicode`,
  `FSGetCatalogInfo`, …), stdio auf echte Dateien, `exit(0)`. Auf x86-64 und mit dem AArch64-JIT
  (qemu, Cortex-A72 = Pi 4) geprüft.
- libSystem nativ: Speicher, Zeichenketten, ctype, stdio (FILE-Strukturen, die einen Host-FILE benennen; `getc`/`putc`-Makros
  laufen über `__srget`/`__swbuf`), printf-Familie, sscanf, Dateien/Verzeichnisse, Zeit, Mathematik, qsort/bsearch,
  pthread-Grundlagen (einfädig), Mach-Zeit, `vm_allocate`/`mmap`.
- Carbon nativ (Anfang): Memory Manager (Handles), File Manager mit FSRef.
- `tools/qrxppc/macho_imports.py`: Bestandsaufnahme der Importe.

Aufruf:

```
tools/qrxdarwin/build.sh                    # oder CC=aarch64-linux-gnu-gcc für den Pi 4
qrx-darwin [-t] [-s] Programm|Programm.app [Argumente]
  -t Aufrufe der nativen Bibliotheken mitschreiben, -s Zähler am Ende
  QRX_DARWIN_MISSING=1 fehlende Systemsymbole auflisten, QRX_DARWIN_LENIENT=1 sie liefern 0
  QRX_DARWIN_HOME Wurzel der Mac-Domänen (Standard ~/.qrx-darwin)
```

## Bestandsaufnahme der Testprogramme

`macho_imports.py` über Firefox 2, Adobe Reader 7.1, Nanosaur 2 Demo, iCab 3 (OS X), Opera 9, QuickTime 7.6:
**rund 3700 verschiedene Systemsymbole** zusammen.

| Bibliothek | Symbole |
| --- | --- |
| Carbon (inkl. HIToolbox, QuickDraw, CarbonCore über den Schirm) | 1770 |
| AppKit | 660 |
| libSystem | 357 |
| ApplicationServices (CoreGraphics, ATS, …) | 177 |
| Cocoa | 135 |
| CoreServices | 114 |
| CoreFoundation | 110 |
| QuickTime | 101 |
| Foundation | 88 |
| OpenGL | 83 |
| AGL | 19 |

Nanosaur 2 Demo braucht nur 277 (Carbon 102, CoreServices 66, libSystem 33, OpenGL 29, QuickTime 28, AGL 11, IOKit 8):
das erste Ziel mit Grafik, mit demselben Profil wie Halo (Carbon + OpenGL). iCab 3 für OS X ist CFM/PEF (Carbon im
klassischen Format): dafür ist Executor mit CarbonLib der kürzere Weg.

## Stand M2–M5 (Nanosaur 2)

Nanosaur 2 Demo ist spielbar: Legal-Screen (GIF als Textur), Pangea-Logo in 3D, Menü, Wurmloch-Intro und Level 1
mit HUD, Gelände, Wald und Sauriern; Steuerung über die HID-Tastatur ([Bilder](../benchmarks/qrxdarwin-2026-12-08/)).
Mit llvmpipe (Software-GL, ohne GPU) etwa 25 Bilder/s. Neu:

- `qd_gl.c` + `qd_gl_gen.h` (aus `gen_gl.py`): alle 759 Slots der CGL-Dispatch-Tabelle (Ordnung von 10.5) und die
  gleichnamigen Importe. AGL liefert ein CGL-Kontextobjekt im PowerPC-Speicher (CGLMacro-Programme rufen die Slots
  direkt). Pixeldaten laufen mit `GL_UNPACK_SWAP_BYTES`/`GL_PACK_SWAP_BYTES`; Client-Arrays werden je APPLE-VAO
  aufgezeichnet und beim Zeichnen gewandelt; Buffer-Objekte liegen im PowerPC-Speicher (`glMapBuffer`); Fences,
  VAR, Apple-Enums werden nachgebildet. Host: SDL2-Fenster mit GL-Compatibility-Kontext (Pi 4: Mesa V3D).
- `qd_cf.c`: CoreFoundation (CFString inkl. CFSTR-Konstanten, CFNumber, CFBoolean, CFArray, CFDictionary, CFData,
  CFUUID, CFBundle, CFURL, Preferences-Platzhalter).
- `qd_toolbox.c`: Carbon Event Manager (Handler, Timer, Modal-Loops; Nib-Dialoge werden mit OK beantwortet),
  klassische Ereignisse und `GetKeys`, Fenster/Controls/Menüs soweit Spiele sie brauchen, QuickDraw-GWorlds und
  CopyBits, QuickTime-Grafikimporter (JPEG/PNG/GIF über stb_image, TIFF/LZW nativ) und `DecompressImage`,
  Filme zeitgesteuert (stumm), CoreGraphics-Bildschirmmodi, IOKit ohne Geräte, Gestalt (10.5.8), Zeit.
- `qd_iokit.c`: IOKit mit einer HID-Tastatur (Registry-Eintrag mit Elementen der Usage-Page 7,
  IOHIDDeviceInterface/IOHIDQueueInterface als COM-Objekte im PowerPC-Speicher, Werte aus der Host-Tastatur).
- `qd_sound.c`: Sound Manager auf SDL-Audio (44,1 kHz Stereo-Mixer; bufferCmd/soundCmd/freqCmd mit Schleifen,
  volumeCmd/ampCmd/rateMultiplierCmd, Befehlswarteschlangen, callBackCmd, SndChannelStatus; 8/16 Bit, twos/sowt/raw,
  IMA4). Ton von QuickTime-Filmen (Musik und Sprecher, AAC in .m4a) wird mit libavformat/libavcodec/libswresample
  im Hintergrund dekodiert, wenn sie beim Bauen vorhanden sind (sonst stumm).
- `qd_carbon.c`: FSSpec und klassischer File Manager, Alias-Records (ResolveAlias/FSResolveAlias), Resource Manager (Resource-Forks als `name:rsrc`,
  AppleDouble `._name` oder `..namedfork/rsrc`), FindFolder; Pfade ohne Rücksicht auf Groß-/Kleinschreibung (HFS+).
- Threads: kooperativ (je Thread eigener PowerPC-Zustand und Host-Stack per ucontext), Wechsel nach jeder
  Zeitscheibe des JIT und bei blockierenden Aufrufen.
- Unbeaufsichtigte Läufe: `QRX_DARWIN_SHOTS=dir` (Bilder alle `QRX_DARWIN_SHOT_EVERY` Frames),
  `QRX_DARWIN_KEYS="5000:space,9000:return,12000:w*3000,15000:click@400;300,16000:move@10;10"` (Tasten, gehaltene
  Tasten, Mausklicks), `QRX_DARWIN_FRAMES=n`, `SDL_VIDEODRIVER=offscreen`; Ablaufprotokolle mit `QRX_DARWIN_TRACE_FILES`,
  `QRX_DARWIN_TRACE_HID`, `QRX_DARWIN_TRACE_KEYS`, `QRX_DARWIN_TRACE_UI`, `QRX_DARWIN_TRACE_GL`.

Bauen auf dem Raspberry Pi 4 (Raspberry Pi OS / Debian, 64 Bit):

    sudo apt install libsdl2-dev zlib1g-dev libavformat-dev libavcodec-dev libswresample-dev
    tools/qrxdarwin/build.sh

Kreuzübersetzt (Ubuntu, arm64-Multiarch mit `libsdl2-dev:arm64` usw.):

    PKG_CONFIG_LIBDIR=/usr/lib/aarch64-linux-gnu/pkgconfig CC=aarch64-linux-gnu-gcc \
      SDL2_CFLAGS="$(PKG_CONFIG_LIBDIR=/usr/lib/aarch64-linux-gnu/pkgconfig pkg-config --cflags sdl2)" \
      SDL2_LIBS="$(PKG_CONFIG_LIBDIR=/usr/lib/aarch64-linux-gnu/pkgconfig pkg-config --libs sdl2)" \
      tools/qrxdarwin/build.sh qrx-darwin-a64

Unter qemu-aarch64 (A64-JIT aktiv) erreicht Nanosaur 2 damit ebenfalls das Hauptmenü; auf dem Pi zeichnet Mesa V3D.

### Halo-Demo

Die Halo-Demo (Carbon/CFM, OpenGL mit ARB-Vertex- und Fragmentprogrammen) ist spielbar: Hauptmenü mit Ring-Flug,
Profil anlegen, Schwierigkeitsgrad, dann die Mission „The Silent Cartographer“ mit HUD, Bewegungsmelder, Marines und
Allianz; Checkpoints werden gespeichert. Mit llvmpipe (Software-GL) etwa 7 Bilder/s. Menübestätigung wie beim Original
mit der Enter-Taste des Ziffernblocks, Navigation mit den Pfeiltasten. Die Demo darf laut Lizenz nicht weitergegeben
werden; sie liegt deshalb nicht im Repository, auch keine Bildschirmfotos. Dafür nötig waren:

- `qd_call` stellt nach einem Rückruf den ganzen Prozessorzustand wieder her (vorher blieben r3/r4/f1 des Rückrufs in
  unterbrochenem Code stehen und zerstörten Halos Ogg-Vorbis-Decoder).
- Thread Manager kooperativ: Threads aus `NewThread` wechseln nur bei `YieldToThread`/`YieldToAnyThread`, nicht durch
  Zeitscheiben (Halos kritische Abschnitte verlassen sich darauf; `QRX_DARWIN_PREEMPT_ALL=1` schaltet zurück).
- ARB-Programme: `ALIAS name = result.…` wird für Mesa in `OUTPUT` umgeschrieben; `glProgramEnvParameter4fvARB`.
- `GL_AUX0..3` als Framebuffer-Objekte in Fenstergröße (Halo rendert Effekttexturen dorthin und kopiert sie mit
  `glCopyTexSubImage2D`); Render-Ziel-Texturen ohne Daten werden auf Ebene 0 begrenzt, weil Halo dort den
  Mipmap-Filter stehen lässt (Apples Treiber tastet dann Ebene 0 ab, Mesa nennt die Textur unvollständig).
- Fenster folgen nur Zeichenflächen ab 64 Pixeln (Halos 10×10-Testkontexte), Alpha-Kanal im Pixelformat,
  `CGWarpMouseCursorPosition` (Mausblick über Deltas mit Zurücksetzen in die Mitte).
- Ton: Halo streamt Musik und Effekte (Ogg Vorbis, selbst dekodiert) in 550-Frame-Puffern über den Sound Manager und
  füllt den nächsten Puffer erst im Rückruf nach. Auf dem Mac läuft der Rückruf zur Interrupt-Zeit; hier reiht der
  Mischer die Puffer selbst lückenlos aneinander, und die Warteschlange wird bis zu 400 ms im Voraus abgearbeitet
  (`QRX_DARWIN_SOUND_LEAD=ms`), Rückrufe laufen bei jeder Zeitscheibe, nie innerhalb von `SndDoCommand`. Damit sind
  Menümusik und Spielton lückenlos (geprüft über SDLs Disk-Audio-Treiber: keine Aussetzer, keine Sprünge an
  Puffergrenzen).
- Fehlersuche: `QRX_DARWIN_GL_DEBUG=1` (GL-Fehler, Texturen, Programme; `=p` gibt Programme aus),
  `QRX_DARWIN_GL_FRAME=n` (Zustand und Bildinhalt nach jedem Zeichenaufruf des Frames n, mit
  `QRX_DARWIN_GL_PIXEL=x,y` ein Pixel), `QRX_DARWIN_WATCH=adr` mit `QRX_DARWIN_JIT=0` (Schreibzugriffe beobachten).

### Opera (in Arbeit)

Opera für Mac ist ein kleiner Starter, der `Contents/Frameworks/Opera.framework` (Carbon, C++) per CFBundle lädt.
Dafür kann der Lader jetzt:

- Bilder verschieben (Slide): ein Bild, dessen Wunschadresse belegt ist (Opera.framework will Adresse 0 wie das
  Programm), kommt in den nächsten freien 1-MB-Bereich unter dem Heap; die lokalen Relokationen (VANILLA und
  `PPC_RELOC_PB_LA_PTR`, auch gestreut) werden angewendet.
- Relokationsadressen zählen ab dem ersten Segment einschließlich `__PAGEZERO` (wie dyld); vorher landeten externe
  Relokationen von Programmen um 0x1000 daneben (CFSTR-Konstanten ohne Klasse).
- `dlopen`/`dlsym`/`dlerror`/`dlclose`, dyld-Bildliste (`_dyld_image_count`, `_dyld_get_image_header`,
  `_dyld_get_image_vmaddr_slide`, `_dyld_get_image_name`), `NSLookupSymbolInImage`/`NSAddressOfSymbol`,
  `__keymgr_global` im Aufbau von 10.4, Frameworks ohne Info.plist (Programmname = Ordnername).

Dazu für den Programmstart:

- `FSFindFolder` legt Benutzerordner (Downloads, Sites, Musik, Filme, Bilder ...) bei Bedarf an; FSRefs auf `dir/`
  meinen `dir` (Opera sucht seine Ressourcen über den Elternordner von `Contents/MacOS/`).
- Sprache und Gebietsschema: `AppleLanguages`/`AppleLocale` über `CFPreferencesCopyAppValue`, `CFLocaleCopyCurrent`,
  `CFLocaleGetValue` (Schlüssel `locale:...`); Sprache aus `QRX_DARWIN_LANG`, sonst `LANG`, sonst Englisch.
- QuickDraw-Regionen als Rechtecke (Hülle), `setjmp`/`longjmp`, `mkstemp`/`mkdtemp`, `readdir_r`, die
  64-Bit-Hilfen aus libgcc (`__udivdi3`, `__cmpdi2`, `__floatdidf` ...), Textkodierung (`TECConvertText` über iconv),
  Icon Services als Platzhalter (`GetIconRef` ...), Appearance-Schriften und -Farben, Schriftliste (`ATSFontIterator`).

Dazu kamen für das Zeichnen und die Bedienung:

- **Quartz 2D als Software-Renderer** (`qd_cg.c`): Bitmap-Kontexte und Kontexte über QuickDraw-Ports
  (`QDBeginCGContext`), Pfade mit Kurven und Bögen, Füllen (Nonzero/Even-Odd) mit Kantenglättung, Striche, Clipping
  als Maske, Farben, Farbräume, Muster, Verläufe (Shadings), Bilder (`CGImage`, Data Provider) mit Transformation.
- **Text** (`qd_text.c`, FreeType): ATSUI-Layouts (Messen, Zeichnen, Umbruch), `CGFont`, `CGContextShowGlyphs*`,
  `ShowText`, `SelectFont`; Glyphen werden als Abdeckung über den Renderer in der Füllfarbe gezeichnet.
- **Appearance/HITheme** als freie, Aqua-ähnliche Nachbildung: Knöpfe (Push, Bevel, Popup, Combo, Pfeile,
  Checkbox, Radio, Disclosure, Listenkopf), Kopfleisten, Placards, Rahmen von Textfeldern, Fokusringe, Gruppen,
  Reiter und Reiterflächen, Scrollbalken, Schieber und Fortschrittsbalken (auch Treffertest und Daumenregion),
  `GetThemeMetric` mit Aqua-Maßen; `HIThemeDraw*` in CG-Kontexte, `DrawTheme*` in den aktuellen Port.
- **Fenster**: Klassen und Attribute, Strukturbreiten, Fensterregionen, Gruppen, Eigenschaften, Fokus, Aktivierung,
  `MoveWindow`/`SizeWindow`/`SetWindowBounds` mit `kEventWindowBoundsChanged`, `LocalToGlobal`/`GlobalToLocal`,
  Update-Ereignisse (`InvalWindowRect`/`InvalWindowRgn`, leere Regionen zählen nicht, ein Update je Fenster in der
  Warteschlange), Shown/Activated/Deactivated. Ein 2D-Kompositor zeigt die Ports aller Fenster auf einem
  Schreibtisch, solange das Programm keinen AGL-Kontext hat.
- **Maus**: Carbon-Mausereignisse (Down/Up/Moved/Dragged) an das Fenster unter dem Zeiger, mit `kEventParamMouseLocation`,
  `kEventParamWindowMouseLocation`, Klickzahl, Fensterteil; Tastenereignisse gehen an das Fokusfenster.
  `QRX_DARWIN_KEYS` kennt dazu `click@x;y`, `move@x;y` und `type@text` (eine Taste je Zeichen, mit Umschalttaste).
- `QDRegionToRects` schickt Init/Parse/Terminate (1/2/3) wie das Original (vorher kam nur „Init“ an, Opera bekam
  dadurch eine leere Clip-Region und zeichnete nichts).
- **Port-Ursprung**: Der CG-Kontext von `QDBeginCGContext` folgt dem Ursprung des Ports (`SetOrigin`) wie unter
  Mac OS X: Benutzerkoordinaten haben ihren Nullpunkt bei lokal (0, Höhe), die Pixel beginnen beim Port-Rechteck.
  Opera setzt so seine Unteransichten (Adressleiste, Seite) an ihren Platz; vorher landeten sie verschoben.
- **Threads in der Ereignisschleife**: `RunApplicationEventLoop` und die modalen Schleifen geben im Leerlauf an die
  anderen Threads ab (`qd_yield`) statt nur zu schlafen; Operas Hintergrund-Threads (Namensauflösung) liefen vorher nie.
- **Netz** (`qd_net.c`): BSD-Sockets sind Host-Sockets (die Deskriptoren sind die des Hosts), auf dem Host immer
  nicht blockierend; ein Aufruf, den das Programm blockierend will, wartet und lässt dabei die anderen Threads laufen.
  Übersetzt werden `sockaddr` (mit `sin_len`), Socket-Optionen, `fd_set` (Big-Endian-Worte), `errno`-Werte,
  `O_NONBLOCK`/`FIONBIO`/`FIONREAD`. Dazu `select`, `poll`, `gethostbyname`/`gethostbyname2` über den Resolver des
  Hosts, `inet_ntoa`/`inet_aton`/`inet_pton`/`inet_ntop`. **CFSocket** (Erzeugen, auch aus einem Deskriptor,
  `ConnectToAddress` ohne Warten, Lesen/Schreiben/Verbinden/Annehmen/Daten-Callbacks, Flags, Invalidate) und
  **CFRunLoop-Quellen** (Version 0 mit `Signal`/`perform`, Socket-Quellen): Die Callbacks kommen aus der
  Carbon-Ereignisschleife, wie unter Mac OS X aus dem Haupt-Run-Loop. Wie in CoreFoundation schaltet das Einhängen
  einer Socket-Quelle die Callbacks wieder ein, mit denen der Socket erzeugt wurde (Opera schaltet „Lesen“ vorher ab).
- Veränderliche `CFData` (`CFDataCreateMutable`, `AppendBytes`, `SetLength` ...), `CFURLGetString`; die ctype-Einstiege
  von Mac OS X 10.4 (`___toupper`, `___tolower`, `___runetype`, `_CurrentRuneLocale`) neben den älteren.
- `SIGTERM`/`SIGINT` beenden `qrx-darwin` (SDL fängt die Signale nicht mehr ab und macht daraus kein Quit-Ereignis,
  das ein Spiel ignorieren könnte).
- Pasteboard Manager (im Prozess), Launch Services als Platzhalter, `CFUUID`, `CFDateFormatter`, Bundle-Ressourcen
  in flachen Bundles und `.lproj`-Ordnern, `FSFindFolder` für 'cusr', 'fram', 'pubb', 'utmp', 'ƒnet' (unbekannte
  Typen liefern `fnfErr` statt einen Ordner mit dem Typcode anzulegen).

Stand: Opera 10.00 Beta 1 startet, zeigt die Frage nach dem Standardbrowser mit Text, Aqua-Knöpfen und Checkbox,
nimmt Mausklicks an („Nein“), zeigt danach „Willkommen bei Opera“ (Bild, Radioknöpfe, Liste, „Start“) und öffnet nach
„Start“ das Browserfenster mit Reiterleiste, Adressleiste, Seitenbereich und Statusleiste. **Eine URL auf der
Kommandozeile** (`qrx-darwin Opera.app http://...`) lädt Opera über das Netz und stellt die Seite dar
(Überschriften, Fett, Umlaute, Listen, Tabellen, Hintergrundfarben; getestet mit einem lokalen HTTP-Server).
Seit 2026-12-09 zeichnet Opera die ganze Oberfläche: Reiter mit Titel, Navigationsknöpfe, Adressfeld mit URL,
Google-Suchfeld, Statusleiste mit Zoom. Ursache für die leeren Leisten war `GetWindowRegion`: es lieferte für jede
Region das ganze Fenster. Opera zieht die Überlappung mit der Größenänderungsecke (`kWindowGrowRgn`) von der
Leistenbreite ab (Breite 0, also kein Layout), und es malt nur, was in der Aktualisierungsregion
(`kWindowUpdateRgn`) liegt (vorher ~550 Neuzeichnungen ohne Ende). Jetzt gibt es eigene Regionen für Titelleiste,
Knöpfe, Größenecke, Inhalt und Struktur sowie eine echte Aktualisierungsregion (umschließendes Rechteck in
globalen Koordinaten): `InvalWindowRect/Rgn` fügen hinzu, `ValidWindowRect/Rgn` ziehen ab, `BeginUpdate`/
`EndUpdate` und das Aktualisierungsereignis leeren sie. Der Kompositor zeichnet über jedem Fenster mit Titelleiste
eine graue Aqua-artige Leiste mit Schließen/Minimieren/Zoomen (vorher blieben dort alte Bildschirminhalte stehen).
Tastatur (2026-12-09): `KLGetCurrentKeyboardLayout`, `KLGetKeyboardLayoutProperty` und `UCKeyTranslate` liefern
eine US-Belegung mit Umschalt- und Feststelltaste; eine Taste, die ein Zeichen tippt, geht wie bei TSM zuerst als
`kEventTextInputUnicodeForKeyEvent` hinaus (mit `kEventParamTextInputSendText`, `…SendKeyboardEvent`, `…SendSLRec`),
erst danach als rohes Tastenereignis; Tastenereignisse tragen ihre Modifikatoren. Opera nimmt beides an und
übersetzt die Taste. Damit Eingabefelder den Tastaturfokus bekommen, muss `GetWindowActivationScope` für
Dokumentfenster und Dialoge `kWindowActivationScopeAll` (2) liefern; vorher kam `Independent` (1), und Opera
behandelte das Fenster wie ein Hilfsfenster ohne Fokus. Jetzt funktionieren: URL ins Adressfeld tippen und mit
Return laden, Links anklicken (Zurück-Knopf wird aktiv), Text in HTML-Formularfelder tippen (mit Umschalttaste),
DOM-Mausereignisse (mousedown/up/click/move mit richtigen Koordinaten), JavaScript, Leistenknöpfe (Neu laden).
`GetThemeBrushAsColor` kennt die Markierungsfarben −3/−4 (vorher Weiß). URLs auf der Kommandozeile
(Argumente mit „://“) gibt `qrx-darwin` nicht mehr als argv weiter, sondern stellt sie als Apple Event `'GURL'`
zu, wie der Finder bzw. Launch Services auf einem echten Mac. Vorher öffnete Opera zwei Browserfenster
übereinander (Speed Dial und die URL, also eine zweite Titelleiste); jetzt kommt die Seite als Reiter in das eine
Fenster. Dafür gibt es eine kleine Apple-Event-Schicht in `qd_toolbox.c`: `AEInstallEventHandler` (auch `'****'`),
`AEProcessAppleEvent`, `AEGetParamPtr`/`AEGetParamDesc`/`AEGetDescData(Size)`, `AEGetAttributePtr`
(`evcl`/`evid`), `AEDuplicateDesc`, `ConvertEventRefToEventRecord` und das Carbon-Ereignis `'eppc'` 1, das der
Standard-Handler an den Apple-Event-Handler gibt. Opera ist anfangs noch nicht bereit und schickt das Ereignis
mit `AESend` an sich selbst zurück; `AESend` stellt es nach 200 ms erneut zu (sofort gäbe eine Endlosschleife).
`QRX_DARWIN_URL_ARGV=1` schaltet auf das alte Verhalten (URL in argv) zurück. Ein leerer Reiter „Blank page“ aus
der Startsitzung bleibt neben der URL stehen. Dazu kamen TSM-Dokumente (`ActivateTSMDocument`,
`TSMGetActiveDocument` ...). Sendet `SelectWindow` dem vorigen Fenster
`kEventWindowDeactivated`, stürzt Opera in den meisten Läufen ab (Nullzeiger bei Framework-Adresse 0x204750), ebenso
bei `<input autofocus>`; deshalb bleibt die Deaktivierung vorerst aus.
Menüs (`qd_menu.c`): der Menu Manager behält Menüs mit Einträgen, Befehlskennungen, Tastenkürzeln, Untermenüs und
Zustand (`CreateNewMenu`, `InsertMenuItemTextWithCFString`, `SetMenuItemData` mit `MenuItemDataRec` in
mac68k-Ausrichtung, `AppendMenu` mit Metazeichen, `GetIndMenuItemWithCommandID` ...). Cmd-Tasten gehen zuerst an die
Menüleiste und kommen als `kEventCommandProcess` mit `HICommand` (Menü und Index) beim Programm an. Der Kompositor
zeichnet oben eine 22 Pixel hohe Menüleiste (Programmname fett, Titel, Ausklappmenüs mit ⌘-Kürzeln, Trennlinien,
Untermenüs) und bedient sie mit der Maus (gedrückt ziehen oder klicken). Beim Öffnen gehen `kEventMenuBeginTracking`,
`kEventMenuPopulate`, `kEventMenuOpening` und je Eintrag `kEventCommandUpdateStatus` an das Programm, so füllt Opera
Lesezeichen- und Fenstermenü selbst. `QRX_DARWIN_TRACE_MENU` zeigt Menüaufbau und Befehle. In Testskripten halten
`cmd+`, `shift+`, `opt+` und `ctrl+` die Zusatztasten (`35000:cmd+t`). Checkbox und Radioknopf haben jetzt Breite
(Theme-Metriken 50–53). Der Reiter „Blank page“ kommt aus der gespeicherten Sitzung des Testprofils, nicht aus
`qrx-darwin`. HTTPS: Opera baut die TLS-Verbindung mit seiner eigenen SSL-Implementierung auf und zeigt bei einem
selbstsignierten Zertifikat den Warndialog. Offen: Opera übernimmt beim allerersten Start eine Fenstergröße von 0 aus der leeren Sitzung (Zustand
„maximiert“) und bekommt dadurch ein 1000×40-Fenster; Checkbox- und Radio-Rechtecke kommen mit Breite 0;
`CFPlugInCreate` (Druckdialog-Plugin), `pthread_cancel`; Namensauflösung blockiert den Prozess, solange der
Host-Resolver wartet; HTTPS ist ungetestet.

Fehlersuche: `QRX_DARWIN_TRACE_EVENTS` (Handler und Ereignisse), `QRX_DARWIN_DEBUG_2D` (Kompositor),
`QRX_DARWIN_TRACE_UI` (Theme-Knöpfe, Port-Kontexte, Füll-/Clip-Rechtecke mit Farbe, Bilder),
`QRX_DARWIN_TRACE_NET` (CFSocket-Erzeugung und -Bereitschaft), `QRX_DARWIN_DEBUG_2D` (auch Fensterliste mit
Rechtecken), `QRX_DARWIN_2D_SKIP=n` (das n-te Fenster von vorn nicht zeichnen), `QRX_DARWIN_SHOT_LAST=<Datei>` (das jeweils neueste 2D-Bild alle 500 ms als PPM), `QRX_DARWIN_TRACE_MENU` (Menüs), `QRX_DARWIN_DUMP_IMAGES=<Ordner>` (jedes gezeichnete
CGImage einmal als PAM-Datei, z. B. für Skin-Grafiken), `QRX_DARWIN_EXIT_STACK` (Rücksprungadressen bei `ExitToShell`),
mit `QRX_DARWIN_JIT=0`: `QRX_DARWIN_BTRACE=n` (Ring der letzten Sprünge, Ausgabe bei Ende oder SIGUSR1),
`QRX_DARWIN_BTRACE_AT=pc`, `QRX_DARWIN_REGS_AT=pc` (Register, Stapel und 12 Rücksprungadressen der Rahmenkette beim
Erreichen von pc), `QRX_DARWIN_REGS_MEM=reg:offset:wörter[,..]` (dazu Speicher ab einem Register, mit `*reg:..`
über das Wort, auf das das Register zeigt), `QRX_DARWIN_TRACE_STACK` (Thread-Erzeugung, `pthread_setspecific`,
Stapelgrenzen),
`QRX_DARWIN_TRACE_NIB` (geladene Nibs), `QRX_DARWIN_TRACE_UI` (auch Fensterrahmen und Zellentexte),
`QRX_DARWIN_STACK_ON=Name` (Rücksprungkette bei jedem Aufruf dieser HLE-Funktion, Name ohne Unterstrich),
`QRX_DARWIN_TRACE_RET=hex` (jede HLE-Funktion, die genau diesen Wert zurückgibt, z. B. `ffffffd5` für -43),
`QRX_DARWIN_TRACE_MACH` (gesendete und empfangene Mach-Nachrichten).

Stand 2026-12-15:
- **Erster Start mit leerem Profil:** Das Browserfenster hat jetzt die volle Größe. Vorher war es 1000×40 groß.
  Ursache: `gdPMap` des Hauptgeräts war kein Handle, und die Grenzen der PixMap waren 0×0. Opera rechnet die
  Fensterhöhe aus diesen Grenzen (Höhe − 40).
- **Fensterwechsel:** `SelectWindow` schickt dem vorigen Fenster wieder `kEventWindowDeactivated`. Mit 10.00 Beta 1
  stürzt Opera dabei nicht mehr ab, auch nicht bei `<input autofocus>`; geprüft mit neuem Fenster, Schließen und
  neuem Fenster in je drei Läufen. `QRX_DARWIN_NO_DEACTIVATE=1` schaltet das alte Verhalten ein.
- **Opera 9.62** läuft: Startseite, Formular, Return schickt es ab. Dafür kamen hinzu: `FSOpenIterator`,
  `FSGetCatalogInfoBulk`, `FSCloseIterator`, `flock`, `tempnam`, `__fegetfltrounds`. Außerdem stehen
  Dateiende und Fehler jetzt in `_flags` der PowerPC-`FILE`-Struktur (`__SEOF`, `__SERR`). Darwins `feof()` ist
  ein Makro darauf; vorher las Opera 9.62 seine Einstellungen endlos.

Opera 10.63 (letzte PPC-Version, von afterdawn.com) lädt ebenfalls sein Framework (dazu: `dlopen` von
Systembibliotheken, Symbolvarianten wie `sprintf$LDBL128` fallen auf die einfache Funktion zurück, `sigaction`).
10.63 ist aber eine Cocoa-Anwendung (eigene Unterklassen von NSApplication-Delegate, NSWindow, NSView, dazu
Growl und GStreamer) und springt für `objc_msgSend` direkt an die feste Adresse 0xfffeff00 (GCCs
`-fobjc-direct-dispatch`). Es braucht also den Objective-C-1-Laufzeitkern und eine Foundation/AppKit-Teilmenge (M6).

Nächste Schritte: Messung auf echter Pi-4-Hardware, Leistung im Spiel, Opera-Funktionen.

### M6: Objective-C-Laufzeit, Foundation und AppKit (in Arbeit)

Neu in `tools/qrxdarwin/`:
- `qd_objc.c`/`qd_objc.h`: eigene Objective-C-1-Laufzeit. Klassen, Kategorien, Protokolle, Selektoren und
  Klassenverweise kommen beim Laden aus den `__OBJC`-Abschnitten (vor den Initialisierern, mit `+load`).
  `objc_msgSend` und Verwandte sind Sprung-Stubs: Die Laufzeit sucht die Methode (Cache 64K) und springt per
  `bctr` hinein, entweder in PowerPC-Code oder in eine native Methode. Die feste Adresse 0xfffeff00
  (`-fobjc-direct-dispatch`) ist belegt. Referenzzähler liegen in einer Nebentabelle, Autorelease-Pools je
  Thread, `@try/@catch` über `objc_exception_*`. Unbekannte Klassen werden zu Platzhaltern (Meldung
  „class X is not implemented (placeholder)“; `QRX_DARWIN_OBJC_QUIET=1` blendet sie aus, `QRX_DARWIN_OBJC=1`
  protokolliert jede Nachricht).
- `qd_foundation.c`: Toll-free Bridging mit den CF-Objekten aus `qd_cf.c` (NSString, NSArray, NSDictionary,
  NSNumber, NSData, NSURL sind CF-Objekte mit NSCF-Klassen), dazu NSSet, NSValue, NSNull, NSCharacterSet und
  Property-Listen (XML, binär, `.strings`).
- `qd_nsservices.c`: NSDate, NSProcessInfo, NSBundle, NSUserDefaults (`~/Library/Preferences`),
  Benachrichtigungen, NSFileManager, NSError, NSException, NSThread, Sperren, NSTimer/NSRunLoop,
  NSInvocation, KVC, `NSLog` und die gängigen C-Funktionen.
- `qd_cxx.c`: nativer Ausschnitt der libstdc++ (COW-`std::string`, Rot-Schwarz-Bäume, Listen, Ausnahmeklassen
  mit vtables und typeinfo, `__cxa_*`) und `malloc_zone_*`. C++-Ausnahmen werden über die `__eh_frame`-Tabellen
  der Programme abgewickelt (DWARF-CFI, LSDA, native gxx-Personality mit Typvergleich über Basisklassen);
  Aufräumblöcke und `_Unwind_Resume`, `catch (...)`, Rethrow und `__cxa_end_catch` mit Destruktor gehen.
  Ohne passenden Handler wird der Typ gemeldet und das Programm beendet. `QRX_DARWIN_TRACE_EH=1` zeigt die Sprünge.
- `qd_nscoder.c`: NSCoder/NSKeyedUnarchiver für Schlüsselarchive (`$objects`, UIDs, Klassenzuordnung,
  `unarchiver:didDecodeObject:`), Grundlage der Nibs.
- `qd_appkit.c`: AppKit-Kern. Der Zustand der AppKit-Objekte liegt in einer Host-Tabelle nach Objektadresse, weil
  die Unterklassen der Programme Apples Instanzgrößen voraussetzen. Enthalten: NSApplication (Ereignisschleife über
  die Toolbox-Eingabe, `sendAction:to:from:` über die Responder-Kette, Fenster, Delegat und Dokument-Controller),
  NSWindow (Toolbox-Fenster auf QRXDesktop, Cocoa-Koordinaten mit Ursprung unten links), NSView (Rahmen, Bounds,
  gespiegelte Ansichten, Autoresizing, Zeichnen per Quartz in die Fensterpixel), NSEvent, NSMenu/NSMenuItem (als
  native Menüs in der gemeinsamen Menüleiste, Tastenkürzel, Validierung), NSGraphicsContext, NSColor, NSFont,
  NSScreen, NSCursor, NSWindowController, NSDocument/NSDocumentController (Typen aus `CFBundleDocumentTypes`) und
  das Laden von `keyedobjects.nib` (NSIBObjectData, NSCustomObject, NSCustomView, NSClassSwapper,
  NSWindowTemplate, Outlet- und Action-Verbindungen, `awakeFromNib`). `NSApplicationMain` liest
  `NSPrincipalClass` und `NSMainNibFile`.
- `qd_main.c`: Datensymbole, die nach Konstanten aussehen (`kFoo`, `NSFooNotification`, `NSFooKey` …), bekommen
  beim Binden einen CFString mit ihrem Namen, wenn es sie noch nicht gibt.
- Das Heimatverzeichnis bekommt beim ersten Zugriff die üblichen Ordner (`Library/Preferences`,
  `Library/Caches`, `Documents` …), weil Programme ihre Unterordner ohne Zwischenordner anlegen.

- `qd_icu.c`: ICU-Brücke (`libicucore`) zur ICU des Hosts (`pkg-config icu-uc icu-i18n`, mit `ICU=0` abschaltbar,
  dann einfache libc-Ersatzfunktionen). Abgedeckt: Zeicheneigenschaften und Groß-/Kleinschreibung (`u_*`),
  Normalisierung, IDNA, Textgrenzen (`ubrk_*`), Zeichensatzwandler (`ucnv_*` mit den Standard-Callbacks),
  Kollation, Suche, reguläre Ausdrücke, Zeichenmengen und Zeichensatzerkennung. Gast-UTF-16 ist Big-Endian und wird
  an der Grenze umgewandelt; ICU-Objekte sind Handles in einer Host-Tabelle.
- libSystem: `OSAtomic*` (Vergleichen-und-Tauschen, Addieren, Bitoperationen, 64 Bit, Spinlocks), `statfs`,
  `pread`/`pwrite`, `confstr`, `host_info`, `getpwuid`, ASL (Ausgabe mit `QRX_DARWIN_ASL=1`), `kill(pid, 0)` fragt
  den Host (veraltete Sperrdateien).
- CoreFoundation: `CFRunLoopTimer*` (laufen in derselben Schleife wie NSTimer), `CFReadStream` auf Dateien,
  `CFStringCreateWithFormatAndArguments`, `CFURLCreateAbsoluteURLWithBytes`, `CFCopySearchPathForDirectoriesInDomains`;
  `CFRunLoopRunInMode` arbeitet Timer und Ereignisse ab.
- QRXPPC: AltiVec-Grundmenge im Interpreter (`lvx`/`stvx`, Element-Laden/Speichern, `lvsl`/`lvsr`, `vperm`,
  `vsel`, `vsldoi`, logische Operationen, `vsplt*`, VRSAVE, VSCR). Die ppc_7400-Ausgaben von WebCore und
  JavaScriptCore verwenden sie ohne Prüfung.
- `qd_nsurl.c`: URL-Ladesystem von Foundation. NSURLRequest/NSMutableURLRequest, NSURLResponse/NSHTTPURLResponse,
  NSURLConnection (http und https über libcurl des Hosts, `CURL=0` baut ohne; `file:` und `data:` direkt; die
  Delegat-Aufrufe kommen in der Run-Loop in Apples Reihenfolge), NSURLCache (speichert nichts), NSURLProtocol,
  Zugangsdaten, Cookies (curls Cookie-Speicher in `~/Library/Cookies`), NSAppleEventManager, NSTimeZone,
  NSScriptSuiteRegistry. `QRX_DARWIN_TRACE_NET=1` zeigt die Ladevorgänge.
- `qd_imageio.c`: ImageIO-Bildquellen (`CGImageSource*`, auch inkrementell für WebKit) über die Decoder von
  `qd_toolbox.c` (PNG, JPEG, GIF, BMP, TGA, TIFF).
- CoreFoundation: `CFRunLoopObserver*` (vor Timern, vor und nach dem Warten), `CFWriteStream` in den Speicher,
  `CFPropertyListCreateFromStream`. libSystem: Multiprocessing Services (Semaphoren, kritische Bereiche),
  `pthread_rwlock_*`, Mach-Ports und `bootstrap_look_up` (Dienste gibt es nicht: PubSub fängt das ab).
- `QRX_DARWIN_IMAGES=1` zeigt die Adressbereiche der geladenen Images.

- `qd_controls.inc` (in `qd_appkit.c` eingebunden): Steuerelemente für Nibs und Code. NSControl/NSCell mit
  Aktionen, NSButton(Cell) (Druck-, Häkchen-, Radio-Knöpfe), NSTextField(Cell) mit Eingabe, NSSearchField,
  NSPopUpButton, NSSlider, NSSegmentedControl, NSMatrix, NSBox, NSProgressIndicator, NSTabView, NSSplitView,
  NSScrollView/NSClipView/NSScroller, NSToolbar/NSToolbarItem, NSImage/NSBitmapImageRep (Größen aus PNG-, GIF-,
  JPEG-, TIFF-, BMP- und ICNS-Köpfen), NSTrackingArea, NSShadow,
  NSViewController, NSAnimation (springt zum Ende), NSWorkspace. Ausklappmenüs öffnen sich noch nicht auf dem
  Bildschirm.
- CoreFoundation: `CFSet*`, `CFStringFind(WithOptions)`, `CFStringCreateWithSubstring`, Zeichensatz-Umrechnungen
  zwischen CF, NSString und IANA-Namen, `CFURLGetBytes`, `CFURLGetByteRangeForComponent`. CoreGraphics: die
  `CGRect*`-Geometriefunktionen und `CGRectNull`. LaunchServices: Uniform Type Identifiers (`UTType*`,
  `kUTType*`, `kUTTagClass*`) aus einer festen Tabelle der üblichen Typen. Foundation: NSScriptCommand.
- Wichtig für alle Seitentabellen: `ak()` ist `noipa`. GCC hatte aus dem `calloc` darin ein malloc-Attribut
  abgeleitet und Schreibzugriffe über das Ergebnis als tot entfernt (`setContentView:` verlor die Clip-Ansicht).

- Objective-C: Weiterleitung von Nachrichten. Überschreibt eine Klasse `-forwardInvocation:` und kennt einen
  Selektor nicht, baut die Laufzeit über `methodSignatureForSelector:` eine NSInvocation, ruft
  `forwardInvocation:` und liefert den Rückgabewert (nicht für Struktur-Rückgaben und Metaklassen). Das braucht
  WebKits `_WebSafeForwarder`.
- Strukturen wie CFRange gibt Darwin-PPC über einen versteckten Zeiger in r3 zurück, die Argumente rücken eins
  weiter (`CFStringFind`, `CFURLGetByteRangeForComponent`).
- AppKit: Symbolleiste über dem Inhalt (`NSToolbar` mit Element-Ansichten, Bild-Elementen als Knöpfe, flexiblen
  Abständen), Bilder werden jetzt gezeichnet (PNG, JPEG, GIF, TIFF, BMP aus Datei oder Daten, auch in Zellen und
  Knöpfen; PDF noch nicht), `NSDrawThreePartImage`, `NSDrawNinePartImage` und das private
  `_NSDrawThreeSectionImage` (Reihenfolge Anfang, Ende, Mitte). Ohne gesetzte Größe gilt die Pixelgröße.
- Foundation/WebKit-Kategorien: `-_web_domainFromHost`, `-_web_domainMatches:`, die
  `…StringWith…Mapping`-Methoden, `-_web_createDirectoryAtPathWithIntermediateDirectories:attributes:`,
  NSURLConnectionDelegateProxy. CoreGraphics: `CGColorCreateGenericRGB/Gray`, `CGColorGetConstantColor`,
  `kCGColorWhite/Black/Clear`, `CGRectDivide`.
- CoreFoundation-Lücken (`qd_cf.c`) und CFNetwork (`qd_cfnet.c`): veränderliche Strings, CFCharacterSet,
  URL-Bestandteile und Auflösung gegen eine Basis-URL (RFC 3986), CFDate/CFTimeZone/CFError, Bundle-Lokalisierung,
  CFNotificationCenter (alle Zentren lokal), CFHTTPMessage und CFHTTPAuthentication (nur Basic). Cookies, CFHost
  und Proxys sind Platzhalter.

- Schriften für WebCore: `CTFontCopyGraphicsFont`, `CGFontGetGlyphsForUnichars`, `CGFontGetGlyphAdvancesForStyle`
  (Schrift, Matrix, Stil, Glyphen, Anzahl, Vorschübe), Leading, x-Höhe, Versalhöhe, Tabellen (`CGFontCopyTableForTag`),
  `CTFontGetBoundingRectsForGlyphs`, `-[NSFont matrix]`. NSFontManager kennt die üblichen Mac-Familien (Lucida Grande,
  Helvetica, Times, Courier, Monaco, Georgia, Verdana …) mit PostScript-Namen und Schnitten; gezeichnet werden sie
  mit einer serifenlosen, Serifen- oder dicktengleichen Host-Schrift (DejaVu, Liberation oder Free).
- libSystem: `vm_map` (anonymer, ausgerichteter Speicher für JavaScriptCore), `nextafter`, `backtrace` (leer),
  CommonCrypto `CC_SHA256*`. CoreFoundation: `kCFRunLoopDefaultMode`/`kCFRunLoopCommonModes` haben jetzt Werte
  (ohne sie plant WebCore keine Verbindung ein und startet sie nie). NSMapTable (Instanzen sind CF-Wörterbücher).
- NSURLConnection: `startImmediately:` steht beim privaten Initialisierer im sechsten Argumentwort
  (`maxContentLength` ist `long long`); die Verbindungsliste übersteht Rückrufe, die die Verbindung freigeben.
- Text in CGContext: die Textposition ist die Verschiebung der Textmatrix (wie bei Apple); WebCore setzt die
  Schriftgröße 1 und die Größe in die Textmatrix. Scherung und Drehung aus Textmatrix und CTM gibt FreeType
  weiter (WebCores künstliche Kursivschrift). `CGContextGetUserSpaceToDeviceSpaceTransform`, CommonCrypto `CC_MD5*`.
- Bei einem Fehler im Host-Code nennt qrx-darwin die native Funktion und gibt die Host-Aufrufkette aus
  (`addr2line -e qrx-darwin`).
- Threads richtig getrennt (Voraussetzung für JavaScript): `pthread_getspecific`/`setspecific` gelten je Thread
  (vorher teilten sich alle Threads die Werte, z. B. JavaScriptCores `WTFThreadData`); `pthread_main_np` ist nur im
  Haupt-Thread 1; `pthread_get_stackaddr_np`/`stacksize_np` liefern den echten Stapel des Threads;
  `pthread_mach_thread_np`, `mach_thread_self` (je Thread), `thread_suspend`/`thread_resume`/`thread_get_state`
  (PPC_THREAD_STATE) für den konservativen Garbage Collector, der die Stapel der anderen Threads absucht.
- Lauf-Schleife: `performSelectorOnMainThread:` aus einem anderen Thread wird in die Haupt-Schleife gestellt (mit
  `waitUntilDone:` wartet der Aufrufer); Timer, Sockets und NSURLConnection-Rückrufe laufen nur im Haupt-Thread,
  die AppKit-Ereignisschleife bedient NSURLConnection jetzt selbst. Vorher lud WebKit Seiten in einem
  Hintergrund-Thread, und JavaScriptCores Parser brach wegen falscher Stapelgrenzen mit „Parse error“ ab.

Safari 5.0.6 kommt damit durch die WebKit-Initialisierung (PubSub mit C++-Ausnahmen), lädt `Browser.nib` und zeigt
sein Browserfenster auf QRXDesktop: Symbolleiste mit Vor/Zurück, Adressfeld und Google-Suchfeld,
Lesezeichenleiste und WebView. Die Startseite wird über NSURLConnection angefragt; ohne Netz zeigt WebCore Safaris
Fehlerseite. Lokale HTML-Seiten (`file://`) werden mit CSS, Tabellen, Farben und serifenlosen, Serifen- und
dicktengleichen Schriften dargestellt; JavaScript läuft (`document.write`, `innerHTML`, DOM-Zugriffe). Es fehlen
noch: QuartzCore, NSBezierPath und NSTableView. Das Fenster wird noch zu oft neu gezeichnet.
Opera 10b1 (Carbon) läuft unverändert weiter.

iTunes 10.6.3 (nur lokal; `CoreFP.framework` aus dem iTunes-Paket muss mit unter
`System/Library/PrivateFrameworks` liegen) startet bis zum Lizenz-Dialog. Dafür nötig waren:
- Dateizweige: `FSGetForkSize`, `FSGetForkPosition`, `FSSetForkPosition`, `FSWriteFork`, `FSFlushFork`,
  `FSGetDataForkName`/`FSGetResourceForkName`. Vorher las iTunes seine `Localizable.strings` als leere Datei und
  zeigte einen leeren Fehlerdialog.
- `CFPropertyListCreateFromXMLData` liest XML-, Binär- und „strings“-Listen (UTF-16), `sscanf` beachtet `h`/`hh`
  und die Feldbreite bei Zahlen (iTunes zerlegt Schlüssel wie „128.001“ mit `%hd.%hd`).
- Security: ein leerer Schlüsselbund (`SecKeychainSearchCopyNext` meldet errSecItemNotFound; vorher lief die
  Suche endlos), `getpwuid_r`/`getpwnam_r`, `CSCopyUserName`, `arc4random`, `task_get_special_port`,
  `GetApplicationTextEncoding`.
Stand 2026-12-16 (nur lokal getestet, keine Apple-Dateien im Repo):
- **Lizenzdialog:** NSAttributedString/NSMutableAttributedString/NSTextStorage und NSText/NSTextView mit
  Zeilenumbruch und Bildlauf; RTF wird zu Text umgewandelt (`License.rtf` erscheint lesbar). „Agree“ funktioniert.
  Im automatischen Test hat `QRX_DARWIN_KEYS="40000:click@757;525"` den Knopf „Agree“ geklickt.
- **Dateien:** `FSGetVolumeInfo`/`FSGetVolumeParms` (beschreibbares H+-Volume), Zugriffsrechte in
  `FSCatalogInfo.permissions` (vorher „gesperrtes Volume“), `FSGetForkCBInfo` (auch Iteration über alle offenen
  Zweige), `FSMoveObject`, `FSRenameUnicode`, `FNNotify`/`FNSubscribe`; `FSFindFolder` kennt `pfrm`, `sdat`, `trsh`,
  und System-Frameworks werden zuerst unter `QRX_DARWIN_ROOT` gesucht.
- **Ressourcen:** `Contents/Resources/<Programm>.rsrc` eines gebündelten Mach-O-Programms ist beim Start die
  aktuelle Ressourcendatei, wie bei Carbon (iTunes merkt sich `CurResFile()`).
- **`dlopen`:** private Frameworks, die der Installer unter `QRX_DARWIN_ROOT/System/Library/PrivateFrameworks`
  ablegt (CoreFP, CoreFP1), werden als echter PowerPC-Code geladen.
- **CoreAudio (neu, `qd_coreaudio.c`):** AudioComponent/Component Manager für Ausgabe-Units, AudioUnit-Eigenschaften
  und Render-Callback, ein Ausgabe-Thread mischt in den Ring von `qd_sound.c`; HAL-Objekte (System, Gerät, Stream).
  Vorher meldete iTunes „-200“.
- **CoreText (neu, `qd_coretext.c`):** CTFont, CTLine (Zeichnen, Maße, Kürzen), CTFramesetter/CTFrame mit
  Zeilenumbruch.
- **Mach-IPC im Prozess:** echte Ports mit Nachrichtenwarteschlangen (`mach_msg` senden/empfangen, Zeitlimit,
  Antwort-Ports). iTunes' Hauptthread wartet per `mach_msg` auf Hilfsthreads.
- **Run Loops je Thread:** `CFRunLoopGetCurrent` liefert auf Nebenthreads einen eigenen Run Loop; Timer und
  Quellen laufen in dem Thread, dessen Run Loop sie hinzugefügt wurden (`CFRunLoopRun`/`CFRunLoopStop` je Run Loop).
  Vorher hingen iTunes' Hilfsthreads an Timern, die nie feuerten.
- Weiteres: `___memcpy_chk` und andere `_chk`-Varianten, `__dynamic_cast`, `UCGetCharProperty`,
  `UCCompareTextDefault`, `CGColorGetComponents`/`NumberOfComponents`/`ColorSpace`, `CGImageCreateWithImageInRect`,
  `CGDataProviderCreateDirect`, `CGImageSourceCreateWithDataProvider`, Bonjour (`DNSService*` ohne gefundene
  Dienste), DiskArbitration/FSEvents-Sitzungen ohne Ereignisse.
- **CoreText-Speicher:** Zeilen und Absatzstile werden beim letzten `CFRelease` freigegeben. iTunes erzeugt
  zehntausende; vorher lief die Kennungstabelle voll, und die Seitenleiste verlor nach einigen Bildern ihre Texte.
iTunes zeigt danach „Checking iTunes Library…“ und das Hauptfenster: Wiedergabeknöpfe, Lautstärke, LCD-Anzeige,
Ansichtsknöpfe, Suchfeld, Seitenleiste mit Symbolen und Texten (Mediathek, Store, Geteilt, Genius,
Wiedergabelisten) und die untere Leiste. Ohne Netz meldet iTunes danach korrekt „could not connect to the iTunes
Store“. Offen sind ein Fehlerdialog „An unknown error occurred (-50)“ beim Anlegen der Mediathek (die Ursache liegt
in iTunes' asynchroner Fehlerwarteschlange) und NSTableView für die Titelliste.

#### iTunes-Einstellungen und NSTableView (2026-12-19)
- **NSTableView/NSTableColumn/NSTableHeaderView** (`qd_controls.inc`, Präfix `tbl_`/`tc_`/`th_`): Datenquelle
  (`numberOfRowsInTableView:`, `tableView:objectValueForTableColumn:row:`), Delegate-Zellen
  (`dataCellForTableColumn:row:`, `willDisplayCell:`), Auswahl mit Cmd/Shift, Checkboxen über
  `tableView:setObjectValue:forTableColumn:row:`, Doppelklick, Pfeiltasten, Gitter, Wechselfarben, Kopfzeile mit
  Klick an den Delegate. `NSScrollView` legt Kopf-Clip und Eckview dazu. Aus Nibs werden `NSTag` (iTunes findet
  Tabellen per `viewWithTag:`) sowie eingebettete `NSDelegate`/`NSDataSource` gelesen. Dazu **NSIndexSet** und
  **NSMutableIndexSet**.
- **Modale Sitzungen als Stapel:** `runModalForWindow:`, `beginModalSessionForWindow:`/`runModalSession:`/
  `endModalSession:`, `stopModal`, `stopModalWithCode:`, `abortModal`; während einer Sitzung gehen Mausklicks nur
  an das modale Fenster.
- **Hauptmenü aus dem Nib:** das Objekt „MainMenu“ bzw. „Main Menu“ der Namenstabelle wird `setMainMenu:`; der
  Nib-Owner wird nach dem Laden aus den Objektlisten entfernt (vorher blieb er für immer festgehalten, und iTunes'
  Dialog-Controller wurde nie freigegeben). Tastenkürzel fallen auf Carbon-Menüs zurück; Modifier werden je
  Taste festgehalten, Modifier-Tasten selbst sind `flagsChanged`.
- **Toolbars aus Nibs:** `NSToolbar`/`NSToolbarItem` werden dekodiert (`NSWindowTemplate` legt die Toolbar unter
  „NSViewClass“ ab). Einträge ohne eigene View zeigen Symbol und Beschriftung (`_QRXToolbarItemView`), auswählbare
  Einträge bleiben markiert; die Höhe richtet sich nach dem Anzeigemodus (Symbol+Text 56, nur Symbol 36,
  nur Text 28).
- **CGColor-Freigabe:** `CGColorRelease`/`CFRelease` geben Farben frei. iTunes erzeugt tausende; vorher lief die
  CG-Objekttabelle (8192) voll, danach bekam kein Fenster mehr einen Zeichenkontext (leeres Einstellungsfenster,
  fehlendes LCD). Läuft die Tabelle voll, meldet `qrx-darwin` einmal, welche Objektart sie füllt.
- **icns-Decoder** (`qd_toolbox.c`): PNG-Einträge und die klassischen RLE-Formate `is32`/`il32`/`ih32`/`it32` mit
  Masken; `NSBitmapImageRep initWithCGImage:` behält das Bild (iTunes lädt so seine Einstellungssymbole).
- Debug: `QRX_DARWIN_OBJC=Wort,Wort` filtert die Nachrichten-Trace nach Klasse oder Selektor („Klasse sel“ für
  beides), `QRX_DARWIN_TRACE_RC=Klasse` zeigt retain/release mit Zähler, `QRX_DARWIN_DEBUG_2D=1` die
  2D-Komposition, `QRX_DARWIN_SHOT_LAST` holt einen gedrosselten letzten Frame nach.

Stand: Cmd+, öffnet iTunes' Einstellungen; alle sieben Bereiche (Allgemein, Wiedergabe, Freigabe, Store,
Kindersicherung, Geräte, Erweitert) lassen sich umschalten, das Fenster passt seine Größe an, und unter „Freigabe“
zeigt die NSTableView die 14 Wiedergabelisten mit Checkboxen.

#### Safari: Einstellungen und Lesezeichen (NSPreferences, NSOutlineView) (2026-12-19)
- **NSPreferences/NSPreferencesModule** (private AppKit-Klassen, die Safari als `WBPreferences` nutzt):
  `+sharedPreferences`, `addPreferenceNamed:owner:`, `showPreferencesPanel` baut ein Fenster mit Toolbar (ein Eintrag
  je Modul). Beim Umschalten lädt das Modul sein Nib (`preferencesNibName`, Outlet `preferencesView`), bekommt
  `initializeFromDefaults`/`willBeDisplayed`/`moduleWasInstalled`, und das Fenster passt seine Größe an (obere Kante
  bleibt). Die AppKit-Systembilder einiger Toolbar-Symbole gehören Apple und werden nicht mitgeliefert.
- **Checkboxen in neueren Nibs:** nur `NSAlternateImage` (`NSSwitch`/`NSRadioButton`) verrät den Typ; ein
  `NSButtonCell`-Objektwert ist sein Zustand (CFNumber oder CFBoolean), nicht sein Titel.
- **NSOutlineView** (`qd_controls.inc`, Präfix `ol_`): eine NSTableView, deren Zeilen die sichtbaren Knoten eines
  Baums sind. Bei jedem Neuaufbau wird der Baum über `outlineView:numberOfChildrenOfItem:`/`child:ofItem:`/
  `isItemExpandable:` flach gelegt; Werte kommen aus `outlineView:objectValueForTableColumn:byItem:`, Delegate-Zellen
  aus `outlineView:willDisplayCell:forTableColumn:item:`. Einrückung je Ebene, Aufklapp-Dreieck in der
  Outline-Spalte (Klick, Opt+Klick für alle Unterknoten, Pfeil links/rechts), `expandItem:`/`collapseItem:` mit
  `shouldExpandItem:` und den Will/Did-Notifications, `itemAtRow:`, `rowForItem:`, `levelForItem:`, `parentForItem:`;
  die Auswahl folgt beim Auf- und Zuklappen ihren Knoten. Nib-Schlüssel: Outline-Spalte und Einrückung.
- **NSBox** führt ihren Inhalts-View immer mit (wie Cocoa, unabhängig von dessen Autoresizing-Maske),
  **NSSplitView** ist geflippt (oberer Bereich zuerst), **NSCalendarDate** hat Kalenderfelder
  (`dayOfMonth`, `dayOfCommonEra`, `dateByAddingYears:…`, `descriptionWithCalendarFormat:`), und Klassenkonstruktoren
  von NSDate liefern die Klasse des Empfängers. `_CACFViewCreate` (Cover Flow) gibt ein leeres CF-Objekt zurück –
  Cover Flow bleibt grau, die Liste darunter funktioniert.
- **NSComboBox/NSComboBoxCell:** Textfeld mit Werteliste (aus dem Nib `NSPopUpListData`, per
  `addItemsWithObjectValues:` oder über eine Datenquelle); der Pfeil rechts schaltet wie bei unseren Pop-up-Knöpfen
  zum nächsten Wert und meldet `comboBoxSelectionDidChange:`. **NSFormatter/NSNumberFormatter** (Format „0.00“,
  Minimum/Maximum, `allowsFloats`, aus Nibs `NS.positiveformat`/`NS.min`/`NS.max`) prüft Eingaben und formatiert
  Zellwerte; **NSDecimalNumber** liefert CFNumbers (`decimalNumberWithMantissa:exponent:isNegative:` u. a.).
- Debug: `QRX_DARWIN_DUMP_VIEWS=Datei` schreibt höchstens einmal pro Sekunde den View-Baum des zuletzt gezeichneten
  Fensters (Klasse, Frame, Autoresizing-Maske).

Stand: Cmd+, öffnet Safaris Einstellungen mit zehn Toolbar-Einträgen, die Bereiche lassen sich umschalten.
Cmd+Opt+B zeigt die Lesezeichen: Sammlungen links (Verlauf, Lesezeichenleiste, Lesezeichenmenü …), rechts die
NSOutlineView mit Ordnern, Aufklappen und Auto-Click-Checkboxen; der Verlauf ist nach Tagen gruppiert.

#### iTunes: Musik importieren, Bibliothek speichern, Beenden (2026-12-19)
- **zlib** (`qd_libsystem.c`, Präfix `zs_`): `deflate*`/`inflate*`, `compress`/`uncompress`, `crc32`, `adler32`
  laufen über die zlib des Hosts (`-lz`, Paket `zlib1g-dev`). Der `z_stream` des Programms (56 Byte, big-endian)
  wird je Gastadresse auf einen Host-Stream gespiegelt; vor und nach jedem Aufruf werden Zeiger und Zähler
  übertragen. iTunes speichert damit `iTunes Library.itl` (komprimiert) und `iTunes Music Library.xml`.
- **Aliase:** `FSNewAlias`, `FSNewAliasMinimal`, `FSNewAliasFromPath`, `FSUpdateAlias`, `GetAliasSize` bauen einen
  Alias-Datensatz Version 2 (Volume „QRX“, Blattname, Mac-Pfad Tag 2, POSIX-Pfad Tag 18); `FSResolveAlias` liest
  Tag 18 zuerst. iTunes merkt sich so die importierten Dateien.
- **Text Encoding Converter:** `CreateUnicodeToTextInfo(ByEncoding)`, `ConvertFromUnicodeToText` (UTF-8 und
  MacRoman, `kTECOutputBufferFullStatus` bei vollem Puffer), `DisposeUnicodeToTextInfo`.
- **Beenden:** antwortet `applicationShouldTerminate:` mit `NSTerminateLater` (iTunes, solange ein Dialog offen
  ist), wartet NSApplication auf `replyToApplicationShouldTerminate:` und beendet erst dann.
- Debug: `QRX_DARWIN_FAULT_CHAIN=1` (PowerPC-Rücksprungkette bei Speicherfehlern, „after exit“ wenn das Programm
  schon beendet wurde), `QRX_DARWIN_TRACE_LOCKEY=Schlüssel` (wer `CFBundleCopyLocalizedString` danach fragt),
  `QRX_DARWIN_TRACE_SETSTR=Text` (wer einer Zelle diesen Text gibt), `QRX_DARWIN_TRACE_ERRNO=n`.

- **Formatierung:** printf/CFString-Formate verstehen Positionsangaben (`%2$@`, iTunes' Statuszeile
  „%1$S, %2$S, %3$S“) sowie `%S` (nullterminiertes UTF-16) und `%C` (unichar).
- **Locale:** `CFLocaleGetValue` kennt auch die Schreibweise der exportierten Konstanten
  (`kCFLocaleDecimalSeparator` …); `GetIntlResource` liefert `itl0` (Dezimal-/Tausendertrennzeichen, Datumsreihenfolge,
  12/24 Stunden, metrisch) und `itl1` (Tages-/Monatsnamen) aus der globalen Locale von QRX OS One.
  Debug: `QRX_DARWIN_TRACE_LOCALE=1`.
- **Dateien:** `FSExchangeObjects` (tauscht Inhalte, Namen bleiben; über `renameat2(RENAME_EXCHANGE)`) – so speichert
  iTunes Bibliothek und XML nach einer Änderung.
- **Maus:** `GetCurrentButtonState`/`GetCurrentEventButtonState` (iTunes' eigene Knöpfe verfolgen damit die Maus).
- **Beenden von Opera (Cmd+Q):** zwei Fehler im Ablauf nach `main`:
  - Endete ein Programm-Thread und lebte danach nur noch der Hauptthread, gab der endende Thread die CPU nie ab
    (`yield_` kehrt bei einem einzigen lebenden Thread sofort zurück) – das Programm hing. Der endende Thread
    übergibt jetzt immer an einen lebenden.
  - `crt1` prüft `__cxa_atexit`, indem es einen Handler mit einer Stack-Adresse als `dso` registriert und sofort
    `__cxa_finalize(dso)` aufruft. `__cxa_finalize` tat nichts, der Handler blieb liegen und stürzte bei `exit` ab.
    atexit- und `__cxa_atexit`-Handler stehen jetzt in einer gemeinsamen Liste (LIFO wie libc), `__cxa_finalize`
    führt die eines `dso` aus und entfernt sie. Debug: `QRX_DARWIN_TRACE_ATEXIT=1`.
  - `AERemoveEventHandler` entfernt installierte AppleEvent-Handler.
- **HTTP-Streams** (`qd_cfnet.c`, Präfix `hs_`): `CFReadStreamCreateForHTTPRequest` lädt über libcurl (Multi-
  Schnittstelle, angetrieben aus dem Run-Loop wie NSURLConnection). Methode, Kopfzeilen und Rumpf kommen aus der
  CFHTTPMessage; der Client-Callback hört OpenCompleted, HasBytesAvailable, EndEncountered oder ErrorOccurred;
  `kCFStreamPropertyHTTPResponseHeader` liefert die Antwort als CFHTTPMessage, `…HTTPFinalURL` die URL nach
  Umleitungen. `CFReadStreamRead` blockiert wie bei CFNetwork, bis Daten oder das Ende da sind. Fehler: NetDB
  bei unbekannten Hosts, sonst POSIX. Debug: `QRX_DARWIN_TRACE_HTTP=1`.
- **CFXMLParser-Baum:** `CFXMLTreeCreateFromData` (Elemente mit Attributen und `CFXMLElementInfo`, Text,
  Leerraum, Kommentare, CDATA, Processing Instructions, DOCTYPE; Entitäten ersetzt) mit `CFTreeGetChildCount`,
  `…ChildAtIndex`, `…FirstChild`, `…NextSibling`, `…Parent`, `CFTreeFindRoot`, `CFXMLNodeGetTypeCode`/`…String`/
  `…InfoPtr`, `CFXMLCreateStringByEscapingEntities`. Debug: `QRX_DARWIN_TRACE_XML=1`.
- `CFHTTPCookieCopyRequestHeaderFields`, `CFDateFormatterGetFormat` (ICU-Muster der Stile).

Stand: Eine selbst erzeugte WAV-Datei (Sinuston 440/660 Hz) in „Automatically Add to iTunes“ wird importiert,
nach `iTunes Media/Music/Unknown Artist/Unknown Album/` verschoben und mit Länge, Bitrate und Abtastrate in die
Bibliothek eingetragen; Bibliothek und XML werden geschrieben und beim nächsten Start gelesen. Die Titelliste
zeigt den Titel, die Statuszeile „1 song, 8 seconds, 1.4 MB“. **Play spielt den Titel ab:** das LCD zeigt Titel und
Fortschritt, die Ausgabe-Unit von CoreAudio liefert die Samples (mit `SDL_AUDIODRIVER=disk` nachgeprüft: 8 s,
links 440 Hz, rechts 660 Hz). Offen: der Dialog „unknown error (-50)“ beim Start (asynchroner Startpfad, nicht
XML oder HTTP); der Store braucht Netz zu Apple-Hosts (hier gesperrt, die Anfragen scheitern sauber); Cover Flow,
iPod und AAC-Kodierung fehlen.

## Fahrplan

1. **M1 (erledigt):** Lader, Binden, JIT, libSystem, erstes echtes Programm.
2. **M2 CoreFoundation nativ:** CFString/CFArray/CFDictionary/CFNumber/CFData/CFURL/CFBundle/CFPreferences/CFRunLoop;
   Objekte bleiben auf dem Host, das Programm hält Kennungen; `__cfstring`-Konstanten (CFSTR) werden beim Laden
   erkannt.
3. **M3 Carbon für Spiele:** Fenster, Ereignisse (Carbon Event Manager, WaitNextEvent), Menüs, Ressourcen
   (`.rsrc`/Resource-Forks), Dateien; Fenster auf QRXDesktop.
4. **M4 OpenGL/AGL:** OpenGL-1.x/2.x-Aufrufe nativ an den Host (Pi 4: V3D, Mesa), Byte-Reihenfolge der
   Client-Arrays; AGL-Kontexte auf das Fenster. Ziel: **Nanosaur 2**, danach **Halo-Demo**.
5. **M5 QuickTime, Sound Manager/CoreAudio → AHI/Host, Threads** (eine Host-Thread je PowerPC-Thread, JIT je Thread).
6. **M6 Objective-C und Cocoa:** Objective-C-1-Laufzeit nativ (Klassen der Programme im PowerPC-Speicher, native
   Klassen für Foundation/AppKit; `objc_msgSend` springt in den JIT oder nativ), Foundation/AppKit als Nachbau
   (Cocotron/GNUstep-Ideen, MIT/LGPL beachten).
7. **M7 QRX OS One:** Start aus dem Gast (`QRXDarwin Programm.app`) über einen Board-Dienst, Fenster und Eingabe über
   QRXDesktop, Dateien über hostfs; Pi-4-Abbild.

Offen: libstdc++ der Programme (C++-Laufzeit als PowerPC-Code aus GCC-Quellen oder nativ).
