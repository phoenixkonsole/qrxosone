# Quesa (QuickDraw 3D) as a static library for the HOST side of QRX OS One (Linux x86-64/AArch64 with
# EGL, macOS with CGL), and, kept from phase 1 but no longer the plan, for m68k64-unknown-aros. Both use the QUESA_OS_QRX platform (QUESA_OS_UNIX without X11): pixmap draw
# contexts render through src/QRXGLContext.cpp into an FBO that is read back into the pixmap.
#   m68k64: GL 3.3 core door of the 68100EC64 board (tools/qrxgl68k/guest/qgl3*.c, built here into
#           libqrxgl3.a together with exported gl* symbols)
#   Linux:  EGL (surfaceless) + libOpenGL/libGL, no X11 code
#   macOS:  CGL + OpenGL.framework (untested)
# Configure with -DQUESA_DIR=<patched Quesa tree> (build.sh does all of it).
cmake_minimum_required(VERSION 3.16)
project(qd3d C CXX)

set(QUESA_DIR "" CACHE PATH "Quesa source tree with patches/*.patch applied")
set(QGL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../qrxgl68k/guest" CACHE PATH "GL door guest sources (qgl3*.c)")
option(QD3D_TESTS "build the test program" ON)
if(NOT QUESA_DIR OR NOT EXISTS "${QUESA_DIR}/Development/Source/Renderers/Common/GLDrawContext.cpp")
  message(FATAL_ERROR "set QUESA_DIR to the patched Quesa tree")
endif()

if(CMAKE_SYSTEM_PROCESSOR STREQUAL "m68k64" OR CMAKE_SYSTEM_NAME STREQUAL "AROS")
  set(QD3D_DOOR ON)
else()
  set(QD3D_DOOR OFF)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)

set(SRC "${QUESA_DIR}/Development/Source")
file(GLOB_RECURSE QUESA_SOURCES
  "${SRC}/Core/*.cpp" "${SRC}/Core/*.c"
  "${SRC}/FileFormats/*.cpp"
  "${SRC}/Renderers/Common/*.cpp"
  "${SRC}/Renderers/OpenGL/*.cpp"
  "${SRC}/Renderers/Generic/*.cpp"
  "${SRC}/Renderers/MakeStrip/*.cpp")
list(APPEND QUESA_SOURCES
  "${SRC}/Platform/Unix/E3UnixDebug.cpp"
  "${SRC}/Platform/Unix/E3UnixStackCrawl.cpp"
  "${SRC}/Platform/Unix/E3UnixSystem.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/QRXGLContext.cpp")
# not built: E3UnixDrawContext.cpp (the X11 draw context) and E3UnixStorage.cpp (the obsolete
# Unix path storage, never registered and no longer compiling against E3ClassTree)

file(GLOB_RECURSE _hdrs "${SRC}/*.h")
set(QUESA_INCLUDES "${QUESA_DIR}/SDK/Includes/Quesa" "${QUESA_DIR}/SDK/Includes")
foreach(h ${_hdrs})
  get_filename_component(d "${h}" DIRECTORY)
  string(FIND "${d}" "/Platform/Mac" _m)
  string(FIND "${d}" "/Platform/Windows" _w)
  string(FIND "${d}" "/Platform/Cocoa" _c)
  if(_m EQUAL -1 AND _w EQUAL -1 AND _c EQUAL -1)
    list(APPEND QUESA_INCLUDES "${d}")
  endif()
endforeach()
list(REMOVE_DUPLICATES QUESA_INCLUDES)

add_library(quesa STATIC ${QUESA_SOURCES})
target_include_directories(quesa PUBLIC ${QUESA_INCLUDES})
target_compile_definitions(quesa PUBLIC QUESA_OS_UNIX=1 QUESA_OS_QRX=1 PRIVATE Q3_DEBUG=0)
# Quesa's C++ is old in places; keep the warnings of a foreign tree quiet
target_compile_options(quesa PRIVATE -w -fno-strict-aliasing)

if(QD3D_DOOR)
  # GL 3.3 door guest library + exported gl* entry points (Quesa calls the GL 1.x/2.x/3.x
  # functions by name; the door only offers them through qgl3_GetProcAddress)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(_exp "${CMAKE_CURRENT_BINARY_DIR}/qgl3_exports.c")
  add_custom_command(OUTPUT "${_exp}"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/qrx/gen_qgl3_exports.py" "${QGL_DIR}/qgl3_gen.c" "${_exp}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/qrx/gen_qgl3_exports.py" "${QGL_DIR}/qgl3_gen.c")
  add_library(qrxgl3 STATIC "${_exp}")   # includes qgl3.c and qgl3_gen.c
  target_include_directories(qrxgl3 PUBLIC "${QGL_DIR}")
  target_compile_options(qrxgl3 PRIVATE -w)
  target_include_directories(quesa PRIVATE "${QGL_DIR}")
  target_link_libraries(quesa PUBLIC qrxgl3)
elseif(APPLE)
  # macOS host (ARMithlon on Apple Silicon): CGL, not built yet
  target_link_libraries(quesa PUBLIC "-framework OpenGL")
else()
  find_path(EGL_INCLUDE_DIR EGL/egl.h REQUIRED)
  find_library(EGL_LIBRARY EGL REQUIRED)
  # glvnd: libOpenGL (no GLX) where it is installed, else libGL
  find_library(OPENGL_LIBRARY NAMES OpenGL GL REQUIRED)
  target_link_libraries(quesa PUBLIC ${EGL_LIBRARY} ${OPENGL_LIBRARY} m)
endif()

if(QD3D_TESTS)
  add_executable(qd3d_test test/qd3d_test.cpp)
  target_link_libraries(qd3d_test PRIVATE quesa)
endif()
