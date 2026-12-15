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

## manifest.tsv (tab separated, 14 columns)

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
| Ziel | path under SYS: the build installs to: `Software/<Runner>/<id>` for programs; libraries where the runner loads them (`Libs68k`, `LibsMOS`, `Libs`, `Classes68k`) |
| Quelle-URL | the download address |
| Session | the session that added the entry |

## Rules

- **Licence first.** `weitergabe=ja` needs a licence text or readme that allows redistribution;
  it goes into the drawer. Open source, public domain, freeware and Aminet archives whose readme
  allows free distribution qualify, as do demos whose licence allows passing them on.
- **Commercial or unclear: `weitergabe=nein`.** Commercial programs, installers of vendors
  (Spotify, Steam games ...), abandonware, game demos without a redistribution clause, Mac
  programs for Executor without a free licence: the manifest line only, no file committed.
  These are never shipped.
- **Size.** No file over 95 MB (GitHub refuses 100 MB). A larger program: `weitergabe=nein`
  with a note in apps.tsv, or ask the organizer session.
- **No secrets, no keys, no saved logins** in any file.
- Run `tools/compat/check-distfiles.sh` before committing; it must print nothing.

## Build

`tools/armithlon/build-qrxos64.sh` calls `tools/compat/install-distfiles.sh distfiles SYSTEM64`:
each `weitergabe=ja` entry is checked against its sha256, unpacked to its Ziel and gets its
licence file next to it. `QRX_DISTFILES=-` builds without them.
