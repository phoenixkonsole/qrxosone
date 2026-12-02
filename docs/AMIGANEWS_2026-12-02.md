# amiga-news.de, die ersten beiden Seiten (Stand 2026-12-02): AmigaOS-4-, AROS- und AmigaOS-3-Software

Ergänzt die Liste in docs/QRXOS4.md (OS4Depot bis 28.11. und Vault). Quelle: https://www.amiga-news.de/ und ?frm_start=7 (Meldungen AN-2026-11-00111 bis AN-2026-12-00015). Getestet wird in QRX OS One 64 (m68k64-AROS) mit QRXOS4 (OS4/PPC), QRXOS3 (68k) und, wo nötig, einer Schicht für AROS-Binaries anderer CPUs.

Zuständig: **OS4** = Session "QRX-OS-One version 22.5.11" (QRXOS4), **OS3** = Session "QRX OS AmigaOS 3.x Kompatibilität" (QRXOS3), **Aminet** = Session "Aminet releases compatibility checklist" (docs/AMINET_2026-11-28.md). Nicht aufgenommen: Hardware, Emulatoren und Werkzeuge für Windows/macOS/Linux/iOS, Magazine/E-Books, reine MorphOS-Meldungen.

## Einzelmeldungen

| Meldung | Programm | System | Zuständig | Stand |
| --- | --- | --- | --- | --- |
| 00117 | PuTTY 1.0 | OS4 | OS4 | von OS4Depot geladen, Test folgt |
| 00120 | Pragtical 3.12.5 (Code-Editor) | OS4 (MOS) | OS4 | offen |
| 00140/00176 | Quasar 0.9 / 0.9.2 Beta (WebKit-Browser) | OS4 | OS4 | 0.9: lädt Seiten über HTTP (docs/QRXOS4.md); 0.9.2 offen |
| 00150 | Video Vortex 2.0 | OS4 | OS4 | läuft bis zum MUI-Royale-Fenster |
| 00170 | Battle for Wesnoth 1.19.28 | OS4 | OS4 | Daten gefunden, Fenster scheitert |
| 12-00001 | Vault 1.30 | OS4 | OS4 | Plugins laden, Absturz beim Fensteraufbau |
| 00137 | a1222_audioctrl | OS4 (A1222-Hardware) | OS4 | braucht A1222-Hardware |
| 00162 | Neon Blast | OS3 und OS4 | OS3 + OS4 | offen |
| 00112 | Mass Fraction | OS3 (Festplatte) | OS3 | offen |
| 00113 | Another World 20th Anniversary (AGA/RTG) | OS3 | OS3 | offen |
| 00116 | Devtest 2.0 | OS3 | OS3 | offen (Blockgeräte) |
| 00118 | Mundialito 3 (Demo, ADF) | OS3 | OS3 | offen (ADF/Bootblock) |
| 00122 | CrylicEdit 1.4 | OS3 | OS3 | offen |
| 00125 | FireFront (RTG) | OS3 | OS3 | offen |
| 00129 | Operation Backstab (Demo) | OS3 | OS3 | offen |
| 00130 | Bloody Rocks | OS3 | OS3 | offen |
| 00139 | Flashback 25th Anniversary (AGA/RTG) | OS3 | OS3 | offen |
| 00146 | Race or Destroy (AGA) | OS3 | OS3 | offen |
| 00147 | Pancho Rossrooba | OS3 | OS3 | offen |
| 00149 | markdown.datatype 1.0 | OS3 (Datatype) | OS3 | offen |
| 00151 | The Aviator | OS3 | OS3 | offen |
| 00152 | PrismRTG 1.4.1 | OS3 (Treiber) | OS3 | Treiber, kein Programm |
| 00153 | Spirit of Eternal Racer 0.6 (Demo) | OS3 | OS3 | offen |
| 00156 | AmiSnip 1.3 | OS3 | OS3 | offen |
| 00157 | SkinPatch 1.4 | OS3 | OS3 | offen (Systempatch) |
| 00163 | WiZONK! Magic Arena 2.0 / Wizonk+ | OS3 | OS3 | offen |
| 00165 | Fate's Hand | OS3 | OS3 | offen |
| 00166 | Titan Force (AGA/RTG/MiniGL) | OS3 | OS3 | offen |
| 00167 | Super Bikes (AGA, Demo) | OS3 | OS3 | offen |
| 00168/12-00014 | Hangar (Paketmanager) | OS3 | OS3 | offen |
| 00181 | Velox 0.1.6 | OS3 | OS3 | 0.1.5 läuft (docs/QRXOS3.md); 0.1.6 offen |
| 12-00002 | Santatron 2024 1.0.5 | OS3 | OS3 | offen |
| 12-00005 | AmiBlitz 3.15.0 | OS3 | OS3 | offen |
| 12-00007 | BDTZ: The Platform (Demo) | OS3 | OS3 | offen |
| 12-00012 | Moonlight-Amiga 0.3.38 | OS3 (PiStorm32) | OS3 | braucht PiStorm32 |
| 12-00013 | WebFloppy | OS3 | OS3 | offen |
| 00131 | WHDLoad-Pakete bis 21.11. | OS3 (WHDLoad) | OS3 | offen (WHDLoad, Kickstart) |
| 00123 | PiAROS 0.5 | AROS (ARM-Distribution) | – | eigenes System, nicht in QRX OS One |
| 00136 | Pragtical 3.14.0 für AROS (in Entwicklung) | AROS | – | noch nicht veröffentlicht |
| 00171 | aos-linphone (Testversion) | AROS/MOS | Aminet (AROS-Schicht) | offen |
| 12-00009 | Blackflow - Oil & Industry (in Entwicklung) | OS3 | – | noch nicht veröffentlicht |

