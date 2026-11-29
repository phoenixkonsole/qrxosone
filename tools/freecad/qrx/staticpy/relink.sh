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
  if "$NM" --defined-only -g "$a" 2>/dev/null | grep -q " T PyInit_"; then MODS+=("$a"); fi
done < <(find "$B" -name '*.a' -not -path '*/qrx-static/*' | sort)
[ ${#MODS[@]} -gt 0 ] || { echo "relink: no module archives in $B"; exit 1; }
python3 -I "$FC_TOOLS/qrx/staticpy/mkinittab.py" "$NM" "$W/inittab.c" "${MODS[@]}"
m68k64-aros-cc $FC_OPT_CFLAGS -I"$FC_STAGE/include/python3.13" -c "$W/inittab.c" -o "$W/inittab.o"
# the GUI modules only into the GUI program
CMD_MODS=(); for m in "${MODS[@]}"; do case $(basename "$m") in *Gui.a|*Gui.so) ;; *) CMD_MODS+=("$m");; esac; done
relink() {   # relink TARGET OUTPUT MODULES...
  local t=$1 out=$2; shift 2
  local cmd o; cmd=$(ninja -C "$B" -t commands "$t" | tail -1)
  o=$(sed -n 's/.* -o \([^ ]*\) .*/\1/p' <<<"$cmd" | head -1)
  # the link line with -o pointed at our output, the table and the modules (whole) added
  (cd "$B" && eval "${cmd/ -o $o / -o $out } $W/inittab.o -Wl,--whole-archive $* -Wl,--no-whole-archive")
}
relink bin/FreeCAD "$W/FreeCAD" "${MODS[@]}"
relink bin/FreeCADCmd "$W/FreeCADCmd" "${CMD_MODS[@]}"
install -D -m755 "$W/FreeCAD" "$FC_STAGE/bin/FreeCAD"
install -D -m755 "$W/FreeCADCmd" "$FC_STAGE/bin/FreeCADCmd"
echo "relinked: ${#MODS[@]} modules"
