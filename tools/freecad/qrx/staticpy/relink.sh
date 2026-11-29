#!/usr/bin/env bash
# Links FreeCAD's programs (FreeCAD with the GUI, FreeCADCmd) again with every Python module of the
# build (Part, PartGui, Sketcher, ...) and the table that registers them as built-in modules
# (mkinittab.py); installs them over the ones `ninja install` put into the staging root.
# On AROS CMake builds FreeCAD's SHARED libraries as static archives (no shared libraries here):
# each module archive goes in whole (its types register themselves in static initializers).
# Run from pkgs/freecad.sh with B (the build dir) and the env of tools/freecad/env.sh.
set -Eeuo pipefail
W="$B/qrx-static"; rm -rf "$W"; mkdir -p "$W"
NM="$QRX_LLVM/bin/llvm-nm"
# the module archives: those that define a PyInit_<name>, except FreeCAD's own core libraries
MODS=()
while read -r a; do
  case $(basename "$a") in libFreeCAD*|FreeCAD*) continue;; esac
  if "$NM" --defined-only -g "$a" 2>/dev/null | grep -c " T PyInit_" > /dev/null; then MODS+=("$a"); fi
done < <(find "$B" -name '*.a' -not -path '*/qrx-static/*' | sort)
[ ${#MODS[@]} -gt 0 ] || { echo "relink: no module archives in $B"; exit 1; }
# the GUI modules only into the GUI program; each program its own table
CMD_MODS=(); for m in "${MODS[@]}"; do case $(basename "$m") in *Gui.a|*Gui.so) ;; *) CMD_MODS+=("$m");; esac; done
python3 -I "$FC_TOOLS/qrx/staticpy/mkinittab.py" "$NM" "$W/inittab.c" "${MODS[@]}"
python3 -I "$FC_TOOLS/qrx/staticpy/mkinittab.py" "$NM" "$W/inittab-cmd.c" "${CMD_MODS[@]}"
# the terminate handler that runs before any other static object (qrxearly.cpp)
m68k64-aros-c++ $FC_OPT_CFLAGS -std=gnu++20 -I"$B/src" -I"$FC_WORK/src/freecad/src" -I"$FC_STAGE/include/python3.13" \
  -I"$FC_STAGE/include/pycxx" -c "$FC_TOOLS/qrx/staticpy/qrxearly.cpp" -o "$W/qrxearly.o"
for t in inittab inittab-cmd; do
  m68k64-aros-cc $FC_OPT_CFLAGS -I"$FC_STAGE/include/python3.13" -c "$W/$t.c" -o "$W/$t.o"
done
# what the modules link besides FreeCAD's own libraries (the core programs do not need them all):
# OCCT, Coin3D, OpenGL, Xerces, libE57Format, zipios++, yaml-cpp, fmt, Boost; lld finds symbols in
# archives regardless of their order
DEPS=$(ls "$FC_STAGE"/lib/libTK*.a | tr '\n' ' ')
DEPS="$DEPS -lQt6Concurrent -lQt6Svg -lQt6Gui -lQt6Xml -lQt6Core -lQt6BundledHarfbuzz -lQt6BundledPcre2 -lQt6BundledLibpng -lQt6BundledLibjpeg -lCoin -lGL -lGLU -lxerces-c -lE57Format -lzipios -lyaml-cpp -lfmt $(ls "$FC_STAGE"/lib/libboost_*.a | tr '\n' ' ')"
relink() {   # relink TARGET OUTPUT TABLE MODULES...
  local t=$1 out=$2 tab=$3; shift 3
  local cmd o; cmd=$(ninja -C "$B" -t commands "$t" | tail -1)
  cmd=${cmd#: && }; cmd=${cmd% && :}      # ninja's wrapping of the link command
  o=$(sed -n 's/.* -o \([^ ]*\) .*/\1/p' <<<"$cmd" | head -1)
  # the link line with -o pointed at our output, the table and the modules (whole) added
  (cd "$B" && eval "${cmd/ -o $o / -o $out } $W/qrxearly.o $W/$tab.o -Wl,--whole-archive $* -Wl,--no-whole-archive $DEPS")
}
relink bin/FreeCAD "$W/FreeCAD" inittab "${MODS[@]}"
relink bin/FreeCADCmd "$W/FreeCADCmd" inittab-cmd "${CMD_MODS[@]}"
install -D -m755 "$W/FreeCAD" "$FC_STAGE/bin/FreeCAD"
install -D -m755 "$W/FreeCADCmd" "$FC_STAGE/bin/FreeCADCmd"
echo "relinked: ${#MODS[@]} modules"
