# Third-party software in the distribution (`distfiles/`)

The compatibility sessions keep the apps, games, demos and libraries they test in the repository,
so that they are part of QRX OS One 64 (Mac/x86 bundle and Pi 4 image). Only software whose licence
allows redistribution is shipped.

## Layout

```
distfiles/manifest.tsv             one line per program or library
distfiles/<Runner>/<id>/           e.g. distfiles/QRXOS3/bloboats/
    <original archive>             unchanged, as downloaded (lha, zip, tar.*, exe ...)
    LICENSE / COPYING / *.readme   the licence or the readme that grants redistribution (required)
    files/                         only for Format=files: the unpacked program, when the host
                                   cannot unpack the archive (lzx, dms, 7z, msi, installer exe)
```

`<Runner>` is the runner column of `docs/compat/apps.tsv` without spaces or brackets: `QRXOS3`,
`QRXOS4`, `QRXMorphOS`, `QRXAROS86`, `qrx-win32`, `qrx-win64`, `qrx-x64`, `qrx-darwin`,
`Executor`. `<id>` is lower case, letters, digits and `-`, with the version where several are kept.

## manifest.tsv (tab separated, 15 columns)

| Column | Content |
|---|---|
| id | as the drawer name |
| App, Version | as in apps.tsv |
| Typ | App, Spiel, Demo, Library |
| Runner, Original-System | as in apps.tsv |
| Lizenz | GPL-2.0, LGPL, BSD, MIT, Freeware, Public Domain, Aminet-frei, Demo (frei weitergebbar), kommerziell ... |
| weitergabe | `ja` only if the licence or readme allows redistribution, otherwise `nein` |
| Datei | the archive's file name in the drawer (`-` for Format=files) |
| sha256 | of that file (`-` for Format=files) |
| Format | `lha`, `zip`, `tar`, `files` or `copy` (Datei copied unchanged, e.g. a single .exe) |
| Ziel | libraries: where the runner loads them (`Libs68k`, `LibsMOS`, `Libs`, `Classes68k`); programs: `Software/<Runner>/<id>` (not used: programs go to `APPS:<platform>/<App>`, see below) |
| Quelle-URL | the download address |
| Session | the session that added the entry |
| Start | the command that starts the program from the start menu, `%D` standing for its drawer, e.g. `QRXOS3 "%D/WLA-6502"`, `QRXOS4 "%D/Odyssey"`, `QRXMorphOS "%D/Bloboats"`, `qrx-win32 "%D/game.exe"`, `Executor "%D/Escape Velocity"`. Empty: the menu opens the drawer |

## Rules

- **Licence first.** `weitergabe=ja` needs a licence text or readme that allows redistribution;
  it goes into the drawer. Open source, public domain, freeware and Aminet archives whose readme
  allows free distribution qualify, as do demos whose licence allows passing them on.
- **Released by the user (2026-12-15):** "Alles was im aminet oder morphoszone oder os4depot ist
  darf rein. Windows shareware und Demos ebenso." Programs from Aminet, MorphOS-Storage/
  MorphOSZone and OS4Depot, and Windows shareware and demos, are `weitergabe=ja` whatever their
  readme says; the Lizenz column keeps the original terms and adds
  `Weitergabe vom Nutzer freigegeben`.
- **Spotify (Windows and Linux) is shipped** at the user's decision (2026-12-15, "Mit rein").
- **Commercial or unclear (other sources): `weitergabe=nein`.** Commercial programs, installers of vendors
  (Spotify, Steam games ...), abandonware, game demos without a redistribution clause, Mac
  programs for Executor without a free licence: the manifest line only, no file committed.
  These are never shipped.
- **Size.** No file over 95 MB (GitHub refuses 100 MB); that is the only size limit. In a
  Format=files drawer a bigger file is kept in parts (`split -b 90M -d -a 2 NAME NAME.part` gives
  `NAME.part00`, `NAME.part01` ...); the install puts them back together. Otherwise a larger
  program: `weitergabe=nein` with a note in apps.tsv.
- **No secrets, no keys, no saved logins** in any file.
- Run `tools/compat/check-distfiles.sh` before committing; it must print nothing.

## Where they appear

- **APPS:** (the Apps drawer): one drawer per platform, `AmigaOS 3`, `AmigaOS 4`, `MorphOS`,
  `AROS`, `Windows`, `Linux`, `Mac OS Classic`, `Mac OS X` (after the Runner column), in it one
  drawer per program, named after the App column. An archive holding only one drawer is unpacked
  without it, so `%D` is that drawer's contents.
- **Start menu, tab "All Apps":** every shipped program under its platform heading, together
  with the Windows programs that setups have installed (their Start menu links). A click runs
  the Start command; programs without one open their drawer.
- **Pi 4:** APPS: is the user's own drawer there (`/data/user/Apps64`); the image keeps the
  shipped platform drawers in `System64/AppsShipped` and mounts each one into APPS: at start, so
  a system update brings their new versions.

Check where your program ends up: `sh tools/compat/install-distfiles.sh distfiles /tmp/x` and
look at `/tmp/x/Apps/<platform>/<App>` and `/tmp/x/S/QRXApps.tsv`.

## Build

`tools/armithlon/build-qrxos64.sh` calls `tools/compat/install-distfiles.sh distfiles SYSTEM64`:
each `weitergabe=ja` entry is checked against its sha256, unpacked to its drawer and gets its
licence file next to it; `SYS:S/QRXApps.tsv` lists the programs for the start menu. `QRX_DISTFILES=-` builds without them.

## Our own ports

The App Store ports (ThunderCat, ThunderRaven, GIMP, PawOffice, PawCAD, PawSlic3, PawCast, PawHub,
KittyPlay, ARES AV, QRXCode; Blender for the 32-bit system) ship installed in advance: their
packages lie in `dist/appstore/` (a package over 95 MB as `NAME.part00`, `NAME.part01`, ...), each
must have its SHA-256 in the App Store catalog (`tools/armithlon/pi/image/rootfs/qrx/appstore/catalog.tsv`).
`tools/armithlon/appstore/preinstall.py` (called by build-qrxos64.sh, `QRX_PORTS=-` leaves them
out) installs them to `SYS:Apps/<id>` with `.qrx-store` as the App Store does and lists them first
in "All Apps", under **QRX OS One**. On the Pi, respin.py moves them to the user's Apps64, where the
App Store updates them.

![Start menu, All Apps: our ports under QRX OS One](screenshots/startmenu-ports-qrxdesktop.png)
![Start menu, All Apps: AmigaOS 3](screenshots/startmenu-all-apps-qrxdesktop.png)
![Start menu, All Apps scrolled: AmigaOS 4, MorphOS, Mac OS Classic](screenshots/startmenu-all-apps-scrolled-qrxdesktop.png)
