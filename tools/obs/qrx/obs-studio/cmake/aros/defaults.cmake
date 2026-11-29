# OBS CMake defaults for QRX OS One 64 (m68k64-unknown-aros), after cmake/linux/defaults.cmake:
# the same install layout under the app's prefix (/APPS/<id>), without PulseAudio, Wayland, D-Bus,
# CPack and ECM.

include_guard(GLOBAL)

set(ENABLE_PULSEAUDIO OFF CACHE BOOL "No PulseAudio on AROS" FORCE)
set(ENABLE_WAYLAND OFF CACHE BOOL "No Wayland on AROS" FORCE)
option(ENABLE_PORTABLE_CONFIG "Enable support for portable config file location" OFF)

include(GNUInstallDirs)

set(OBS_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/rundir")
set(OBS_EXECUTABLE_DESTINATION "${CMAKE_INSTALL_BINDIR}")
set(OBS_INCLUDE_DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/obs")
set(OBS_LIBRARY_DESTINATION "${CMAKE_INSTALL_LIBDIR}")
set(OBS_PLUGIN_DESTINATION "${CMAKE_INSTALL_LIBDIR}/obs-plugins")
set(OBS_SCRIPT_PLUGIN_DESTINATION "${CMAKE_INSTALL_LIBDIR}/obs-scripting")
set(OBS_DATA_DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/obs")
set(OBS_CMAKE_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake")

set(OBS_PLUGIN_PATH "${CMAKE_INSTALL_LIBDIR}/obs-plugins")
set(OBS_SCRIPT_PLUGIN_PATH "${CMAKE_INSTALL_LIBDIR}/obs-scripting")
set(OBS_DATA_PATH "${OBS_DATA_DESTINATION}")
set(OBS_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")

set(CMAKE_FIND_PACKAGE_TARGETS_GLOBAL TRUE)

# OpenGL: the board's GL 3.3 door (tools/qrxgl68k/guest/qgl3.c, libqgl3.a from pkgs/qrx-qgl3.sh).
# glad finds it as OpenGL::GL; libobs-opengl links QRX::qgl3.
find_library(QRX_QGL3_LIBRARY NAMES qgl3 REQUIRED)
find_path(QRX_QGL3_INCLUDE_DIR NAMES qgl3.h REQUIRED)
if(NOT TARGET QRX::qgl3)
  add_library(QRX::qgl3 STATIC IMPORTED GLOBAL)
  set_target_properties(
    QRX::qgl3
    PROPERTIES IMPORTED_LOCATION "${QRX_QGL3_LIBRARY}" INTERFACE_INCLUDE_DIRECTORIES "${QRX_QGL3_INCLUDE_DIR}"
  )
endif()
set(OPENGL_opengl_LIBRARY "${QRX_QGL3_LIBRARY}" CACHE FILEPATH "" FORCE)
set(OPENGL_gl_LIBRARY "${QRX_QGL3_LIBRARY}" CACHE FILEPATH "" FORCE)
set(OPENGL_INCLUDE_DIR "${QRX_QGL3_INCLUDE_DIR}" CACHE PATH "" FORCE)
set(OpenGL_GL_PREFERENCE LEGACY)

# SIMDe: clang knows _Float16 for m68k64 but the backend cannot use it; the portable half floats
add_compile_definitions(SIMDE_FLOAT16_API=1)
