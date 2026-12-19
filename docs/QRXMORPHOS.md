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
- **intuition.library** (`qrx_mos_gui.c`): echte AROS-Fenster auf dem Workbench-Screen –
  OpenWindowTagList und OpenWindow (NewWindow), CloseWindow, ModifyIDCMP, SetWindowTitles, Activate/
  Move/Size/ChangeWindowBox, WindowToFront/Back, WindowLimits, Begin/EndRefresh, RefreshWindowFrame,
  LockPubScreen/UnlockPubScreen, Get/FreeScreenDrawInfo, EasyRequestArgs als echter Requester, DisplayBeep;
  eigene Screens (OpenScreen, OpenScreenTagList mit den SA_-Tags, CloseScreen, ScreenToFront/Back,
  PubScreenStatus); Gadget-Listen (AddGList, RemoveGList, RefreshGList, RefreshGadgets, On/OffGadget,
  ActivateGadget); BOOPSI (NewObjectA auch mit eigener MUI-Klasse, DisposeObject, SetAttrsA, GetAttr).
- **graphics.library:** Pens und Zeichenmodi (SetAPen, SetBPen, SetDrMd, SetABPenDrMd, SetRPAttrsA,
  GetRPAttrsA mit RPTAG_FgColor/BgColor/PenMode), Move/Draw/PolyDraw, RectFill, EraseRect, SetRast,
  DrawEllipse, ScrollRaster, Read/WritePixel, WriteChunkyPixels, Text/TextLength, OpenFont/CloseFont/
  SetFont, ObtainBestPenA/ReleasePen, GetBitMapAttr, WaitTOF; Bitmaps (AllocBitMap, FreeBitMap,
  InitBitMap, AllocRaster/FreeRaster, InitRastPort auf eigenen RastPorts im Gastspeicher), Blitter
  (BltBitMap, BltBitMapRastPort, BltMaskBitMapRastPort, ClipBlit), Palette (SetRGB32, SetRGB4,
  LoadRGB32, LoadRGB4, GetRGB32, SetRGB32CM, ObtainPen, GetVPModeID), SetWriteMask, SetOutlinePen.
- **cybergraphics.library:** WritePixelArray, ReadPixelArray, FillPixelArray, Write/ReadRGBPixel,
  GetCyberMapAttr, LockBitMapTagList/UnLockBitMap: Der Bildspeicher liegt im Host, der Gast bekommt
  eine Kopie in seinem Speicher (ARGB32, bei 8 Bit und weniger LUT8), UnLockBitMap schreibt sie zurück.
- **diskfont.library:** OpenDiskFont, AvailFonts (Liste des Hosts, für den Gast mit 10- bzw.
  14-Byte-Einträgen und den Namen dahinter neu geschrieben; „zu klein“ meldet die fehlenden Bytes).
- **GadTools-Gadgets:** CreateContext, CreateGadgetA (alle Arten; Labels, Listen, TextAttr werden für
  den Host übersetzt und leben mit dem Gadget), FreeGadgets, GT_SetGadgetAttrsA, GT_GetGadgetAttrsA,
  GT_RefreshWindow, DrawBevelBoxA, WA_Gadgets. Die Gadgets sind AROS' eigene; der Gast sieht je Gadget
  eine 32-Bit-`struct Gadget` (GadgetID, UserData, Lage, Flags) und bei String-/Integer-Gadgets eine
  `StringInfo` mit Puffer und LongInt. IDCMP-Nachrichten tragen den Spiegel in IAddress; die
  Nachrichten der Fenster holt QRXMorphOS mit GT_GetIMsg, damit GadTools Klicks wie im Original
  aufbereitet.
- **Menüs:** gadtools.library CreateMenusA, LayoutMenusA, FreeMenus, Get/FreeVisualInfo, GT_GetIMsg,
  GT_ReplyIMsg, GT_Begin/EndRefresh; intuition SetMenuStrip, ClearMenuStrip, ResetMenuStrip,
  ItemAddress, OnMenu/OffMenu. Der Gast bekommt gespiegelte 32-Bit-`struct Menu`/`MenuItem` mit der
  GadTools-Benutzerangabe dahinter; CHECKED und NextSelect werden bei jedem `IDCMP_MENUPICK`
  nachgezogen.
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

## Fenster (QRX OS One 64)

![MorphOS-Fenster neben einem nativen AROS-64-Programm](qrxmorphos-side-by-side.png)

Links das MorphOS-PPC-Programm `mos-tests/gui.c` unter QRXMorphOS, rechts ein natives m68k64-Programm,
beide auf dem Workbench-Screen von QRX OS One 64 (EC64, 4 Kerne, Bild von `qrx_ec64_run --capture`).

- **Spiegelstrukturen:** Der Gast bekommt eigene 32-Bit-Strukturen `struct Window` (Position, Größe,
  Ränder, Flags, IDCMPFlags, RPort, UserPort, WScreen, IFont, GZZ-Maße), `RastPort` (Pens, Zeichenmodus,
  Stiftposition, Font, Textmaße, BitMap), `Screen` (Größe, Ränder, Font als TextAttr, ViewPort.ColorMap,
  RastPort), `TextFont` und `DrawInfo`. Ein Verzeichnis ordnet jede davon dem AROS-Objekt zu.
- **Ohne Kopie:** Zeichenketten, Pixelfelder (RGB, ARGB, LUT8 …) und WORD-Felder übergibt die Brücke
  direkt, denn Gastspeicher ist gewöhnlicher Hostspeicher und der 68100EC64 ist wie der PowerPC big endian.
- **IDCMP:** AROS-Nachrichten werden sofort beantwortet und als Gast-IntuiMessage (Class, Code,
  Qualifier, Maus, Zeit, IDCMPWindow) an den Gast-UserPort gehängt; das signalisiert den Gast-Task. Die
  Gast-ReplyMsg gibt die Kopie frei. Wartet jeder Gast-Task, wartet der Host-Task auf die Fenstersignale
  und CTRL-C, statt eine Verklemmung zu melden; der Prozess verbraucht dabei keine Rechenzeit.
- **Aufräumen:** Bricht ein Programm ab, schließt QRXMorphOS seine Fenster, gibt Screens, Fonts und
  DrawInfos frei.
- **Ohne Grafik:** intuition, graphics und cybergraphics werden erst bei Bedarf geöffnet. Auf einem System
  ohne Grafik (oder auf dem Linux-/macOS-Host) schlagen Fenster sauber fehl, Requester erscheinen als Text.
- **Eigene RastPorts:** Legt ein Programm einen RastPort in seinem Speicher an (InitRastPort, dann
  `rp.BitMap = AllocBitMap(...)`), bekommt der Host beim ersten Zeichenaufruf einen eigenen RastPort
  auf dieselbe Bitmap; zeigt der Gast-RastPort später auf eine andere Bitmap, folgt der Host. Eine
  planare Bitmap, die das Programm selbst baut (InitBitMap, AllocRaster), wird für den Host eingepackt:
  ihre Planes zeigen in den Gastspeicher.

![GadTools-Menü eines MorphOS-Programms](qrxmorphos-menu.png)

![GadTools-Gadgets eines MorphOS-Programms](qrxmorphos-gadgets.png)

`mos-tests/gadgets.c`: Knopf, Checkbox, Cycle, String (nach Klick und Eingabe „abcqrx“), Slider und
Listview, dazu ein DrawBevelBox, alles aus PPC-Code über gadtools.library.

![Eigener Screen eines MorphOS-Programms](qrxmorphos-screen.png)

`mos-tests/screen.c` auf seinem eigenen 640×480-Screen: eine Bitmap aus AllocBitMap, mit eigenem RastPort
bemalt und zweimal ins Fenster geblittet (rechts nach LockBitMapTagList mit dem blauen Balken, den das
Programm direkt in die Pixel geschrieben hat), daneben eine selbst gebaute planare Bitmap in Farbe 1
(per SetRGB32 gelb) und Text in topaz aus OpenDiskFont.

### MUI (Zune) und der STACKED-Fehler im AROS-64-Port

![MorphOS-MUI-Programm auf Zune](qrxmorphos-mui.png)

`mos-tests/mui.c`, ein MorphOS-MUI-Programm (Application, Window, Text, Button, String), unter
QRXMorphOS auf Zune in QRX OS One 64, nach dem Klick auf den Knopf.

MorphOS-Programme sind fast alle MUI-Programme; die Brücke führt sie auf Zune, AROS' MUI:

- **muimaster.library im Gast:** `MUI_NewObjectA`, `MUI_DisposeObject`, `MUI_RequestA`, `MUI_Error`,
  `MUI_SetError`, `MUI_MakeObjectA`, dazu `NewObjectA`, `DisposeObject`, `SetAttrsA` und `GetAttr` in
  intuition. Jedes Zune-Objekt bekommt ein Gast-Proxy-Objekt; vor ihm liegt (`obj[-4]`, wie bei BOOPSI)
  eine Gast-`IClass`, deren `h_Entry` in den Host führt. Ruft das Programm `DoMethod` über den
  Klassen-Dispatcher (CallHookPkt bzw. EmulCallDirect68k), landet das in `qrx_mos_mui.c`.
- **Attribute:** Die Typen (Zahl, Zeichenkette, Objekt, Feld) erzeugt `gen_mos_mui.py` aus AROS'
  `mui.h` (`qrx_mos_mui_tab.h`). Zeichenketten und Objekte werden zwischen Gast und Host übersetzt,
  32-Bit-Zahlen vorzeichenrichtig erweitert.
- **Methoden:** OM_SET/OM_GET, OM_ADDMEMBER, MUIM_Set/NoNotifySet, MUIM_Notify (auch mit
  MUIM_CallHook auf Gast-Hooks, also PPC-Code), MUIM_CallHook, MUIM_Application_NewInput (eigenes
  Gast-Signalbit je Application, Wait deckt es ab), MUIM_Window_SetCycleChain, List_Insert/
  InsertSingle/GetEntry; andere Methoden reicht die Brücke mit übersetzten Objekt-Argumenten durch.
- **Aufräumen:** Endet das Programm, entsorgt QRXMorphOS übrig gebliebene Applications und
  danach seine eigenen Klassen.

#### Process.mui

Zune führt `MUIM_Process_Process` auf einem eigenen AROS-Task aus; dort kann der PPC-Code des
Programms nicht laufen (nur auf dem Task des Interpreters). QRXMorphOS ersetzt Process.mui daher:
ein Process-Objekt ist ein Zune-Semaphore-Objekt mit einem Datensatz (Quellobjekt, Quellklasse,
Name, Priorität, Stack, ein Kill-Wort im Gastspeicher). `MUIM_Process_Launch` (und AutoLaunch)
startet einen emulierten Task, der direkt in den Gast-Dispatcher des Quellobjekts (bzw. von
`MUIA_Process_SourceClass`) mit `MUIM_Process_Process(&kill, proc)` springt, MorphOS- wie OS4-artig;
`MUIM_Process_Signal` signalisiert ihn, `MUIM_Process_Kill` setzt kill, schickt CTRL-C und wartet
(der Aufruf läuft alle 20 ms erneut), `MUIA_Process_Task` liefert ihn, DisposeObject wartet auf sein
Ende. Unterklassen von Process.mui (`MUI_CreateCustomClass(…, "Process.mui", …)`) bekommen
Semaphore.mui als Zune-Oberklasse; ihre Process-Methoden laufen über `super_dispatch` hier. In einem
verschachtelten Aufruf (das DoSuperMethod einer Unterklasse über CallHookPkt) wartet Kill über
`qrx_mos_nested_until` (siehe unten). `mos-tests/proc.c` prüft beides in
`test_mos_mui.sh` (Zune in QRX OS One 64). Anlass: Odyssey unter QRXOS4.

#### Warten in einem verschachtelten Aufruf

Ein Task kann sonst nur auf oberster Ebene blockieren: Ruft das System das Programm zurück (ein
MUI-Dispatcher, ein Hook), liegt der Aufruf auf dem Host-Stack. Wait und WaitPort lassen dort
jetzt die anderen Tasks laufen (`qrx_mos_nested_wait` in qrx_mos.c, ein Scheduler-Durchlauf auf
oberster Ebene), bis eines der Signale eintrifft. Vorher kam sofort CTRL-C zurück („would block
forever“). Ebenso warten ObtainSemaphore auf ein Semaphor eines anderen Tasks sowie Kill und
DisposeObject von Process.mui (bis der Prozess endet); dafür gibt es `qrx_mos_nested_until` mit
einer Bedingung und optionaler Frist. Verschachtelte Wartende enden in umgekehrter Reihenfolge:
Ein äußerer Task geht erst weiter, wenn der innere fertig ist. `QRX_MOS_NONESTWAIT` schaltet das ab (zum Vergleich),
`QRX_MOS_SCHEDDEBUG` protokolliert es. Test: `mos-tests/threads` (ein Hook wartet auf das Signal
und die Nachricht eines Prozesses). Anlass: Odyssey unter QRXOS4, das in einem Dispatcher auf
seine Threads wartet.

#### Listtree.mcc

Zunes Listtree hält seine Knoten (`struct MUIS_Listtree_TreeNode`) im Host-Speicher, mit
64-Bit-Zeigern. Das Programm bekommt Spiegel im 32-Bit-Layout (`tn_Name` 8, `tn_Flags` 12,
`tn_User` 14). Die Brücke bringt sie auf den neuesten Stand, wenn ein Knoten vorbeikommt.
Insert, GetEntry, FindName, GetNr, Remove, Open, Close und Rename übersetzen Knoten in beide
Richtungen: aus DoMethod, aus DoSuperMethod einer Unterklasse (RapaGUI) und wenn Zune eine
Unterklasse des Programms aufruft. `MUIA_Listtree_Active` und die Display-, Sort-, Construct-
und Destruct-Hooks sind ebenfalls abgedeckt. AROS' Listtree liefert bei OM_GET von
`MUIA_Listtree_Active` den Knoten von NListtree statt des eigenen; die Brücke bildet ihn
zurück ab. AROS' Listtree nimmt die Hooks nur in OM_NEW an; laut Autodoc sind sie [IS.], und
RapaGUI setzt sie per SetAttrs. Deshalb bekommt das Programm für „Listtree.mcc“ eine
Unterklasse der Brücke (`lt_class`). Diese gibt Zune immer eigene Construct-, Destruct- und
Display-Hooks, die zu den Hooks des Programms weiterleiten, auch zu später gesetzten. Ohne Hook
des Programms verhalten sie sich wie Zune ohne Hook. Test: `mos-tests/lt` in `test_mos_mui.sh`, wenn der AROS-Build Listtree.mcc hat
(`classes-zune-nlist-class-quick classes-zune-nlisttree-class-quick
workbench-classes-zune-listtree`).

#### Layout-Hooks und Clip-Regionen

`MUIA_Group_LayoutHook` (LumiGram): Zune ruft den Hook mit einer `struct MUI_LayoutMsg` im
Host-Speicher. Die Brücke legt eine Gastfassung an (`lm_Type` 0, `lm_Children` 4 als MinList
der Gast-Stellvertreter, `lm_MinMax` 8 mit sechs WORDs, `lm_Layout` 20; 36 Bytes), ruft den
Hook des Programms und schreibt MinMax und Layout zurück. Ohne diese Übersetzung meldeten die
Gruppen keine Mindestgröße, und LumiGrams Fenster öffneten 8 px breit. Dazu kommen
`MUI_Layout` (-126), `MUI_AddClipRegion`/`MUI_RemoveClipRegion` (-180/-186; MUI übernimmt die
Region und gibt sie beim Entfernen frei, die Brücke vergisst deshalb die Gast-Region),
`ClearRectRegion` (graphics -522), `InstallLayerHook` (layers -198, ohne Wirkung) und
`CurrentTime` (intuition -84).

#### Scrollgroup.mui als externe Klasse

Ist Zunes Scrollgroup als externe Klasse gebaut (`Classes/Zune/Scrollgroup.mui`, wie im
Desktop-Prebuilt), fehlt OM_GET in dem Dispatcher, den genmodule aus `scrollgroup.conf` erzeugt.
`MUIA_Scrollgroup_Contents`, `_VertBar` und `_HorizBar` lieferten deshalb 0, und RapaGUI-Programme
(Vault unter QRXOS4) riefen danach Methoden auf NULL auf. Die AROS-Korrektur steht in
`tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-zune-scrollgroup.patch`. Für ältere Builds beantwortet
die Brücke die drei Attribute selbst (`sg_get`), wenn Zune 0 liefert. Sie nimmt dafür die Gruppe,
die Scrollgroups OM_NEW anlegt: Inhalt, senkrechter Balken, waagrechter Balken, Knopf. Test:
`mos-tests/lt` in `test_mos_mui.sh`; mit `QRX_ZUNE_CLASSES=<Verzeichnis>` kopiert das Skript
weitere Zune-Klassen in den Gast. Ohne Scrollgroup.mui meldet der Test SKIP.

#### MUIM_List_Display

`MUIM_List_Display` (entry, array, entry_pos, preparses) übergibt Arrays von String-Zeigern, eines
pro Spalte; `array[-1]` ist die Position des Eintrags. Bisher gingen Zunes Host-Arrays als gekürzte
64-Bit-Zeiger an das Programm. Rief eine Unterklasse (RapaGUIs Listen in Vault) DoSuperMethod mit
einer eigenen Kopie der Nachricht auf, schrieb Zune die Strings an eine falsche Adresse. Die
Listen blieben leer. Jetzt bekommt jede Seite eigene Arrays. Was die andere Seite geschrieben hat,
kopiert die Brücke zurück: in `msg_to_guest` und `mcc_dispatch` für Nachrichten von Zune, in
`do_method` (`ld_do`) für Aufrufe des Programms. Gibt die Unterklasse Zunes eigene Nachricht
weiter, sieht das Programm danach auch, was Zunes List eingetragen hat. Zunes Arrays haben Platz
für die Spalten und zehn weitere. Zunes eigene Strings (Preparses aus dem Format) kopiert die
Brücke deshalb nur aus den ersten zehn Spalten. Test: `mos-tests/lt` (List.mui mit Display-Hook,
eine Unterklasse und eine Unterklasse, die die Nachricht kopiert).

`\33A[Adresse]` in Strings für Zunes Text-Engine (MUI 4) zeigt auf eine `struct MUI_AlphaData`
(Breite, Höhe, zwei LONGs, dann ARGB). Im Gast ist das eine Gast-Adresse, mit der Zune nichts
anfangen kann. RapaGUI (Vault) schreibt außerdem `\33A[Adresse,Länge]` in seine Listeneinträge.
Für Strings aus Display-Hooks und Display-Methoden bekommt Zune deshalb eine Kopie mit
Host-Adresse. Zeigt die Adresse auf eine `MUI_AlphaData` im Gast, wird nur die Adresse übersetzt
(gleiches Layout). Steht dort eine PNG- oder JPEG-Datei, wird sie dekodiert und zwischengespeichert;
die Decoder gibt es nur in QRXOS4 (`qrx_os4_png_decode`, schwache Platzhalter in QRXMorphOS). Mit
`QRX_MOS_MUILOG` protokolliert die Brücke die ersten 16 Bytes jedes solchen Bildes und das
Ergebnis. Test: `mos-tests/lt`.

