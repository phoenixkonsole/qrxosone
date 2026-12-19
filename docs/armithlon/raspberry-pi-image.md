# QRX ARMithlon für den Raspberry Pi 4: das fertige SD-Karten-Image

Ein Image, das man auf eine SD-Karte schreibt. Der Pi 4 startet damit direkt in QRX OS One,
wie früher Amithlon: Linux ist nur der Unterbau.

## Stand 2026-12-18: Snapshot `2026-12-18`

- **Dateien:**
  - `dist/pi4/QRX-ARMithlon-Pi4-2026-12-18.img.xz.part00` bis `part44`: zusammenfügen mit `cat …part* > QRX-ARMithlon-Pi4-2026-12-18.img.xz`, prüfen mit der `.sha256`-Datei.
  - Gepackt 4,2 GB, entpackt 13,8 GB; **die SD-Karte braucht 32 GB**.
  - QRX OS One 64 für Linux x86-64: `dist/qrx64/QRX-OS-One-64-x86_64-linux-2026-12-18.tar.xz.part*` (44 Teile, 3,9 GB).
  - Release-Text: `dist/snapshot-2026-12-18.md`.
- **Neu:**
  - alle Ports vorinstalliert, jetzt auch ThunderRaven und GIMP (öffnet Bilder dank systemweitem Shared Memory);
  - 273 mitgelieferte Programme, darunter 89 Windows-Demos und Shareware-Titel;
  - Engines und Komponenten aus dem Stand vom 18.12.
- **Bau:** `mkimage.sh` schreibt das ext4 jetzt direkt in das Kartenimage (`mkfs.ext4 -E offset`). `respin.py --qrx64-move` verschiebt System64, statt es zu kopieren. Damit passt der Bau auf eine Platte mit etwa 13 GB frei. Partitionstabelle und Dateisystem des Images sind geprüft.
- **Geprüft:** auf der x86-Engine (bootet ohne Guru). Auf einem echten Pi 4 noch nicht.

## Stand 2026-12-16: Snapshot `2026-12-16`

- **Dateien:**
  - `dist/pi4/QRX-ARMithlon-Pi4-2026-12-16.img.xz.part00` bis `part18`: zusammenfügen mit `cat …part* > QRX-ARMithlon-Pi4-2026-12-16.img.xz`, prüfen mit der `.sha256`-Datei. Gepackt 1,7 GB, entpackt 9,5 GB; die SD-Karte braucht mindestens 16 GB.
  - QRX OS One 64 für Linux x86-64: `dist/qrx64/QRX-OS-One-64-x86_64-linux-2026-12-16.tar.xz.part*` (18 Teile).
  - Release-Text: `dist/snapshot-2026-12-16.md`. Das GitHub-Release legt der Nutzer an.
- **Neu:**
  - 179 getestete Programme aller Plattformen in `APPS:<Plattform>` (auf dem Pi aus `System64/AppsShipped` eingebunden);
  - der Reiter „All Apps“ im Startmenü;
  - vorinstalliert im Apps64 des Nutzers: ThunderCat, PawOffice, PawCAD, PawSlic3 Rev. 2, QRXCode, PawCast, PawHub, KittyPlay und ARES AV, dazu Blender (32 Bit).
- **Geprüft:** auf der x86-Engine (bootet ohne Guru, „All Apps (188)“). Auf einem echten Pi 4 noch nicht, auch nicht das Einbinden der Plattform-Ordner.

## Stand 2026-12-15: Snapshot `2026-12-15`

- **Dateien:**
  - `dist/pi4/QRX-ARMithlon-Pi4-2026-12-15.img.xz.part00` bis `part02`: zusammenfügen mit `cat …part0* > QRX-ARMithlon-Pi4-2026-12-15.img.xz`, prüfen mit `QRX-ARMithlon-Pi4-2026-12-15.img.xz.sha256`.
  - QRX OS One 64 für Linux x86-64: `dist/qrx64/QRX-OS-One-64-x86_64-linux-2026-12-15.tar.xz`.
  - Release-Text: `dist/snapshot-2026-12-15.md`. Das GitHub-Release `snapshot-2026.12.15` legt der Nutzer an (diese Session darf keine Releases anlegen).
- **Basis:** `pi4-2026.12.14-pre1`, also derselbe Kernel, dieselbe Firmware und dasselbe Linux-Userland. Neu kommen hinzu:
  - QRX OS One 64 vom 15.12. mit beiden Engines aus dem aktuellen Quelltext;
  - das 32-Bit-System aus `2026-12-09`;
  - die Bluetooth-Audio-Pakete (`bluealsa`);
  - vorinstalliert: KittyPlay, PawHub, ARES AV, PawCast, Blender und ThunderCat Rev. 2.
- **Neu im System:**
  - **Desktop:** kein Flackern, Topmenüs wechseln beim Überfahren.
  - **Schriften und Bilder:** Zune mit arial 13, PNG- und WebP-Datatypes.
  - **68k-Bibliotheken:** `SYS:Libs68k` und `SYS:Classes68k` sind dabei.
  - **Runner:** die Verbesserungen der Kompatibilitäts-Sessions.
- **Geprüft:** auf der x86-Engine (bootet ohne Guru; ThunderCat mit 2 und 4 GB). Auf einem echten Pi 4 noch nicht.
- **Hinweis:** Im Image sind weder ein Update-Schlüssel noch ein Entwickler-SSH-Schlüssel.

## Stand 2026-12-09: Image `2026-12-09`

**Fertiges Image:** `dist/pi4/QRX-ARMithlon-Pi4-2026-12-09.img.xz`.
- Größe: 252 MB als `.xz`, entpackt 2470 MiB. Es liegt in drei Teilen unter 100 MB vor.
- Zusammensetzen: `cat QRX-ARMithlon-Pi4-2026-12-09.img.xz.part* > QRX-ARMithlon-Pi4-2026-12-09.img.xz`.
- Die SHA256-Summen aller Formen stehen in der `.sha256`-Datei.
- Auf die Karte schreiben mit dem Raspberry Pi Imager („Eigenes Image“) oder mit `dd`.
- Es ersetzt `08c`. Gebaut wurde es mit
  `respin.py --base …-08c.img.xz --system32 <Slot von 08c>` und dem Stand von `claude/qrx-22.5.11`
  vom 2026-12-09, 23:00 UTC.

**Neu gegenüber `08c`:**
- **AROS 64 neu gebaut** mit allen QRX-Patches. Neu ist der foreign-programs-Patch für `dos.library`:
  MorphOS-, AmigaOS-4- und 68k-Programme starten per Name in der Shell und per Doppelklick in der Workbench,
  über `QRXMorphOS`, `QRXOS4` und `QRXOS3`. Dazu kommen `Classes/Gadgets` (colorwheel, gradientslider)
  und Commodities Exchange.
- **QRXOS4** ist jetzt dabei (Odyssey und Programme für AmigaOS 4).
  - Die Tabellen im Programm werden aus dem AmigaOS-4.1-SDK erzeugt (`os4gen/qrx_os4_gen.h`).
  - Header und SDK liegen nicht im Repository. Der Header wird lokal erzeugt, `tools/qrxppc/.gitignore`.
  - `FONTS:TrueType` enthält Open Sans, Bitstream Vera und DejaVu. Odyssey braucht eine Serifenschrift.
- **Windows-Software im QRX-Startmenü:** Installer legen Startmenü-Einträge an. Diese erscheinen im
  QRX-Startmenü im Reiter „All Apps“ unter „Windows“, lassen sich dort starten und verschwinden beim Deinstallieren.
  Siehe [windows-software.md](windows-software.md).
- qrx-win32 und qrx-win64: `IShellLinkW`, `--lnk`, die Uninstall-Registry bleibt erhalten, echte
  NSIS-Installer und -Deinstaller laufen, dazu C++-Ausnahmen und Direct3D-7-Licht.
- QRXMorphOS mit fluidsynth.library, vorbisfile.library, Reggae und CFF-Fonts. QRXAROS86 mit ARexx und
  Commodities. qrx-x64 und qrx-win64.
- **App-Updates ohne System-Update:** ein signierter App-Store-Katalog
  (siehe [qrx-appstore.md](qrx-appstore.md)). Der Katalog im Image hat die Seriennummer `202612090000`.
- Beide Engines (32 und 64 Bit) sind neu gebaut.

**Geprüft:**
- QRX OS One 64 auf der x86-Engine: bootet ohne Guru, Desktop steht.
- Windows-Software-Ablauf in QRX OS One 64: Installer, Startmenü, Start, Deinstaller.
- Das 64-Bit-System des Images mit der Pi-Engine unter qemu (`qemu-aarch64-static`), siehe unten.

Unter qemu startet das 64-Bit-System aus dem Slot `2026-12-09` des Images mit der AArch64-Engine
`armithlon64` ohne Guru und meldet `qrx-booted`. Danach erscheint, wie beim ersten Start erwartet,
das Kontofenster:

![Erster Start unter qemu](../screenshots/pi4-2026-12-09-account-qemu.png)

**Nicht geprüft:** auf einem echten Pi 4.

## Stand 2026-12-08: Image `2026-12-08c` (ersetzt durch `2026-12-09`) und das schwarze Bild auf dem Pi 4

**Fertiges Image:** `dist/pi4/QRX-ARMithlon-Pi4-2026-12-08c.img.xz`. Es ist 237 MB groß, liegt in drei Teilen
unter 100 MB vor und ist entpackt 2438 MiB groß.
- Zusammensetzen: `cat QRX-ARMithlon-Pi4-2026-12-08c.img.xz.part* > QRX-ARMithlon-Pi4-2026-12-08c.img.xz`.
- Die SHA256-Summen aller Formen stehen in der `.sha256`-Datei.
- Auf die Karte schreiben mit dem Raspberry Pi Imager („Eigenes Image“) oder mit `dd`.

**Was drin ist:**
- QRX OS One 64 (Standard), gebaut aus dem aktuellen Branch mit
  - allen Fixes,
  - Aura (`SYS:Aura`, Modelle in den Einstellungen laden),
  - ARES AV,
  - qrx-win32,
  - QRXMach/QRXPPC/QRXAppRun/QRX68KRun, QRXMorphOS und QRXOS3 (mit minigl),
  - Executor,
  - App Store,
  - Mixer und Kontofenster mit Tipps.
- Das 32-Bit-System als Rückfall. Es ist das aus `21d`, weil es auf dem Build-Rechner kein 32-Bit-AROS-SDK gibt.
- Vorinstalliert: ThunderCat (Browser, Firefox 153.8), KittyPlay, PawHub, ARES AV, PawCast, Blender.

**Neu in `08c` gegenüber `08b`:** ThunderCat for AROS ist vorinstalliert (`/data/user/Apps64/thundercat`, in QRX
OS One 64 `SYS:Apps/thundercat`, Start: `Execute APPS:thundercat/Start`). Sonst unverändert; `08c` entstand mit
`respin.py --base …-08b.img.xz --system32 <Slot von 08b>`. ThunderCat selbst ist auf der x86-Engine geprüft
(Startseite, gezeichnet von WebRender in Software); auf dem Pi und unter qemu noch nicht. Im Image ist es Byte
für Byte das geprüfte Programm. Es braucht 2 GB Gast-RAM und belegt installiert 554 MB.

![ThunderCat in QRX OS One 64](screenshots/thundercat-qrx64.png)

**Was fehlte in `08c`:** QRXOS4 (in `2026-12-09` enthalten).

**Unter qemu mit der Pi-Engine geprüft (Bildschirmfotos von `08b`):**
- Probelauf → aktuell.
- Kontofenster mit Vorschlag, danach Desktop mit Mixer.
- Aura öffnet sich.

![Konto](../screenshots/pi4-2026-12-08b-account-qemu.png)
![Desktop](../screenshots/pi4-2026-12-08b-desktop-qemu.png)
![Aura](../screenshots/pi4-2026-12-08b-aura-qemu.png)

**Gemeldet:** Auf einem Pi 4 (128-GB-microSD, Originalnetzteil, HDMI-Adapter) blitzt mit dem
Image `21d` kurz weißer Text auf, dann bleibt der Bildschirm schwarz.

**Ursache, soweit ohne Pi feststellbar:** Das Userland des `21d`-Images ist in Ordnung: aus dem
Image entnommen startet die Pi-Engine unter qemu (Cortex-A72) das 32-Bit-System bis zum
System-Volume. Schwarz wird es an der Stelle, an der Linux den Bildschirm übernimmt:

1. **Linux war unsichtbar.** `cmdline.txt` hatte `quiet console=tty3`: Kernel- und Startmeldungen
   gingen auf eine Konsole, die nie gezeigt wird. Nach dem Text des Pi-Bootloaders kam also
   nichts mehr, was auch immer schiefging.
2. **Kein Bild ohne Hotplug-Meldung.** Der KMS-Treiber (`vc4-kms-v3d`) gibt HDMI nur aus, wenn
   der Monitor sich meldet (Hotplug, EDID). Adapter und manche Monitore tun das nicht oder zu
   spät. Die Firmware zeigt dann noch ihren Text, Linux schaltet den Ausgang ab. `hdmi_force_hotplug`
   wirkt nur auf die Firmware, nicht auf KMS.
3. **Die Engine gab sofort auf.** Sie nahm nur Anschlüsse mit Status „connected“, ohne zu warten.
   Fand sie keinen, endete sie mit Fehler, Init startete sie jede Sekunde neu: schwarzes Bild
   ohne Ende, ohne Meldung, ohne Log (die Logs lagen im RAM unter `/run`).
4. **Grafikmodus bleibt nach Absturz.** Stürzt die Engine im Grafikmodus ab, bleibt das Terminal
   im Grafikmodus, und auch Text auf tty1 bleibt unsichtbar.
5. Ein 4K-Monitor bekam 3840×2160 (vierfache Speicherbandbreite, für den Gast nutzlos).

Welche dieser Stellen es auf dem gemeldeten Pi genau war, zeigt erst das neue Image (Log unten).

**Änderungen im Image `2026-12-08`:**

