#!/usr/bin/env bash
# Links FreeCAD's programs (FreeCAD with the GUI, FreeCADCmd) again with every module of the build
# (Mod/*/*.so: relocatable objects, see mkinittab.py) and the table that registers them as
# built-in Python modules; installs them over the ones `ninja install` put into the staging root.
# Run from pkgs/freecad.sh with B (the build dir) and the env of tools/freecad/env.sh.
set -Eeuo pipefail
W="$B/qrx-static"; rm -rf "$W"; mkdir -p "$W"
mapfile -t MODS < <(find "$B/Mod" -name '*.so' -type f | sort)
[ ${#MODS[@]} -gt 0 ] || { echo "relink: no modules in $B/Mod"; exit 1; }
python3 -I "$FC_TOOLS/qrx/staticpy/mkinittab.py" "$QRX_LLVM/bin/llvm-nm" "$W/inittab.c" "${MODS[@]}"
m68k64-aros-cc $FC_OPT_CFLAGS -I"$FC_STAGE/include/python3.13" -c "$W/inittab.c" -o "$W/inittab.o"
# the GUI modules only into the GUI program
CMD_MODS=(); for m in "${MODS[@]}"; do case $(basename "$m") in *Gui.so) ;; *) CMD_MODS+=("$m");; esac; done
relink() {   # relink TARGET OUTPUT MODULES...
  local t=$1 out=$2; shift 2
  local cmd; cmd=$(ninja -C "$B" -t commands "$t" | tail -1)
  # the link line, with -o pointed at our output and the modules and the table added
  local o; o=$(sed -n 's/.* -o \([^ ]*\) .*/\1/p' <<<"$cmd" | head -1)
  (cd "$B" && eval "${cmd/ -o $o / -o $out } $W/inittab.o $*")
}
relink bin/FreeCAD "$W/FreeCAD" "${MODS[@]}"
relink bin/FreeCADCmd "$W/FreeCADCmd" "${CMD_MODS[@]}"
install -m755 "$W/FreeCAD" "$FC_STAGE/bin/FreeCAD"
install -m755 "$W/FreeCADCmd" "$FC_STAGE/bin/FreeCADCmd"