Listenformate aus MUI 4/5 (`COL=`, `HIDDEN`, `MINWIDTH=<n>px`, `SORTABLE` mit Sortieren per Klick
auf den Spaltentitel und einem Dreieck für die Sortierrichtung, `ORDER`, `ISOBJECT` für Objekte
statt Texten, `ELIDE` zum Kürzen mit "...") und `MUIA_List_SortColumn` versteht Zune selbst, mit `tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-zune-list-format.patch`
(muimaster.library neu bauen). Ohne den Patch scheiterte Zunes ReadArgs am Format, und Zune zeigte
alle Spalten unformatiert, in Vault die versteckte ID-Spalte. Die Brücke folgt Zeigern in Zunes
Strings-Array nur in den Gastspeicher. Das Array hat ohne den Patch nur Platz für die Spalten.
Test: `mos-tests/mui` (eine Liste mit dem Format `H,SORTABLE BAR,E=RIGHT` und Titel im Fenster; der
Test klickt zweimal auf den Titel).

#### Eigene MUI-Klassen (MUI_CreateCustomClass)

![Eigene MUI-Klasse mit PPC-Dispatcher](qrxmorphos-mcc.png)

`mos-tests/mcc.c`: zwei Objekte einer eigenen Unterklasse von Area.mui (das untere aus einer
Unterklasse davon); ihr Inneres zeichnet der PPC-Dispatcher bei MUIM_Draw selbst.

- **Zwei Klassen je Klasse:** Für den Host legt QRXMorphOS eine Zune-Klasse an, deren Dispatcher die
  Nachricht in den Gast übersetzt und den PPC-Dispatcher des Programms aufruft. Der Gast bekommt eine
  32-Bit-`struct IClass` mit seinem eigenen Dispatcher und `struct MUI_CustomClass` (mcc_Class,
  mcc_Super, die Bibliotheksbasen). `cl_Super` zeigt auf eine Gast-Klasse, deren Dispatcher zurück in
  den Host führt: `DoSuperMethodA` landet in der Zune-Oberklasse. Ist die Oberklasse selbst eine
  Gast-Klasse, bleibt der Aufruf im Gast.
- **Nachrichten:** Reicht der Dispatcher die Nachricht weiter, die Zune geschickt hat, geht Zunes eigene
  Nachricht an die Oberklasse (danach werden MinMax und die Draw-Flags zurückgespiegelt). Eigene
  Nachrichten des Gasts (`DoSuperNew`, OM_SET mit eigener Tagliste) werden übersetzt. OM_NEW, OM_SET,
  OM_UPDATE, OM_GET, OM_DISPOSE, MUIM_Setup/Cleanup/Show/Hide, MUIM_AskMinMax, MUIM_Draw,
  MUIM_HandleEvent/HandleInput haben feste Übersetzungen, eigene Methoden (etwa über MUIM_Notify)
  gehen mit bis zu acht Argumenten durch.
- **Objektdaten:** Ein Objekt einer eigenen Klasse trägt vor den Instanzdaten (`INST_DATA`,
  `cl_InstOffset`) die Notify- und Area-Daten, die MUI-Makros lesen: `_mleft`, `_mwidth`, `_flags`,
  `muiRenderInfo` mit `_rp`, `_pens`, `_win`, `_screen`, `_dri`, `_window`, `_font`, dazu `_app` über
  MUI_GlobalInfo. Sie werden vor jedem Aufruf und nach jedem DoSuperMethod aus Zune nachgezogen.
  RastPort, Fenster, Screen und DrawInfo sind Spiegel der Zune-Objekte; Zeichenaufrufe auf `_rp(obj)`
  gehen an Zunes RastPort.
- **Dazu:** MUI_DeleteCustomClass, MUI_Redraw, MUI_RequestIDCMP/RejectIDCMP, MUI_ObtainPen/ReleasePen,
  MUI_AddClipping/RemoveClipping, MUI_BeginRefresh/EndRefresh, Ereignisbehandler
  (MUIM_Window_Add/RemEventHandler mit `struct MUI_EventHandlerNode`, ehn_Class auf die eigene Klasse).

Dafür musste ein Fehler im AROS-64-Port weg, der native Zune-Programme genauso traf: Jede über
`DoMethod` gebaute Nachricht kam mit `MethodID 0` an. Die Nachrichtenstrukturen deklarieren
`STACKED ULONG MethodID` (und rund 850 weitere `STACKED`-Felder) als 4-Byte-Feld am Anfang eines
8-Byte-Slots; die Varargs-Makros (`DoMethod`, `DoSuperMethod`, `CoerceMethod`) bauen ein IPTR-Array.
Auf dem little-endian x86-64 liest der Dispatcher zufällig die richtige Hälfte, auf dem big-endian
m68k64 die obere, also null. Auch GadTools-Gadgets (`CreateGadget`) scheiterten daran.

Behoben mit `tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-m68k64-stacked.patch` (nach dem
qrx-m68k64-Patch anzuwenden): In `arch/m68k64/include/aros/cpu.h` steht vor jedem `STACKED_*`-Feld ein
unbenanntes Bitfeld, das das Feld an das Ende seines Slots schiebt
(`#define STACKED_ULONG long : 0; long : 32; ULONG`); Initialisierer überspringen unbenannte Bitfelder,
also bleibt jeder Quelltext gültig. Dazu kommen Stellen, die `&msg.MethodID` statt `(Msg)&msg`
übergaben, Ein-Feld-Nachrichten als `ULONG` statt `STACKED`/`IPTR`, ULONG-Methodenfelder in
BoopsiStubs, `consoleif.h` und `amigaguide.h`, und in Zune die Parameter von `MUIM_Notify` und
`MUIM_Application_PushMethod`, die ab dem Slot-Anfang gelesen werden müssen. `build-linux.sh` baut
Zune (`muimaster`, `commodities`, `datatypes`, `icon`, `rexxsyslib`; commodities braucht die
`timeval32`-Korrektur des qrx-Patches) mit. Danach laufen native GadTools-Gadgets und Zune-Programme,
und die QRX-Boot-, GadTools- und MUI-Tests sind grün.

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

BlueFox (UXP, mehrere Millionen Zeilen gcc-Code) fand weitere Fehler im Kern:

- **Sprungweite von `bc`:** Das 14-Bit-Feld BD wurde ab Bit 13 (0x2000) statt ab Bit 15 (0x8000) mit
  Vorzeichen erweitert. Jeder bedingte Sprung über mehr als 8 KB ging damit in die falsche Richtung
  (Interpreter und JIT); in BlueFox brach so zlibs `inflate` ab. Die `bdnz`-Kodierungen der Tests waren
  passend zum Fehler geschrieben; korrigiert und um `far_branch` ergänzt.
- **XO-Formen mit OE=1** (`addo.`, `subfo`, `mullwo` …) wurden nicht dekodiert (illegale Instruktion);
  ein Überlauf setzt jetzt auch das klebende XER[SO] (Test `add_overflow`).

## Tests

| Test | Prüft | Ergebnis |
| --- | --- | --- |
| `tools/qrxppc/test_mos.sh` (Host) | `hello`, `apitest` (38 Prüfungen exec/dos/utility/timer), `ReadArgs` inkl. Fehlerpfad, CPU-Differentialtest, Ablehnung von Nicht-ELF; mit `WAYFARER=…` das echte Wayfarer-Startprogramm | 0 Fehler |
| `tools/qrxppc/test_mos_guest.sh` (QRX OS One 64) | dieselben Programme im EC64-Gast auf 2 Kernen, dann vier MorphOS-Programme (eines davon mit vier Tasks) gleichzeitig neben der nativen Shell auf 4 Kernen (`QRX_EC64_SMP_SPREAD=1`), dann Start über den Namen (ohne `QRXMorphOS`) und aus der Workbench (`WBOpen`, Tool-Icon) | 0 Fehler |
| `mos-tests/threads.c` | vier Prozesse über `CreateNewProc`, ein gemeinsamer Zähler unter einer Semaphore (Lesen-Ändern-Schreiben über mehrere Zeitscheiben), `Delay`, Ergebnisse per `PutMsg` an den Port des Haupttasks | Zähler 800/800, nie zwei Halter, Host und Gast |
| `tools/qrxppc/test_mos_gui.sh` (QRX OS One 64 mit Grafik) | `mos-tests/gui.c` öffnet ein Fenster, zeichnet mit Pens, RGB-Füllung, Farbverlauf (WritePixelArray), Ellipse, Polygon und Text, liest Pixel zurück, hängt ein GadTools-Menü an; eingespeiste Ereignisse tippen „qrx“, klicken ins Fenster und wählen About, Toggle (Häkchen) und Quit | 12 Prüfungen, 0 Fehler |
| `tools/qrxppc/test_mos_mui.sh` (QRX OS One 64 mit Zune und STACKED-Patch) | `mos-tests/mui.c`: MUI-Objekte, Klassen-Dispatcher, GetAttr einer Zeichenkette, Fenster offen; eingespeiste Klicks lösen am Knopf ReturnID, MUIM_Set mit Gast-Zeichenkette und MUIM_CallHook in PPC-Code aus, das Schließgadget ReturnID_Quit | 8 Prüfungen, 0 Fehler |
| `tools/qrxppc/test_mos_gadgets.sh` (QRX OS One 64 mit Grafik) | `mos-tests/gadgets.c`: sechs GadTools-Arten, Spiegel mit GadgetID/UserData/StringInfo, GT_Set/GetGadgetAttrs, Listview-Liste zurück; Klicks auf Knopf, Checkbox und Cycle, Eingabe in das String-Gadget | 13 Prüfungen, 0 Fehler |
| `tools/qrxppc/test_mos_screen.sh` (QRX OS One 64 mit Grafik) | `mos-tests/screen.c`: eigener Screen mit Fenster, Screen.BitMap, Palette, AllocBitMap mit eigenem RastPort, BltBitMapRastPort, LockBitMapTagList lesen und schreiben, planare Bitmap, OpenDiskFont, AvailFonts, CloseScreen | 17 Prüfungen, 0 Fehler |
| `tools/qrxppc/test_mos_mcc.sh` (QRX OS One 64 mit Zune) | `mos-tests/mcc.c`: eigene Klasse und Unterklasse mit PPC-Dispatchern: OM_NEW mit Instanzdaten, eigenes Attribut über GetAttr/SetAttrs, eigene Methode aus PPC-Code und über MUIM_Notify aus Zune, DoSuperMethod über zwei Stufen, AskMinMax, Setup, Draw mit `_rp`/`_pens`/`_mleft`, Ereignisbehandler, Cleanup, MUI_DeleteCustomClass | 15 Prüfungen, 0 Fehler |
| `mos-tests/libtest.c` (in `test_mos.sh` und `test_mos_guest.sh`) | öffnet `qrxtest.library` (aus `testlib.c`, gebaut wie eine MorphOS-Bibliothek) aus PROGDIR:, ruft native und SystemV-Vektoren, prüft Open-Zähler, Versionsprüfung und Close | 9 Prüfungen, Host und Gast |
| `mos-tests/sdltest.c` (in `test_mos.sh`) | powersdl_image (PNG mit Alpha, 24-Bit-BMP, IMG_isPNG, IMG_Load_RW), powersdl_ttf (TTF_OpenFont, Höhe, TTF_SizeText, TTF_RenderText_Blended), `SDL_LoadWAV_RW`, `SDL_OpenAudio` mit Callback, `SDL_MixAudio` mit Begrenzung und Lautstärke, `Mix_Linked_Version`; die Dateien erzeugt `test_mos.sh` | 21 Prüfungen |
| `mos-tests/compute.c` | gleicher C-Quelltext nativ und als MorphOS-Programm: CRC32, Sortieren, Rekursion, Sprungtabellen, Bitoperationen, 64-Bit, float/double, `fmadd`/`fmadds`, gepackte (unausgerichtete) Strukturen | bitgleich, Host und Gast |