- **Sichtbarer Start:** `console=tty1 loglevel=4` (Kernelmeldungen auf dem Bildschirm), dazu
  Zeilen wie `QRX: Linux is up`, `QRX OS One is starting ...`. Serielle Konsole auf GPIO 14/15
  (`enable_uart=1`, `console=serial0,115200`) für einen USB-Seriell-Adapter.
- **HDMI erzwungen:** `video=HDMI-A-1:1920x1080@60D` (KMS hält HDMI 0 eingeschaltet, auch ohne
  Hotplug), `hdmi_force_hotplug=1` für die Firmware.
- **Engine (`linux/qrx_lio.c`):**
  - wartet bis zu 15 s auf einen Bildschirm (`QRX_SCREEN_WAIT`);
  - nimmt auch Anschlüsse mit Status „unknown“;
  - bevorzugt einen Anschluss mit EDID, also einen echten Monitor, vor einem nur erzwungenen;
  - Bildschirmmodus: der eigene des Monitors bis 1920×1200, sonst der größte bis 1920×1080 nahe
    60 Hz. `screen=native` in `qrx.txt` nimmt auch 4K, `screen=1280x720` eine feste Größe;
  - lässt sich ein Modus nicht setzen, probiert sie die nächstkleineren;
  - schreibt jeden Anschluss mit Status, Modi und EDID ins Log.
- **Kein schwarzes Bild mehr bei Fehlern (`/qrx/session`):**
  - nach jedem Ende der Engine holt `qrx-console` die Textkonsole zurück und zeigt Exit-Code und
    die letzten Log-Zeilen;
  - ab dem 3. Fehlstart: sichere Anzeige (CPU-Skalierung statt Overlay-Ebene, 1280×720);
  - nach 5 Fehlstarts bleibt die Meldung stehen, mit Shell (`qrx-start` versucht es neu) und SSH
    wie im Developer-Modus;
  - ein Ende mit 0 innerhalb von 20 s gilt als Fehlstart, nicht als Herunterfahren: der Pi schaltet
    sich nicht mehr ab, nur weil die Engine keinen Bildschirm fand.
- **Logs auf der Karte (`qrx-log`):** In `QRXBOOT/qrx-log/` (an jedem Rechner lesbar):
  - `boot.txt`: Board, Kernel, Speicher, Drosselung, Karte, HDMI-Anschlüsse mit Status/EDID/Modi;
  - `dmesg.txt`: Kernel-Log;
  - `session.txt`: jeder Start und jeder Fehlstart;
  - `engine32.log` / `engine64.log`: das Log der Engine.

  Die Logs des vorigen Starts liegen in `prev/`. Keine WLAN-Namen, Schlüssel oder Seriennummern.
  `log=0` in `qrx.txt` schaltet es ab.
- Sprache von Bootmenü und Startbildschirmen: Englisch, oder Deutsch, wenn QRX OS One auf Deutsch
  steht. `lang=de` oder `lang=en` in `qrx.txt` legt sie fest (siehe `docs/QRX_LOCALE.md`).
- **QRX OS One 64 neu:** der Desktop-Stand vom 2026-12-01 (`prebuilt-toolchains`,
  `qrxos64-desktop-5b5fd4c-m68k64`: QRXDesktop mit Hintergründen, Zune, App Store, QRXMorphOS,
  Mac-Werkzeuge). Er läuft über hostfs aus `/data/qrx64` statt aus `QRXOS64.img`, also installiert
  der App Store dorthin. Aus dem alten System übernommen: `qrx-win32`, `EC64GLDemo`, `QRXSystem`,
  `QRXNetwork`, `QRXWireless`. Bootmenü: **3** startet QRX OS One 64 einmalig.
- **Vorinstallierte App-Ports** (nur Archive, deren SHA-256 im Katalog des Images steht):

  | System | Apps |
  | --- | --- |
  | QRX OS One 64 (`APPS:`) | KittyPlay 1.0 (VLC), PawHub 1.0 (GitHub Desktop), ARES AV 1.0 (ClamAV), PawCast 1.0 (OBS) |
  | QRX OS One (32 Bit) | Blender 2.79b |

  ThunderCat, ThunderRaven, GIMP, PawOffice, PawCAD und PawSlic3 stehen im Katalog. Ihre Archive
  liegen aber weder im Repository noch in einem GitHub-Release, also sind sie nicht im Image und
  im App Store noch nicht ladbar.
- **Demos:** die AROS-Demos (`SYS:Demos`), Windows-Testprogramme in `SYS:X86`
  (`C:qrx-win32 SYS:X86/dxtest.exe`), `EC64GLDemo` im 64-Bit-System.
- Developer-Modus vollständig: dropbear, `sftp-server`, `rsync`, `gdbserver` (fehlten in `21d`).
- Bootmenü mit drei Einträgen; `netctl system 64` akzeptiert das System in `/data/qrx64`.
- **Gebaut mit** `tools/armithlon/pi/image/respin.py`: Kernel 6.6.78, Firmware und Ubuntu-Userland
  aus `21d`, alles Geänderte aus dem Repository. Die neue Engine ist cross-gebaut
  (`-mcpu=cortex-a72`, Release).

**Geprüft:**

| Prüfung | Ergebnis |
| --- | --- |
| Partitionstabelle, `fsck.vfat -n`, `e2fsck -fn` | ok |
| Jedes neue Programm lädt mit den Bibliotheken des Images (qemu-aarch64): Engines, dropbear, rsync, sftp-server, gdbserver, qrx-console | ok |
| Konsolen-Tests der Engine (`qrx_lio_window_tests`, `qrx_ec64_window_tests`) unter qemu Cortex-A72 | PASS |
| Modus-Wahl: 4K-Monitor, SXGA-Monitor, erzwungen ohne EDID, erzwungen mit EDID, `native`, feste Größe | 1920×1080@60, 1280×1024, 1920×1080, 1280×1024, 3840×2160, 1280×720 |
| 32-Bit-System aus dem Image (Engine unter qemu Cortex-A72, Bildschirm im Speicher, 1280×720) | QRX-Desktop nach 240 s Gastzeit ([Bild](../screenshots/pi4-2026-12-08-desktop-qemu.png)) |
| Session mit einer Engine, die keinen Bildschirm findet | Meldung und Log je Versuch, ab 3 sichere Anzeige, nach 5 Shell statt Endlosschleife |

**Nicht geprüft:**
- auf echter Pi-Hardware (das Bild über KMS/HDMI, also genau die Änderung oben);
- QRX OS One 64 aus `/data/qrx64` bis zum Desktop auf der Pi-Engine. Unter qemu bootet der Kern
  mit allen Modulen; der Desktop ist im Archiv selbst geprüft, hier wegen des Tempos von qemu-user
  nicht.

**Wenn das Bild schwarz bleibt:**
1. Micro-HDMI-Buchse **HDMI 0** nehmen, die neben der USB-C-Stromversorgung. Mit dem erzwungenen
   Anschluss zeigt nur sie sicher ein Bild. Wenn möglich ein direktes Micro-HDMI-auf-HDMI-Kabel
   statt Adapter.
2. Die Karte an einen Rechner stecken und `QRXBOOT/qrx-log/` ansehen bzw. schicken.
3. Mit Tastatur: **Strg+Alt+F2** gibt eine Shell; mit `mode=dev` in `qrx.txt` startet der
   Developer-Modus mit SSH.
4. In `qrx.txt` `screen=1280x720` probieren.

## Updates, Fernsteuerung vom Mac, Ton, Speicher (2026-12-08)

### Ausfallsichere Updates (`qrx-update`, App Store)

Das System liegt als **Slot** in `/data/system/slots/VERSION/`: beide Engines (`bin/`), das 32-Bit-System
(`System/`, ROMs, `boot.adf`), QRX OS One 64 (`System64/`, Kickstart `qrx64/`) und `USERDATA`.
Was dem Benutzer gehört, liegt in `/data/user/` und wird beim Start in den Slot eingehängt
(bind mount; `USERDATA`: `System64/Apps Apps64`, `System64/Home Home64`). 32-Bit-Apps bleiben in `/data/Apps`,
Benutzer und verschlüsselte Homes liegen in `/data/user/vault`.

- **Update holen:** Im App Store unter *Updates* steht „QRX OS One“. Der Store fragt höchstens alle
  6 Stunden im Hintergrund den Update-Kanal ab (`qrx-update check`). Standard ist das GitHub-Release
  `qrx-system-stable`; ein anderer Kanal lässt sich mit `update_url=` in `QRXBOOT/qrx-update.conf` einstellen.
- **Vertrauen:** `manifest.txt` muss Ed25519-signiert sein. Der öffentliche Schlüssel liegt in
  `/etc/qrx/update.pub` oder wird einmalig aus `QRXBOOT/qrx-update.pub` übernommen. Das Manifest legt das
  Archiv über SHA-256 und Größe fest. Eine Version, die älter ist als die laufende, wird nicht angeboten;
  ein wiedereingespieltes altes Manifest bewirkt also nichts. Eine Version, die hier schon einmal
  gescheitert ist, wird ebenfalls nicht mehr angeboten.
- **Probelauf:** Die neue Version wird als `trial` entpackt; der nächste Start benutzt sie.
  - Sie gilt erst als „gut“, wenn der Desktop oben ist: QRX OS One 64 schreibt `SYS:T/qrx-booted`,
    das 32-Bit-System seinen `hostfs-boot-marker.txt`.
  - Zwei Starts ohne diese Marke (Absturz, Hänger, Stromausfall) bedeuten: Die Version wird als `bad`
    markiert, und die vorige startet von selbst. Auf dem Bildschirm steht dazu ein Hinweis.
  - Von Hand geht es zurück mit Bootmenü-Taste **4** oder `qrx-update rollback`.
  - Es bleiben höchstens drei Versionen: aktuelle, vorige, Probe.
