# Windows-Software im QRX-Startmenü

Installiert ein Windows-Installer (NSIS, Inno Setup, MSI …) ein Programm und legt dabei
einen Eintrag im Windows-Startmenü an, dann erscheint dieses Programm im QRX-Startmenü
im Reiter **All Apps** unter der Überschrift **Windows**. Von dort lässt es sich starten. Entfernt der Deinstaller
den Eintrag wieder, verschwindet das Programm auch aus dem QRX-Startmenü.

![QRX-Startmenü, Reiter Windows Software](screenshots/startmenu-windows-software.png)

## So funktioniert es

- Laufwerk **C:** der installierten Windows-Programme ist `SYS:Home/Windows`. Es liegt auf
  der Benutzerpartition und übersteht deshalb System-Updates.
- Windows-Programme legen Startmenü-Verknüpfungen (`.lnk`) in zwei Ordnern ab:
  - `C:\ProgramData\Microsoft\Windows\Start Menu\Programs` für alle Benutzer
    (NSIS `SetShellVarContext all`, MSI `ALLUSERS=1`),
  - `C:\users\qrx\AppData\Roaming\Microsoft\Windows\Start Menu\Programs` für den
    aktuellen Benutzer.

  qrx-win32 bildet `SHGetFolderPath`/`SHGetSpecialFolderLocation` (auch die `CSIDL_COMMON_*`-Ordner)
  und `IShellLinkA/W` mit `IPersistFile::Save/Load` dorthin ab. Die `.lnk`-Dateien
  sind echte MS-SHLLINK-Dateien in Little-Endian und damit auch unter Windows lesbar.
- Beim Öffnen durchsucht das QRX-Startmenü (`QRXDesktop`) beide Ordner bis zu drei Ebenen tief.
  Die Gruppe ist der Unterordner, `Startup` wird übersprungen. Die Einträge erscheinen
  im Reiter „All Apps (N)“ unter der Überschrift „Windows“, nach Name sortiert; die Gruppe steht
  rechts daneben. Im selben Reiter stehen die mit dem System ausgelieferten Programme, je
  Plattform unter einer eigenen Überschrift (`docs/compat/DISTFILES.md`).
  - Reiter umschalten: Klick auf den Reiter oder die Tab-Taste.
  - Blättern: Mausrad.
  - Starten: Enter startet den ersten Eintrag.
- Ein Klick führt `C:qrx-win32 --lnk "<Pfad der .lnk>"` aus, in einem eigenen Prozess mit
  1 MB Stack. Meldungen landen in `T:qrx-apps.log`. qrx-win32 liest aus der Verknüpfung
  Ziel, Argumente und Arbeitsordner und löst `C:\…` gegen `SYS:Home/Windows` auf.
  64-Bit-Programme (PE32+) startet es über `qrx-win64`.
- Deinstallieren: Den Deinstaller wie unter Windows starten, etwa
  `qrx-win32 "SYS:Home/Windows/Program Files/<Programm>/uninstall.exe"`.
  Ein NSIS-Deinstaller kopiert sich nach `C:\WINDOWS\TEMP` und löscht aus dieser Kopie
  das Original, die Verknüpfungen, den Programmordner und den Uninstall-Schlüssel
  (`QRXREG.TXT`, bleibt zwischen den Starts erhalten).

## Getestet

- `tests/test-installer-startmenu.sh` (x86-runtime-22.5.12, Host-Build), Ergebnis 18/18.
  Getestet werden drei echte NSIS-Installer: pro Benutzer, für alle Benutzer und als
  Unicode-Build. Geprüft wird jeweils:
  - Verknüpfung am Ort, den das QRX-Startmenü durchsucht,
  - `--lnk` startet das Programm mit seinen Argumenten,
  - Uninstall-Schlüssel bleibt erhalten,
  - der Deinstaller entfernt Verknüpfung, Ordner, `uninstall.exe` und Schlüssel.
  Nötig sind `makensis` (Paket nsis) und `i686-w64-mingw32-gcc`.
- In QRX OS One 64 (emuliert) wurden drei Installer ausgeführt: pro Benutzer, für alle
  Benutzer und ein 64-Bit-Programm.
  - Das Startmenü zeigt „All Apps (3)“ (vor 2026-12-16: „Windows Software (3)“).
  - Ein Klick startet das 32- und das 64-Bit-Programm mit ihren Argumenten.
  - Nach den Deinstallern sind Verknüpfungen und Programmordner wieder weg.

## Grenzen

- Ein Installer, der *außerhalb* von `SYS:Home/Windows` gestartet wird (etwa aus einem
  Download-Ordner), installiert trotzdem nach `SYS:Home/Windows`. Dafür muss sein Name wie
  ein Installer aussehen: `setup*.exe`, `install*.exe`, `*setup.exe` oder `*install*.exe`.
  Andere Programme behalten wie bisher ihren eigenen Ordner als C: (portable Spiele).
  Ein Installer mit einem anderen Namen bekommt das richtige C: über
  `SetEnv QRX_WIN_DRIVE_C SYS:Home/Windows` vor dem Start.
  Die Startup-Sequence legt `SYS:Home/Windows` an, wenn es fehlt.
- Inno Setup und MSI sind nicht eigens getestet, nur NSIS.