## OS4Depot-Uploads bis 21.11.2026 (AN-2026-11-00134), zuständig OS4

| Paket | Beschreibung | Stand |
| --- | --- | --- |
| soundcraft.lha | 4.1 The SoundForge clone for OS4. | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| a1222_audioctrl.lha | 4.0 Mixer for Volume, Line-in & ... | braucht A1222-Hardware |
| webpdt.lha | 4.1 WEBP picture datatype, built on ... | Datatype, kein Programm |
| os4testbridge.lha | 4.1 AmigaOS 4 guest component for OS... | Testkomponente, kein Anwenderprogramm |
| pragtical.lha | 4.1 The practical and pragmatic code... | bricht mit Lua-Fehler ab (match: string expected, got nil) |
| filebrowser.lha | 4.1 ListBrowser subclass with an ico... | Demo läuft (docs/qrxos4-desktop-filebrowser.png) |
| sftphandler.lha | 4.1 FTP and SFTP sites as folders of... | Dateisystem-Handler (QRXOS4 lädt keine Handler) |
| webdavhandler.lha | 4.1 WebDAV and Nextcloud servers as ... | Dateisystem-Handler (QRXOS4 lädt keine Handler) |
| amiarcadia.lha | 4.0 Signetics-based machines emulator | läuft (Hauptfenster) |
| mupen64plus.zip | 4.1 Nintendo 64 Emulator | Startfenster läuft (docs/qrxos4-desktop-mupen64plus.png); Spiel braucht Mesa (s. Craft) |
| abadiaextensum.lha | 4.1 The Abbey of Crime Extensum port... | endet beim Start ("no task left to run", Host) |
| sandrasgame.lha | 4.0 Rock, Paper, Scissors, game. | NULL-Zeiger beim Start (Host) |
| aveterna.lha | 4.0 An online game for every fan of ... | meldet "not enough memory" für das Spielfenster |
| photocraft.lha | 4.1 The Photoshop clone for OS4. | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| cadcraft.lha | 4.1 The AutoCAD clone for OS4. | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| vectorcraft.lha | 4.1 The Illustrator clone for OS4. | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| amelinium.lha | 4.0 Web browser with JS + HTML mail ... | läuft (HTTPS-Seite) |
| odyssey4.lha | 4.1 WebKit based browser | stürzt beim Start ab |
| webkitty.zip | 4.1 WebKitty is a Web Browser based ... | läuft (Browserfenster) |
| roadshow.catalog_de.lha | 4.1 Fixed german roadshow.catalog | Katalog, kein Programm |
| solidcraft.lha | 4.1 The SolidWorks clone for OS4. | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| designcraft.lha | 4.1 The InDesign clone for OS4. | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| pdfcraft.lha | 4.1 The Acrobat clone for OS4. | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| deckcraft.lha | 4.1 The PowerPoint clone for OS4. | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| gridcraft.lha | 4.1 The Excel clone for OS4. | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| wordcraft.lha | 4.1 The Word clone for OS4. | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| afa-viewer.lha | 4.1 Browse AmigaFuture Archive-DVD | läuft (docs/qrxos4-desktop-afaviewer.png) |
| arcedit.lha | 4.1 Edit archives (LHA, ZIP, LZX, TA... | CLI-Programm startet (braucht Argumente) |
| extraversion.lha | 4.1 Finds the extra (non-Amiga) vers... | Shell-Werkzeug |
| edgesnap.lha | 4.0 Tile windows by dragging them to... | läuft als Hintergrundprogramm (kein Fenster) |
| effectcraft.lha | 4.1 The AfterEffects clone for OS4 | Mesa-GL-Fenster scheitert (Code -103): die OS4-mesa.library braucht ogles2/Warp3D Nova (Radeon); QRXOS4-Mesa über die GL-Tür in Arbeit |
| v-mplayer.lha | 4.1 Modern Mediaplayer with ReAction... | unbekannter Befehl 7c7f189e (Host) |

## Aminet-Uploads bis 21.11.2026 (AN-2026-11-00135), zuständig Aminet (OS4-Pakete darin: OS4)

119 Pakete; die Einträge kommen in docs/AMINET_2026-11-28.md (wie die Liste bis 28.11.).

## AROS-Archives-Uploads bis 21.11. und 28.11.2026 (AN-2026-11-00133, -00173)

Alle Pakete sind für i386, x86_64 oder aarch64 gebaut; QRX OS One 64 ist ein m68k64-AROS, sie brauchen also eine Schicht für AROS-Binaries anderer CPUs (Entscheidung beim Nutzer, Aminet-Session) oder einen Neubau aus den Quellen.

| Paket | Beschreibung |
| --- | --- |
| fabasic.aarch64-aros.lha | BASIC with GUI, gpio, games, sou... |
| sandrasgame.i386-aros.lha | Rock, Paper, Scissors, game. |
| amelinium.lha | Web Browser and E-mail client |
| edgesnap.aarch64-aros.lha | Tile windows by dragging them to... |
| edgesnap.i386-aros.lha | Tile windows by dragging them to... |
| edgesnap.x86_64-aros-v11.lha | Tile windows by dragging them to... |
| targa_datatype.aarch64-ar... | Pi_Aros version of Targa Dataype |
| fabasic.aarch64-aros.lha | BASIC with GUI, gpio, games, sou... |
| homeworld.x86_64-aros-v11... | Porting of Homeworld |
| vcmi.x86_64-aros-v11.zip | VCMI for AROS |
| adjust_hsl.x86_64-aros-v1... | Adjust_HSL & Reverse HSL wit... |
| amelinium.lha | Web Browser and E-mail client |
| amigram.aarch64-aros.lha | First native Telegram client for... |
| amigram.i386-aros.lha | First native Telegram client for... |
| amigram.x86_64-aros-v11.lha | First native Telegram client for... |
| anzip.x86_64-aros-v11.zip | unzip zip archives |
| arzip.x86_64-aros-v11.zip | arZip zip file archiver |
| quickcalc.aarch64-aros.zip | QuickCalc MUI Calculator for Pi_... |
| quickcalc.x86_64-aros-v11... | QuickCalc MUI Calculator for Aro... |
| installerlg.i386-aros.lha | Commodore Installer replacement |
| installerlg.x86_64-aros-v... | Commodore Installer replacement |
