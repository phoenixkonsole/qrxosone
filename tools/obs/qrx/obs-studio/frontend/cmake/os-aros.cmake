# The frontend on QRX OS One 64 (m68k64-unknown-aros): Qt with the AROS platform plugin (FreeCAD
# port, tools/freecad/qrx/qpa-aros), no D-Bus, X11 or libpci.
target_sources(
  obs-studio
  PRIVATE utility/CrashHandler_Linux.cpp utility/NativeEventFilter.cpp utility/platform-aros.cpp
          utility/system-info-aros.cpp
)
target_compile_definitions(
  obs-studio
  PRIVATE OBS_INSTALL_PREFIX="${OBS_INSTALL_PREFIX}" $<$<BOOL:${ENABLE_PORTABLE_CONFIG}>:ENABLE_PORTABLE_CONFIG>
)
if(Qt6_VERSION AND Qt6_VERSION VERSION_LESS "6.9.0")
  target_link_libraries(obs-studio PRIVATE Qt::GuiPrivate)
endif()

# the port's own name (tools/obs/env.sh: OBS_APP_NAME, OBS_APP_VERSION): title bar, About dialog
set(QRX_APP_NAME "PawCast" CACHE STRING "Name of the port")
set(QRX_APP_VERSION "1.0" CACHE STRING "Version of the port")
target_compile_definitions(obs-studio PRIVATE QRX_APP_NAME="${QRX_APP_NAME}" QRX_APP_VERSION="${QRX_APP_VERSION}")
