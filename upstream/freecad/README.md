# Quellen für den FreeCAD-Port (QRX OS One 64)

Unveränderte Original-Archive (`*.orig.tar.*`) aus dem Ubuntu-Archiv (`archive.ubuntu.com/ubuntu/pool`),
geholt von `tools/freecad/fetch.sh` nach der Liste `tools/freecad/sources.list`.

- Jedes Archiv ist gegen die `Checksums-Sha256` der `.dsc`-Datei des Pakets geprüft und in `SHA256SUMS` festgehalten.
- Hier wird nichts verändert. Die Anpassungen für AROS 64 liegen getrennt davon als Patches in
  `tools/freecad/patches/<paket>/`, eigener Code in `tools/freecad/qrx/`.
- Bibliotheken, die schon der GIMP-Port mitbringt (zlib, libpng, libjpeg-turbo, freetype, expat, libxml2, …),
  liegen nicht doppelt hier, sondern werden aus `upstream/gimp` gebaut.

| Archiv | Projekt | Lizenz |
| --- | --- | --- |
| `freecad_1.1.3+dfsg.orig.tar.xz` | FreeCAD 1.1.3 (Debian-dfsg: ohne gebündeltes PyCXX und OndselSolver) | LGPL-2.1-or-later |
| `opencascade_7.8.1+dfsg1.orig.tar.xz` | Open CASCADE Technology 7.8.1 | LGPL-2.1 mit OCCT-Exception 1.0 |
| `coin3_4.0.7+ds.orig.tar.xz` | Coin3D 4.0.7 | BSD-3-Clause |
| `qt6-base_6.8.3+dfsg.orig.tar.xz`, `qt6-svg_6.8.3`, `qt6-tools_6.8.3` | Qt 6.8.3 (LTS) | LGPL-3.0 / GPL |
| `python3.13_3.13.7.orig.tar.xz` | CPython 3.13.7 | PSF-2.0 |
| `pycxx_7.1.8.orig.tar.gz` | PyCXX 7.1.8 (Debian removes FreeCAD's copy) | BSD |
| `ms-gsl_4.2.1.orig.tar.gz` | Microsoft GSL 4.2.1, headers (Debian removes FreeCAD's submodule) | MIT |
| `libe57format_3.4.0.orig.tar.gz` | libE57Format 3.4.0 (Debian removes FreeCAD's copy) | BSL-1.0 |
| `libkdtree++_0.7.5.orig.tar.gz` | libkdtree++ 0.7.5, headers (Debian removes FreeCAD's copy) | Artistic-2.0 |
| `nlohmann-json3_3.11.3.orig.tar.gz` | nlohmann/json 3.11.3, headers (Debian removes FreeCAD's copy) | MIT |
| `zipios++_0.1.7.orig.tar.gz` | zipios++ 0.1.7 (Debian removes FreeCAD's copy) | LGPL-2.1-or-later |
| `boost1.88_1.88.0.orig.tar.xz` | Boost 1.88 | BSL-1.0 |
| `xerces-c_3.2.4+debian.orig.tar.xz` | Xerces-C++ 3.2.4 | Apache-2.0 |
| `eigen3_3.4.0.orig.tar.bz2` | Eigen 3.4.0 | MPL-2.0 |
| `fmtlib_11.1.1+ds1.orig.tar.xz` | {fmt} 11.1.1 | MIT |
| `yaml-cpp_0.8.0+dfsg.orig.tar.xz` | yaml-cpp 0.8.0 | MIT |

OpenGL kommt nicht aus Mesa, sondern über die GL-2.1-Tür des Boards von der GPU des Hosts
(`tools/qrxgl68k/guest`, als `libGL.a` gebaut von `tools/freecad/pkgs/qrx-qgl.sh`).
