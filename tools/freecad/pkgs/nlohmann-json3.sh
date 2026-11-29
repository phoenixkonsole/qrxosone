# nlohmann/json 3.11.3: headers only (FreeCAD's PartDesign; Debian's archive leaves FreeCAD's copy out).
# FreeCAD includes "json_fwd.hpp" without the nlohmann/ directory (pkgs/freecad.sh adds it to the path)
rm -rf "$FC_STAGE/include/nlohmann"; mkdir -p "$FC_STAGE/include"
cp -r "$S/single_include/nlohmann" "$FC_STAGE/include/nlohmann"
