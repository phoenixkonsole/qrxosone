# nlohmann/json 3.11.3 as the FreeCAD port installs it (single header in <stage>/include/nlohmann,
# tools/freecad/pkgs/nlohmann-json3.sh): the CMake package OBS asks for.
set(nlohmann_json_VERSION 3.11.3)
find_path(NLOHMANN_JSON_INCLUDE_DIR NAMES nlohmann/json.hpp REQUIRED)
if(NOT TARGET nlohmann_json::nlohmann_json)
  add_library(nlohmann_json::nlohmann_json INTERFACE IMPORTED GLOBAL)
  set_target_properties(nlohmann_json::nlohmann_json PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${NLOHMANN_JSON_INCLUDE_DIR}")
endif()
set(nlohmann_json_FOUND TRUE)