Die Testprogramme baut `mos-tests/build.sh` mit `clang --target=powerpc-unknown-elf -mcpu=750` und
`ld.lld -r` (dasselbe Format wie MorphOS' gcc); `mos-tests/mos.h` ist ein kleiner, SDK-freier
ABI-Header. Vorgebaute Binaries liegen in `mos-tests/bin` (für Gäste ohne Cross-Compiler).

Gast-Test nachstellen:

```sh
git fetch origin prebuilt-toolchains        # LLVM mit m68k64 und AROS 64, siehe docs/armithlon/prebuilt-toolchains.md
upstream/armithlon/2.6/tools/fetch-musashi.sh
cmake -G Ninja -DQRX_ENABLE_MUSASHI=ON upstream/armithlon/2.6/engine -B /tmp/eng && ninja -C /tmp/eng qrx_ec64_run
tools/qrxppc/build64.sh <tc/bin> <aros bin> <out>
QRX_EC64_RUN=/tmp/eng/qrx_ec64_run tools/qrxppc/test_mos_guest.sh <out>/QRXMorphOS <aros bin>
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
vorhandenen MorphOS-Installation. Den Ladepfad dafür gibt es jetzt (Abschnitt „Native MorphOS-Bibliotheken“):
`QRXMorphOS --assign MOSLIBS=<Libs-Verzeichnis der eigenen MorphOS-Installation> Wayfarer` lädt
`objdata.library` von dort, unverändert. Ob das reicht, ist ungeprüft: Eine MorphOS-Installation liegt hier
nicht vor, und objdata.library dürfte selbst MorphOS-Interna erwarten. Danach bräuchte Wayfarer
WebKit-Umfang: bsdsocket, Threads auf mehreren Kernen und weit mehr MUI.

## Start wie ein natives Programm (2026-12-09)

In QRX OS One 64 startet ein MorphOS-Programm wie jedes andere, ohne `QRXMorphOS` davor und ohne
Optionen:

    1> cd SYS:BlueFox
    1> bluefox

Das gilt auch über `Path`, `Run`, Skripte und den Doppelklick auf das Icon in der Workbench.
Möglich macht das ein kleiner AROS-Patch (`tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-foreign-programs.patch`):
`LoadSeg()` erkennt eine 32-Bit-PowerPC-ELF vom Typ ET_REL (das Format von MorphOS-Programmen) und
lädt stattdessen `C:QRXMorphOS`. QRXMorphOS sieht dann, dass sein Befehlsname nicht `QRXMorphOS` ist,
und findet das Programm selbst: aus der Shell über PROGDIR: (die Shell setzt es auf die Schublade des
Programms) und den getippten Namen, aus der Workbench über die WBStartup-Nachricht (das Programm
bekommt dann selbst eine WBStartup-Nachricht, wie mit `--wb`). Alle Argumente gehören dem Programm.
Derselbe Patch ordnet AmigaOS-4-Programme (PowerPC-ELF, ET_EXEC) `C:QRXOS4` zu (QRXOS4 findet sie
seit d756798e ebenso selbst; Odyssey startet so per Name und aus der Workbench) und auf m68k64
68k-HUNK-Programme `C:QRXOS3`.

Ohne `--mem` wählt QRXMorphOS den Gastspeicher nach der Programmgröße: 96 MiB, ab 2 MiB Programm
256 MiB, ab 16 MiB 1024 MiB (BlueFox), höchstens drei Viertel des größten freien Blocks.

Geprüft mit BlueFox (2 Kerne, 2 GB): Die Startup-Sequence enthält nur `CD SYS:BlueFox` und
`bluefox`. BlueFox zeichnet seine Oberfläche, und eine eingetippte Adresse (`about:license`) ist
nach 240 s geladen, wie mit `QRXMorphOS --mem 1024 bluefox`:

![BlueFox, gestartet als „bluefox“ ohne QRXMorphOS davor](screenshots/qrxmorphos-bluefox-by-name.png)

(Bei Testläufen jedes Mal eine frische Kopie des Profils nehmen: ein durch abgebrochene Läufe
verschmutztes Profil ließ BlueFox Eingaben ignorieren oder sich gleich beenden.)

Die Workbench startet ein Programm ohne eigenes Icon als Shell-Programm (wie AmigaOS); echte
Programme bringen ihre Icons mit. Test: `test_mos_guest.sh` startet `hello`, `args` und `libtest`
über den Namen (auch über `Path` aus RAM:) und `wbstart` mit einem Tool-Icon über `WBOpen`
(`OpenWorkbenchObjectA`, wie ein Doppelklick). Die Textausgabe eines von der Workbench gestarteten
Programms geht wie unter MorphOS in ein `CON:`-Fenster, das beim ersten Schreiben aufgeht; der
Test prüft, dass sie zurückkommt. (Ohne gadtools.library in LIBS: hängt AROS' con-handler beim
Menü seines Fensters; ein vollständiges System hat sie immer, das schlanke Testsystem bekommt sie
jetzt mit.)

## BlueFox

BlueFox (<https://bluefox.morphos.me>, UXP/Gecko für MorphOS, quelloffen und unverschlüsselt) ersetzt
Wayfarer als großes Zielprogramm. Das Archiv `BlueFox` (155 MB: `bluefox` 95 MB PPC-ELF, `omni.ja`,
ICU-Daten) läuft unverändert unter QRXMorphOS:

    cd BlueFox && bluefox          (oder: QRXMorphOS bluefox)

Stand (2026-11-30):

- **Linux-Host:** BlueFox startet in rund 40 s (0,9 Mrd. PPC-Instruktionen, 0,85 Mio. Bibliotheksaufrufe,
  10 Threads) bis zur Oberfläche: libnix-Start mit Stapeltausch, ICU, XPCOM, SpiderMonkey, Profil
  (prefs.js, extensions.json, sqlite), Sockets, Timer. Dort ruft es `LockPubScreen`; ohne Bildschirm auf
  dem Host endet es geordnet.
- **QRX OS One 64 (m68k64, EC64):** derselbe Weg, rund 45-mal langsamer (verschachtelte Emulation:
  der PPC-Interpreter schafft dort etwa 0,8 Mio. Instruktionen/s). Nach etwa 28 Minuten sperrt BlueFox
  den Workbench-Bildschirm, nach 35 Minuten öffnet es sein Fenster (bildschirmfüllend, eigener IDCMP-Port)
  und malt das erste Bild (weiß) über Back-Buffer, `LockBitMapTagList` und `BltBitMapRastPort`. Nach
  58 Minuten zeichnete Gecko eigene XUL-Oberfläche: den Dialog „Unresponsive script“ mit Symbol,
  Ankreuzfeld und Knöpfen (ohne TrueType-Schriften noch mit Ersatzkästchen statt Text). Die vollständige
  Browser-Oberfläche braucht mehrere Milliarden Instruktionen; ein Lauf über zwei Stunden (4,7 Mrd.)
  reichte noch nicht.
  ![BlueFox' XUL-Dialog in QRX OS One 64](screenshots/qrxmorphos-bluefox-dialog.png)
- **Stand 2026-12-01, mit der PowerPC-Tür der EC64-Engine** (Board-Service 18: der Host rechnet den
  PPC-Code mit qrx_ppc.c): Fenster nach etwa 75 s, Browser-Oberfläche geladen nach etwa 85 s. Nach einer
  Größenänderung des Fensters zeichnet BlueFox seine vollständige Oberfläche (Menüleiste, Tab-Leiste,
  Adress- und Suchfeld, Symbolleiste, DejaVu-Schrift):

  ![BlueFox in QRX OS One 64](screenshots/qrxmorphos-bluefox-ui-full.png)

  Gefunden auf dem Weg dahin: `WA_UserPort` ist `WA_Dummy + 162` = `0x80000105` (QRXMorphOS las
  `0x80000106`, BlueFox bekam nie eine IDCMP-Nachricht); der Scheduler pumpt die Fenster jetzt auch,
  wenn alle Tasks warten; der Heap hat Größenklassen statt einer sortierten Freiliste.
  Danach lädt BlueFox seine Startseite (`about:home`) und zeichnet sie; Tastatureingaben erscheinen
  (hier im Suchfeld der Startseite):

  ![BlueFox' Startseite in QRX OS One 64](screenshots/qrxmorphos-bluefox-startpage.png)

  Mit `user_pref("layout.frame_rate", 0);` in der `user.js` zeichnet BlueFox auch von selbst neu:
  Adresse eingetippt, Return, und `about:license` erscheint ohne weiteres Zutun:

  ![about:license in BlueFox unter QRX OS One 64](screenshots/qrxmorphos-bluefox-about-license.png)

  Ohne diese Einstellung treibt Gecko' Software-Vsync-Thread (`SoftwareVsyncThread`, ein Chromium-
  `base::Thread`) den Refresh-Driver; der bleibt nach dem Start in einem Warten ohne Frist stehen, und
  spätere Änderungen kommen erst mit dem nächsten `IDCMP_REFRESHWINDOW` (Größenänderung) auf den
  Bildschirm. `layout.frame_rate = 0` (ASAP) lässt den Refresh-Driver über nsITimer laufen.
  Nachprüfung am 9.12.: Mit dem heutigen Stand ist die Einstellung nicht mehr nötig. Ohne sie (Profil
  ohne `layout.frame_rate`, keine Größenänderung) zeichnet BlueFox die Startseite von selbst, und
  eingetipptes `about:license` erscheint nach 24 s. Der Vsync-Thread (`pthread thread #17`) stellt
  dabei laufend Timer-Anfragen von 10 bis 16 ms (`QRX_MOS_TIMERLOG` protokolliert jede Anfrage mit
  Task, Unit und Frist). BlueFox' `libpthread` wartet über `UNIT_MICROHZ`; `UNIT_WAITUTC` öffnet es
  nur zur Versionsprüfung. Welche der seitherigen Korrekturen (Timer-Units, Scheduler, Sockets) das
  Wecken repariert hat, lässt sich nicht mehr eindeutig sagen.
  Auf dem Weg gefunden und behoben:
  - timer.device: die Units waren verschoben. `UNIT_ECLOCK` (2) ist eine relative Wartezeit in
    E-Clock-Takten, `UNIT_WAITUNTIL` (3) eine absolute Systemzeit, `UNIT_WAITECLOCK` (4) ein absoluter
    E-Clock-Wert; QRXMorphOS las 2 als absolut und 3 als relativ (eine absolute Zeit als Wartezeit:
    24 Stunden). `apitest` prüft beide.
  - Zeitbasis: Gecko' `TimeStamp` liest auf MorphOS direkt `mftb`. Hinter der PowerPC-Tür zählt die
    Uhr des Hosts, in QRXMorphOS die des Gasts; die beiden lagen 0,9 s auseinander, und `TimeStamp`
    sprang beim Wechsel zurück. QRXMorphOS misst den Abstand beim Start (zwei `mftb` durch die Tür) und
    gleicht seine Zeitbasis an (`qrx_ppc_tb_offset`); `--heartbeat` zeigt den Rest (±2 µs).

  Der Engpass davor war `FreePooled`: Die Blöcke eines Pools hingen in einer einfach verketteten
  Liste, jede Freigabe suchte sie linear; nach dem Laden der Startseite verbrachte QRXMorphOS fast
  seine ganze Zeit darin (Profil mit `qrx_ec64_run --profile` und `ec64prof.py`). Jetzt ist die Liste
  doppelt verkettet. `--mostrace` findet das Offset-Wort von BlueFox' Spurpuffer und setzt es nach
  jedem Auslesen zurück, damit die 256 KiB nicht schon beim Start des JS-JIT voll sind.
- **Für Läufe in QRX OS One:** TrueType-Schriften in `SYS:Fonts/_ttf` (BlueFox sucht nur dort und in
  `MOSSYS:Fonts/_ttf`), und in der `user.js` des Profils `dom.max_chrome_script_run_time` und
  `dom.max_script_run_time` auf 0, sonst hält der Dialog „Unresponsive script“ den Start an.
  `QRXMorphOS --heartbeat 600` zeigt alle zehn Minuten Fortschritt und Taskzustände.

Was BlueFox dafür brauchte, neben den Kernkorrekturen oben:

- exec: `NewRawDoFmt`/`VNewRawDoFmt` (SysV-Varargs), TLS, `NewGetTaskAttrsA`, `NewPPCStackSwap`,
  asynchrone timer.device-Anfragen; ein `Wait` mit nur einem Task übersieht keinen schon fälligen
  Timer mehr.
- Scheduler: Am Ende einer Zeitscheibe bleibt der laufende Task Kandidat. Vorher schlief der Host bis
  zur nächsten Wartefrist (10-ms-Socket-Abfragen), sobald kein anderer Task bereit war; BlueFox lief so
  mit 9 % CPU.
- dos: 64-Bit-Aufrufe (`Seek64`, `SetFileSize64`, `Examine64`, `ExamineFH64`, `ExNext64`), `Info`,
  Satzsperren, Handler-Port in `fh_Type`/`fl_Task` (libnix hält 0 für NIL:), `"VOL:/name"`; auf AROS
  bleiben Pfade Amiga-Pfade (kein `.`/`../`).
- bsdsocket: echte Sockets des Hosts; ohne TCP/IP-Stack (QRX OS One ohne bsdsocket.library) laufen sie
  prozessintern über Loopback, was NSPRs Socket-Paar zum Wecken der Threads braucht. Mit
  `C:QRXHostSocket` (bsdsocket.library auf dem Netzdienst des 68100EC64-Boards, also den Sockets des
  Hosts; das Startskript von QRX OS One 64 startet es) hat BlueFox echtes Netz: Adresse eingetippt,
  und die Seite kommt per HTTP vom Host:

  ![BlueFox lädt eine Seite per HTTP in QRX OS One 64](screenshots/qrxmorphos-bluefox-http.png)

  HTTPS geht seit den sqlite-Korrekturen (unten): NSS legt `cert9.db`/`key4.db` an und prüft
  Zertifikate. Eine Testseite des Hosts mit selbst signiertem Zertifikat ergibt die richtige
  Warnseite, der Server sieht den TLS-Alarm „unknown CA“ (vorher `SEC_ERROR_PKCS11_DEVICE_ERROR`):

  ![HTTPS in BlueFox unter QRX OS One 64: Zertifikatsprüfung](screenshots/qrxmorphos-bluefox-https.png)

  Auf langsamen Läufen helfen
  `browser.urlbar.autocomplete.enabled`/`browser.urlbar.suggest.*` = false: die Vorschläge der
  Adressleiste rechnen nach jedem Zeichen lange.
- ahi.device (`qrx_mos_ahi.c`): die Geräteschnittstelle von AHI, wie BlueFox' cubeb sie benutzt
  (`CMD_WRITE` mit `AHIRequest`, `ahir_Link`, 8/16/32 Bit mono/stereo, Lautstärke, Panorama;
  `CheckIO`/`WaitIO`/`AbortIO`, `BeginIO`/`AbortIO` am Gerät). Die Daten werden auf 48 kHz
  umgerechnet und gehen in QRX OS One 64 in den Audio-Ring des Boards (`QEC64_AUDIO_*`; die Engine
  spielt ihn auf dem Host ab, ohne Fenster in die `--audio-wav`-Datei); eine Anfrage kommt zurück,
  wenn das Board ihren letzten Takt gespielt hat. Ohne Board (Linux-Host) dauern Anfragen so lange wie
  ihr Ton, still. Die Bibliotheksschnittstelle (`AHI_NO_UNIT` öffnet, `AHI_AllocAudioA` …) bleibt stumm. QRXOS4 nutzt dieselbe Umsetzung (vorher eine stille ahi.device).
  `apitest` spielt zwei verkettete Töne und bricht einen dritten ab; im Gast landen sie als 440-Hz-Ton
  im WAV der Engine. Eine Anfrage kommt schon zurück, wenn noch 100 ms Ton vor ihr im Ring liegen
  (`QRX_MOS_AHI_LEAD_MS`), damit Programme mit Doppelpuffer Zeit zum Nachlegen haben.

  BlueFox spielt so WebAudio: eine Seite vom Host mit `AudioContext` und vier Oszillatoren (C-Dur-
  Dreiklang mit Oktave) erzeugt die Töne sauber (Sinus, 523/659/784/1047 Hz), sie stehen im WAV der
  Engine ([Ausschnitt](screenshots/qrxmorphos-bluefox-webaudio.wav)).

  ![WebAudio in BlueFox unter QRX OS One 64](screenshots/qrxmorphos-bluefox-webaudio.png)

  Auch `<audio>` spielt: eine WAV-Datei vom Host, mit Steuerleiste, bis zum Ende:

  ![<audio> in BlueFox unter QRX OS One 64](screenshots/qrxmorphos-bluefox-audio-element.png)

  Was dabei aus dem Audio-Ring kam: [Aufnahme](screenshots/qrxmorphos-bluefox-audio-wav.wav) (die
  Tonleiter mit den Lücken der zu langsamen Wiedergabe, siehe unten).

  Vorher endete es mit „error 4: Failed to open media“: Geckos MediaCache öffnet eine anonyme
  Temporärdatei (`PROGDIR:tmp/mozilla-temp-…`) und löscht sie sofort (Unix-Art); QRXMorphOS löschte
  sie auf dem Host-Dateisystem von AROS, und der offene Handle schrieb danach nicht mehr (`Seek64`:
  `ERROR_SEEK_ERROR`). Jetzt geht eine noch offene Datei mit ihrem letzten `Close` (`apitest` prüft
  das).

  Mit dem schnelleren 68100EC64-JIT der Engine (Stand 2026-12-01 abends, `qrx_ec64_run` neu gebaut)
  spielt der WebAudio-Test in Echtzeit: die vier Töne (523/659/784/1047 Hz, je 0,45 s) stehen in
  1,88 s, ohne Unterläufe (die Aufnahme oben ist von diesem Lauf).
  Das `<audio>`-Element bleibt auch mit dem neuen JIT lückig: die 3,2 s der Tonleiter verteilen sich
  auf 19 s (vorher 45 s); der Medien-Pfad (Dekoder-Threads, AudioSink) ist langsamer als WebAudio.

  Stand 2026-12-02 abends: 3,2 s Ton auf **3,4 s** mit einer Lücke (225 ms; vorher 8,5 s mit 258;
  [Aufnahme](screenshots/qrxmorphos-bluefox-audio-element-2026-12-02.wav)). Wege dahin:
  - BlueFox' cubeb schickt ahi.device Anfragen von nur 11 ms (490 Takte); jede braucht einen ganzen
    Umlauf durch cubebs Thread. Größere Puffer über Geckos Einstellungen helfen deutlich:
    `media.cubeb_latency_playback_ms = 400`, `media.cubeb_latency_msg_frames = 4096` (ohne sie im
    gleichen Lauf 4,4 s mit 67 Lücken).
  - Mit funktionierendem sqlite startet BlueFox über 32 Threads; der Audio-Thread war der 33. und
    `CreateNewProc` scheiterte (OnMediaSinkAudioError). QRXMorphOS hat jetzt 128 Task-Plätze und meldet,
    wenn keiner mehr frei ist.
  - Ein nicht blockierendes `connect` wartet bis zu 0,5 s auf den Aufbau: seit die Host-Sockets wirklich
    nicht blockieren, sah NSPR seine Verbindung nie zustande kommen (keine Seite lud).
  - Die Verkettung des x86-64-JIT ist seit dem 9.12. wieder an (`QRX_PPC_NOCHAIN` schaltet sie ab; vom
    2. bis 9.12. war sie aus und `QRX_PPC_CHAIN=1` schaltete sie ein): mit ihr stürzte
    BlueFox in QRX OS One 64 in 3 von 7 Läufen ab (zerstörte AROS-Semaphore, einmal die Engine selbst in
    übersetztem Code), ohne sie lief es 4 von 4 Mal durch. Der neue Stresstest `test_chain.c`
    (Programme aus vielen Blöcken, Budgets, Codeänderungen mit Invalidierung) findet keinen Unterschied
    zum Interpreter; die Ursache ist offen.
    Nachprüfung am 9.12.: 16 BlueFox-Läufe mit `QRX_PPC_CHAIN=1` (2 Kerne, 500 bis 900 s, 6 davon mit der
    Ton-Seite von `http://127.0.0.1:8080/ton.html`, je 3 bis 10 Millionen verkettete Sprünge) liefen alle
    durch, 12 mit dem aktuellen Stand und 4 mit Engine und QRXMorphOS vom 2.12. (`engE`, `out64b`). Bei
    3 von 7 Abstürzen wären 16 saubere Läufe in Folge sehr unwahrscheinlich (unter 0,2 %); die damaligen
    Abstürze hängen also eher an etwas anderem aus diesen Läufen (an demselben Tag liefen z. B. viele
    Vergleiche mit übrig gebliebenen `SetEnv`-Schaltern, siehe unten). `test_chain N far` prüft jetzt auch
    Kollisionen in der Blocktabelle (drei Programmteile im Abstand von 4 MB), Übersetzungen, die über
    viele Programme stehen bleiben, und mit `-DARENA=65536u` eine volle Arena: 0 Unterschiede. Danach
    wieder eingeschaltet; bei einem Absturz zuerst mit `QRX_PPC_NOCHAIN=1` vergleichen.
  - Die Läufe streuen: mit denselben Einstellungen lag die Tonleiter zwischen 3,4 s (eine Lücke) und
    4,4 s (59 Lücken). Ein einzelner Absturz von input.device mit der Engine vom Abend ließ sich nicht
    wiederholen (die Wiederholung lief 900 s durch).
  - Vorsicht bei Tests: `SetEnv` im Gast schreibt nach `SYS:ENV` auf dem Host-Dateisystem und bleibt
    für spätere Läufe stehen (ein vergessenes `QRX_MOS_NOPAST` verfälschte so einen halben Tag
    Vergleiche).
  Vorher (älterer JIT): BlueFox' Audio-Graph rendert nur etwa halb so schnell,
  wie der Ton abläuft; 2 s WebAudio werden 3,7 s mit vielen kurzen Lücken (Unterläufe), und die
  3,2 s des `<audio>`-Beispiels verteilen sich auf 45 s. Einmal stürzte QRXMorphOS während eines
  solchen Laufs in exec `ReleaseSemaphore` ab (Privilege violation); ein zweiter Lauf lief durch, die
  Ursache ist offen.
- intuition: `GetDrawInfoAttr`, `WindowAction`, `WA_UserPort` (gemeinsamer IDCMP-Port), `DoubleClick`,
  `GetSkinInfoAttrA` (0).
- keymap.library (Version 51): `MapRawKey` und `MapRawKeyUCS4` übersetzen über AROS' `MapRawKey` mit
  der eingestellten Tastaturbelegung (auf dem Host US-Belegung); vorher lieferte ein Platzhalter 0 und
  Tippen erzeugte keine Zeichen.
- exec: `AllocPooledAligned` (Gecko-Bildflächen); `random.library` liefert Zufallsbytes (NSS);
  `pr_WindowPtr = -1`, damit fehlende Volumes wie `RANDOM:` keinen Requester aufmachen.
- Schnelle exec-Aufrufe hinter der PowerPC-Tür (2026-12-02, `qrx_mos_fast.h`): jeder Bibliotheksaufruf
  des PPC-Codes kehrte durch die Tür nach QRXMorphOS im Gast zurück. Gezählt (`QRX_MOS_CALLSTATS=1`)
  sind 95 % von BlueFox' Aufrufen zehn exec-Funktionen. `FindTask(NULL)`, `Forbid`/`Permit`, `CopyMem`
  und Semaphore, die kein anderer Task hält, beantwortet jetzt der Host selbst im PPC-Speicher und
  rechnet weiter (etwa 60 % aller Aufrufe). Der Gast gibt dazu ExecBase, EmulHandle, Process, die
  Forbid-Tiefe und „Tasks warten auf Semaphore“ im Anfrageblock mit (Felder ab 624, Kennung „FAS1“);
  alles andere geht wie bisher an den Gast. Im BlueFox-Lauf (1200 s): 25,9 Mio. Aufrufe auf dem Host,
  Türdurchgänge von etwa 26 400/s auf 11 300/s, PPC-Code etwa 9 % schneller (Läufe nicht ganz
  gleich). `QRX_MOS_NOFAST=1` schaltet es ab; `test_mos_fast.c` prüft die Logik, `apitest`, `threads`,
  `files64` und `compute` laufen im Gast. Nebenbei: das Board prüfte nur 488 Bytes des Anfrageblocks,
  jetzt `QRX_PPCD_SIZE`.
- sqlite (2026-12-02): die Datenbanken des Profils (cookies, places, permissions …) blieben leer oder
  bei 24 Nullbytes und wurden als `*.corrupt` beiseitegelegt. Vier Ursachen, alle in `qrx_mos_dos.c`:
  1. **Satzsperren.** `LockRecord` meldete Erfolg. libnix' `fcntl()` hält dann die POSIX-Sperren für
     echte DOS-Sperren und lehnt sqlites Wechsel von SHARED auf EXCLUSIVE ab (errno 86): jede
     Schreibtransaktion wurde mit SQLITE_BUSY zurückgerollt. Unter MorphOS kennen SFS/FFS keine
     Satzsperren (`ERROR_ACTION_NOT_KNOWN`), und libnix verwaltet die Sperren selbst. QRXMorphOS
     antwortet jetzt genauso (`LockRecord(s)`, `UnLockRecord(s)`, auch die 64-Bit-Formen).
  2. **`ExamineFH64`** lieferte die Größe ohne den stdio-Puffer (sqlite prüft das Journal direkt nach
     dem Schreiben seines Kopfs) und einen leeren Namen; jetzt wird vorher geleert, der Name steht drin.
  3. **`NameFromFH`** fehlte (sqlite fragt den Namen des Journals); jetzt der volle Name, mit dem die
     Datei geöffnet wurde.
  4. **Seek hinter das Dateiende:** AROS' C-Bibliothek verlängerte die Datei schon beim `fseek`. sqlite
     liest beim Öffnen einer leeren Datenbank bei 24 den Änderungszähler, fand danach 24 Nullbytes statt
     einer leeren Datei und erklärte sie für kaputt. QRXMorphOS merkt sich die Position jetzt selbst;
     Lesen dort ergibt Dateiende, erst ein Schreiben füllt die Lücke mit Nullen (Unix-Verhalten).
  Gefunden mit der Trace-Ausgabe (`--tracelib`, jetzt mit D3/D4 und den Rücksprungadressen `lr`/`lr2`)
  und dem Disassemblat von BlueFox' libnix-Sperrcode. `apitest` und `files64` prüfen alle vier Punkte;
  auf dem Linux-Host legt BlueFox jetzt eine gültige `cookies.sqlite` an (`integrity_check`: ok), in
  QRX OS One 64 alle Profil-Datenbanken (cookies, places, permissions, webappsstore, content-prefs,
  storage, cert9/key4), im WAL-Modus, keine mehr als `.corrupt`.

## Native MorphOS-Bibliotheken

Wie Wine native DLLs lädt, lädt QRXMorphOS PPC-Bibliotheken aus Dateien, wenn es eine Bibliothek nicht
selbst nachbildet (`qrx_mos_native.c`). OpenLibrary sucht `name.library` in `PROGDIR:Libs/`, `PROGDIR:`,
`MOSLIBS:` (eine Zuweisung, etwa `--assign MOSLIBS=/pfad/zu/MorphOS/Libs`), `MOSSYS:Libs/` und `LIBS:`;
AROS-eigene Bibliotheken in LIBS: werden am ELF-Kopf erkannt und übersprungen.

- **Laden:** derselbe Lader wie für Programme (ELF-REL, Relokationen). Gesucht wird die `struct Resident`
  (RTC_MATCHWORD, rt_MatchTag auf sich selbst); verlangt sind RTF_AUTOINIT und eine Init-Tabelle.
- **Sprungtabelle:** aus dem Funktionsfeld im Format des MorphOS-SDK (`exec/libraries.h`):
  FUNCARRAY_BEGIN … FUNCARRAY_END mit Blöcken FUNCARRAY_32BIT_NATIVE (und den QUICK/SR/D0D1/RESTORE-
  Varianten), den NR-Varianten (TRAP_LIBNR), FUNCARRAY_32BIT_SYSTEMV (Eintrag `CODE_ILLEGAL, Funktion`,
  PPC-Aufrufer rufen direkt), 68k-Zeigern und 16-Bit-relativen Feldern; auch die alten Formen ohne
  BEGIN. Native Funktionen bekommen ein EmulLibEntry-Tor, der Vektor ein `JMP` dorthin.
- **Init:** InitStruct, Library-Knoten (Name, Version, Revision aus RTF_EXTENDED, IdString), dann die
  Init-Routine (bei RTF_PPC als SystemV-Funktion `(Basis, Segliste, SysBase)`), dann der Open-Vektor;
  CloseLibrary ruft den Close-Vektor. EmulCallDirectOS auf einer solchen Basis führt den Vektor aus.
- **Getestet** mit `mos-tests/testlib.c` → `qrxtest.library` (ROMTag mit RTF_PPC, nativer Block mit
  Open/Close/Expunge/Reserved/Add/Greet, SystemV-Block mit Mul) und `libtest.c`, auf dem Host und im Gast.
  Echte MorphOS-Systembibliotheken sind ungetestet: Es liegt keine vor.

## Grenzen und nächste Schritte

1. **GUI-Ausbau:** weitere MUI-Methoden und -Klassen nach Bedarf echter Programme (Listen mit
   Display-Hooks, MUI-Menüs aus NewMenu, Datei-Requester über asl); öffentliche MCCs als native
   Bibliotheken. ReAction gibt es unter MorphOS nicht (es ist AmigaOS 3.5/4); für QRXOS4 ist es dort
   ein eigenes Vorhaben.
2. **Threads auf mehreren Kernen:** Die Tasks eines MorphOS-Programms laufen heute nacheinander in einem
   AROS-Prozess (mehrere Programme verteilen sich schon über die Kerne). Echte Parallelität innerhalb
   eines Programms bräuchte einen PPC-Kontext pro AROS-Task und atomare Reservierungen (`lwarx`/`stwcx.`)
   über Kerne hinweg. `timer.device`-Anfragen mit SendIO laufen noch synchron.
3. **Netz:** erledigt über `QRXHostSocket` (oben), HTTPS mit NSS eingeschlossen.
4. **Native Bibliotheken:** Bibliotheken mit eigenem Small-Data-Bereich (r13) bekommen heute das r13
   des Programms; SysV-Funktionen der nachgebildeten Bibliotheken (Varargs wie NewRawDoFmt) fehlen.
5. **68k-Code** in MorphOS-Programmen über den vorhandenen Musashi-Kern (`qrx_m68k.c`).
6. **Tempo:** In QRX OS One 64 gibt es drei Wege für den PPC-Code, in dieser Reihenfolge: die
   PowerPC-Tür der EC64-Engine (Board-Service 18, der Host rechnet mit qrx_ppc.c; BlueFox nach 120 s
   bei 1,9 Mrd. Instruktionen), der PPC→68100EC64-JIT `qrx_ppc_jit64.cpp` (Grundblöcke werden
   68100EC64-Langmodus-Code, den die Engine ihrerseits übersetzt; 0,28 Mrd.) und der Interpreter
   (0,1 Mrd.). Der JIT prüft jeden Speicherzugriff gegen `[access_floor, mem.size)` und gibt sonst an
   den Interpreter ab, verkettet Blöcke, übersetzt erst ab 50 Läufen und verwirft bei `icbi`/
   `CacheClearE` nur die betroffenen Blöcke. `test_jit64.sh` vergleicht ihn auf dem Host gegen den
   Interpreter (generierter Code auf dem Referenz-Interpreter der Engine; 29 409 Zufallsblöcke ohne
   Abweichung, dabei drei Interpreterfehler gefunden). `--nojit` schaltet ihn ab, `QRX_PPC_NODOOR` die
   Tür.

   **PPC→x86-64-JIT (2026-12-01):** Hinter der Tür rechnete der Host auf x86 bisher mit dem
   Interpreter (nur AArch64 hatte `qrx_ppc_a64.c`). `qrx_ppc_x64.h` übersetzt dieselben Befehle
   unter derselben Schnittstelle (`qrx_a64_*`, `qrx_ppc_a64.c` bindet es auf x86-64 ein); so nutzen die
   Tür der Engine und die Host-Builds von QRXMorphOS/QRXOS4 ihn ohne eigene Änderung (abschalten:
   `QRX_PPC_NOJIT`, in der Engine `QRX_EC64_PPCJIT=0`). `test_a64.c` prüft ihn gegen den Interpreter
   (200 000 Zufallsfolgen ohne Abweichung). Zwei Dinge machten den Unterschied: `icbi` verwirft nur die
   Blöcke über der Cache-Zeile statt aller Übersetzungen (BlueFox' JavaScript-JIT schreibt ständig
   Code: 53 000 Komplettleerungen beim Start), und die Tabelle hat 2^20 statt 2^16 Einträge (BlueFox
   hat 95 MB Code). BlueFox' Start auf dem Linux-Host (0,88 Mrd. Instruktionen bis `LockPubScreen`):
   11,2 s im Interpreter, 3,2 s mit dem JIT. `CacheClearE` mit Bereich erreicht jetzt auch die
   Übersetzungen des Hosts: das Tür-Protokoll trägt bis zu 16 geänderte Bereiche (`QRX_PPCD_NINVAL`,
   `QRX_PPCD_INVAL`), `qrx_a64_invalidate` verwirft sie.

   Im Gast ist danach nicht mehr der PPC-Code der Engpass (ein Viertel der Zeit von QRXMorphOS
   während BlueFox' `<audio>`-Wiedergabe), sondern die Nachbildung der Bibliotheken. Dort fielen:
   `GetMsg`/`WaitPort` riefen jedes Mal die Fensterpumpe, die über alle 2048 Objekt-Slots lief und die
   Fensterdaten kopierte (21 % der Zeit; jetzt nur, wenn ein Fenster-Port signalisiert hat, die
   Suchen enden am höchsten belegten Slot); `qrx_mos_timers` las bei jedem Aufruf die Uhr und lief über
   256 Slots; die Funktion zu einem Bibliotheksvektor wurde linear gesucht (jetzt eine Tabelle nach
   LVO). Ergebnis bei der `<audio>`-Wiedergabe: 3,2 s Ton auf 8,5 s statt 19 s verteilt; WebAudio läuft
   in Echtzeit.

   **Zweite Runde (2026-12-02):**
   - *Verkettung im x86-64-JIT:* Ausgänge mit festem Ziel (`b`, `bc`, Blockende) springen direkt in
     den Folgeblock, solange vom Budget etwas übrig ist (`qrx_ppc_t.jit_left`, jeder Ausgang zieht
     seine Befehle ab); noch nicht übersetzte Ziele werden nachgetragen, sobald es sie gibt. `blr`/
     `bctr` schauen im Block selbst in der Tabelle nach. Ein verworfener oder aus der Tabelle
     verdrängter Block bekommt am Ketteneinstieg ein `ret` (die erste Fassung ließ verdrängte Blöcke
     verkettet; sie entgingen so `icbi`, und BlueFox' WebAudio im Gast war stumm). Geprüft im Gast:
     WebAudio-Töne in korrekter Höhe und Länge. `QRX_PPC_NOCHAIN` schaltet die Verkettung ab. BlueFox-Start auf dem Linux-Host: 2,0 s (vorher 3,2 s, Interpreter
     11,2 s); 369 statt 5,5 Befehle pro Dispatcher-Aufruf, der erzeugte Code schafft rund
     600 Mio. PPC-Befehle/s.
   - *`?d64000` im Profil* war AROS' `stdlib.library`, fast nur `memmove` (gut 10 % der Zeit von
     QRXMorphOS): die Tür kopierte die Register zweimal pro Aufruf mit `memcpy`, und `CopyMem`/
     `qrx_mos_put`/`get` riefen es auch. Jetzt kopieren 16 64-Bit-Moves in Zeile bzw. `qrx_mos_copy`
     (8 Bytes je Schritt, überlappend richtig). `--heartbeat` gibt einmal die AROS-Bibliotheken mit
     ihren Code-Adressen aus (`[libmap]`), damit Profile sie zuordnen können.
   - *Kernel:* `SetSignal` sperrt Interrupts, was auf zwei Kernen teuer ist; die Fensterpumpe liest
     die Signal-Bits jetzt zuerst direkt. ahi.device verwendet die Puffer fertiger Anfragen wieder.
   - *Speicher:* MorphOS' libnix gibt jedem neuen pthread die Stackgröße seines Erzeugers, und
     BlueFox läuft auf 16 MiB: rund 70 Threads mit je 16 MiB (1,2 GB), beim `<audio>`-Laden lief der
     Heap über („BlueFox is out of memory“). Neue Tasks bekommen höchstens 4 MiB
     (`QRX_MOS_MAXSTACK` in MiB); der Heap bleibt jetzt bei 360–640 MB statt bis 1 GB.
7. **Start ohne Präfix:** erledigt (2026-12-09), siehe „Start wie ein natives Programm“.

## --seconds, --start-at und SystemTagList (2026-12-08)

- `QRXMorphOS --seconds s` beendet das Programm nach s Sekunden (unbeaufsichtigte Läufe), auch wenn es
  in einem Requester (EasyRequest, MUI_RequestA) oder im Warten auf MUI-Signale steht; unter
  `--seconds` erscheint MUI_RequestA als System-Requester mit denselben Knopfnummern.
  `--start-at s` wartet auf dem 68100EC64-Board, bis die Maschine s Sekunden läuft (wie QRXOS3).
- dos `SystemTagList` startet in QRX OS One: ein MorphOS-Programm (ELF, PowerPC) über
  `C:QRXMorphOS`, ein AmigaOS-3-Programm (HUNK) über `C:QRXOS3`, alles andere über die Shell des
  Systems; Ein- und Ausgabe sind NIL:, `SYS_Asynch` wird beachtet, eine laufende `--seconds`-Frist
  geht an das Kind weiter. Auf einem Host gibt es keine Shell (-1). Gilt auch für QRXOS3.
- `z.library` (2026-12-08): zlib als Bibliothek, Funktionen wie in AROS'
  `workbench/devs/diskimage/sfd/z_lib.sfd` (ZlibVersion bis InflateSync, 68k-Register), auf der zlib des
  Systems; jeder z_stream des Programms hat einen Host-z_stream daneben. QRXMorphOS wird dafür mit
  `-l:libz.static.a` gebunden.
- `sdl2.library` (2026-12-09, `qrx_mos_sdl.c`): MorphOS' SDL2-Port v53. Die Vektortabelle erzeugt
  `gen_mos_sdl.py` aus dem `sdl2_lib.fd` des Ports (github.com/BeWorld2018/SDL, Zweig
  release-2.32.x-MOS): Basis in r12, Argumente ab r3; `SDL_InitTGL`/`SDL_InitTGL2`/`SDL_SetExitPointer`
  mit der Basis in r3 (der Startcode des Programms übergibt damit die Adressen seiner Variablen
  `__tglContext` und `TinyGLBase`, die `SDL_GL_CreateContext` füllt). Ein Fenster; Ereignisse aus
  denselben IntuiMessages wie bei powersdl, im SDL2-Layout (56 Bytes; Tasten mit Scancode nach
  USB-HID und Keycode, Maus in logischen Koordinaten des Renderers, Fokus, Schließen →
  WINDOWEVENT_CLOSE + QUIT). 2D-Renderer: Texturen in zehn Pixelformaten als Host-ARGB-Kopien,
  RenderClear/FillRect/Copy (nächster Nachbar, Alpha-Blending, Farbmodulation) in einen Host-Rahmen,
  RenderSetLogicalSize mit Letterbox, RenderPresent über WritePixelArray. OpenGL über die GL-Tür
  wie bei powersdl. Audio: SDL_OpenAudioDevice mit Callback (U8/S8/S16/U16 LSB/MSB, F32), der
  Callback wird aufgerufen, wann immer das Programm vorbeikommt, und auf 48 kHz Stereo gewandelt
  in den Audio-Ring gemischt. Speicher-/String-Hilfen, Zeit (GetTicks64 und Performance-Counter
  mit 64-Bit-Ergebnis in r3:r4), Hints. Joysticks: keine. RWops im SDL2-Layout (Datei, Speicher; die
  Funktionszeiger im RWops zeigen auf die eigenen Vektoren), SDL_LoadWAV_RW, SDL_BuildAudioCVT/
  ConvertAudio, SDL_ConvertSurfaceFormat. Noch nicht: SDL_vsnprintf/vsscanf, Atomics.
- `ixemul.library` (2026-12-09, `qrx_mos_ixemul.c`): MorphOS' native ixemul (v50+). Programme rufen
  nicht über Vektoren: der Startcode nimmt die Funktionstabelle von Basis+36 (`basearray`), jeder
  libc-Stub lädt Eintrag n-1 für Funktion n aus ixemuls `include/sys/syscall.def` und springt (SysV).
  Startpfad: `__init_stk_limit` (Grenze 0: kein Stack-Wachstum), `__stkext_startup` springt mit
  denselben Argumenten nach r10, `ix_startup(aline, alen, expand, wb, start_stdio, &errno)` baut
  argv und ruft start_stdio, das `ix_get_vars` nach `_ctype_`, SysBase, DOSBase, `__sF` fragt.
  Umgesetzt ist, was Terminalprogramme brauchen: Speicher, Zeichenketten, printf-Familie (auch
  va_list), Dateien als Host-Deskriptoren (ixemul-Namen: `/vol/x` ist `vol:x`), stat, die Konsole
  (tcgetattr/tcsetattr schalten den Rohmodus, poll wartet auf die Konsole, `__srget` liest);
  auf AROS über SetMode/WaitForChar/Read des Konsolenfensters, wobei Output() gelesen wird, wenn
  Input() keine Konsole ist (`<>CON:` aus einem Skript), die Fenstergröße kommt aus der
  Fenstergrenzen-Abfrage (CSI 0 q), und CHA (CSI n G) wird zu CUP, Scrollbereiche und private
  Modi entfallen. Keine Prozesse (fork/exec/pipe: ENOSYS), keine Sockets. Nummern, die die
  öffentliche syscall.def nicht hat: 595 (ix_get_long, errno bei +3244), 688 stpcpy, 754 poll.
- `xadmaster.library` (2026-12-09, `qrx_mos_xad.c`): xadmaster v13 mit zwei eingebauten Clients,
  LhA (lh0, lh4-lh7 mit kanonischen Huffman-Tabellen, Header-Stufen 0, 1, 2) und Zip (stored,
  deflate über zlib). xadAllocObjectA/FreeObjectA, xadRecogFileA, xadGetInfoA (Datei oder Speicher,
  xadArchiveInfo 76 Byte, xadFileInfo 100 Byte mit Name, Größen, Datum, Kommentar), xadFileUnArcA
  (Ausgabe in Datei mit Verzeichnisanlage und Überschreiben, oder in Speicher), xadFreeInfo,
  xadGetErrorText, xadGetClientInfo. Keine Disk-Archive (DMS, ADF), keine weiteren Packer.
  MUI dazu: `Textinput.mcc` wird als String-Klasse, `Textinputscroll.mcc` als TextEditor gebaut;
  GetAttr spiegelt die Area-Daten eines herausgegebenen Objekts (Programme lesen `_rp(obj)`).
- `objdata.library` (2026-12-09, `qrx_mos_native.c`): MorphOS 3.20s Lader für ELF-Objekte im
  Speicher. LVO -66 (Tags 0x80023301 Puffer, 0x80023302 Größe) lädt das Objekt mit dem
  Programmlader (Sektionen mit 8 Byte Segmentkopf, verkettet), -78 gibt mit Tag 0x80023004 die
  Segmentliste als BPTR, -72 gibt den Griff frei. Alle SysV. Hollywood-Applets durchsuchen die
  Segmente nach ihrem Modulkopf ("HOLIWOOD") und rufen dessen Init.
- `charsets.library` (2026-12-09, `qrx_mos_stubs.c`): -78 GetByteSize(src, len, srcMIB, dstMIB),
  ohne Basis in r3, mit abschließender Null; -84 ConvertTagList(base, src, len, dst, dstlen,
  srcMIB, dstMIB, tags). MIBs 106 (UTF-8), 3, 4, 2252; 0 und -1 sind der Systemzeichensatz
  (ISO-8859-1).
- `datatypes.library` (2026-12-09, `qrx_mos_datatypes.c`): Dateityp-Erkennung. ObtainDataTypeA
  auf einen Lock (DTST_FILE) oder Speicher (DTST_MEMORY, DTA_SourceSize) liest die ersten 2 KB
  und gibt ein struct DataType mit Header (Name, BaseName, GroupID, ID, Flags) zurück;
  Verzeichnisse sind "directory". ReleaseDataType, GetDTString (Fehlertexte, Gruppennamen).
  Objekte (NewDTObjectA...) gibt es nicht: die Aufrufe liefern 0. QRXOS3 behält seine eigene
  datatypes.library für Bilder: OpenLibrary sucht jetzt von hinten, die von QRXOS3
  hinzugefügten Bibliotheken zuerst.
- exec `FindResident("MorphOS")`: ein Resident mit rt_Version 3 (Programme lesen daraus die
  Systemversion).
- dos `NextDosEntry`/`FindDosEntry` (2026-12-09): LockDosList baut die Liste jedes Mal neu, auf
  AROS aus der DosList des Systems (Volumes, Geräte, Assigns), sonst aus den `--assign`-Namen.
  Einträge sind struct DosList (44 Byte, dol_Type bei 4, dol_Name als BSTR bei 40). Geräte und
  Volumes tragen in dol_Task den Handler-Port der Dateien (Dateimanager wie EasyFiles lassen
  Einträge ohne dol_Task als nicht eingehängt weg; vorher fehlten QRXSYS: und RAM Disk:).
- MUI: `MUIM_Application_Input(&sigs)` wird wie NewInput behandelt (nur Ausgabe). Scintilla.mcc
  wird ein TextEditor, auch als Oberklasse in MUI_CreateCustomClass und bei NewObject.
- Direkte SysV-Sprünge in Vektoren, deren HLE-Funktion die 68k-Form hat: `qrx_mos_direct_func`
  (qrx_mos_os3libs.c) liefert eine eigene Funktion. z.library: -90 inflateInit2_(strm,
  windowBits, version, size), -96 inflate(strm, flush), -102 inflateEnd(strm), ohne Basis (Diapos).
- `ttengine.library` (2026-12-09): Platzhalter (v11), alle Aufrufe liefern 0.
- `openssl4.library` (2026-12-09): Platzhalter (Version 4), damit Programme, die sie beim Start
  verlangen (EasyFiles, Cardex, Diapos), starten; alle Aufrufe liefern 0, TLS gibt es nicht.
- Musik in powersdl_mixer und sdl2_mixer (2026-12-09, `qrx_vorbis.c`, `qrx_mod.c`): ein eigener
  Ogg-Vorbis-I-Decoder (Ogg-Seiten, Codebücher mit Lookup 1/2, Floor 1, Residue 0/1/2, Kanalkopplung,
  IMDCT über eine komplexe FFT, Fenster und Überlappung; Ausgabe Stereo 16 Bit) und ein
  ProTracker-Player (M.K./M!K!/FLT4/FLT8/xCHN/xxCH und das alte 15-Sample-Format, 4–32 Kanäle, alle
  Effekte 0–F samt Exy, Amiga-Panorama L R R L). Mix_LoadMUS/_RW/LoadMUSType_RW halten die Datei auf
  der Hostseite (das Mix_Music des Gasts ist ein 'QMUS'-Kennzeichen mit Index), Mix_PlayMusic/
  FadeInMusic öffnet einen Decoder darauf, mix_pump rechnet das Ergebnis linear auf 48 kHz um und
  mischt es mit den Effekten. Schleifen (-1 endlos), VolumeMusic, Halt/Pause/Resume/Rewind,
  FadeOutMusic, PlayingMusic/PausedMusic/FadingMusic, GetMusicType (MUS_OGG 5, MUS_MOD 3) und
  HookMusicFinished (der Rückruf läuft beim nächsten Durchgang durch den Mixer). Geprüft: alle 24
  Ogg-Dateien der Kenta-Cho-Spiele (Länge = Granule-Position, Pegel), 41 Module aus dem Gast-Baum, im
  Gast PARSEC47 mit Musik und Effekten im Spiel (mitgeschnitten). A7Xpg hält die Musik im Titel selbst an.
- `sdl2_image.library`, `sdl2_mixer.library`, `sdl2_ttf.library` (2026-12-09, `qrx_mos_sdl.c`): die
  Vektoren aus den FDs der Ports (BeWorld2018/SDL_image, SDL_mixer, SDL_ttf, Zweig SDL2-MOS).
  IMG_Load/IMG_Load_RW: PNG über denselben Decoder wie QRXOS4, Ergebnis eine ARGB8888-Fläche.
  Mix_*: wie powersdl_mixer (WAVE-Effekte und Musik, Ogg Vorbis/MOD, in den Audio-Ring).
  TTF_*: die Schrift muss als Datei da sein, gezeichnet wird aber mit dem eingebauten 8x8-Font,
  auf die Punktgröße skaliert und vierfach überabgetastet (Blended mit Alpha, Solid mit Colorkey).
  `tglGetProcAddress` (TinyGL-Vektor 4440, über ihn geht SDL_GL_GetProcAddress des Programms)
  liefert 0: keine Erweiterungen, PolyPanzer nimmt dann seinen Weg ohne VBOs.
- `powersdl.library`, `powersdl_mixer.library`, `tinygl.library` (2026-12-08, `qrx_mos_sdl.c`): SDL 1.2
  und TinyGL für MorphOS-Spiele (Kenta Chos Portierungen). Die Vektortabellen macht
  `gen_mos_sdl.py` aus den ppcinline-Headern des PowerSDL-SDKs (Aminet dev/misc/powersdl_sdk.lha) und
  Free Pascals `tinygl.inc`; die GL-Funktionen von TinyGL gehen dabei gleich an die GL-Tür
  (`tools/qrxgl68k/guest`, jetzt Teil von QRXMorphOS). Aufrufkonventionen: powersdl Basis in r3,
  Argumente ab r4; powersdl_mixer Basis in r12, Argumente ab r3; tinygl lädt die Funktion aus dem
  Vektor von TinyGLBase und übergibt den GLContext in r3, die Argumente ab r4/f1. Die Offsets der
  Header zeigen auf das Adresswort des Vektors (LVO − 2). Drei TinyGL-Vektoren außerhalb der FPC-Liste
  wurden an ihren Aufrufstellen erkannt (406 glPixelStorei, 1258 glFinish, 3886 glVertex2f).
  SDL_SetVideoMode öffnet ein Fenster in Modusgröße; SDL_OPENGL-Modi und GLAInitializeContextWindowed
  bekommen einen Kontext der GL-Tür, dessen Bild bei SDL_GL_SwapBuffers/GLASwapBuffers per
  WritePixelArray ins Fenster geht; Software-Surfaces werden bei SDL_Flip/UpdateRect(s) nach ARGB
  gewandelt. Ereignisse: RAWKEY (SDL-Tasten nach Rohcode), Maus, Schließknopf (SDL_QUIT), Aktivierung.
  Surfaces, Pixelformate, Paletten und SDL_RWops sind Gaststrukturen im Layout von SDL 1.2 (Blit mit
  Farbschlüssel und Alpha, SDL_LoadBMP 1/4/8/16/24/32 Bit). Der Mixer lädt WAVE-Dateien (PCM 8/16 Bit,
  mono/stereo, jede Rate) als 48-kHz-Stereo-Chunks und mischt bis zu 32 Kanäle (Lautstärke je Kanal
  und Chunk, Schleifen, Zeitlimit, Pause) in den Audio-Ring der Karte (derselbe wie ahi.device), immer
  wenn das Programm vorbeikommt (Ereignisse, Swap, Delay; 100 ms Vorlauf). Musik (Ogg Vorbis,
  ProTracker-MOD) läuft als weitere Quelle in diesem Mix (siehe unten). `QRX_MOS_MIXLOG=1` protokolliert Laden und Abspielen. Threads, Timer-Callbacks, Joysticks und CD fehlen.

## Method IDs of IPTR-array messages: Cardex (2026-12-09)

Zune sends some methods to a program's custom class as an IPTR array (`DoMethod(obj,
MUIM_List_Display, entry, array, pos, preparses)`). `Msg` declares MethodID as a ULONG at the
start, so on the big-endian 64-bit host the ID of such a message sits in the second ULONG, and
reading `msg->MethodID` gives 0. The class bridge (`msg_id` in qrx_mos_mui.c) now takes the low half
of the first IPTR when the ULONG reads 0. Before, Cardex' list subclass never saw
MUIM_List_Display, so all its columns stayed empty and zero pixels wide; now it lists its cards
([picture](screenshots/qrxmos-cardex.png)).

The same goes for the fields after the ID: in an IPTR array a ULONG argument sits in the low half
of its 8-byte slot, so the bridge reads MUIM_Draw's flags as `(uint32_t)a[1]` (Diapos' canvas
stayed empty while the flags read 0).

## ttengine.library: TrueType text for Diapos (2026-12-09)

`qrx_mos_ttengine.c` answers ttengine.library (version 11) with its own TrueType reader and
rasterizer, `qrx_ttf.c` (cmap formats 4 and 12, simple and composite glyf outlines, TrueType
collections, kern format 0; coverage by signed-area accumulation, bold by a horizontal smear,
italic by a shear). TT_OpenFontA takes TT_FontFile, TT_FontSize, TT_FontStyle and TT_FontWeight;
TT_SetAttrsA keeps antialiasing, encoding (UTF-8, UTF-16, UTF-32, Latin-1), screen, window,
colour map, transparency and scaling per guest RastPort. TT_Text renders every glyph and blends it
with ReadPixelArray/WritePixelArray in ARGB into the RastPort, so the layers clip it; on a
bitmap of 8 planes or less it uses BltTemplate in the pen. The colour is the RastPort's RGB
foreground, or its pen (read as UBYTE: pens above 127 read negative, and GetRGB32 does not
check the pen against the table) in the screen's colour map, the default public screen's for an
off-screen RastPort. TT_TextLength, TT_TextExtent, TT_TextFit, TT_GetAttrsA (ascender/descender),
TT_GetPixmapA and TT_FreePixmap are there too. QRX_MOS_TTLOG=1 logs the calls.

Diapos finds its fonts with `MatchFirst("SYS:Fonts/_ttf/#?.ttf")`, so dos.library's
MatchFirst/MatchNext/MatchEnd are real now (AnchorPath with ap_Info, ap_Buf and an AChain whose
lock is the directory). The distribution build copies the DejaVu fonts with their licence into
SYS:Fonts/_ttf (`QRX_TTF_DIR`, default the build host's /usr/share/fonts/truetype/dejavu).
Diapos loads fulldemo.pptx and draws all slides, thumbnails and notes
([picture](screenshots/qrxmos-diapos.png)).

## Papio-Design: colour pickers, PNG checks and early area reads (2026-12-09)

- **Coloradjust.mui** (Zune, disk class) opens `gadgets/colorwheel.gadget` and
  `gadgets/gradientslider.gadget`, but if the wheel's Boopsi object exists it calls
  `ConvertRGBToHSB` through `data->colorwheelbase` without checking it. Zune's Boopsi.mui
  creates the object even when the BOOPSI class is missing, so without the gadget the call
  goes through a NULL base: bus fault at `-48(NULL)`. Found natively (a small m68k64 test
  program crashed the same way) and located by assembling the class with a label per
  instruction. The distribution now carries both gadgets, built from the AROS tree
  (`make workbench-gadgets-colorwheel-quick workbench-gadgets-gradientslider-quick`), in
  `SYS:Classes/Gadgets`; `build-qrxos64.sh` copies them. Poppen and every MUI colour picker
  needed them too.
- **z.library -150** is `crc32(crc, buf, len)` for direct SysV callers (Pixelios checks each
  PNG chunk with it; with a failing check it fell back to multimedia.class, which is a stub).
- **png.library** is a placeholder library so Momento starts.
- **Area mirrors after a window opens**: Graphos reads `_mri(obj)->mri_WindowObject` and
  `_mwidth(obj)` of its own objects straight after `set(win, MUIA_Window_Open, TRUE)`. The
  mirrors were only refreshed when Zune called one of the program's classes, so `_mri` was
  still NULL. Opening a window through the bridge's SetAttrs now refreshes every mirror.
- Papio-Music: Arrangio, Composito and Pulsio open their windows; sound needs
  fluidsynth.library and vorbisfile.library, Resonance needs Piano.mcc, Amplitude Reggae
  (`multimedia/*.stream`, `audio.output`).

## Resonance: Piano.mcc, vorbisfile.library, PeekQualifier (2026-12-09)

- **Piano.mcc** is a host class in `qrx_mos_mui.c` (Area subclass) that Resonance subclasses.
  Its protocol comes from how Resonance uses it: tags `0xfed90003` (octaves) and `0xfed90004`
  (first octave, C of octave n = MIDI 12*(n+1)), method `0xfed90001 (note, state)` lights or
  clears a key, `0xfed90002` clears all. Mouse presses, drags and releases send
  `0xfed90001` to the object, so the program's subclass hears them. Messages on the 64-bit
  host are IPTR arrays: the class reads the method with `msg_id()` and the fields by index.
- Resonance plays a note-on only while `PeekQualifier()` (input.device -42) shows the left
  button. The new `qrx-input.hle` gives input.device that vector: the host's qualifier plus
  the buttons the Piano class saw go down (events injected into the guest do not pass the
  host input.device).
- **EmulCallDirectOS** on a base QRXMorphOS does not know (Resonance's input.device base)
  now follows the vector: a `JMP` to a library's magic address names the library.
- **vorbisfile.library** (PPC SysV, `qrx_mos_datatypes.c`): `-30 ov_clear`, `-96 ov_pcm_total`
  (64-bit in r3:r4), `-156 ov_info`, `-168 ov_read` (8/16 bit, either endianness, signed or
  not), `-636 ov_fopen`, taken from Resonance's calls. A file is decoded once with
  `qrx_vorbis.c` into PCM; the last file stays cached because Resonance opens one sample for
  several neighbouring keys. Loading the 88 keys takes about 2.5 minutes in the guest.
- **List display hooks** with `MUIV_List_ConstructHook_String`: the entry is a host copy, so
  the hook gets a guest copy and column pointers into it map back.
- **"VOL:/name"** means the parent's `name` again (Resonance: `PROGDIR:/Shared/Piano`). The
  BlueFox reading (`PROGDIR:/icudt78b.dat` = the drawer itself) is only taken when the parent
  has no such entry.
- Still missing: fluidsynth.library (General MIDI for Resonance, Arrangio, Composito, Pulsio)
  and Reggae for Amplitude.

## fluidsynth.library: our own SoundFont synthesizer (2026-12-09)

- `qrx_mos_fluid.c` implements the functions of FluidSynth's MorphOS port that Papio-Music
  calls (PPC SysV, base in r12). The offsets follow FluidSynth 2's headers in order and were
  checked against the call sites in Arrangio: settings (`new_fluid_settings` -54, `setnum`
  -114, `setint` -138), synth (`new_fluid_synth` -186, `noteon` -210, `noteoff` -216, `cc`
  -222, `pitch_bend` -240, `program_change` -264, `program_select` -294, `system_reset` -324,
  `all_notes_off` -330, `get_voicelist` -378, `sfload` -384, `set_gain` -738,
  `get_active_voice_count` -762, `write_s16` -840, `write_float` -858, `set_channel_type`
  -882) and voices (-2232 .. -2280, for level meters). Reverb, chorus and mode settings are
  accepted and do nothing.
- The synthesizer reads SoundFont 2 files itself: presets, instruments, zones with key and
  velocity ranges, generators (sample offsets, loops and loop modes, root key, coarse and fine
  tune, scale tuning, attenuation with EMU's 0.4 factor, pan, delay/attack/hold/decay/
  sustain/release, exclusive classes). Channels keep volume, expression, pan, sustain pedal,
  pitch bend and its range, bank and program; channel 10 and channels set to type 1 play bank
  128. No filters, LFOs or modulation envelopes. 64 voices, linear interpolation.
- Downloading FluidSynth's own MorphOS port was not possible from here, so this is the
  distribution's fluidsynth.library.
- vorbisfile.library keeps decoded files in `SYS:T/QRXVorbisCache` (about 80 MB for
  Papio-Music's piano): the first start decodes for about two and a half minutes, later starts
  read the PCM back.
- Guest memory without `--mem` is at least 384 MB when three quarters of the largest free block
  is 1 GB or more: Resonance and Composito keep 88 decoded keys of about 2.5 MB each.

## Composito: CFF outlines and UTF-8 counts in ttengine.library (2026-12-09)

- `qrx_ttf.c` reads OpenType fonts with PostScript outlines: the `CFF ` table's INDEXes and
  DICTs (CharStrings, Private, local and global Subrs) and a Type 2 charstring interpreter
  (moves, lines, the curve operators, flex, hint masks, subroutine calls with their bias).
  Curves are cubic Béziers, flattened like the quadratic ones. CID-keyed CFF fonts (FDArray,
  FDSelect) are not read. Composito draws its score with Bravura.otf (SMuFL).
- `TT_Text`, `TT_TextLength` and `TT_GetPixmap` count characters, also in UTF-8: Composito
  draws each SMuFL symbol (three UTF-8 bytes) with a count of 1.

## Guest memory reserved, not filled (2026-12-09)

- The guest's memory (one block: PPC programs address it with 32-bit pointers, and Zune keeps
  pointers into it, so it cannot move or grow) is now taken with `malloc` instead of `calloc`.
  Only the low area and the stacks are cleared at start; heap blocks are cleared when the program
  asks for it (MEMF_CLEAR, as on MorphOS; the loader's sections always are). QRX OS One 64's RAM
  comes from the host page by page, so pages the program never touches cost nothing.
- So the reservation is large: a third of the largest free block when 1.5 GB or more is free,
  at most 1 GB (`--mem` still sets it); with 1 GB free 384 MB, below that 96 MB. (First half of
  the free block: AROS takes the reservation out of its free list, so four MorphOS programs
  started at once in 512 MB starved each other and hung the guest; test_mos_guest.sh's
  four-core check, 2026-12-15.) Resonance with its piano samples: 772 MB for the whole guest, against 287 MB without a
  program; the 1 GB reservation itself costs only what is used. AROS counts the reservation as
  used (the taskbar's RAM figure shows it).

## Reggae (multimedia.class) and picture paths for Zune (2026-12-09)

- `qrx_mos_reggae.c`: our own Reggae for sound programs. multimedia.class's
  MediaNewObjectTagList decodes a file.stream or memory.stream at once (WAV PCM, float, A-law,
  mu-law and IMA ADPCM; AIFF/AIFC; 8SVX and 16SV; Ogg Vorbis) behind one MMFC_AUDIO_INT16 port;
  NewObjectA of memory.stream, file.stream, rawaudio.filter and audio.output gives objects that
  MediaConnectTagList chains; MMM_Pull, MMM_Seek, MMM_GetPort/SetPort, MMM_Play, MMM_Pause,
  MMM_Stop, MMM_SignalAtEnd, GetAttr and SetAttrsA work on them. audio.output plays in the same
  48 kHz ring as ahi.device. MP3 and FLAC are not decoded.
- Dtpic.mui names and "5:" image specs with a volume or a directory go to Zune as host paths
  (PROGDIR: of the program is not Zune's PROGDIR:).


## Amplitude and the datatypes (2026-12-09)

- Amplitude (Papio-Music) plays through `qrx_mos_reggae.c`: memory.stream → rawaudio.filter →
  audio.output, MMM_Play on the output; the Play button and the space bar start it. Amplitude
  needs about 40 s in the guest before its window takes input (it decodes the sound and draws
  the wave first); clicks before that are lost.
- Zune's Dtpic.mui reads the PNG toolbar icons through datatypes. The guest now carries AROS's
  picture.datatype, png.datatype, png.library (needs z1.library) and the Devs/DataTypes
  descriptors (built with the `-quick` make targets), and the startup has to run
  `AddDataTypes REFRESH QUIET`; without that the toolbars of Amplitude and Resonance are empty.

## TheBar.mcc (2026-12-09)

- TheBar.mcc, TheBarVirt.mcc, TheButton.mcc and TheBar.mcp are built for Zune from the free
  source (github.com/amiga-mui/thebar, LGPL): copied to contrib/zune/classes/thebar in the AROS
  tree, `include/mccinit.c` replaced by the one from workbench/classes/zune/texteditor, and
  `-DAROS_ABI_V1` added to the three mmakefile.src; then `make contrib-zune-classes-thebar-mcc-quick
  contrib-zune-classes-thebar-mccv-quick contrib-zune-classes-thebar-mcp-quick
  contrib-zune-classes-thebutton-mcc-quick`. They go to SYS:Classes/Zune.
- The MUI bridge (`qrx_mos_mui.c`, `tb_value`) converts TheBar's structures for the host:
  MUIA_TheBar_Buttons (struct MUIS_TheBar_Button[], 32 → 48 bytes, the guest class to its Zune
  class), Images/SelImages/DisImages and the StripBrushes (struct MUIS_TheBar_Brush; the colors
  pointer is at 18 on 68k, at 20 on PPC; the pixel data is big-endian on both sides and is used
  in place), Pics/SelPics/DisPics, PicsDrawer and the Strips (guest paths as host paths).
  LumiSnap (QRXOS3) shows its toolbar with icons and help bubbles.

## Kompatibilität: Aminet-Programme (2026-12-10)

Getestet mit MorphOS-Paketen von Aminet, im Gast über den reinen Namen gestartet (System auf
einem Host-Verzeichnis, Grafik, Zune-Klassen in `SYS:Classes/Zune`, `LIBS:` um `SYS:Classes`
ergänzt):

| Programm | Art | Ergebnis |
|---|---|---|
| RoadFighter 1.0 (game/race) | SDL 1.2, powersdl_image (BMP, JPEG), powersdl_ttf, powersdl_mixer | Vorspann und Menü mit TrueType-Schrift ([QRXDesktop](compat/screenshots/roadfighter-1.0-mos-qrxdesktop.png)) |
| abombniball 0.2b (game/think) | SDL 1.2 mit eingebautem SDL_mixer (`SDL_OpenAudio`, `SDL_MixAudio`) | Titelbild, Menü, Musik ([QRXDesktop](compat/screenshots/abombniball-0.2b-mos-qrxdesktop.png)) |
| AmiReplace 1.2 (text/edit) | MUI mit NList, NListtree, TextEditor, BetterString | startet bis zur Abfrage von ImageButton.mcc (Drittanbieter-Klasse, die auch unter MorphOS nachinstalliert wird; das Readme nennt sie) |

Dafür neu:

- **powersdl_image.library** (`qrx_mos_sdl.c`): `IMG_Load`, `IMG_Load_RW`, `IMG_LoadTyped_RW`,
  `IMG_LoadBMP/PNG/JPG_RW`, `IMG_isBMP/PNG/JPG/GIF`. BMP geht durch `SDL_LoadBMP_RW` (Palette
  bleibt), PNG und JPEG werden zu 32-Bit-Surfaces (Alpha-Maske nur, wenn das Bild transparente
  Pixel hat). JPEG mit der IJG-libjpeg der AROS-Ports, die `build64.sh` jetzt auch für
  QRXMorphOS baut und dazulinkt (`qrx_os4_jpeg.c`, wie bei QRXOS3/QRXOS4).
- **powersdl_ttf.library**: SDL_ttf 2.0 mit `qrx_ttf` (TrueType und CFF): Öffnen aus Datei und
  RWops, Höhe/Ober-/Unterlänge/Zeilenabstand wie FreeType bei 72 dpi, `TTF_Size*`,
  `TTF_GlyphMetrics`, `TTF_Render{Text,UTF8,UNICODE,Glyph}_{Solid,Shaded,Blended}`, Stile fett,
  kursiv, unterstrichen. (Der SDL2-Teil zeichnet weiter mit dem 8x8-Zeichensatz.)
- **SDL-1.2-Audio** in powersdl.library: `SDL_OpenAudio`/`PauseAudio`/`CloseAudio`/
  `GetAudioStatus` laufen über dasselbe Callback-Gerät wie sdl2.library; dazu `SDL_MixAudio`,
  `SDL_LoadWAV_RW`/`SDL_FreeWAV`, `SDL_BuildAudioCVT`/`SDL_ConvertAudio` und
  `SDL_AudioDriverName`. Vorher meldete `SDL_OpenAudio` „No audio device“, und Spiele mit
  eingebautem SDL_mixer (abombniball) beendeten sich sofort.
- Fehler in der Callback-Pumpe (auch sdl2.library): sie fasste 8192 Frames; ein Puffer von 4096
  Samples bei 22050 Hz ergibt bei 48 kHz 8916, die Phase wurde negativ und der nächste Lesezugriff
  ging außerhalb des Gastspeichers (Absturz im Gast). Der Puffer wächst jetzt mit.
- `Mix_Linked_Version` (fehlte; RoadFighter las die Version über einen NULL-Zeiger), die
  SDL2-Gegenstücke `IMG_/Mix_/TTF_Linked_Version`, `Mix_HookMusic` (NULL nimmt den Hook zurück,
  eigene Musik-Hooks werden nicht gespielt).
- `gen_mos_sdl.py` erzeugt die Tabellen von powersdl_image und powersdl_ttf aus den
  ppcinline-Headern des SDK. Die übrigen Eingaben: Free Pascals `tinygl.inc`, `sdl2_lib.fd` und
  `sdl2_ttf_lib.fd` von BeWorld2018 (wie oben); `sdl2_image_lib.fd` und `sdl2_mixer_lib.fd`
  waren nicht mehr zu finden und wurden aus den Tabellen des bisherigen Headers zurückgewonnen
  (mit allen Eingaben erzeugt der Generator den alten Header byte-gleich).
- Zune-Klassen: TextEditor.mcc, BetterString.mcc, Busy.mcc, Lamp.mcc und HotkeyString.mcc baut
  `build-linux.sh` schon (der für diese Tests benutzte ältere Build hatte sie noch nicht);
  Calendar.mcc, Clock.mcc und Rawimage.mcc kommen jetzt dazu (für Calendar das volle Ziel, die
  anderen mit `-quick`). Zune findet Klassen unter `LIBS:Zune/`, daher
  `Assign LIBS: SYS:Classes ADD` in der Startup-Sequence.


## Papio-3D: TinyGL bitmaps and the method ID (2026-12-10)

- Modulo renders its 3D view with TinyGL into a bitmap: `GLAInitializeContextBitMap` (LVO -1074)
  attaches a context of the bitmap's size, `glFinish`/`glFlush` copy the frame into it
  (WritePixelArray, ARGB), `GLADestroyContextBitMap` (-1080) detaches. The bitmap comes from
  `qrx_mos_gui_host_of` kind 3. Also new: glPolygonMode (-60), glColor3ub (-126), glFinish (-2364).
- Zune builds some messages field by field (Group's MUIM_AskMinMax to its children). On the
  big-endian 64-bit host a STACKED_ULONG MethodID is in the low half of its slot and the high half
  holds stack garbage. `msg_id` now reads the low half first. Before, Stratos' model view got
  method 0x000000ff instead of MUIM_AskMinMax, Zune laid it out at 0x0 pixels and never drew it.
- Zune's Dtpic.mui blended alpha with a ULONG whose low byte it took as alpha (little-endian).
  It now works on bytes (A, R, G, B in memory): tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-zune-dtpic-be.patch,
  applied by build-linux.sh.

## TheBar methods and notifications (2026-12-10)

- TheBar's method structures used `STACKED ULONG`, the high half of the slot that DoMethod()
  fills, so every TheBar method read ID 0 (MUIM_TheBar_GetObject gave the same button for every
  ID). build-linux.sh turns them into STACKED_ULONG/STACKED_LONG when it fetches TheBar.
- TheButton forwards a notification itself (MUIM_TheButton_SendNotify). It took the parameters
  from the slot after FollowParams' own address, 4 bytes off on this CPU, and cloned them into a
  ULONG array. It now takes them after struct MUIP_Notify, as IPTRs (also in build-linux.sh).
- The MUI bridge turns MUIM_TheBar_Notify/KillNotify into MUIM_Notify/KillNotify(Obj) on the
  button (MUIM_TheBar_GetObject), so the destination and the method are translated like any
  notification. LumiSnap's "Screen" button now takes a screenshot.
- Diagnostics (QRX_MOS_MUILOG): the guest's event handlers, HandleEvent results, NewInput return
  IDs; QRX_MOS_MUITREE also prints each object's input mode.

## Zune Scrollgroup: FreeHoriz/FreeVert (2026-12-10)

- Zune ignored MUIA_Scrollgroup_FreeHoriz/FreeVert. oybED's tab bar, a Scrollgroup that only
  scrolls sideways around a Virtgroup at most 12 pixels high, took half the window. In a direction
  that is not free, the Scrollgroup now takes the contents' default size, at most their maximum
  (plus the other direction's scroller), and never shows a scroller there. Both stay TRUE by
  default. Patch: tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-zune-scrollgroup-free.patch, applied by
  build-linux.sh.

## MUI timer input handlers while other timers run (2026-12-15)

Amplitude adds a MUI timer input handler (50 ms) that moves the play cursor. Its wake-up came only
from the windows' wait (`qrx_mos_gui_wait`) and the scheduler's idle path (`qrx_mos_mui_poll`). While
Reggae plays, the program's `Wait()` sleeps in `sleep_for_timer` instead, because the Reggae pump
reports its next due time, so the handler ran only after input. `qrx_mos_timers` now looks at the
MUI timer handlers too: a due one signals the application's bit (`qrx_mos_mui_timer_wake`), and the
next due time counts for the sleep. `qrx_mos_mui_poll` also checks the timers when no Zune signal is
allocated.

## Reggae: MP3 and FLAC (2026-12-15)

`MediaNewObjectTagList()` on a file or memory stream now also decodes MP3 (an ID3v2 tag or an MPEG
audio frame header) and FLAC (`fLaC`). The decoders are dr_mp3 and dr_flac from mackron/dr_libs
(public domain or MIT No Attribution), unchanged in `tools/qrxppc/third_party/dr_libs` and compiled
into `qrx_mos_reggae.c` (no stdio, no SIMD), so the build lists stay as they are. Amplitude shows
an MP3 and a FLAC file of Guitare.wav with the same 448055 frames.

## WebP pictures: AROS webp.datatype (2026-12-15)

The MorphOS WebP datatype on Aminet (webpdt.ppc-morphos) is a PPC class for MorphOS' datatypes.library;
QRXMorphOS' datatypes.library recognizes WebP files but makes no datatype objects. QRX OS One 64
itself now has AROS' webp.datatype (workbench/classes/datatypes/webp, libwebp 1.5.0): build-linux.sh
builds it after png.datatype. `src/webp/config.h` (target `workbench-datatypes-webp-generated`) comes
first, because the parallel library builds otherwise compile before it exists. A test program in the
guest (NewDTObject, PDTA_DestBitMap, ReadPixelArray) reads a 400x300 WebP with the same pixels as the
PNG made from it, so Zune's Dtpic shows WebP pictures to MorphOS and OS3 programs.

## amiga-news-Releases (13.11.–10.12.2026), getestet 2026-12-15

Im QRXDesktop (QRX OS One 64, 2 EC64-Kerne, 2 GB), Programm über seinen Namen gestartet. Bilder in
`docs/compat/screenshots/*-mos-qrxdesktop.png`.

| Programm | Ergebnis |
|---|---|
| LumiGram 0.5 (Aminet `comm/net/LumiGram_MOS.lha`) | Hauptfenster („Select a chat“); ohne Konto und Netz keine Anmeldung; `codesets.library` fehlt (Programm läuft weiter) |
| Amelinium/Emalinium 2.0.4 (Aminet `comm/www/Amelinium.lha`, neuer als die gemeldete 2.0.1; am 18.12. getestet) | Sprachwahl, dann Browser mit seiner `amelinium://about`-Seite (BUILD MOS 2026-12-17); das Fenster öffnet bildschirmfüllend über der Taskleiste und baut nach einer Größenänderung sauber neu auf; Emalinium mit Postfach-Fenster |
| iGame 3.0.0 (GitHub-Release `iGame-v3.0.0-20261217.lha`, `iGame.MOS`; am 18.12. getestet) | Hauptfenster mit Filter, Spieleliste und Genre-Liste; WHDLoad-Titel starten nicht (68k-Chipsatz), `Urltext.mcc` fehlt |
| RodLegacy 0.7.1 (GitHub-Release `rodlegacy-0.7.1-morphos.lha`) | SDL2-Setup-Bildschirm; das Spiel braucht die Street-Rod-Disketten (`sr1amiga.zip` usw., streetrodonline.com) |
| MorphUAE 2.0 (Aminet `misc/emu/MorphUAE.lha`, neuer als die gemeldete 1.3) | Fenster „MorphUAE [AGA]“ mit seinem Logo in der Emulatoranzeige; mit dem beiliegenden AROS-Kickstart ist nach 7 Minuten kein Amiga-Bild zu sehen (die 68k-Emulation läuft in der PPC-Emulation, sehr langsam) |
| Medusa 1.1.0 (medusa4morphos.netlify.app) | Splash mit Logo und Fortschritt, eingebettetes Python 3.14 startet, dann das Fenster „first settings“: die Nutzung braucht einen eigenen YouTube-API-Schlüssel, MorphOS-Ports von MPlayer und ffmpeg und das Netz (`C:QRXHostSocket`) |
| AmiNonogram 1.0 (Aminet) | läuft: Profil anlegen, Rätselpaket wählen, Gitter; Klicks markieren Felder |
| Bloboats 1.0.1-2 (Aminet, PowerSDL + TinyGL) | läuft: Menü, Spielername, Levelwahl, Tutorial 1 mit den Pfeiltasten spielbar |
| AmiReplace 1.2 (Aminet `text/edit`) | läuft: Suchen/Ersetzen-Text eingeben, Dateien über die ASL-Auswahl in die Liste (Verzeichnis, Name, Größe), „Treat“ ersetzt in den Dateien (über RAM:) |
| Iris 1.58 (iris-morphos.com) | läuft nicht: das Programm ist ein verschlüsselter MorphOS-Container wie Wayfarer und verlangt ICU-Dateien von MorphOS |

Dafür neu:

- **sdl2.library, Surfaces**: `SDL_UpperBlit`/`LowerBlit` (Clipping, Farbschlüssel, Alpha,
  Farb-/Alpha-Modulation, Formatumwandlung, INDEX8 über die Palette), `SDL_UpperBlitScaled`/
  `LowerBlitScaled`, `SDL_FillRect(s)`, `SDL_Set/GetClipRect`, `SDL_Set/GetColorKey`,
  `SDL_Set/GetSurfaceBlendMode`, `SDL_SetSurfaceColorMod/AlphaMod/RLE`, `SDL_ConvertSurface`,
  `SDL_DuplicateSurface`. **Renderer**: `SDL_CreateTextureFromSurface`, `SDL_Lock/UnlockTexture`,
  `SDL_RenderDrawPoint(s)/Line(s)/Rect(s)`, `SDL_RenderFillRects`, `SDL_RenderCopyEx`
  (Spiegeln; eine Drehung wird ungedreht gezeichnet).
- **timer.device**: `GetUpTime` (-72) und die MorphOS-Einheiten `UNIT_CPUCLOCK` (5) und
  `UNIT_WAITCPUCLOCK` (6) in Zeitbasis-Takten (33 MHz, wie `TBCLOCKFREQUENCY`). Vorher galten
  33 000 000 Takte (eine Sekunde) als 33 Sekunden: MorphUAE wartete beim Messen der CPU endlos.
- **Reggae**: `rawvideo.filter` und `file.output` lassen sich öffnen (MorphUAE verlangt sie beim
  Start für seine Videoaufnahme; Objekte davon gibt es nicht).
- **datatypes.library, Bildobjekte**: `NewDTObjectA` auf PNG, JPEG und ILBM (Datei oder Speicher),
  `GetDTAttrsA` (`PDTA_BitMapHeader`, `PDTA_BitMap`/`PDTA_DestBitMap` als 24-Bit-Bitmap,
  `DTA_Nominal*`/`Total*`), `DoDTMethodA`/`DoMethod` (`DTM_PROCLAYOUT`, `PDTM_READPIXELARRAY`,
  `OM_GET`), `DisposeDTObject`. Vorher scheiterte jedes `NewDTObjectA`.
- **MUI-Bridge**: `MUIA_Bitmap_Bitmap` reicht Zune die Bitmap hinter der `struct BitMap` des
  Programms; vorher blittete Bitmap.mui aus der Gastkopie und hängte (Medusas Splash).
- **exec**: `NewGetTaskAttrsA(TASKINFOTYPE_TASKMSGPORT)`, der eigene Port eines Tasks (Pythons
  Threads in Medusa). **z.library** direkt über -30 `zlibVersion()`; **lzma.library**, **bz2.library**
  und **zstd.library** als Platzhalter, die sich öffnen lassen (Medusas Python verlangt sie);
  zstd beantwortet die Versionsabfragen -30/-36 von Pythons `_zstd` beim Import. Revisionen von muimaster (6400), cybergraphics (22), iffparse (51.10) und
  weiteren angehoben: Medusa prüft Mindestrevisionen.
- **Nullseite lesbar**: Lesezugriffe unter 0x1000 liefern Nullen (Adresse 4: ExecBase), wie
  MorphOS sie nur als „low memory hit“ meldet; Schreibzugriffe bleiben ein Fehler. MorphUAEs
  Anzeigeklasse liest `_rp(obj)` über ein noch leeres `_ri(obj)`, bevor ihr Fenster offen ist.
  Der PPC-Door des Boards kennt unter der Grenze nur „Fehler“: dieser eine Befehl läuft dann im
  Interpreter.
- **powersdl_net.library** (SDL_net 1.2.7): `SDLNet_Init`, `ResolveHost` für INADDR_ANY, UDP-Pakete
  und -Sockets ohne Verkehr, TCP schlägt sauber fehl (Bloboats öffnet sie für sein Netzspiel).
  `SDL_GL_GetAttribute(SDL_GL_DOUBLEBUFFER)` meldet 1 („No double buffer support!“ in Bloboats);
  TinyGL -390 `glTexEnvfv`.
- **MCC-Abfrage per OpenLibrary** (iGame): `OpenLibrary("mui/TextEditor.mcc", 15)` und andere
  `.mcc`/`.mcp`-Namen öffnen eine gemeinsame Platzhalter-Basis (`QRXZune.mcc`, Version 30), wenn
  Zune die Klasse hat (`MUI_GetClass`) oder die Bridge einen Ersatz kennt; die Objekte entstehen
  danach wie immer über `MUI_NewObjectA`.
- **MUI-Bridge für AmiReplace**: `ImageButton.mcc` (Drittanbieter) wird ein Text.mui-Objekt;
  muimaster `MUI_AllocAslRequest`/`MUI_AslRequest`/`MUI_FreeAslRequest` (-48/-54/-60) laufen über
  die asl.library der Bridge; `MUIA_Textinput_Contents` (Setzen und Lesen) geht an String.mui bzw.
  an TextEditor.mcc (`MUIM_TextEditor_ExportText`), die Stellvertreter von Textinput/Textinputscroll;
  `MUIM_NListtree_Display` wird für Unterklassen des Programms übersetzt (Baumknoten-Spiegel,
  Spaltenfelder hin und zurück); gibt eine Unterklasse bei `MUIM_NList_Construct` Zunes eigenen
  Eintrag zurück, behält NList ihn (vorher wurde er als Gastzeiger umgerechnet: leere Zeilen).
  AmiReplace braucht außerdem `NListview.mcc` und `Virtgroup.mui` aus `Classes/Zune` sowie RAM:
  (beides im System von `build-linux.sh`/`build-qrxos64.sh` enthalten).
- **cybergraphics**: `ScalePixelArray` (-90), mit dem MorphUAE seine Anzeige zeichnet.
- MorphUAE.lha hat leere Verzeichniseinträge, an denen `lha` und `lhasa` aufhören (21 von 75
  Dateien); eintragsweise entpackt ist es vollständig.

Nicht getestet: Wayfarer 13.1 (bleibt „läuft nicht“, siehe Abschnitt Wayfarer: der verschlüsselte
Container braucht MorphOS' eigene `objdata.library`); BlueFox: getestet ist 57.4.2, neuer als die
gemeldete 57.4.1.

## ReAction for MorphOS programs (2026-12-15)

AmiArcadiaMOS needs the ReAction classes (window.class, layout.gadget, button.gadget, chooser.gadget,
listbrowser.gadget, texteditor.gadget, arexx.class...). QRXMorphOS now links QRXOS3's bridge
(`qrx_os3_bridge.c`) and QRXOS4's classes (`qrx_os4_boopsi.c`, `qrx_os4_reaction.c` and the gfx/font
helpers they use). `qrx-mos.c` adds the class libraries, but not the bridge's datatypes.library and
Picasso96API.library (`qrx_os3_bridge_reaction_defs`), as extra libraries after QRXMorphOS' own. It
then calls `qrx_os3_bridge_init` and sets `lib_override` to `qrx_os3_bridge_call`. The intuition
calls on these objects (NewObjectA of a ReAction class, SetAttrsA, GetAttr, DoGadgetMethodA...) go
to the bridge; Zune's objects stay with QRXMorphOS.

- A MorphOS program's DoMethod on a ReAction object calls h_Entry in the magic window. The
  EmulCallDirect68k path already passes that to `m->ext68`; `qrx_mos_call_68k` (CallHookPkt) now
  does too.
- The other way round, a class or hook of the program is an EmulLibEntry (TRAP_LIB). For it,
  `qrx_mos_call_ppc` puts (class, object, message) into A0, A2 and A1 of the EmulHandle instead of
  r3 to r5.
- `pr_ReturnAddr` (Process + 176) points to a longword with the stack size, as AmigaOS' CLI start
  leaves it; AmiArcadia checks it.

Build lists: `build64.sh` (QRXMorphOS) and `test_mos.sh` have the eight files too.

## Directory Opus 5 (MorphOS) (2026-12-15)

DOpus 5.107 for MorphOS (Aminet util/dopus/DOpus5_mos.lha) opens its screen, a lister and the
button bank. What it needed:

- `DOSBase->dl_Root` (qrx-mos.c, `mos_dos_root`): a RootNode with a DosInfo and an empty
  `rn_CliList`. libnix' startup sets RNF_WILDSTAR in `rn_Flags`; without a root that was a write
  to 0x34.
- The ELF loader (qrx_mos.c) accepts an undefined symbol that no relocation uses
  (dopus5.library has an unused `__start`).
- Native libraries are also looked for in `SYS:LibsMOS/`. The distribution puts the MorphOS
  build of codesets.library 6.22 (LGPL, from the same Aminet archive as the 68k one) there:
  `fetch-libs68.sh` → `<drawer>/LibsMOS`, `build-qrxos64.sh` → `SYS:LibsMOS`.
- A native library's base counts as known while its init routine runs (codesets calls its own
  vectors through CodesetsBase during init).
- exec `AllocVecPooled`/`FreeVecPooled`; keymap `AskKeyMapDefault`, `GetKeymapCodepage`
  ("ISO-8859-1"), `ToUCS4`; locale `UCS4ToUTF8` (SysV); dos `AttemptLockDosList` (as
  LockDosList), `StartNotify`/`EndNotify` (accepted, nothing is ever sent).
- The guest BOOPSI's strgclass and propgclass (qrx_os4_boopsi.c, shared with QRXOS3) give their
  gadgets a StringInfo or PropInfo in `SpecialInfo`; dopusstrgclass reads it after OM_NEW.

The lister reads directories (Examine64/ExNext64 in a "dopus_function" process). An empty
lister on RAM: in a fresh guest is right: RAM: is empty there. Still open: the lister's status
stays "BUSY" instead of "SRCE". One process waits for a signal nobody sends ("Wait(0x20000000)
would block forever"), and one finds a semaphore held by another task while inside a nested
call. With --trace (slower) neither happens. The lister toolbar images have wrong colours, as
in the OS3 version.

`--log FILE` (qrx-mos.c) sends the diagnostics and `--trace` to a file. In the guest the
console keeps only the start of a long trace.

## Image2PDF (MorphOS, Hollywood/RapaGUI) (2026-12-15)

- dos `LoadSeg`/`UnLoadSeg` (-150/-156, qrx_mos_dos.c): a MorphOS ELF object (Hollywood
  plugins, `*.hwp`) is loaded and relocated with `qrx_mos_load`, like the program. Its sections
  form a seglist (size and next BPTR in the 8 bytes before each section), and the BPTR of the
  first section is returned. Hollywood searches the segments for its plugin header. `UnLoadSeg`
  keeps the sections.
- PNG icons (qrx_mos_icon.c): a `.info` with no DiskObject header is read as a MorphOS/OS4 PNG
  icon. Its `icOn` chunk gives DefaultTool, ToolTypes, ToolWindow, StackSize, position and type.
  Width and height come from IHDR. There is no icon image.
- On AROS the volume "Ram Disk" only exists after RAM: has been used once. A path on
  "Ram Disk:" first locks RAM:. Image2PDF's tool types name "Ram Disk:", and without the
  volume it stopped with "A tooltype setting is not valid".
- Result: complete main window, the same as the OS3 version. Converting was not tested.

## QRXOS3: Open Bus (2026-12-16)

On an Amiga a read from an address with nothing behind it returns garbage. It does not raise a
bus error. The 68k core (`upstream/armithlon/2.6/engine`) now has `qec64_cpu.open_bus`:
- With it, data reads past the RAM below 4 GB return 0.
- Instruction fetches and writes still fault.
- `open_bus_reads` and `open_bus_first` count these reads.

QRXOS3 turns it on together with the chipset (`QRX_OS3_NOOPENBUS=1` turns it off) and logs the
first such read. In the guest the 68k code runs through the 68100EC64's door, which carries the
switch: `QRX_M68KD_OPENBUS` = 'OPEN', with the count and first address returned
(`QRX_M68KD_OBREADS`, `QRX_M68KD_OBFIRST`, door block now 484 bytes). That means rebuilding
qrx_ec64_run.

EFFECT's Nix Miz Mee #14 and #15 need this. Their overlay loader leaves D2/D3 from decrunching,
and the demo's main() takes them as argc/argv: 20 "arguments" read through text pointers.

## QRXOS3: Fenster-Layer, RTG-Bildschirme, audio.device in Echtzeit (2026-12-16)

- **Fenster-Layer.** `Window.WLayer` zeigt auf einen Layer mit `rp` (der RastPort des Fensters),
  `bounds`, `Window` und einer einzelnen ClipRect ohne `lobs`. Damit gilt der Layer als nicht verdeckt.
  Xtracker2 prüft das (`LockLayer`, `ClipRect->Next`/`lobs`), bevor es selbst in
  `rp->BitMap->Planes[]` zeichnet. Ohne ClipRect zeichnete es nie.
- **Planar-Bildschirme.** Der RastPort eines Fensters oder Bildschirms trägt die BitMap der angezeigten
  Planes, nicht mehr das Token der Host-BitMap. Text und RectFill des Hosts landen für Fenster in der
  Bildschirmecke in denselben Planes (`planar_rp`).
- **RTG-Modi.** Ein Bildschirm auf dem Modus, den `BestCModeIDTagList` geliefert hat, wird kein
  Planar-Bildschirm. Das Programm zeichnet dort chunky (WWIII: 24 Bit).
- **audio.device.** `CMD_WRITE` mit `ioa_Cycles` ≥ 1 kommt in eine Warteschlange pro Kanal und wird nach
  der Spieldauer beantwortet. Die Spieldauer ist Zyklen × Länge × Periode / 3546895 Hz. Danach übernimmt
  der nächste Auftrag des Kanals. `CheckIO` und `WaitIO` warten darauf; WaitIO blockiert den Task, und
  die anderen laufen weiter. `ioa_Cycles` 0 (Endlosschleife) bleibt wie bisher. Vorher waren alle
  Aufträge sofort fertig: Der Sound-Task von WWIII (zwei Puffer je Kanal) lief dann ohne Pause, und der
  Spiel-Task kam nie dran.
- **Testeingaben.** `QRX_MOS_TESTKEYS="sekunden:rawkey,..."` schickt zu diesen Zeiten (ab dem ersten
  Fenster) einen Tastendruck als IDCMP_RAWKEY an das neueste Fenster mit RAWKEY. Das ist für
  Batch-Tests von Programmen auf eigenen Bildschirmen. `QRX_AHI_DEBUG` schreibt AHI-Aufträge jetzt ins
  Log statt nach stderr.
- **Chip-RAM und INTENA (Maldita Castilla).** `AvailMem` mit MEMF_CHIP meldet unter QRXOS3 höchstens
  2 MB (`MEMF_TOTAL`: 2 MB, sonst 0x1F0000); `AllocMem(MEMF_CHIP)` bekommt weiterhin jede Größe. INTENA
  beginnt mit 0x602C (INTEN, EXTER, VERTB, PORTS, SOFT) wie unter AmigaOS: Programme sichern INTENAR beim
  Übernehmen des Systems und schreiben den Wert danach zurück.

## QRXOS3: Maldita Castilla, Timebomb, FireFront (2026-12-16)

- **Anzeigefenster.** Liegt DIWSTOP vor DIWSTART (auch mit DIWHIGH), bleibt das Fenster bis zum Ende
  der Zeile bzw. des Bildes offen, wie auf dem Chip. Maldita Castilla setzt DIWSTOP 2ba0 mit DIWHIGH
  3010. Vorher war das Fenster leer und das Bild schwarz.
- **INTENA.** `qrx_os3_audio.c` übernimmt INTENAR aus dem Kern, den der 68100EC64 bei jedem Schreiben
  von $DFF09A sofort setzt; `chipset_init` schreibt den Startwert nach $DFF01C. Vorher konnte die eigene
  Kopie VERTB wieder abschalten, und Malditas Hauptschleife wartete ewig auf ihren VBL-Zähler.
- **Interrupt-Vektoren.** Die Autovektoren der Stufen 1–7 ($64–$7C) zeigen, wenn leer, auf ein `RTE`.
  Ein eigener Handler, der mit `jmp alter_vektor` endet (Malditas Tastatur-Handler), kehrt so aus dem
  Interrupt zurück. Vorher sprang er auf 0 und stürzte bei der ersten Taste ab.
  `QRX_OS3_VECLOG=1` protokolliert die Aufrufe eigener Handler.
- **Blitter-Modulos.** Bit 0 der vier BLTxMOD-Register gibt es auf dem Chip nicht und wird ignoriert.
  Malditas Cookie-Cut-Blits setzen -1 für A und B; das Logo war vorher verrauscht.
- **CIA-A Port A.** Bits, die DDRA ($BFE201) als Eingang schaltet, lesen den Pin, Ausgänge den letzten
  Schreibwert. Die Pins (Feuerknöpfe) liegen bei $DFD408, der Schreibwert bei $DFD409; QRXOS3 setzt die
  Pins aus Tastatur und Maus. Maldita liest ein CD32-Pad, indem es /FIR1 als Ausgang treibt. Vorher
  blieb das geschriebene 0-Bit stehen und galt als gedrückter Feuerknopf, also startete das Spiel nie.
- **WaitBlit, OwnBlitter, DisownBlitter** erhalten alle Register wie im ROM. Die Blitter-Routinen von
  AMOS behalten BLTSIZE in D0 über ein WaitBlit hinweg. Mit D0 = 0 lief ein Blit von 64×1024 Wörtern
  über den Heap, und AllocMem gab danach dieselbe Adresse mehrfach aus (Timebomb: leeres Spielfeld).
- **ReadPixelArray8/WritePixelArray8** nehmen das Array aus A2, nicht aus A1 (laut graphics_lib.fd;
  A1 ist der temprp).
- **Picasso96 CLUT.** `p96WritePixelArray`/`p96ReadPixelArray` und `BltBitMapRastPort` einer
  8-Bit-P96-Bitmap in einen RastPort, der keine P96-Bitmap ist, schreiben bzw. lesen die Stifte selbst
  (WriteChunkyPixels, ReadPixelArray8). Vorher liefen sie als Graustufen über ARGB. FireFront zeigte
  graue Kacheln, und seine Prüfung nach dem Schreiben schlug fehl, sodass es jedes Bild Punkt für Punkt
  setzte (Titelbild 55 s statt 0,24 s).
- **Planar-Anzeige.** `planar_show` vergleicht nur geänderte Zeilen (64-Bit-Vergleiche, wenn beide
  Zeiger gleich ausgerichtet sind) und wandelt 8 Pixel auf einmal über eine Tabelle. Es zeigt nichts
  neu an, wenn sich nichts geändert hat. MakeScreen, RemakeDisplay und RethinkDisplay zeigen den
  Planar-Bildschirm neu. `QRX_MOS_REQANSWER=n` beantwortet EasyRequest in Batch-Tests mit n.

## QRXOS3: Chess AI RTG (2026-12-18)

- **Picasso96-Argumente als 16 Bit.** `p96WritePixelArray`, `p96ReadPixelArray`, `p96RectFill`,
  `p96WritePixel` und `p96ReadPixel` werten nur das untere Wort der Koordinaten- und Größenregister aus
  (UWORD bzw. WORD laut Prototyp). Chess AI RTG lädt die Breite mit `move.w` in D4; das obere Wort war
  zufällig belegt, die Breite kam als 0x1D0038 an und die Funktion verwarf alle 64 Brettfelder. Die
  Brettfläche blieb grün, nur die Felder mit Figuren wurden gezeichnet.

## Dateisystem-Handler als AROS-Geräte: `--mount` (2026-12-19)

QRXMorphOS startet jetzt wie QRXOS3 einen MorphOS-DOS-Handler als echtes AROS-Gerät (gleiche
Brücke, `qrx_os3_handler.c`):

    Run >NIL: QRXMorphOS --mount NFS0: DEVS:DOSDrivers/NFS0
    List NFS0:          ; oder über den Datenträger: List Linux:
    QRXOS3 C/NFSDismount NFS0:   ; NG-nfs-handlers MorphOS-NFSDismount ist ein 68k-Programm

![NG-nfs-handler 1.2.4 (MorphOS): Info, List und Type im QRX Terminal](compat/screenshots/ng-nfs-handler-1.2.4-mos-qrxdesktop.png)

Getestet mit NG-nfs-handler 1.2.4 (Aminet `comm/net/NG-nfs-handler.lha`, PPC-ELF `MOS/L/nfs-handler`)
gegen `tools/qrxppc/os3-tests/nfs/nfsd.py`: Info, List (auch ALL), Type, Copy hin und zurück
(300 KB bitgleich), MakeDir, Echo in eine Datei, Rename, NFSDismount. Die 68k-Fassung aus demselben
Archiv läuft so unter QRXOS3. Dafür geändert:

- **Paket-Port**: NG-nfs-handler legt nach dem Startpaket einen eigenen Port an und trägt ihn in
  `dn_Task` ein; die Brücke schickt die Pakete jetzt dorthin (sonst wie bisher an `pr_MsgPort`,
  AmiNFSv3).
- **Eigener DeviceNode in der DOS-Liste**: der Handler sucht seinen DeviceNode regelmäßig per
  LockDosList/NextDosEntry und beendet sich, wenn er fehlt („orfano“). QRXMorphOS
  (`d_lockdoslist`) und QRXOS3 (`dl_build`) setzen den Gast-DeviceNode an die Stelle des
  AROS-Geräts (`m->hb_devnode`).
- **WaitSelect**: ein Handler, der in `WaitSelect` wartet, bekam AROS' Pakete nie (die
  Leerlaufschleife lief dort nicht); `wait_again` ruft jetzt `idle_pump` auf.
- `nfsd.py` beantwortet MOUNTPROC3_EXPORT (NG-nfs-handler fragt die Exportliste zuerst ab).
- Meldungen tragen den Programmnamen (`QRXMorphOS: NFS0: mounted`).

## QRXMorphOS: ReggaeTracker (2026-12-18)

- **xpkmaster.library** (in `qrx_mos_xad.c`): die Vektoren der fd, ohne Packer. XpkPack, XpkUnpack,
  XpkOpen, XpkExamine und XpkQuery geben XPKERR_MISSINGLIB zurück (wie xpkmaster, wenn der Packer in
  LIBS:Compressors fehlt), XpkFault und XpkPrintFault liefern die Texte, XpkAllocObject und
  XpkFreeObject geben gelöschten Speicher aus bzw. frei. ReggaeTracker öffnet die Bibliothek beim
  Start (libnix) und endete vorher sofort.
- **Eigene Unterklassen von multimedia.class.** `MakeClass(NULL, "multimedia.class", NULL, size, 0)`
  liefert eine Gast-IClass mit cl_Super = der Reggae-Klasse von QRXMorphOS. NewObjectA schickt OM_NEW
  durch den Dispatcher des Programms; dessen DoSuperMethod legt das Objekt an (Instanzdaten ab
  Offset 32). MMM_AddPort, MMM_SetPort und OM_SET landen in den eigenen Feldern; beim Verbinden fragt
  audio.output Format, Kanäle und Rate mit MMM_GetPort ab. Den Ton holt es mit MMM_Pull in Blöcken von
  8 KB über den Dispatcher des Programms. Verschachtelte Pulls werden übersprungen.
- **`qrx_mos_call_ppc` sichert `fault_addr`.** Der Scheduler ruft seine Pumpen (Reggae, AHI, Timer)
  auf, wenn ein Lauf an einer Dienstadresse endet und bevor der Dienst ausgeführt wird. Ein Aufruf ins
  Programm aus einer Pumpe ließ seine Rücksprungadresse (0xFFF00084) in `fault_addr` stehen. Danach
  galt der anstehende Dienst (EmulCallDirect68k) als Speicherfehler.

## MUI: Urltext.mcc als Text (2026-12-19)

- `Urltext.mcc` ist nicht frei weitergebbar ("All Rights Reserved"), deshalb liefern wir die Klasse nicht mit. Der MUI-Bridge legt ein
  `Text.mui`-Objekt an (`mcc_alias`); `MUIA_Urltext_Text` (oder `MUIA_Urltext_Url`, wenn kein Text
  angegeben ist) wird zu `MUIA_Text_Contents`. Der Link ist damit sichtbar, aber nicht anklickbar
  (UniPrefs, About-Seite).

## QRXOS3: Atari800-RTG im Vollbild (2026-12-19)

- `p96AllocModeListTagList` gibt jetzt eine Liste von `struct P96Mode` zurück (Breite 0x3e, Höhe 0x40, Tiefe 0x42, DisplayID 0x44). Die Liste hat 320x240 bis 1024x768 bei 8, 16 und 24 Bit, die IDs kommen aus cybergraphics `BestCModeIDTagList`. Sie wird einmal gebaut; `p96FreeModeList` gibt sie nicht frei.
- audio.device: `ADCMD_ALLOCATE` (0x20) per DoIO teilt die erste Kanalmaske aus `ioa_Data` zu. `ADCMD_FREE`, `SETPREC` und `LOCK` werden ohne Fehler beantwortet. Bisher kam `IOERR_NOCMD` zurück, und Atari800 meldete "Paula unavailable".
- Ergebnis: der Altirra-Bootschirm erscheint im Vollbild, der POKEY-Ton geht direkt über Paula (15977 Hz). Es läuft mit etwa 15 von 50 Bildern pro Sekunde.

## QRXOS3: FireFront, Befund zu Magenta und WritePixel (2026-12-19)

- Neue Testhilfe: `QRX_MOS_TRACEFN=Name1,Name2` protokolliert nur diese Bibliotheksfunktionen, egal aus welcher Bibliothek (zusammen mit `--log`).
- Magenta: Die gemeinsame Bildpalette der `.ffg`-Dateien hat an Index 0 den Farbwert ff00ff (Transparenzfarbe). Die Vermutung, das magentafarbene HUD sei Originalverhalten, war falsch. Die Ursache war die Tabelle der 8-Bit-Bitmaps aus `p96AllocBitMap` in der QRXOS3-Brücke: Sie fasste nur 64 Einträge. FireFront legt deutlich mehr an (Sprites in allen Richtungen), der Rest wurde ARGB-Softbitmap, und dort kamen die Stifte als Grau bzw. gar nicht an.
- WritePixel-Rückfall: Nach `p96WritePixelArray` liest das Spiel Stichproben mit `ReadPixel` zurück. Die 8-Bit-Bitmaps liegen beim Host als Truecolor-Bitmaps vor. `ReadPixel` liefert dort den ersten Stift mit derselben Farbe. Die Palette hat doppelte Einträge, z. B. liest `tank_01` an (2,0) 0x12 statt 0xca. Die Prüfung schlägt fehl, und das Spiel setzt das Bild Punkt für Punkt. Das Bild ist trotzdem richtig, nur langsamer.
- Abhilfe (2026-12-19): `WriteChunkyPixels` behält eine Kopie der geschriebenen Stifte. `ReadPixel` antwortet aus dieser Kopie, solange niemand sonst auf diese BitMap gezeichnet hat (Zähler in `host_rp_ex`/`host_bm`). Ergebnis bei FireFront: Gegnergrafiken laden in 5,4 statt 17,4 s, das Spiel beginnt etwa 10 s früher.
- Tabelle auf 1024 Einträge erweitert (`P96_MAXBM`). Neue Bitmaps aus graphics löschen einen veralteten Softbitmap-Eintrag an derselben Adresse (`qrx_os4_gfx_forget`). Ergebnis: Das HUD hat seine richtigen Farben, jede Ladephase dauert unter 1 s (vorher Tileset 28 s, Explosionen 20 s), und das Spiel beginnt im Batch-Lauf nach etwa 100 s statt 170 s.
- `QRX_MOS_TRACEFN` gilt jetzt auch für die Picasso96-Aufrufe der QRXOS3-Brücke (`bridge Picasso96API/...`).

## QRXOS3: GCC 6.5.0b im Gast (2026-12-19)

- `gcc` startet cc1, as und collect2, collect2 startet ld, jeweils per `SystemTagList` als eigenes `C:QRXOS3`. Die Befehlszeile von collect2 und ld ist über 256 Zeichen lang, und die Shell schneidet sie ab. ld sah dann ein abgeschnittenes `-lnix` als "-" und brach ab, collect2 meldete "ld returned 1".
- `d_systemtaglist`: Ist die Zeile länger als 200 Zeichen, gehen die Argumente in eine Datei `T:qrxargs.*`, und das Kind wird mit `--argfile` gestartet. QRXOS3 und QRXMorphOS lesen diese Datei einmal und löschen sie dann.
- `Seek`: ld liest Archive über libnix-stdio, das bei jedem kleinen `fseek` den 8-KB-Puffer neu füllt. Bisher fragte jeder Seek die Größe ab (fflush und fstat), und `Seek(fh, 0, OFFSET_CURRENT)` setzte den Datenstrom neu. Jetzt wird die Größe nur noch beim Vorwärtssuchen geprüft, und die reine Abfrage bewegt nichts.
- Ergebnis: `gcc -noixemul -o RAM:hello RAM:hello.c` braucht etwa 4 min, das Programm gibt "QRX gcc hello ok" aus. Ein Hello World ohne Linken (`-c`) braucht etwa 1 min.

## QRXOS3: GadgetInfo-Layout und planare AllocBitMap (2026-12-19)

- `struct GadgetInfo` (intuition/cghooks.h) beginnt mit `gi_Screen` (0), dann `gi_Window` (4),
  `gi_Requester` (8), `gi_RastPort` (12). Die ReAction-Schicht (`qrx_os4_reaction.c`, `win_gi`,
  `gi_of`) schrieb den Screen an Offset 8. Fremde 68k-Gadgets wie html.gadget 1.2 (Kickdown) lasen
  an Offset 0 einen Null-Screen, bekamen Tiefe 0 und keine ColorMap und zeichneten nichts. Seit dem
  Fix rendert die Kickdown-Vorschau.
- AllocBitMap ohne Friend-Bitmap mit Tiefe 1–8 liefert unter QRXOS3 jetzt eine planare Bitmap mit
  Planes im Gastspeicher, ein Block mit Struktur und Planes (auch BMF_INTERLEAVED). Bisher waren
  `Planes[]` 0, und Flashcards kopierte seine IFF-Bilder per CopyMem in die Vektortabelle. Die
  P96-Brücke fordert ihre 8-Bit-Bitmaps mit BMF_SPECIALFMT weiter als Host-Bitmaps an.
  `QRX_OS3_HOSTBM=1` schaltet auf das alte Verhalten zurück.
- Regressionstest: befehl, Monster Smash, Zelda, Arnold, Dune Legacy, nmm14/17, Jake, Image2PDF
  OS3, Chess MOS/RTG, cdscan, Atari800, FireFront, UniPrefs, PlumagePrefs, LumiFTP, Kickdown,
  Flashcards: keine Abstürze, Bilder wie vorher.

## ixemul.library als C-Bibliothek für Ports: TeX Live 2025 (2026-12-19)

TeX Live 2025 für MorphOS (Aminet/GitHub `TeXLive2025.lha`, Port von Oliver Urbann) läuft jetzt in
QRX OS One 64: `tex`, `pdftex`, `luahbtex`, `kpsewhich`, `bibtex`, `makeindex`, `mktexlsr` und
`tlunpack` sind MorphOS-ixemul-Programme. Bisher kannte die ixemul-Nachbildung in
`qrx_mos_ixemul.c` nur den Teil der C-Bibliothek, den neatvi braucht (rund 60 Funktionen). Die
TeX-Programme rufen zusammen 194 verschiedene auf, die Liste stammt aus den Sprungstümpfen im
Programmcode (`lis r12; lwz r12; lwz r12,(n-1)*4(r12); mtctr; bctr`). Neu sind rund 140, die
Nummern und Strukturen nach den ixemul-Headern des MorphOS-SDK:

- **stdio auf Dateien.** Ein Gast-`FILE` bleibt leer (`_r = _w = _lbfsize = 0`). Dadurch rufen die
  Makros `getc` und `putc` immer `__srget` bzw. `__swbuf` auf. Die Daten laufen über einen
  Host-Stream (Dateien) oder die Konsole (0..2). `feof`, `ferror` und `fileno` sind Makros, deshalb
  werden `_flags` und `_file` mitgeführt. Neu: `fopen`, `freopen`, `fclose`, `fread`, `fwrite`,
  `fgets`, `fgetc`, `fputc`, `fputs`, `ungetc`, `fseek(o)`, `ftell(o)`, `fflush`, `tmpfile`,
  `vfprintf`, `vsprintf`, `fscanf`, `sscanf` und `perror`.
- **64-Bit-ABI.** `time_t` und `off_t` sind 64 Bit. `time`, `ftello`, `lseek` und `strtoull`
  liefern r3:r4, `double` kommt in f1. `struct stat` (neue Nummern 763/770/774) ist auf 2 Byte
  gepackt und 92 Byte groß.
- **Verzeichnisse und Dateinamen.** `opendir`, `readdir`, `closedir`, `mkdir`, `rmdir`,
  `remove`, `unlink`, `rename` (ersetzt das Ziel wie unter Unix), `chdir`, `mkstemp`, `mkdtemp`
  und `utime`.
- **setjmp/longjmp.** Gesichert werden r1, r2, lr, cr, r13-r31 und f14-f31. `longjmp` setzt die
  Register und springt über `m->jumped` zurück. TeX bricht damit Fehler ab.
- **Weitere Gruppen.** `qsort` (Heapsort im Gastspeicher, der Vergleich läuft als PPC-Aufruf),
  `str*` und `ctype`, `strtod`, `modf`, `ldexp`, `strftime`, `putenv`/`unsetenv` (eine eigene
  Ebene über `getenv`), `uname`, `getpwnam`, `localeconv`, `mmap` (nur anonym) und `gettimeofday`.
  Netz und Prozesse antworten mit ENOSYS.
- **`malloc` liefert gelöschten Speicher.** Das statisch gelinkte `localtime` (tzcode) legt seinen
  Zeitzonenzustand mit `malloc` an. Findet es `MOSSYS:Data/zoneinfo/localtime` nicht, lässt es
  den Zustand ungefüllt. Mit Müll in `leapcnt` stürzte pdftex beim ersten Datum ab.

Getestet: Erst `Echo ppc-morphos >TeX:tlpkg/arch` (das macht sonst Install-Packages). Ohne diese
Datei nimmt `TeX-Assigns` unter QRX die OS4-Programme, weil exec.library Version 50 hat. Danach
`Execute TeX:S/TeX-Startup`, wie es TeX-Shell tut: `mktexlsr` (6244 Einträge) und `tlunpack -mem auto`
laufen. `MakeFormats` baut `tex.fmt`, `pdflatex.fmt`, `pdftex.fmt` und `lualatex.fmt`, dazu die
luaotfload-Schriftliste, zusammen in unter 5 Minuten. Dann `pdflatex hello` und
`lualatex -jobname=hellolua hello`: je eine PDF-Seite, Text und Formeln stimmen. `bibtex` setzt
mit `plain.bst` den Eintrag aus `refs.bib`, und `makeindex` sortiert einen Index. Die Beispiele
`paper`, `thesis` und `unicode` brauchen Pakete aus den Bündeln (fontspec, booktabs, babel-ngerman),
die das Grundarchiv (scheme-basic) nicht enthält.

![TeX Live 2025 (MorphOS): pdflatex hello.tex im QRX Terminal](compat/screenshots/texlive-2025-mos-qrxdesktop.png)

Das Archiv liegt als `distfiles/QRXMorphOS/texlive-2025-mos` bei. Es enthält auch die Programme
für AmigaOS 3 und 4.

## MCAmiga 0.9 (MorphOS) und Task-Pool-Speicher (2026-12-19)

- exec.library: `AllocTaskPooled` (-858), `FreeTaskPooled` (-864), `AllocVecTaskPooled` (-870)
  und `FreeVecTaskPooled` (-876) sind gewöhnliche Belegungen. MorphOS gibt sie mit dem Task frei,
  hier endet der Speicher mit dem Programm. MCAmiga (Free Pascal) holt so seine Puffer.
- MCAmiga 0.9 läuft mit der `powerpc-morphos`-Fassung aus dem Aminet-Archiv. Beide Listen
  funktionieren, Cursor und Return wechseln Verzeichnisse, und „Parent“ zeigt Laufwerke und
  Assigns. Distfile `distfiles/QRXMorphOS/mcamiga-mos`, Start `QRXMorphOS
  "%D/powerpc-morphos/MCAmiga"`. Version 1.0 gibt es nur auf blog.alb42.de und MorphOS-Storage,
  beide sind von hier aus gesperrt.

![MCAmiga 0.9 (MorphOS): Laufwerke und Assigns](compat/screenshots/mcamiga-0.9-mos-qrxdesktop.png)

## InstallerLG 44.10 (MorphOS): Wait in einer Klassenmethode (2026-12-19)

InstallerLG führt seine Eingabeschleife nicht in `main` aus, sondern in einer Methode seiner
eigenen Unterklasse von Window.mui (`MUIM_Application_NewInput` + `Wait` innerhalb des
Dispatchers). QRXMorphOS wartete bei einem einzelnen Task nur auf oberster Ebene (Tiefe 0) auf
die Fenster; in einem verschachtelten Aufruf meldete `Wait(0x80001000)` „would block forever“
und lieferte CTRL-C, das Programm beendete sich ohne Fenster. Jetzt wartet `Wait`/`WaitPort`
in jeder Tiefe auf die Zune-/Intuition-Signale, solange ein Fenster offen ist
(`qrx_mos_exec.c`). Ergebnis: `Installer Install` zeigt den Verlaufshintergrund (`effect`),
Benutzerstufen, Probelauf/Protokoll und die Zielverzeichnis-Seite. test_mos, test_mos_guest,
test_mos_mui und test_os3: 0 Fehler.

## GetBitMapAttr für selbst gebaute planare Bitmaps (2026-12-19)

`GetBitMapAttr` (`qrx_mos_gui.c`) beantwortet jetzt auch Bitmaps, die das Programm selbst mit
InitBitMap angelegt hat und deren Planes es selbst vergibt, aus den Gastfeldern (BytesPerRow, Rows,
Depth, Flags). Bisher kam 0 zurück, solange die Bitmap noch nicht als Host-Bitmap eingepackt war.
Directory Opus 5.107 (MorphOS und OS3) dekodiert seine Toolbar-Bilder nur in so viele Zeilen und
Planes, wie GetBitMapAttr meldet. Die Bilder blieben deshalb leerer, nicht gelöschter Speicher.
Jetzt erscheinen sie richtig. Außerdem nimmt `workbench.library` WorkbenchControlA an (SiriusTrumbs 0.8.5 für OS3.2).
Mit `QRX_MOS_TRACEFN=ReadPixelLine8,WritePixelLine8` protokolliert QRXMorphOS die Bitmap und die erste Zeile.

## nextvi 7.9 und cabextract 1.12: Konsole und altes ixemul-stat (2026-12-19)

- **AROS console.device** (`tools/armithlon/aros-qrx/aros-5b5fd4c-qrx-console-ansi.patch`, in
  `build-linux.sh` eingetragen): `CSI m` ohne Parameter setzt zurück (ECMA-48), `38/48;5;n` und
  `38/48;2;r;g;b` nehmen ihre Unterparameter mit (die `8` aus `38;5;8` schaltete vorher „verborgen“
  ein, danach war jede Ausgabe unsichtbar), helle Farben 90–97/100–107, leere Parameter
  (`CSI ;1;34m`), und `CSI Zeile H` geht an Spalte 1 statt die Spalte zu behalten. Damit zeigt
  nextvi (und jedes Terminalprogramm mit 256-Farben-Sequenzen) im Konsolenfenster korrekt an.
- **ixemul.library**: `__obsolete_stat` (160), `__obsolete_lstat` (97) und `__obsolete_fstat`
  (46) schreiben das alte `struct stat` so, wie cabextract und neatvi es lesen (per
  Disassemblierung geprüft): dev 16 Bit an 0, ino 2, mode 6, nlink 8, uid 10, gid 12, rdev 14,
  size 16 (32 Bit), atime 20, mtime 28, ctime 36, blksize 44, blocks 48. Die frühere Belegung
  (mode an 8) ließ cabextract jedes Verzeichnis als fehlend sehen („can't create file path“).
  Neu: `sigaction` (138), `chmod` (22), `umask` (202), `__obsolete_utime` (206).
- cabextract listet und entpackt eine CAB-Datei samt Unterverzeichnis; neatvi liest und
  schreibt weiter (`:wq`). test_mos, test_mos_guest, test_mos_mui und test_os3: 0 Fehler.

## GIF in den Picture-Datatypes (2026-12-19)

`qrx_os4_gif_decode` (in `qrx_os4_ilbm.c`, neben dem ILBM-Decoder) liest GIF 87a/89a und liefert
ARGB wie die anderen Decoder. Er nimmt das erste Bild auf dem logischen Screen, die globale oder
lokale Farbtabelle, Interlace und die transparente Farbe der Graphic Control Extension (Alpha 0).
`NewDTObject` von QRXOS3 und QRXOS4 (`qrx_os4_gfx.c`) sowie von QRXMorphOS (`qrx_mos_datatypes.c`)
nutzt ihn nach PNG, JPEG und ILBM. Mit `QRX_NOGIFDT=1` geht GIF unter QRXOS3 wie bisher an einen
68k-Datatype. Gegen PIL geprüft: Zufallsbild 400x300 mit 12-Bit-Codes, Interlace, Transparenz und
boing.gif, ohne Abweichung. Ergebnis: Kickdown zeigt das Bild aus Example.md in der HTML-Vorschau.