- **Apps** kommen unabhängig davon über den signierten Katalog (Release `qrx-appstore`, gleicher Schlüssel,
  siehe [qrx-appstore.md](qrx-appstore.md#app-updates-ohne-system-update-der-signierte-katalog)).
- **Linux selbst** (Kernel, Firmware, Bibliotheken) wird so nicht aktualisiert, nur QRX OS One.
  Host-Skripte können im Slot unter `core/` mitkommen und werden bei „gut“ übernommen
  (die alten bleiben als `.prev` erhalten).

Ein Release bauen (auf dem Mac braucht man OpenSSL 3, `brew install openssl@3`; LibreSSL kann kein Ed25519):

```sh
openssl genpkey -algorithm ed25519 -out qrx-update.key        # einmal; NIE ins Repository
openssl pkey -in qrx-update.key -pubout -out qrx-update.pub   # -> QRXBOOT/qrx-update.pub bzw. --update-pub
python3 tools/armithlon/pi/image/respin.py ... --slot-out /tmp/slot --update-pub qrx-update.pub
tools/armithlon/pi/update/make-update.sh /tmp/slot qrx-update.key out/ "Was neu ist"
# out/qrx-system-VERSION.tar.xz, manifest.txt, manifest.sig ins Release qrx-system-stable hochladen
```

Getestet (simuliert auf dem Build-Rechner):
- Installation über den Kanal, Probelauf, „gut“;
- automatischer Rücksprung nach zwei Fehlstarts;
- falsche Signatur abgelehnt; altes Manifest nicht angeboten; gescheiterte Version nicht wieder angeboten;
- Rücksprung von Hand;
- App-Store-Eintrag mit Status und Fortschritt.

### Den Pi vom Mac aus steuern, testen, aktualisieren (`qrx-pi`)

Einmalig den öffentlichen SSH-Schlüssel des Macs auf die Karte legen:
`cp ~/.ssh/id_ed25519.pub /Volumes/QRXBOOT/authorized_keys`.

Danach startet der Pi bei jedem Boot dropbear (nur Schlüssel, keine Passwörter; `ssh=0` in `qrx.txt` schaltet das ab).
Das geht auch, während QRX OS One läuft, nicht nur im Developer-Modus.

```sh
export QRX_PI=qrx-armithlon.fritz.box        # oder die IP-Adresse
tools/armithlon/pi/remote/qrx-pi status       # Versionen, Temperatur, Drosselung, Bildschirmmodus
tools/armithlon/pi/remote/qrx-pi shot a.png   # Bildschirmfoto von QRX OS One
tools/armithlon/pi/remote/qrx-pi click 860 209
tools/armithlon/pi/remote/qrx-pi type "dir SYS:"; tools/armithlon/pi/remote/qrx-pi key return
tools/armithlon/pi/remote/qrx-pi do click 450 300 sleep 500 type echo key return sleep 1000 shot -
tools/armithlon/pi/remote/qrx-pi log          # Engine- und Session-Log
tools/armithlon/pi/remote/qrx-pi deploy out/qrx-system-VERSION.tar.xz   # Update als Probelauf, Neustart
tools/armithlon/pi/remote/qrx-pi deploy-engine build/qrx_ec64_run 64    # nur die Engine tauschen
tools/armithlon/pi/remote/qrx-pi restart | rollback | reboot
```

So funktioniert es:
- Die Engine liest Eingaben aus der FIFO `QRX_REMOTE_INPUT` (`/run/qrx-input`). Das sind Linux-`input_event`s,
  bei `EV_ABS` in Bildschirmpixeln.
- Sie schreibt `/run/qrx-screen.ppm` neu, sobald die Datei fehlt.
- `qrx-remote` auf dem Pi verbindet beides und liefert PNG.
- Getestet unter qemu mit der Pi-Engine: Fenster per Klick geschlossen, im Terminal
  `echo remote-ok` getippt; die Ausgabe erschien im Bildschirmfoto.

Damit kann auch Claude Code auf dem Mac den Pi bedienen: Bildschirmfotos lesen, klicken, Logs prüfen, Updates einspielen.

### Ton: 3,5-mm-Klinke und Mixer in der Taskleiste

Bisher wählte die Session HDMI, sobald die Karte `vc4hdmi0` existierte. Die gibt es aber immer, auch
bei Monitoren ohne Lautsprecher. Deshalb kam an der Klinke **nie** Ton an.

Jetzt gilt:
- `qrx-audio` wählt **automatisch** HDMI nur, wenn das EDID des Monitors „basic audio“ meldet
  (CEA-Erweiterung), sonst die Klinke (`Headphones`, snd_bcm2835, im Kernel).
- Die Engine liest Lautstärke, Stummschaltung und Gerät aus `/run/qrx-audio`. Ein Wechsel wirkt sofort,
  ohne Neustart.
- In der Taskleiste von QRX OS One 64 sitzt ein **Lautsprecher-Modul** mit Prozentanzeige.
  Ein Klick öffnet einen Regler, *Stumm* und den Ausgang *Automatisch / HDMI / Klinke*.
  Tasten: `+`/`-`/`M`. Der Wert wird in `/data/qrx-audio.conf` gespeichert.
- Auf dem echten Pi noch nicht gehört; bitte prüfen.

### Speicher: F2FS für /data, verschlüsselte Homes

**Wie groß sollte das verschlüsselte Home sein?**
- Das Home ist eine Datei fester Größe; sie wächst später nicht mit.
- Beim Anlegen wird sie komplett verschlüsselt geschrieben, auf einer SD-Karte etwa eine Minute je 2 GB.
- Hinein gehören Dokumente, Einstellungen und Downloads. Apps liegen außerhalb (`/data/user/Apps64`, `/data/Apps`).

Das Fenster schlägt deshalb ein Viertel des freien Platzes vor, mindestens 1 GB, höchstens 8 GB
(weitere Benutzer: ein Achtel). Auf einer 128-GB-Karte sind das 8 GB. Darunter stehen vier Tipps
(was ins Home gehört, Vorschlag mit freiem Platz, Dauer, zweiter Admin für Passwort-Resets).

Der Tresor meldet dazu den freien Platz (`a[13]` beim Status). Er lehnt eine Größe ab, die nicht mit
512 MB Reserve passt (`QRX_VAULT_ESPACE`, „Not enough space: at most N MB“). Vorher hätte ein Tippfehler
wie 768064 MB die Karte vollgeschrieben.

Unter qemu mit `qrx-remote` getestet:
- Vorschlag 7680 MB bei 31 GB frei.
- 500000 MB abgelehnt, ohne dass etwas geschrieben wurde.
- 64 MB angelegt, danach kam der Desktop.
- Mixer: Lautsprecher-Modul „80 %“; im Fenster Klinke gewählt und auf 17 % gestellt.
  `/data/qrx-audio.conf` und `/run/qrx-audio` stimmen.

Beim ersten Start teilt `qrx-grow` die Karte auf:
- Die Systempartition (ext4) wächst auf 8 GiB.
- **Der Rest wird `/data` mit F2FS** (Label `QRXDATA`, 4-MiB-ausgerichtet, `noatime,lazytime`).
- F2FS ist log-strukturiert und für Flash gebaut: Eine SD-Karte sieht weniger kleine Überschreibungen,
  das ist schneller beim Schreiben und schont die Karte.
- Vorhandene Daten in `/data` werden übernommen.
- Karten unter 16 GB bleiben bei einer ext4-Partition.
- Ein Stromausfall mitten im Umbau wiederholt einfach Schritt 2.

Verschlüsselte Homes:
- Die Partition selbst ist **nicht** verschlüsselt. Verschlüsselt sind wie auf dem Mac die
  **Home-Images je Benutzer** (Vault der Engine: AES-256-XTS, Argon2id, ML-KEM-1024), in `/data/user/vault`.
- Die Pi-Engine war bisher ohne OpenSSL 3.5 gebaut (Ubuntu 24.04 hat nur 3.0) und hatte deshalb
  **keine Benutzerkonten**.
- Jetzt wird OpenSSL 3.5.9 statisch für AArch64 gebaut (`tools/armithlon/pi/build-openssl.sh PREFIX`) und gelinkt
  (`cmake -DQRX_OPENSSL_ROOT=PREFIX`).
- `qrx_vault_tests` für AArch64 läuft unter qemu durch: Admin, Benutzer, XTS-Images, Argon2id, ML-KEM-Wiederherstellung.
- Ende-zu-Ende unter qemu mit dem fertigen Image-Inhalt, gesteuert über `qrx-remote`:
  - Erster Start: QRX OS One 64 fragt nach dem Admin-Konto. Ich habe eins angelegt; es entstand ein 1-GB-Home,
    verschlüsselt in `/data/user/vault`. Danach kamen Anmeldung und Desktop.
  - Im selben Lauf ein Update als Probelauf gestartet: Desktop-Marke nach 24 s, danach galt die Version als aktuell.
  - Benutzerdaten-Einhängung (bind mounts) und die automatische Wahl der Klinke (ohne EDID) waren korrekt.

## Ältere Images

`dist/pi4/QRX-ARMithlon-Pi4-2026-11-21d.img.xz` (96 MB, entpackt 1283 MiB) und davor. Stand von `21d`:

- **Systeme:** QRX OS One (32 Bit, Standard) und QRX OS One 64 (68100EC64, SMP) auf der
  Boot-Partition. Umschalten mit `C:QRXSystem 64` bzw. `32` oder `system=` in `qrx.txt`.
- **Ausstattung:** die rekonstruierten Hintergrundbilder, Design-Icons und Mauszeiger.
- **Neu gegenüber `21c`:**
  - Start-Stillstand des 32-Bit-Systems behoben;
  - QRX OS One 64 schläft im Leerlauf;
  - geordnete Speicherzugriffe des 64-Bit-JIT nur bei mehreren aktiven Kernen;
  - erweiterter x86-JIT;
  - Windows-Programme im 32-Bit-System: `C:qrx-win32`, `C:qrx-i386`, Testprogramme in `SYS:X86`.
- **Geprüft** (aus dem Image entnommen, Pi-Engine des Images unter qemu Cortex-A72):
  - 32-Bit-System startet, `C:qrx-win32 SYS:X86/dxtest.exe` meldet RESULT PASS;
  - QRX OS One 64 mit 2 Kernen: Start, Shell-Runden, Herunterfahren.

  Auf echter Pi-Hardware lief es nicht. Auf dem ersten getesteten Pi blieb das Bild schwarz
  (siehe oben).

## Was geprüft ist und was nicht

**Auf echter Pi-Hardware lief das Image noch nicht.** Geprüft ist, was ohne Pi geht:

| Prüfung | Ergebnis |
| --- | --- |
| Kernel 6.6.78 (`rpi-6.6.y`) gebaut, jede Option aus `qrx-pi4.config` im fertigen `.config` nachgeprüft | ok (`config check: ok`) |
| Jedes Programm des Images startet mit den Bibliotheken des Images (`qemu-aarch64 -L rootfs`): BusyBox, wpa_supplicant, wpa_cli, iw, dbus-daemon, bluetoothd, bluetoothctl, resize2fs | ok |
| Die Engine startet mit den Bibliotheken des Images, JIT an, AROS-ROM läuft an | ok (unter qemu-user zu langsam zum Durchbooten: 0,3 MIPS) |
| Das QRX-OS-One-Paket des Images bootet bis zum Desktop | ok, mit der x86-64-Variante derselben Engine-Quellen (Bildschirmfoto unten) |
| Ton: neuer AROS-Build des AHI-Treibers `qrxhost.audio`, `QRXAHITest` im Gast | `[AHITEST] PLAYED`, 48000 Frames kamen beim Host an |
| WLAN/Bluetooth-Einstellungen: Gast-App → Door-Dienst 11 → Host-Programm | ok, mit einem Test-`netctl`, das feste Antworten gibt; Mausklicks und Tastatur aus dem Gast kamen als `wifi-connect HomeNet geheim123` und `bt-pair AA:BB:CC:DD:EE:02` an |
| Aus den Einstellungen geöffnet, Passwort getippt | Feld zeigt `*********`, Return verbindet (Bildschirmfoto im Test) |
| Echtes `netctl` gegen ein Test-`wpa_cli` | gespeichertes Netz ohne Passwort, „password needed“ (Exit 3), neues Netz mit abgeleitetem PSK, offenes Netz, zu kurzes Passwort: alle richtig |
| `netctl system 32/64` und die Session-Logik (`qrx.txt`, Kern-/RAM-Wahl, Startbefehl) mit Platzhalterdateien | ok |
| Boot-Wächter mit der echten Engine (x86-64) | 3 von 3 Läufen auf dem Desktop, davon zwei nach Neustarts |
| Image: Partitionstabelle, FAT-Inhalt, `e2fsck -fn` der Root-Partition, Rechte und Links der Startdateien | ok |
| Engine-Release-Build `-mcpu=cortex-a72`: alle Tests | 57 direkt (darunter die beiden Konsolen-Fenster) + 20/20 Python-Tests über die qemu-Wrapper |
| Konsolen-Schicht ohne Hardware (`QRX_LIO_TEST`): RTG-Formate, Skalierung mit Seitenverhältnis, evdev-Tasten als Amiga-Rawkeys, Maus relativ und geklemmt, Tasten, ein nachträglich eingestecktes Gerät; EC64: Konsole, beide Framebuffer-Formate, macOS-Tastencodes, getippter Text mit Shift, Maus | bestanden (x86-64 und AArch64) |
| Boot bis zum Desktop über die Konsolen-Schicht (Testmodus, 1920×1080) | ok; Fenster-Thread im Leerlauf 0,83 s CPU in 30 s |
| Ton über ALSA (`null`-Gerät): `QRXAHITest` im Gast | `[AHITEST] PLAYED` |
| Engine und EC64-Maschine starten mit den Bibliotheken des Images | ok; sie brauchen nur noch EGL, `libOpenGL`, ALSA und libc |

Nicht geprüft, weil es nur auf dem Pi geht: Bild über KMS/HDMI, 3D über Mesa V3D, Ton über
HDMI und Klinke, WLAN- und Bluetooth-Firmware, Ethernet, Tastatur/Maus über USB, die
Vergrößerung der Partition beim ersten Start, und jede Geschwindigkeitsangabe.

## Aufbau

Keine Distribution, sondern ein eigener Kernel und genau die Programme, die das Gerät braucht.

- **Kernel** (`tools/armithlon/pi/kernel/`)
  - Raspberry-Pi-Linux `rpi-6.6.y`, `bcm2711_defconfig` plus `qrx-pi4.config`.
  - Alle nötigen Treiber fest eingebaut, keine Module, keine Initramfs:
    - Bild und 3D: `DRM_VC4`, `DRM_V3D`;
    - Ton: HDMI (`vc4-hdmi`) und Klinke (`SND_BCM2835`), USB-Audio;
    - Ethernet: `BCMGENET`;
    - WLAN: `BRCMFMAC` (SDIO);
    - Bluetooth: `HCIUART_BCM` über serdev, `BT_HIDP`, `UHID`;
    - USB (xHCI über PCIe), HID mit den gängigen Logitech-, Apple-, Microsoft-, Sony- und
      Xbox-Treibern, Touchscreens;
    - ext4, FAT.
  - Die WLAN- und Bluetooth-Firmware und die Funk-Regulierungsdatenbank (signiert) stecken im
    Kernel (`EXTRA_FIRMWARE`).
  - Leistung: Governor `performance`, 1000 Hz, `NO_HZ_FULL`, `RCU_NOCB_CPU`, transparente
    Huge Pages, Debug-Optionen aus.
  - `build-kernel.sh` prüft am Ende jede Option der Datei im fertigen `.config`.
- **Benutzerland** (`tools/armithlon/pi/image/`)
  - Rohstoff sind Ubuntu-24.04-arm64-Pakete (`fetch-debs.sh`, `packages.txt`; `exclude.txt`
    hält systemd, Paketverwaltung, Perl und Python fern).
  - `mkrootfs.py` übernimmt daraus nur die Programme der Liste und die Bibliotheken, die sie
    wirklich laden (ELF `DT_NEEDED`, rekursiv), dazu Mesas per `dlopen` geladenen Treiber.
  - BusyBox ist Init, Shell, DHCP-Client und Werkzeugkasten.
  - **Kein SDL mehr.** Die Engine bindet nur EGL, glvnds `libOpenGL` (OpenGL ohne GLX, also
    ohne X11), ALSA und libc. Ein paar xcb-/Wayland-Client-Bibliotheken kommen nur noch über
    Ubuntus Mesa mit; kein X-Server oder Compositor läuft je. 150 Programme/Bibliotheken statt 211.
  - Größe: etwa 363 MB, davon 133 MB `libLLVM` und 30 MB ICU aus Ubuntus Mesa. Die Quellen für
    ein eigenes, schlankes Mesa (nur V3D/VC4, ohne LLVM) liegen jetzt im Repository
    (`upstream/pi-sources`, siehe unten); gebaut ist es noch nicht.
- **QRX OS One** (`tools/armithlon/pi/bundle/build-bundle.sh`)
  - Grundlage ist das Deadwood-AROS-Release 5b5fd4c aus dem Repository. ROM, Ext-ROM, ISO und
    Bootdiskette werden nur mit ihren gespeicherten SHA256-Summen verwendet.
  - `SystemFull` = der ISO-Baum + `Startup-Sequence-FullISO` + QRX-Desktop, QRX-Apps,
    Host-Eingabe, Host-Speicher, AHI-Treiber (Standard-Tonmodus), `QRXNetwork`, `QRXInfo`,
    `QRXLoadDevice` und die neue App `QRXWireless`.
  - `boot.adf` = Bootdiskette des Releases + `L:QRXHostFS`, `L:QRXAppsFS`, `C:QRXHostMemory`,
    `DEVS:Mountlist` und `Startup-HostFS` als `S:Startup-Sequence`.
  - **ROM:** `patch-boot-rom.py` passt nicht zum ROM des Releases (die Bytes an `0x628e2`
    stehen dort nicht). Das Paket nimmt das Release-ROM deshalb unverändert und meldet das.
    Der Desktop bootet damit. Welches ROM das Mac-Paket nutzt, steht nicht im Repository.
  - Hintergrundbilder und Design-Icons erzeugt auf dem Mac `gen-assets.swift`; unter Linux
    fehlen sie, der Desktop nimmt dann sein eingebautes Bild.
- **Image** (`tools/armithlon/pi/image/mkimage.sh`)
  - Partition 1, FAT32 „QRXBOOT“, 512 MiB: `start4.elf`, `fixup4.dat`, `kernel8.img`,
    `bcm2711-rpi-4-b.dtb`, Overlays, `config.txt`, `cmdline.txt`, `qrx.txt` (welches System,
    Boot-Wächter), Platz für QRX OS One 64.
  - Partition 2, ext4 „qrxroot“: das Benutzerland. `qrx-grow` vergrößert sie beim ersten Start
    auf die ganze Karte (einmal Neustart, dann `resize2fs` im laufenden Betrieb).

## Start und Leistung

- BusyBox-Init → `rcS`: Dateisysteme, Governor `performance`, Ethernet per DHCP,
  `wpa_supplicant` für WLAN, D-Bus und `bluetoothd`.
- Danach `/qrx/session`: die Engine direkt auf dem Kernel (`linux/qrx_lio.c`), ohne SDL und ohne
  Display-Server:
  - **Bild:** DRM/KMS über die ioctls des Kernels (kein libdrm). Das Gastbild liegt in einem
    eigenen Puffer auf einer Overlay-Ebene, die die Display-Hardware (HVS) des Pi auf den
    Bildschirm skaliert, mit Seitenverhältnis und schwarzen Rändern; gewechselt wird im
    Vertical Blank. Ohne skalierende Ebene skaliert die CPU (nächster Nachbar). `QRX_MODE=WxH`
    wählt einen Bildschirmmodus, `QRX_SCALE_INTEGER=1` ganzzahlige Skalierung.
  - **Zeiger:** der Hardware-Cursor der Anzeige (Pfeil, Fadenkreuz wie vom Gast gewählt).
  - **Eingabe:** evdev direkt, Tastaturen, Mäuse, Touchscreens und Tablets; die Geräte werden
    exklusiv übernommen. Später eingesteckte Geräte (auch gekoppelte Bluetooth-Tastaturen)
    findet die Engine sofort über inotify. `QRX_MOUSE_SPEED` skaliert die Maus.
  - **Konsole:** das Terminal geht in den Grafikmodus. **Strg+Alt+F2** wechselt zur
    Notfall-Shell, **Strg+Alt+F1** zurück; die Engine gibt Bild und Eingabe dabei ab und holt
    sie sich zurück, QRX OS One läuft weiter.
  - **Ton:** ALSA (alsa-lib, wegen der IEC958-Aufbereitung für HDMI auf dem Pi), auf einem eigenen
    Thread, 40 ms Puffer.
  - HDMI-Ton, wenn der Bildschirm welchen hat, sonst die Klinke.
  - `/data/qrx-audio` mit einem ALSA-Kartennamen (`Headphones`, `vc4hdmi0`) legt das fest.
- **Kern 3 gehört der 68k-CPU:** `isolcpus=3 nohz_full=3 rcu_nocbs=3`, die Engine setzt ihren
  CPU-Thread per `QRX_CPU_CORE=3` dorthin, alles andere läuft auf Kern 0–2.
- `arm_boost=1` (1,8 GHz auf neueren Pi 4). Übertakten steht auskommentiert in `config.txt`.
- **Bildausgabe ohne Leerlauf-Kosten** (`linux/qrx_aros_window_kms.c`): Das Fenster vergleicht
  jede Zeile des Gastbilds mit einer Schattenkopie und wandelt nur geänderte Zeilen; in den
  Anzeigepuffer gehen nur diese (und die des letzten Bilds, der zweite Puffer hat sie noch nicht).
  Hat sich nichts geändert, gibt es keine Kopie und keinen Bildwechsel, der Thread wartet bis 8 ms
  auf Eingaben. Gemessen (x86-64, ruhender Desktop, Fenster-Thread, CPU in 30 s): ursprünglich
  14,5 s, mit SDL und Zeilenvergleich 1,45 s, jetzt ohne SDL 0,83 s (Testmodus; auf dem Pi
  skaliert die Display-Hardware, das kostet dort gar keine CPU).
- **Start-Stillstand behoben (2026-11-21):** Das AROS-ROM verlor beim Start manchmal einen
  Interrupt von `timer.device` und blieb dann vor dem ersten Diskettenzugriff im Leerlauf
  (`PC=$FE6866`). Betroffen war etwa jeder dritte Start mit dem x86-Interpreter und jeder Start
  mit dem AArch64-JIT unter qemu Cortex-A72; ein Pi wäre also sehr wahrscheinlich immer hängen
  geblieben. Es gab zwei Ursachen, beide in der Engine, keine im ROM:

  1. **Abschnittslänge vor dem JIT-Start:** Solange der JIT auf seinen Start (nach 20 Mio.
     Befehlen) wartet, gab `jit_execute` Musashi Abschnitte von 4096 statt 256 Takten. Erst
     zwischen den Abschnitten laufen CIA-Timer, Strahl und Diskette weiter, deshalb kamen alle
     Timer-Interrupts der Startphase später als ohne JIT. Jetzt gilt bis zum Start dieselbe
     Abschnittslänge wie ohne JIT (`full68k/qrx68100_jit.c`).
  2. **Zwei Uhren im Echtzeitmodus:** Ein Teil der CIA-Timer zählt nach Befehlen, ein anderer
     nach Takten, und die Takte folgen im Echtzeitmodus der Host-Uhr. Damit schwankte ihr
     Verhältnis mit dem Tempo des Hosts.

     Jetzt laufen die ersten 64 Mio. Befehle (`QRX_REALTIME_AFTER`, über das Einbinden der
     Systemdiskette hinaus) nach der eigenen Uhr des Gasts, und der Start ist reproduzierbar.
     Danach übernimmt die Host-Uhr ab der dann erreichten Gastzeit. In der Startphase schläft
     nur der Leerlauf, solange die Gastzeit vor der echten Zeit liegt
     (`full68k/qrx68100_full.c`).

  `QRX_REALTIME=0` schaltet den Echtzeitmodus zum Testen ganz ab.

  Geprüft, Systemdiskette erreicht:

  | Aufbau | vorher | jetzt |
  | --- | --- | --- |
  | x86-64-Interpreter, Echtzeit | 4 von 6 | 6 von 6 |
  | AArch64-JIT unter qemu Cortex-A72 | 0 von 11 | 9 von 9 (Echtzeit und ohne) |

  Alle Starts liefen bis zur ersten Meldung mit derselben Befehlszahl (13 476 248). Der Desktop
  erscheint auch mit dem JIT. Die Tests bestehen weiter (AArch64: 57 direkte und 20 Python-Tests).

  **Nebenwirkung:** Die CPU ist schneller als ein echter 68040, deshalb läuft die Gastzeit in der
  Startphase vor. Danach geht sie im richtigen Takt weiter, liegt aber einige zehn Sekunden vor
  der Wanduhr; im Mittel über 40 s waren es 11,6 statt 7,1 Mio. Takte pro Sekunde. Ob die
  Systemzeit des Gasts davon abweicht, ist nicht geprüft.

  Der Boot-Wächter der Session bleibt als Absicherung: Er startet die Engine neu, wenn das
  System-Volume nach `boot_wait` Sekunden (Standard 15) nicht eingebunden ist. Auf echter
  Pi-Hardware ist das noch nicht geprüft.
- QRX OS One herunterfahren schaltet den Pi aus; stürzt die Engine ab, startet Init sie neu.
- Auf tty2 (Strg+Alt+F2) wartet eine Root-Shell für Notfälle. Wer physisch an den Pi kommt,
  hat damit Root.

## Bootmenü und Developer-Modus (SSH vom ODROID oder Mac)

Nach dem Einschalten zeigt der Pi drei Sekunden lang ein Menü (`qrx-bootmenu`):

    1  ARMithlon (QRX OS One)
    2  Developer mode (SSH)

Ohne Taste startet, was `mode=` in `qrx.txt` auf der Boot-Partition sagt (`armithlon`, so
ausgeliefert, oder `dev`); `menu=0` lässt das Menü weg. Ein Pi ohne Tastatur wird also umgestellt,
indem man auf einem anderen Rechner `mode=dev` in `QRXBOOT/qrx.txt` schreibt. Aus dem laufenden
Pi: `qrx-mode dev|armithlon`, aus QRX OS One über den Einstellungsdienst `netctl mode dev`
(startet neu).

Der Developer-Modus (`qrx-dev`) startet statt QRX OS One:

- **SSH** (dropbear, Port 22) nur mit Schlüsseln, Passwörter sind ganz abgeschaltet. Die
  öffentlichen Schlüssel stehen in `authorized_keys` auf der Boot-Partition (eine Zeile je
  Rechner) und werden bei jedem Start nach `/root/.ssh/authorized_keys` übernommen; der
  Host-Schlüssel entsteht beim ersten Start in `/etc/dropbear` und bleibt.
- **Name im Netz:** Der Pi meldet beim DHCP seinen Namen (`qrx-armithlon`, `/etc/hostname`);
  Router mit lokalem DNS lösen ihn auf (FRITZ!Box: `qrx-armithlon.fritz.box`). Die Adressen
  stehen außerdem auf dem Bildschirm.
- **Werkzeuge:** scp/sftp (OpenSSHs `sftp-server`), `rsync`, `gdbserver`.
- **Eine Shell auf dem Bildschirm**; `qrx-start` startet QRX OS One von dort einmal wie die
  Appliance und kehrt danach zur Shell zurück (statt abzuschalten).

Einrichten auf dem ODROID oder Mac (einmal):

    ssh-keygen -t ed25519                 # falls noch kein Schlüssel da ist
    cat ~/.ssh/id_ed25519.pub >> /Volumes/QRXBOOT/authorized_keys   # Karte im Kartenleser
                                          # (Linux: der Einhängepunkt von QRXBOOT)
    # mode=dev in QRXBOOT/qrx.txt, oder beim Start 2 drücken
    ssh root@qrx-armithlon.fritz.box      # bzw. die Adresse vom Bildschirm

Danach kann Claude Code auf dem ODROID oder Mac den Pi über diese Verbindung steuern: bauen auf
dem ODROID (AArch64 wie der Pi), übertragen und starten, z. B.

    rsync -a build/qrx68100_full_run root@qrx-armithlon:/qrx/bin/armithlon
    ssh root@qrx-armithlon qrx-start
    ssh root@qrx-armithlon cat /run/armithlon.log

Stand: Die Skripte sind mit der BusyBox 1.36.1 des Images geprüft (Menü mit und ohne Taste,
`menu=0`, `qrx-mode`, Schlüsselübernahme ohne Doppelte, Bildschirmtext; dropbear und `ip` dabei
nur als Platzhalter). Ein Image mit den neuen Paketen ist noch nicht gebaut und auf einem Pi
noch nicht gestartet.

## WLAN und Bluetooth aus QRX OS One

Ethernet und WLAN starten parallel. Beide DHCP-Clients rufen ausdrücklich
`/usr/share/udhcpc/default.script` auf. Die Standardroute für Ethernet hat Metrik 10,
WLAN 20. Die Protokolle stehen unter `/run/network-eth0.log` und `/run/network-wlan0.log`.
`/qrx/netctl status` zeigt die vergebenen Adressen.

- Im Home-Menü des Desktops: **„Wi-Fi & BT“** (`C:QRXWireless`), und in den Einstellungen
  (QRX Control Center) die Schaltfläche **„WI-FI & BLUETOOTH“**.
  - WLAN: Netze suchen (Signal, gesichert/offen), mit Passwort verbinden, vergessen.
  - **Passwort:** Tippen geht direkt ins Passwortfeld, es zeigt `*` je Zeichen; „Show“ zeigt
    den Text. Return verbindet, Esc löscht. Nach dem Verbinden und beim Schließen wird es im
    Speicher gelöscht. (GadTools hat kein Passwortfeld, die App verwaltet die Tasten selbst.)
  - Gespeicherte Netze verbinden ohne Passwort. Für ein neues gesichertes Netz ohne Passwort
    antwortet `netctl` mit „password needed“, die App bittet dann darum.
  - `wpa_supplicant` speichert nur den daraus abgeleiteten 256-Bit-Schlüssel
    (`wpa_passphrase`), nicht das Passwort im Klartext.
  - Bluetooth: an/aus, Geräte suchen, koppeln (inkl. Vertrauen und Verbinden), entfernen.
  - Unten: Status von LAN, WLAN und Bluetooth.
- Technik:
  - Neuer Door-Dienst 11 der Engine (`full68k/qrx_hostctl.c`): der Gast übergibt Befehl und
    Argumente als getrennte Zeichenketten.
  - Die Engine startet damit `$QRX_NETCTL` direkt per `execv`, ohne Shell; Gast-Text wird nie
    Shell-Syntax. Zeitlimit 8 s, Ausgabe zurück in den Gastpuffer.
  - `/qrx/netctl` prüft SSID, Passwort und MAC-Adressen und spricht mit `wpa_cli` und
    `bluetoothctl`.
  - Auf dem Mac gibt es kein `QRX_NETCTL`; die App sagt dann, dass WLAN und Bluetooth
    Sache des Host-Systems sind.

## QRX OS One 64 (68100EC64) auf dem Pi

- Das Image enthält die EC64-Maschine `qrx_ec64_run` als `/qrx/bin/armithlon64`, mit einer
  Bildschirmausgabe direkt auf der Konsolen-Schicht (`linux/qrx_ec64_window_kms.c`; für einen
  Linux-Desktop gibt es weiter `linux/qrx_ec64_window_sdl.c`, Gegenstücke zum Mac-Fenster):
  Konsole mit eingebauter 8×8-Schrift, dann der Framebuffer der Karte (XRGB32 ohne Umwandlung,
  RGB565 byte-getauscht), Tasten als macOS-Tastencodes (wie die Karte sie erwartet; die
  Windows-Tasten sind die Amiga-Tasten), Maus in Framebuffer-Pixeln, Ton aus dem Ring der
  Karte. Auch hier wird nur bei einem neuen Bild oder neuer Konsolenausgabe gezeichnet.
  Test: `linux_ec64_window_console_framebuffer_keys_mouse`.
- **JIT auf dem Pi 4:** Der EC64-JIT erzeugt nur ARMv8.0-Befehle (geprüft an allen Opcodes, die
  er ausgibt) und besteht seine Tests auf dem Cortex-A72-Modell. Neu: Mit **einem** Kern
  nimmt er gewöhnliche `LDR`/`STR` mit Register-Offset statt `LDAR`/`STLR` (wie der 32-Bit-JIT);
  die geordneten Zugriffe braucht es nur, wenn sich mehrere Kerne den Speicher teilen, und sie
  sind auf dem Cortex-A72 teuer. `QRX_EC64_JIT_ORDERED=1` erzwingt die alte Form. Der Vergleich
  JIT gegen Interpreter (3000 Zufallsprogramme) besteht in beiden Formen.
- **Kerne festnageln:** `QRX_EC64_CPUS=3,2,…` legt Gastkern k auf Host-Kern Nummer k der Liste.
- **Einschalten:** Auf die FAT-Partition „QRXBOOT“ (am Mac/PC lesbar) aus dem Mac-Paket
  `ARMithlon.app/Contents/Resources/qrx64/` als Ordner `qrx64/` kopieren und `QRXOS64.img`
  daneben legen, dann in `qrx.txt` `system=64` setzen (oder in QRX OS One `C:QRXSystem 64`,
  das startet den Pi neu). `cores64=` bestimmt die Kernzahl (1–4, Standard 2).
- **RAM für QRX OS One 64** lässt sich beim ersten Start und später mit **R** im
  ARMithlon-Bootmenü einstellen. Nach 12 Sekunden bleibt die bisherige Auswahl erhalten.
  Automatik wählt die Hälfte des von Linux erkannten RAM, abgerundet auf 128 MiB.
  **M** nutzt das Maximum, wobei ein Viertel für Linux und ARMithlon reserviert bleibt
  (mindestens 512 MiB). Das Menü speichert die Wahl in `/data/qrx-ram64`.
  Ein explizites `ram64=` in `qrx.txt` hat Vorrang und wird auf das Maximum begrenzt.
  Mit `menu=0` entfällt der Dialog. 8192 MiB Gast-RAM erfordern entsprechend mehr Host-RAM.
  Die FAT-Partition hat 512 MiB.
  Fehlen die Dateien, startet das 32-Bit-System.
- Gastkerne laufen auf Host-Kern 3, dann 2, 1, 0; Fenster, Ton und Linux auf den übrigen.
- Nicht geprüft: QRX OS One 64 selbst lief hier nicht (keine Systemdateien), nur sein Fenster
  im Test und die Session-Logik (Startbefehl, Kern- und RAM-Wahl) mit Platzhalterdateien.

### qrx-win32 in QRX OS One 64 auf dem Pi: x86 über den JIT (2026-11-30)

Windows-Programme in QRX OS One 64 geben ihren x86-Code an die Engine ab (Board-Dienst 17,
`full68k/qrx_ec64_x86door.c`, siehe `qrx64-umstieg.md`). Auf dem Pi übersetzt ihn der x86-JIT der Tür
nach AArch64. Er erzeugt nur ARMv8.0-Befehle und war für Classic schon auf dem Cortex-A72-Modell
geprüft.

| Lauf (Cross-Build mit `toolchain-aarch64-linux.cmake`, `qemu-aarch64 -cpu cortex-a72`) | Ergebnis |
| --- | --- |
| `qrx_ec64_x86door_tests` | 16 von 16, alle Läufe übersetzt, Codeänderungen des Gasts erkannt |
| QRX OS One 64 (2 Kerne, EC64-JIT) mit `qrx-win32 dxtest.exe 60` | Bild Byte für Byte gleich mit der Referenz. 3145 von 3145 x86-Läufen übersetzt, 473 Blöcke, 138 KB Code, 113 Mio. x86-Befehle. Boot plus Test 273 s unter qemu, 1026 s ohne Tür (`Set QRX86_HOST 0`, gleiches Bild), etwa 3,8-mal so schnell |
| `qrx_ec64_tests` | bestehen |

Die Zeiten unter qemu sagen nichts über den Pi selbst, weil qemu den erzeugten ARM-Code nachbildet.
Aussagekräftig ist nur das Verhältnis. Auf echter Pi-Hardware lief es noch nicht.

### Direct3D, OpenGL, Glide in QRX OS One 64 auf dem Pi (2026-11-30)

Windows-Programme in QRX OS One 64 zeichnen jetzt über V3D (EGL, `linux/qrx_hostgpu_gl.c`). Das
KMS-Fenster zeigt diese Bilder, solange sie kommen (`show_host_gpu` in `linux/qrx_ec64_window_kms.c`).
Auf dem Cortex-A72-Modell mit Mesa llvmpipe statt V3D sind die Bilder von `d3d7test`, `d3d9test`,
`gltest` und `glidetest` pixelgleich mit der Referenz. Die Fenstertests bestehen. Einzelheiten in
`qrx64-umstieg.md`.

## 3D-Schnittstellen und Windows-Programme: Stand auf Linux/Pi

| Teil | Was es ist | Stand auf dem Pi |
| --- | --- | --- |
| OpenGL für 68k-Programme (GL-Door, `full68k/qrx_gl68k.c`) | Gast-OpenGL auf Mesa V3D des Hosts | Engine-Seite gebaut und getestet (EGL ohne Fenster); läuft auf echter V3D-Hardware noch nicht geprüft |
| Direct3D, Glide, OpenGL, Vulkan für Windows-Programme (`qrx_hostapi_*.c`, Host-GPU `linux/qrx_hostgpu_gl.c`) | Host-API-Wrapper für QRX86-Programme | gebaut; die Bilder kommen über die Konsolen-Schicht. DirectDraw läuft (`dxtest.exe`, siehe unten); Direct3D, Glide, OpenGL und Vulkan mit einem Windows-Programm auf Linux noch nicht geprüft |
| Warp3D | – | **nicht vorhanden**; QRX3D (`FF000500`) ist eine eigene virtuelle 3D-Schnittstelle, kein Warp3D |
| Windows-Programme (`C:qrx-win32`, `C:qrx-i386`) | x86-Runtime 22.5.12 | **läuft** (2026-11-21): `dxtest.exe` besteht alle 31 Prüfungen (DirectDraw 640×480×8 mit Seitenwechsel, Palette, Farbschlüssel, `GetDC`; DirectSound; DirectInput), auf der x86-64-Engine und auf der AArch64-Engine mit x86-JIT unter qemu Cortex-A72. `bundle/build-bundle.sh` baut sie jetzt mit ins Paket (`C:qrx-win32`, `C:qrx-i386`, `C:QRXInput`, Testprogramme in `SYS:X86`); das Image in `dist/pi4` ist noch das alte. Ursache des „zeichnet nichts“ siehe „Windows-Programme: der Hänger nach dem Fensteröffnen“ |

## Auf dem Pi selbst bauen

- **Engine:** `tools/armithlon/pi/build-pi.sh` baut nativ und führt alle Tests aus.
  - Pakete: `cmake gcc python3 git libegl-dev libopengl-dev libasound2-dev linux-libc-dev`
    (`libsdl2-dev` nur für die SDL-Variante); OpenSSL ≥ 3.5 für Benutzerkonten.
- **Kernel:** `kernel/build-kernel.sh` nimmt auf einem AArch64-Rechner den eigenen Compiler.
- **Image:** `image/fetch-debs.sh`, `mkrootfs.py` und `mkimage.sh` laufen auf dem Pi ohne qemu
  und ohne Cross-Werkzeuge.
  - `fetch-debs.sh` braucht Ubuntu 24.04, weil das Image aus dessen Paketen besteht.
- **QRX-OS-One-Paket:** `bundle/build-bundle.sh` braucht die Deadwood-m68k-AROS-Toolchain.
  - Die ist hier nur auf x86-64 gebaut; auf AArch64 ungeprüft.
  - Das fertige Paket kann man vom PC übernehmen.

## Entwickeln und messen auf dem Pi (Ubuntu Server 24.04)

Für Leistungsmessungen und JIT-Tuning eine zweite SD-Karte mit Ubuntu Server 24.04 (arm64) statt des
Appliance-Images:

- `tools/armithlon/pi/setup-ubuntu-pi4.sh` erledigt:
  - Pakete und Gruppen (video, render, input, audio);
  - holt das Repository;
  - baut die Engine nativ (`-mcpu=cortex-a72`, KMS-Fenster) nach `.build/armithlon-pi` und führt alle Tests aus;
  - holt beide Systeme aus dem neuesten Image in `dist/pi4`;
  - installiert Claude Code.

  Mit `claude remote-control` im Repository kann eine Claude-Sitzung dann auf dem Pi bauen, testen
  und messen. Das Skript ändert keine Boot-Einstellungen; Governor und `isolcpus` schlägt es nur vor.
- `tools/armithlon/pi/bench-pi.sh [SEKUNDEN]` braucht für alle Messungen keinen Bildschirm:
  - die JIT-Tests mit Zeiten;
  - das 32-Bit-System mit dem Bildschirm im Speicher (`QRX_LIO_TEST`). Es misst `[BENCH]`-MIPS, und der Watchdog
    startet bei einem Stillstand neu (`QRX_BOOT_WAIT`, Standard 15 s);
  - QRX OS One 64 auf 1 und 2 Kernen;
  - Takt, Temperatur und Drosselung.

  Ergebnis in `~/qrx-test/bench-<datum>.txt`. Die Systeme holt es ohne root aus dem Image (FAT über
  mtools, ext4 über debugfs).
- Ablauf geprüft (2026-11-21), nicht auf einem Pi:
  - Mit dem x86-64-Build hier (Interpreter, keine JITs): 32-Bit 9,3 MIPS nach zwei erkannten
    Stillständen; QRX OS One 64 mit 34,8 Mio. Befehlen/s auf 1 Kern und 28,7 Mio. auf 2 Kernen.
  - Unter qemu Cortex-A72 kam das 32-Bit-System in keinem der sechs Starts bis zur Systemdiskette
    (seitdem behoben, siehe „Start-Stillstand behoben“).
  - Diese Zahlen sagen nichts über den Pi.

### QRX OS One unter Ubuntu auf dem Bildschirm (statt Dual Boot)

`tools/armithlon/pi/qrx-on-ubuntu.sh [32|64] [KERNE] [RAM-MB]` startet QRX OS One wie auf dem
QRX-Image direkt auf Bildschirm, Tastatur, Maus und Ton (DRM/KMS, evdev, ALSA), ohne Desktop dazwischen:

- **Wo es läuft:** auf einer Konsole des Pi. Aus SSH oder einer Claude-Sitzung wechselt es mit
  `openvt` (sudo) auf eine freie Konsole; die Engine läuft weiter als der Benutzer.
- **Daten:** bleiben in `~/qrx-data`:
  - das Systemvolume `System/`;
  - `Apps/`;
  - die Platte von QRX OS One 64;
  - die Logs.
- **Gleiche Abläufe wie im Image:**
  - die Kernaufteilung (`QRX_EC64_CPUS`, `taskset`);
  - der Boot-Watchdog für das 32-Bit-System.
- **WLAN/Bluetooth:** Die Einstellungen aus QRX heraus sind hier aus (`QRX_NETCTL=/bin/false`);
  das Netz verwaltet Ubuntu.
- **Geprüft hier** (x86-64-Build, Bildschirm im Speicher):
  - 32-Bit: Desktop nach 40 s;
  - 64-Bit: startet mit 2 Kernen und der Kopie der Platte.

  Auf einer echten Pi-Konsole noch nicht.

### JIT-Profil mit perf

Alle drei JITs schreiben mit `QRX_PERF_MAP=1` jeden übersetzten Block nach `/tmp/perf-<pid>.map`
(`full68k/qrx_perfmap.h`):

| JIT | Blocknamen |
| --- | --- |
| 68100 | `m68k_<pc>` |
| 68100EC64 | `ec64_<pc>` |
| QRX86 | `x86_<eip>` |

Die festen Hilfsroutinen heißen `*_stubs`. `perf report` zeigt damit die heißen Gastblöcke neben den
Engine-Funktionen.

- **Aufruf:** `bench-pi.sh --perf 32|64|x86 [SEKUNDEN]` nimmt das Profil auf.
- **Rechte:** Ubuntu erlaubt perf nur root; das Skript setzt dafür `kernel.perf_event_paranoid=1`
  bis zum nächsten Neustart.
- **Last für x86:** vorerst nur der Differenztest des Host-JIT, bis Windows-Programme unter Linux
  laufen.
- **Getestet:**
  - Cross-Build AArch64: 57 direkte und 20 Python-Tests bestanden;
  - Maps aus allen drei JIT-Tests unter qemu Cortex-A72;
  - Profilablauf mit perf 6.8 am x86-64-Build.

**Erster Befund** (x86-64-Interpreter, nicht Pi): QRX OS One 64 im Leerlauf nach dem Start

| Funktion | Anteil der Zeit |
| --- | --- |
| `qec64_board_mmio` | 39 % |
| `clock_gettime` | 14 % |

Die Schleife bei PC `0x1118f0` war die Idle-Task von AROS 64. Sie schreibt das Board-Register IDLE
(`$318`) in einer Schleife, und das Board ließ den Kern dabei weiterlaufen, statt ihn schlafen zu legen.
Das ist inzwischen behoben, siehe den nächsten Abschnitt.

### QRX OS One 64: schlafender Leerlauf (2026-11-21)

**Jetzt Standard:** Ein Kern im Leerlauf schläft beim IDLE-Schreiben, bis ein Interrupt kommt
(Signal eines anderen Kerns, eigener Timer, Gerät), höchstens 1 ms. `QRX_EC64_IDLE_SLEEP=0`
schaltet zurück auf die Dauerschleife.

**Warum es vorher aus war:** Das Schlafen wurde am 17.11. abgeschaltet, nachdem Hänger und ein
Fehler in `core_Switch` aufgetreten waren. Getestet wurde damals aber, während neue Tasks auf alle
Kerne verteilt wurden. Am selben Abend stellte sich die Verteilung als Ursache heraus: `Forbid()`
hält in AROS nur den eigenen Kern an. Die Verteilung ist seitdem aus, das Schlafen blieb aber aus.

**Dazu geändert:** Ein schlafender Kern zählt beim globalen `Forbid()` als angehalten. Der
besitzende Kern wartete sonst bis zu 1 ms auf ihn.

**Gemessen** (x86-64-Interpreter, 2 Kerne):

| Aufgabe | Dauerschleife | Schlafen |
| --- | --- | --- |
| Start, 15 Runden `dir`/`avail`, `Shutdown` (je 3 Läufe) | 5,6 s Laufzeit, 10,2–10,4 s Host-CPU | 5,6–5,8 s Laufzeit, 5,5–5,7 s Host-CPU |
| Start, dann Leerlauf, zusammen 30 s | 59 s Host-CPU (zwei volle Kerne) | 4,2 s Host-CPU, fast nur der Start |

Mit dem AArch64-JIT unter qemu Cortex-A72 kamen 2 und 4 Kerne durch alle Runden. Mit
Verteilung (`QRX_EC64_SMP_SPREAD=1`) kam der Lauf jetzt ebenfalls durch, vorher hing er nach
Runde 2. Die Verteilung bleibt trotzdem aus, wegen `Forbid()`.

**Was das für den Pi heißt:**
- Ein ruhendes QRX OS One 64 belegt keine Pi-Kerne mehr. Das bedeutet weniger Hitze und weniger
  Takt-Drosselung, und Fenster und Ton bekommen mehr Rechenzeit.
- `bench-pi.sh` misst deshalb jetzt eine feste Aufgabe (Start, 15 Runden, `Shutdown`): die Zeit
  bis zum Ende und die Host-CPU. Befehle pro Sekunde zählen nur noch echte Arbeit.

**Weiter offen:** Ohne Verteilung läuft alle Arbeit auf Kern 0; Kern 1 führte in der Aufgabe nur
0,3 Mio. Befehle aus. Mehr Kerne bringen erst etwas mit einem `Forbid()` über alle Kerne, das
auch AROS' Bibliotheken trägt.

### QRX OS One 64: Speicherzugriffe des JIT bei mehreren Kernen (2026-11-21)

**Vorher:** Mit mehr als einem Kern wurde jeder Speicherzugriff des 64-Bit-JIT zu `LDAR`/`STLR`.
Das hält die Reihenfolge, die andere Kerne sehen, kostet auf dem Cortex-A72 aber viel: Jedes `STLR`
wartet auf die Schreibzugriffe davor, ein `LDAR` nach einem `STLR` auf dieses. Das galt auch dann,
wenn die anderen Kerne nur schliefen.

**Jetzt:** Geordnet wird nur noch, solange ein anderer Kern den Speicher wirklich benutzt.
- Ein Kern ist **ruhig**, solange er noch nicht gestartet ist, in `STOP` schläft oder in seiner
  Idle-Task steckt. Die Idle-Schleife schreibt nur das Board-Register IDLE und fasst keinen
  gemeinsamen Speicher an.
- Jeder Kern hat **zwei Code-Caches**, einfach (`LDR`/`STR`) und geordnet. Vor jedem Block aus dem
  Dispatcher wählt er: einfach, wenn alle anderen Kerne ruhig sind, sonst geordnet. Zum Umschalten
  wird nichts neu übersetzt.
- Ein ruhiger Kern, der einen Interrupt annehmen will, meldet sich zuerst als aktiv (`core_wake`,
  aus `qec64_run`). Dann wartet er, bis jeder andere aktive Kern auf geordneten Code umgeschaltet
  hat. Erst danach fasst er Speicher an.
- **Übergabe:** Der aufwachende Kern setzt erst sein Bit in der Maske der aktiven Kerne und liest
  dann die Meldungen der anderen. Ein Kern, der zu einfachem Code wechselt, meldet erst „nicht
  geordnet“ und liest dann die Maske noch einmal. Beides geschieht sequentiell konsistent, also
  sieht mindestens einer den Eintrag des anderen. Beim Wechsel zu geordnetem Code steht zuerst eine
  Barriere, dann die Meldung, so sieht der aufwachende Kern die Schreibzugriffe davor.
- **Wartezeit begrenzt:** Mit mehreren Kernen kehren verkettete Blöcke spätestens nach 4096
  Befehlen zum Dispatcher zurück. Ein Kern im Tor des globalen `Forbid()` (nur bei Verteilung)
  zählt als bestätigt: Er führt dort keinen Gastcode aus und wählt seinen Code erst danach.
- `QRX_EC64_JIT_ORDERED=1` erzwingt wie bisher immer geordneten Code. Mit `QRX_EC64_JIT_STATS=1`
  gibt es Zähler je Cache, die Umschaltungen und die Wartezeit der aufwachenden Kerne.

**Gemessen** unter qemu Cortex-A72 (Start, 8 Runden `dir`/`avail`, `Shutdown`; alle Läufe bis zum
Ende):

| Kerne | Blockeinsprünge von Kern 0 mit einfachem Code | aufwachende Kerne warteten |
| --- | --- | --- |
| 2 | 98 % (3,06 Mio. von 3,13 Mio.) | 2581-mal, im Mittel 0,24 ms |
| 4 | 93 % | 9840-mal, im Mittel 0,22 ms |
| 2, mit Verteilung | beide Kerne arbeiten, meist geordnet | 1381- bzw. 1610-mal, im Mittel 0,16–0,17 ms |

Vorher war bei mehreren Kernen alles geordnet. Mit Verteilung kamen 2 von 2 Läufen durch, mit
immer geordnetem Code ebenfalls 2 von 2. Ohne die Ausnahme fürs `Forbid()`-Tor kam nur 1 von 3
durch.

**Tests:** AArch64 57 direkte Tests, darunter alle EC64- und JIT-Tests. Die 20 Python-Tests
bestanden in 3 von 4 Durchgängen; sie prüfen nur das 32-Bit-System, das diese Änderung nicht
berührt.

**Grenzen:**
- Unter qemu-user auf einem x86-64-Host ordnet der Host die Zugriffe ohnehin streng. Die Läufe
  oben belegen die Abläufe und das Umschalten, aber nicht die Speicherordnung selbst. Die beruht
  auf der Übergabe oben.
- Wie viel schneller es auf dem Pi wird, ist nicht gemessen (`bench-pi.sh`, `QRX_EC64_JIT_ORDERED=1`
  zum Vergleich).
- Der Interpreter nutzt für seine eigenen Zugriffe wie bisher einfache C-Zugriffe.
- Die Wartezeit eines aufwachenden Kerns kommt zu seiner Interrupt-Latenz hinzu.
- Der zweite Cache kostet weitere Übersetzungen und bis zu 32 MB Code-Speicher je Kern.

### x86-Gast-JIT (Windows-Programme): Lücken geschlossen (2026-11-21)

Der QRX86-Host-JIT (`full68k/qrx86_hostjit.c`) übersetzt x86 nach AArch64.

**Unbekannte Befehle beenden den Block nicht mehr.** Ein neuer Längen-Decoder (`xj_length`) kennt
jeden Befehl der 1- und 2-Byte-Opcodetabelle sowie von `0F 38` und `0F 3A`.
- Befehle ohne native Übersetzung, die nicht springen, laufen einzeln im Interpreter, und der Block
  geht danach weiter. Vorher endete er dort.
- Das betrifft unter anderem alle SSE- und MMX-Befehle, `BSWAP`, `BT*`, `BSF`/`BSR`,
  `SHLD`/`SHRD`, `XADD`, `CMPXCHG`, `CLC`/`STC`/`CMC`/`CLD`/`STD` und `PUSHFD`.
- Eine falsch berechnete Länge kostet nur Zeit: Der Hilfsaufruf beendet den Block, sobald `eip`
  nicht dort steht, wo der Decoder es erwartet hat.

**Neu nativ übersetzt:**
- **`ADC`/`SBB` (32 Bit):** Der Übertrag kommt aus den AArch64-Flags oder dem verzögerten
  Flag-Zustand und geht über `ADCS`/`SBCS`. Die verzögerten Flags werden wie im Interpreter
  abgelegt (`LF_ADC`/`LF_SBB` mit `lf_cf`).
- **`MUL`, `IMUL`, `DIV`, `IDIV` mit einem Operanden (32 Bit, `EDX:EAX`):**
  - Bei Division durch null oder zu großem Quotienten geht der Befehl an den Interpreter, der die
    Ausnahme auslöst.
  - Nativ nur, wenn danach niemand die Flags liest.
  - Weil eine Division eine Ausnahme auslösen kann, gelten die Flags davor als gelesen.
- **x87:**
  - `FXCH ST(i)` (mit den Schattenwerten `st_int`/`st_was`/`st_exact`), `FLD ST(i)`,
    `FST`/`FSTP ST(i)`, `FCHS`, `FABS`, `FLD1`, `FLDZ`.
  - `FSQRT`: Negative Werte und NaN gehen an den Interpreter.
  - `FILD m32`.
  - `FIST`/`FISTP m32`: nativ nur bei Rundung „zum Nächsten“ und Werten, die in 32 Bit passen;
    sonst Interpreter.
  - Alle ändern die AArch64-Flags nicht, in denen x86-Flags stehen können.
- Nebenbei: Natives `FLD m` setzt `st_exact` jetzt wie der Interpreter zurück.

**Geprüft:** Der Differenztest (`tests/qrx86_jit_tests.c`) erzeugt jetzt auch Divisionen (mit
und ohne Ausnahme), die genannten Interpreter-Befehle zwischen Flag-Setzern und -Lesern sowie
x87-Folgen mit allen neuen Formen.
- 200 000 Fälle unter qemu Cortex-A72: alle gleich wie der Interpreter, ebenso die übrigen
  AArch64-Tests.
- Zwei Fehler fand der Test unterwegs, beide behoben: die Flags vor einer Division, die eine
  Ausnahme auslöst, und ein `cmp` in `FIST`, das x86-Flags überschrieb.

**Wirkung** (derselbe Zufallsgenerator, 20 000 Fälle):

| | vorher | jetzt |
| --- | --- | --- |
| Blöcke | 68 623 | 47 467 (−31 %) |
| einzeln interpretierte Befehle | 149 662 | 86 843 (−42 %) |

Das ist zufälliger Testcode, keine echte Spiele-Last.

**Weiter offen:**
- SSE/MMX nativ (läuft jetzt im Block, aber einzeln im Interpreter).
- ~~`REP MOVS`/`STOS` als schnelle Kopie~~ (erledigt, siehe unten).
- 8- und 16-Bit-Formen von `ADC`/`SBB`, `MUL`, `DIV`.
- `FCOM`/`FNSTSW` und `FUCOMIP`.
- Messungen mit echten Spielen auf dem Pi. `dxtest.exe` läuft inzwischen, siehe den folgenden
  Abschnitt.

### `REP MOVS`/`STOS` im x86-JIT (2026-11-21)

**Vorher:** Der Interpreter führt `REP`-Stringbefehle in Stücken zu 4096 Elementen aus, jedes
Element einzeln mit eigener Seitenübersetzung. Spiele kopieren und löschen damit ganze Bildpuffer.

**Jetzt:** Für `REP MOVSB/W/D` und `REP STOSB/W/D` erledigt der Hilfsaufruf des JIT ein solches
Stück selbst (`xj_rep_fast`).
- Er arbeitet seitenweise mit `memmove`/`memset` über die Seitentabellen des JIT.
- Wort- und Doppelwort-Füllen geht per `memset`, wenn alle Bytes gleich sind, sonst durch
  verdoppelndes Kopieren.
- Überlappende Vorwärtskopien laufen wie auf x86 Element für Element.
- Der Interpreter übernimmt weiterhin bei: Rückwärtsrichtung, Segmentpräfix, einer Seite ohne
  Tabelleneintrag (nicht eingeblendet, schreibgeschützt, enthält Code) und einem Element über
  eine Seitengrenze. Fehler und Codeschreibzugriffe bleiben damit seine Sache.

**Gemessen** (`qrx86_jit_tests bench`, 4 MiB über den JIT, unter qemu Cortex-A72):

| Befehl | vorher | jetzt |
| --- | --- | --- |
| `REP STOSD` | 136 MB/s | 1891 MB/s |
| `REP MOVSD` | 214 MB/s | 2203 MB/s |
| `REP MOVSB` | 50 MB/s | 2158 MB/s |

Auf dem Pi: `.build/armithlon-pi/qrx86_jit_tests bench`. Die JIT-Statistik zählt die schnellen
Stücke (`rep_fast`).

**Geprüft:** Der Differenztest erzeugt `REP MOVS`/`STOS` aller Größen mit Überlappung, Anzahl 0,
`DF=1` und Seitengrenze. 200 000 Fälle stimmen mit dem Interpreter überein.

### Benchmark-Programme: CrystalMark Retro, Final Reality, 3DMark99 (2026-11-22)

Getestet im 32-Bit-System auf der Pi-Engine (qemu Cortex-A72, also langsamer und ungenauer als
ein echter Pi 4; die Zahlen taugen nur zum Vergleich untereinander).

**CrystalMark Retro 2.1, CPU-Teil (`CMRCPU32.exe`, Tests 1 bis 6, je 10 s):** läuft. Dafür nötig
waren Funktionen der Visual-C++-2019-Laufzeit (SList, `EncodePointer`, `GetModuleHandleExW`,
`CommandLineToArgvW` …), `ProcessParameters` im PEB, und `TlsGetValue`/`GetLastError` direkt
auf dem Host. Danach im x86-JIT:
- `NEG` mit lebenden Flags nativ (`SUBS` von null; vorher 4,5 Mio. Befehle im Interpreter).
- `SAHF` mit lebenden Flags nativ: schreibt EFLAGS wie der Interpreter (AH & 0xD5, OF bleibt),
  die bedingten Sprünge danach lesen NZCV direkt (vorher 4,8 Mio. im Interpreter).
- `FSIN`, `FCOS`, `FPATAN`, `FXAM`, die Konstanten usw.: der Code des Interpreters
  (`fpu_d9_misc`) direkt über einen schlanken Aufruf, ohne Register-Abgleich und Dekodieren.
- Aufrufe von API-Funktionen, die der Host selbst bedient (`TlsGetValue` …), laufen in einem
  übersetzten Block weiter, statt jedes Mal über den Dispatcher (15,2 Mio. → 0,47 Mio. Eintritte).

| Test | vorher | nach NEG/SAHF/x87 | mit API-Blöcken |
| --- | --- | --- | --- |
| 1 | 383 | 388 | 448 |
| 2 | 592 | 569 | 581 |
| 3 | 280 | 319 | 302 |
| 4 | 87 | 96 | 96 |
| 5 | 104 | 111 | 110 |
| 6 | 332 | 376 | 375 |

Unter qemu schwanken die Werte um etwa 5 %. Die API-Blöcke helfen nur Test 1 deutlich: Teuer ist
der Aufruf selbst (Register sichern, Host-Funktion), nicht der Weg über den Dispatcher.

Unterwegs gefunden: `FXTRACT` des Interpreters las bei Unendlich, Null und NaN einen
uninitialisierten Exponenten; jetzt wie die x87 (+∞ / −∞, NaN bleibt NaN). Der JIT-Differenztest
prüft jetzt auch `NEG` und die D9-Befehle mit einem Leser direkt danach; ein Fehlerfall zeigt den
x87-Zustand. Gegenprobe: ein absichtlich falscher Code wird jeweils erkannt.

**Final Reality 1.01 (`fr101.exe`): das Original-Setup installiert.** `SETUP.EXE` ist der
16-Bit-Starter von InstallShield 3; die Laufzeit packt dessen 32-Bit-Engine aus `_INST32I.EX_`
aus und startet sie. Getestet auf der Pi-Engine (Kopfloser Modus mit Testskript, der x86-Code läuft
echt auf dem Ziel, das Bild geht in den Speicher) und auf dem Host: alle Seiten (Willkommen,
Zielordner `C:\Program Files\Final Reality`, Programmordner, Kopieren, Registrieren, Verknüpfungen)
bis „Setup Complete“, ohne Fehlermeldung. Die 28 installierten Programmdateien sind Byte für Byte
gleich denen, die `tools/armithlon/is3-extract.py` auspackt; dazu die drei Deinstallationsdateien
von InstallShield, `C:\WINDOWS\uninst.exe` und die Registry-Einträge (App Paths, Uninstall).

Dafür behoben bzw. neu:
- `CreateDIBitmap` war ein Platzhalter (fester Griff, kein Bild): jetzt ein echtes Bitmap; das
  Setup-Bild erscheint. `CreateDCA` gibt einen Speicher-DC.
- Registry: `ProgramFilesDir`, `CommonFilesDir`, `RegisteredOwner`, `RegisteredOrganization` wie
  unter Windows vorbelegt (vorher Zielordner `\Final Reality` ohne Laufwerk).
- `ole32!CoLoadLibrary`/`CoFreeLibrary` (Selbstregistrierung von MFC42.DLL).
- MSVCRT für MFC42: `_EH_prolog`, die `_mbs*`-Funktionen, Zeitfunktionen (UTC, gegen libc geprüft)
  und gut 30 weitere. Die C++-Ausnahmebehandlung (`__CxxFrameHandler`, `_CxxThrowException`) fehlt
  noch; sie meldet sich, falls ein Programm sie wirklich braucht.
- INI-Dateien: Auf AROS hing das Setup in `WritePrivateProfileString` mit leerem Dateinamen (`""` ist
  auf AROS das aktuelle Verzeichnis, das Öffnen zum Schreiben blockiert); jetzt ein Fehler wie
  unter Windows. INI-Pfade mit Laufwerk gehen jetzt dorthin, wo auch `CreateFile` sie hinlegt (vorher
  relativ zum aktuellen Verzeichnis).
- Testskripte (`qrx-win32 -s`): `waitfor TITEL` wartet auf ein Fenster mit diesem Titel (die
  Installation braucht auf dem Host so 30 s statt 7,5 min mit festen Wartezeiten), `trace 1`
  schaltet das API-Trace ab dieser Stelle ein. Ein Skript-`click` zählt relativ zum aktiven
  Fenster; auf dem Bildschirm bringt jedes Mausereignis sein Fenster selbst mit.

**Danach behoben (2026-11-24):**
- Der Haken „Final Reality jetzt starten“ fehlt zu Recht: Die InstallShield-Engine blendet ihn selbst
  aus (`ShowWindow(…, SW_HIDE)` gleich nach dem Anlegen); unter Windows sieht es genauso aus.
- Abgeschnittene Zeilen: Die Dialogbreite kommt jetzt wie unter Windows aus der Dialogschrift
  (mittlere Breite von A–Z/a–z; unsere ist 6,35 statt 6 Pixel), und Fenstertexte fassen 4096 statt
  256 Zeichen (ein Satz brach genau bei 256 ab).
- Mehrzeilige EDIT-Felder wurden einzeilig gezeichnet: jetzt mit Umbruch, Tabstopps, Rollbalken,
  Mausrad, Tasten und den EM_-Scrollnachrichten. Die Zusammenfassung vor dem Kopieren und der
  Lizenztext von Final Reality erscheinen.
- Der Lizenztext fehlte, weil der Programmordner `C:\` war: FR.exe bildet Pfade als Ordner + `\` +
  Name und suchte `C:\\ENGLISH.TXT`, was sein Archivleser (`FR.RAS`) nicht findet. Ein Programm,
  das die Registry unter App Paths führt und dessen Ordner zu diesem Pfad passt, sieht jetzt den
  installierten Pfad (`C:\Program Files\Final Reality\FR.exe`, aktuelles Verzeichnis dort,
  Laufwerk C: = der Ordner, in dem das Setup lief). Geprüft durch Nachbau des Archivformats
  (verschlüsselter Kopf und Inhaltsverzeichnis, CRC-32): `english.txt` steht im Archiv.
- STATIC-Felder mit `SS_BITMAP`/`SS_ICON` zeichneten nichts: jetzt das Bild aus der Vorlage bzw.
  aus `STM_SETIMAGE`. Die Logos im Hauptfenster erscheinen.
- Auswahllisten zeigten nur das erste Zeichen: MFC reicht `CB_ADDSTRING` über `CallWindowProcA`
  weiter, der Text wurde dabei ein zweites Mal von ANSI nach UTF-16 umgesetzt.

Stand auf der Pi-Engine: Setup → Lizenz (Text lesbar) → „Accept“ → Hauptfenster „Final Reality
Benchmark (1.01)“ mit Logos und Auswahllisten. **Noch offen:** Nach „Run benchmark“ schaltet das
Programm auf DirectDraw 640×480 um, das Bild bleibt im Testskript-Modus (Bild im Speicher) schwarz
(0 Bilder/s); ob Direct3D dort überhaupt gezeichnet wird, ist noch nicht untersucht. Mit Maus auf
dem echten Bildschirm ist das Ganze noch nicht getestet. Die ReactOS-Dialogtests (calc, winmine)
liefen hier nicht, weil die ReactOS-Dateien in dieser Umgebung fehlen.

Vorher, ohne Setup: `tools/armithlon/is3-extract.py ARCHIV ZIEL` packt das Archiv mit eigenem
PKWARE-DCL-Decoder aus (`Group3` gehört nach `e2driver/`). Mit `CoCreateInstance` für
`CLSID_DirectDraw`/`CLSID_DirectSound` und `DirectDrawEnumerateW` läuft `FR.exe` mit seiner eigenen
`MSVCRT.DLL` bis zu seinem Lizenzdialog; der Lizenztext bleibt leer, weiter ist es nicht getestet.

**3DMark99 Max:** noch nicht lauffähig (braucht Direct3D 6 und MFC; etwa 126 fehlende Importe).

### Eigener JIT je Windows-Programm (2026-11-22)

**Vorher:** Die Tür hatte einen Spiegel der x86-Seitentabellen und einen JIT. Beim Wechsel zu einem
anderen Windows-Prozess glich sie den Spiegel an dessen Speicher an. Jede Codeseite, die nun auf
anderen Speicher zeigte, wurde verworfen und gezählt. Nach 16 Wechseln galt sie als flüchtig und
lief nur noch im Interpreter. Zwei Programme liegen fast immer beide bei `0x400000`.

**Jetzt:** Jeder der 8 Prozess-Plätze der Tür hat seinen eigenen Spiegel samt Änderungszähler und
seinen eigenen JIT (Code-Bereich, Blöcke, Tabellen, Zähler; `xj_ctx` in `qrx86_hostjit.c`).
- Ein Wechsel schaltet nur um: 8 KB Seitenverzeichnis kopieren, einen Zeiger setzen.
- Schreibzugriffe der 68k-Seite auf RAM mit x86-Code erreichen jeden Platz, der dort Code hat;
  das Neu-Absichern nach einem Umbau der 68k-Schreibkarte deckt alle Plätze ab.
- Bekommt ein Platz ein neues Programm, werden sein JIT und sein Spiegel geleert.
- Ein frischer Platz legt seinen JIT beim ersten x86-Lauf an (Speicher wird erst bei Benutzung
  belegt).
- Die JIT-Statistik zeigt jeden Platz einzeln.

**Gemessen** (`qrxclock.exe` und `dxtest.exe` gleichzeitig im 32-Bit-System, qemu Cortex-A72):

| | vorher | jetzt |
| --- | --- | --- |
| verworfene Codeseiten | 128 | 0 |
| flüchtige Seiten | 8 | 0 |
| x86-Befehle im Interpreter | 39,7 Mio. von 115 Mio. | 92 715 von 116 Mio. |

Der Vorher-Wert stammt aus der Zeit vor den x87-Verbesserungen; fast der ganze Unterschied kommt
von den flüchtigen Seiten. `dxtest` meldet RESULT PASS.

**Geprüft:**
- Alle AArch64-Tests, darunter der JIT-Differenztest mit 200 000 Fällen; Python-Tests 20 von 20.
- Der x86-64-Build mit der geänderten Tür und seine Tests.

### x86-JIT: Gleitkomma → Ganzzahl wie in MSVC-Programmen (2026-11-21)

**Messwerkzeug:** `QRX86_JIT_STATS=1` zählt, welche x86-Befehle an den Interpreter gehen, und
listet Codeseiten, die der JIT als flüchtig aufgegeben hat.

**Befund mit echten Programmen** (32-Bit-System unter qemu Cortex-A72):
- `dxtest.exe`: nur 3013 Befehle im Interpreter.
- `qrxclock.exe`: 16 % seines x86-Codes liefen im Interpreter, fast alles `D9`/`DB`. Das ist
  MSVCs Muster für Gleitkomma → Ganzzahl (`_ftol`): Rundung mit `FNSTCW`/`FLDCW` auf
  „abschneiden“ stellen, `FISTP`, Rundung zurück.
- Laufen zwei Windows-Programme gleichzeitig, liegen beide bei `0x400000`. Jeder Wechsel
  überschrieb den Code des anderen, und der JIT gab die Seiten auf: rund ein Drittel lief dann
  im Interpreter. Behoben, siehe „Eigener JIT je Windows-Programm“.

**Jetzt nativ:**
- `FIST`/`FISTP m32` mit allen vier Rundungsarten des Steuerworts (`FCVTNS`/`FCVTMS`/
  `FCVTPS`/`FCVTZS`, Auswahl mit `tbnz`, ohne NZCV anzufassen);
- `FLDCW` und `FNSTCW`;
- `FWAIT`.

**Wirkung bei `qrxclock.exe`:** im Interpreter 269 302 → 54 024 Befehle (16 % → 3,7 %).

**Geprüft:** Der Differenztest erzeugt das `_ftol`-Muster mit allen Rundungsarten,
0,5-Grenzfällen und Überlauf; 200 000 Fälle stimmen mit dem Interpreter überein.

### 64-Bit-JIT: kürzere Prüfungen je Speicherzugriff (2026-11-21)

Vor jedem Zugriff prüfte der 68100EC64-JIT Bereich (3 Befehle) und Ausrichtung (2 Befehle),
bei Schreibzugriffen zusätzlich die Code-Tabelle (3 Befehle).

- **Bereich:** `RSIZE` hält ab dem Blockeintritt `ram_size − 8`, ein `cmp` + `b.hi` genügt
  (2 Befehle). Die letzten 8 Byte des RAMs gehen an den Interpreter.
- **Ausrichtung:** Ein unausgerichteter Lesezugriff ist auch im Interpreter ein gewöhnlicher
  Big-Endian-Zugriff, und `LDR` erledigt ihn auf dem Pi. Die Prüfung bleibt deshalb nur bei
  Schreibzugriffen (die Code-Tabelle wird beim ersten Byte geprüft) und im geordneten Modus
  (`LDAR`/`STLR` brauchen Ausrichtung).
- **Wirkung:** Ein Lesezugriff im einfachen Modus braucht 5 statt 8 Befehle, ein
  Schreibzugriff einen weniger.

**Geprüft:**
- Alle EC64-Tests, darunter JIT gegen Interpreter.
- Die feste Aufgabe (Start, Shell-Runden, `Shutdown`) mit 1 und 2 Kernen unter qemu Cortex-A72.
- Das System im Prüfmodus `QRX_EC64_JIT_VERIFY=1`: Jeder Block läuft in JIT und Interpreter;
  175 Mio. Befehle bis `Shutdown` ohne Abweichung.

### x87-Vergleiche im x86-JIT (2026-11-21)

Gleitkomma-Vergleiche laufen jetzt nativ statt einzeln im Interpreter (`K_FCMP`):

- **Compilerstil ab Pentium Pro:** `FCOMI`/`FCOMIP`/`FUCOMI`/`FUCOMIP` laufen über `FCMP`. Die
  Flags bleiben für folgende `Jcc`/`SETcc`/`CMOV` stehen, mit eigener Zuordnung: `B`, `AE`, `E`,
  `NE`, `BE` und `A` sind nativ, andere Bedingungen gehen über die verzögerten Flags, die dann wie
  im Interpreter abgelegt werden.
- **Älterer Stil:** `FCOM`/`FCOMP` mit Speicher- oder Registeroperand, `FCOMPP`, `FUCOM`/`FUCOMP`
  und `FUCOMPP` setzen C3/C0 im Statuswort über SIMD-Vergleiche. Die AArch64-Flags, in denen
  x86-Flags stehen können, bleiben dabei unberührt.
- **`FNSTSW AX`** ist nativ.
- **NaN** geht an den Interpreter, bevor sich etwas ändert.
- Nebenbei: `QRX86_JITOFF` ist jetzt 64 Bit breit, weil die Befehlsarten über 31 hinausgehen.

**Geprüft:** Der Differenztest erzeugt alle Vergleichsformen, gleiche Werte und NaN, danach
`FNSTSW AX` + `TEST AH` und `Jcc`/`SETcc`/`CMOV`. 200 000 Fälle stimmen mit dem Interpreter überein.

**Wirkung** bei diesem Generator (20 000 Fälle): einzeln interpretierte Befehle 198 193 → 168 307.

### 32-Bit-JIT: Flags am Blockende nach den Nachfolgern (2026-11-21)

**Ausgangslage:** Der 68k-JIT hält den Übertrag umgekehrt in den AArch64-Flags. Nach `ADD` muss er
ihn umdrehen, sobald ihn jemand liest. Der Pi 4 hat dafür kein `CFINV`, also braucht er drei
Befehle (`mrs`/`eor`/`msr` auf NZCV). Bisher galten am Blockende alle Flags als gelesen, deshalb
wurde der Übertrag nach einem `ADD` am Blockende fast immer umgedreht, ebenso andere Flags.

**Jetzt:** Bei festen Nachfolgern (Durchfallen, Ausgänge zu festen Adressen) übersetzt der JIT bis
zu acht Befehle jedes Nachfolgers trocken (`live_in`). Als lebendig gilt nur, was dort gelesen
wird, bevor es gesetzt wird. Bei indirekten Sprüngen, Rücksprüngen oder Befehlen, die Musashi
ausführt, gilt der Rest weiter als lebendig. `QRX_JIT_PEEK=0` schaltet das ab; die JIT-Statistik
zeigt `peeked` und `cfinv_emulated`.

**Gemessen** (32-Bit-System aus dem Image, Start, Desktop und `dxtest`, 400 s unter qemu
Cortex-A72; das Modell hat wie der Pi 4 kein `CFINV`):

| | ohne | mit |
| --- | --- | --- |
| `CFINV`-Ersatzfolgen im erzeugten Code | 15 626 | 8 298 (−47 %) |
| Codegröße | 5552 KB | 5453 KB |

Das sind Stellen im Code, keine gezählten Ausführungen. Wie viel Zeit das auf dem Pi spart, zeigt
erst `bench-pi.sh --perf 32`.

**Geprüft:**
- Der 68k-JIT-Differenztest gegen Musashi und die Zwei-Kern-Tests bestehen, auch mit
  `QRX_JIT_ARMV80=1` und mit `QRX_JIT_PEEK=0`.
- Beide Läufe oben starten bis zum Desktop, `dxtest` meldet RESULT PASS.
- Alle direkten AArch64-Tests bestehen.
- Der zeitempfindliche Python-Test `QRX68_2_live_IDCMP…concurrent` schlug im Gesamtlauf einmal
  fehl. Einzeln bestand er 5 von 5 Mal mit und 5 von 5 Mal ohne diese Änderung.

### Windows-Programme: der Hänger nach dem Fensteröffnen (behoben 2026-11-21)

**Bild:** `C:qrx-win32 SYS:dxtest.exe` öffnete sein 640×480-Fenster und zeichnete dann nichts. Die
Tür meldete am Ende nur 769 ausgeführte x86-Befehle. Es war also kein Zeichenfehler: Das Programm
blieb stehen.

**Ursache:** Mit `qrx-win32 -T` (API-Trace) zeigte sich der Hänger. `CreateWindowExA` kehrte
zurück, das folgende `EnterCriticalSection` nicht.
- MinGWs C-Laufzeit sperrt eine Datei, die nicht in ihrem eigenen `_iob`-Feld liegt, über die
  `CRITICAL_SECTION`, die direkt hinter der 32-Byte-`FILE`-Struktur steht (`_FILEX`).
- Unser `fopen` legte nur die 32 Byte an. Die Sperre lag damit im Speicher der nächsten Zuteilung,
  im AROS-Gast in Daten des eben erzeugten Fensters.
- Ihr Besitzerfeld war nicht null, also wartete schon das erste `fprintf` für immer.
- Im reinen Host-Test war der Speicher dort zufällig null, deshalb fiel es nicht auf.

**Korrektur:** `x86-runtime-22.5.12/win32/files.c`: `fopen` legt `FILE` und Sperre an
(32 + 24 Byte) und nullt beides.

**Geprüft:**

| Lauf | Ergebnis |
| --- | --- |
| 32-Bit-System, x86-64-Engine | `dxtest.exe` RESULT PASS, 0 Fehler; das Bild zeigt den Verlauf über die Palette, die Sprites mit Farbschlüssel und den GDI-Text |
| 32-Bit-System, AArch64-Engine mit 68100- und x86-JIT unter qemu Cortex-A72 | RESULT PASS; der x86-JIT gab nur 3017 Befehle einzeln an den Interpreter |
| Host-Tests der x86-Laufzeit (`tests/run-host-tests.sh`) | 10 bestanden, 3 übersprungen (BusyBox- und ReactOS-Dateien fehlen hier) |

**Nicht geprüft:**
- echte Spiele;
- Direct3D, Glide, OpenGL und Vulkan aus einem Windows-Programm auf Linux;
- auf echter Pi-Hardware;
- ein vollständiger Paket- und Image-Bau mit dem neuen Schritt.

## QRX OS One 64 ohne Mac neu gebaut (2026-11-21)

Das Mac-Paket ist verloren; QRX OS One 64 ist jetzt aus dem Repository allein auf Linux gebaut:

1. `tools/armithlon/ec64-llvm/build.sh` – LLVM 22.1.2 (SHA256 geprüft) mit dem m68k64-Backend.
2. `tools/armithlon/aros-qrx/build-linux.sh` – AROS 5b5fd4c mit dem qrx-m68k64-Patch: Kernel,
   32 Kickstart-Module (mit Grafik, Intuition, Tastatur, Maus, `ec64gfx.hidd`), 107 Befehle,
   Bibliotheken. Ergänzt gegenüber der README: `linklibs-hiddstubs` und
   `linklibs-coolimagesstatic` vorher bauen, fehlende Include-Ordner anlegen, Schritte mit einem
   Job wiederholen. Fremdarchive kommen aus dem geprüften Bestand des 32-Bit-Builds
   (`portssources`, SHA256-Liste), weil Intel- und AROS-Spiegel hier 403 liefern.
3. Die 64-Bit-Programme mit dem m68k64-Clang: QRXDesktop, QRXInfo, QRXNetwork, QRXWireless,
   QRXSystem, QRXHostSocket, EC64Input, OpenWB, EC64GLDemo, `qrx-win32`.
4. `tools/armithlon/build-qrxos64.sh` – Systemdisk `QRXOS64.img` (jetzt mit Icons).

**Geprüft:**

| Lauf | Ergebnis |
| --- | --- |
| x86-64-Engine (Interpreter), 2 Kerne | bootet, Startup-Sequence, 64-Bit-Desktop mit Hintergrundbild, Taskleiste, KI-Knopf; ~25 Mio. Befehle/s |
| **AArch64-Engine mit 68100EC64-JIT, 2 Kerne, auf dem Cortex-A72-Modell (Pi 4)** unter qemu | bootet gleich bis zum Desktop. Die Geschwindigkeit unter qemu (5 Mio./s) sagt nichts über den Pi, weil qemu den erzeugten ARM-Code selbst nachbildet. |

**Nicht geprüft:** auf echter Pi-Hardware; Programme wie `qrx-win32` und `EC64GLDemo` im
64-Bit-System; die Mac-Werkzeuge (QRX68KRun, QRXAppRun, QRXMach) sind nicht mitgebaut.

## Hintergrundbilder, Icons, Mauszeiger

- `tools/armithlon/desktop/gen-assets.py` ist die Linux-Fassung des Mac-Generators
  (`gen-assets.swift`): Convergence, Horizon, Aurora in vier Größen und die 28 Icons der vier
  Designs. Schrift Inter statt Avenir Next (nur macOS). Das Paket erzeugt sie beim Bauen.
- Die fünf Zeiger der Desktop-Einstellungen (klassischer Pfeil, QRX neon, Amiga style,
  Fadenkreuz, groß weiß) zeichnet die Konsolen-Schicht wie der Mac, als Hardware-Cursor.

## Bauen

Auf x86-64-Ubuntu 24.04 mit `gcc-aarch64-linux-gnu`, `qemu-user`, arm64-Multiarch,
`xorriso`, `xdftool` (amitools), `dosfstools`, `mtools`, `e2fsprogs`, `fdisk` und der
Deadwood-m68k-Toolchain:

```sh
bash tools/armithlon/pi/kernel/build-kernel.sh LINUX-SRC FIRMWARE-DIR KERNEL-OUT
bash tools/armithlon/pi/image/fetch-debs.sh DEBS          # danach alle .deb nach STAGE entpacken
bash tools/armithlon/pi/bundle/build-bundle.sh BUNDLE
bash tools/armithlon/pi/build-pi.sh --cross               # Engine; fürs Image Release + -mcpu=cortex-a72
ENGINE64=qrx_ec64_run python3 tools/armithlon/pi/image/mkrootfs.py STAGE ENGINE BUNDLE ROOTFS
# Engine fürs Image: QRX_LINUX_FRONTEND=kms (Standard) und -DQRX_GL_LIB=.../libOpenGL.so.0 (arm64)
bash tools/armithlon/pi/image/mkimage.sh ROOTFS KERNEL-OUT STAGE/usr/lib/linux-firmware-raspi qrx-armithlon-pi4.img
```

Auf die Karte: z. B. mit dem Raspberry Pi Imager („eigenes Image“) oder `dd`.

Ohne neuen Kernel und ohne neues 32-Bit-System, aus dem letzten Image (so entstand `2026-12-08`):

```sh
python3 tools/armithlon/pi/image/respin.py --base dist/pi4/QRX-ARMithlon-Pi4-2026-11-21d.img.xz \
  --engine32 BUILD/qrx68100_full_run --engine64 BUILD/qrx_ec64_run \
  --qrx64 qrxos64 --extra64-c OLD64-C --apps APPS --debs DEBSTAGE \
  --version "QRX ARMithlon Pi 4 2026-12-08" --out QRX-ARMithlon-Pi4-2026-12-08.img
```

`qrxos64` ist `qrxos64-desktop-5b5fd4c-m68k64.tar.xz` aus `prebuilt-toolchains` entpackt; `APPS` die
App-Store-Archive (nur solche mit der Prüfsumme des Katalogs werden installiert); `DEBSTAGE` die
entpackten arm64-Pakete `dropbear-bin openssh-sftp-server rsync gdbserver` mit ihren Bibliotheken;
`OLD64-C` m68k64-Programme für `C:`, die dem neuen 64-Bit-System fehlen (hier aus `QRXOS64.img` von
`21d` mit `xdftool` gelesen).

## Bekannte Grenzen

- Nur **Pi 4 Model B** (Gerätebaum `bcm2711-rpi-4-b.dtb`). Pi 400, CM4 und Pi 5 brauchen eigene
  Gerätebäume bzw. für den Pi 5 einen anderen Kernel (`bcm2712`).
- Die Konsolen-Schicht ist ohne Hardware getestet (Testmodus mit Speicherpuffer und
  evdev-Ereignissen aus Dateien), die DRM-/KMS-Aufrufe selbst, die Overlay-Skalierung, der
  Hardware-Cursor und der Terminalwechsel liefen noch nie auf einem Pi. Fällt die Overlay-Ebene
  aus, bleibt die CPU-Skalierung; `QRX_NO_PLANE=1` erzwingt sie zum Vergleich.
- Getippter Text für die Konsole von QRX OS One 64 nimmt das US-Layout (die Tasten selbst gehen
  als Tastencodes an den Gast, der sein eigenes Layout anwendet).
- Das Passwort geht als Argument an `wpa_passphrase`; solange das läuft, steht es in dessen
  Prozessliste (nur lokal sichtbar, für Millisekunden).
- Das WLAN-Land ist `DE` (`/etc/qrx/wpa_supplicant.conf`); in der App noch nicht wählbar.
- QRX OS One 64 selbst (Kernel, Module, `QRXOS64.img`) baut dieses Repository nur mit dem
  m68k64-LLVM (`tools/armithlon/ec64-llvm`) und dem 64-Bit-AROS-Build; beides lief hier nicht
  (zu wenig Platz). Die Dateien kommen deshalb aus dem Mac-Paket, siehe unten.
- Ein eigenes, schlankes Mesa (nur V3D/VC4, ohne LLVM) würde das Image um gut 200 MB
  verkleinern; die Quellen liegen bereit (`upstream/pi-sources`).

## Quellen zum Entschlacken (`upstream/pi-sources`)

Mesa 25.2.8, libdrm 2.4.125, alsa-lib 1.2.11 und BusyBox 1.36.1 als Quellen, genau die Fassungen
im Image (Upstream-Tarball, Ubuntus Patches, `.dsc`). Geprüft: Ubuntus signiertes
`noble-updates`-Verzeichnis → `Sources.xz` → jede `.dsc` → jede Datei; `SHA256SUMS` hält alles
fest. Der Kernel ist zu groß fürs Repository: `tools/armithlon/pi/kernel/fetch-kernel.sh` holt
genau den Commit, aus dem das Image gebaut ist. SDL ist nicht dabei, das Image braucht es nicht
mehr.
