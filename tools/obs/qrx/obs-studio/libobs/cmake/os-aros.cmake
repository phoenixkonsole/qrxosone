# libobs on QRX OS One 64 (m68k64-unknown-aros): the POSIX parts of the Linux build (platform-nix,
# threads, pipes) and obs-aros.c (module table, paths, system information, hotkeys from Intuition).
# Audio monitoring goes to the 68100EC64 board's sound ring (audio-monitoring/qrx).

target_sources(
  libobs
  PRIVATE
    obs-aros.c
    obs-nix-platform.c
    obs-nix-platform.h
    util/pipe-aros.c
    util/pipe-aros.h
    util/platform-aros.c
    util/platform-nix.c
    util/threading-posix.c
    util/threading-posix.h
    audio-monitoring/qrx/qrx-audio-monitoring.c
)

target_compile_definitions(libobs PRIVATE OBS_INSTALL_PREFIX="${OBS_INSTALL_PREFIX}")

set(HAVE_MATH_IN_STD_LIB TRUE)
