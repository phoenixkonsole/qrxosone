# Boost 1.88 from the PawCAD archive (upstream/freecad) with PawCAD's patch: all headers and the
# compiled libraries PrusaSlicer links (CMakeLists.txt, _boost_components), static. Boost.Locale
# without ICU (iconv of the GIMP port), Boost.Log without its setup library's settings parser. Boost.Context and what needs it
# (coroutines, fibers) are left out: no m68k64 context switch; Asio is headers only and
# no longer asks for Context (patch; PrusaSlicer uses Asio for the serial port, not asio::spawn).
# Boost.Filesystem: AROS links fdopendir() but answers ENOSYS; the configure test only compiles, so
# it is answered here (directory iteration through opendir/readdir).
cmake_build -DBOOST_INCLUDE_LIBRARIES="system;filesystem;thread;log;locale;regex;chrono;atomic;date_time;iostreams;nowide;program_options" \
  -DBOOST_EXCLUDE_LIBRARIES="context;coroutine;coroutine2;fiber;cobalt;process" \
  -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF -DBOOST_INSTALL_LAYOUT=system -DBOOST_ENABLE_PYTHON=OFF \
  -DBOOST_ENABLE_MPI=OFF -DBOOST_LOCALE_ENABLE_ICU=OFF -DBOOST_LOCALE_ENABLE_ICONV=ON -DBOOST_LOCALE_ENABLE_POSIX=OFF \
  -DBOOST_IOSTREAMS_ENABLE_ZSTD=OFF -DBOOST_IOSTREAMS_ENABLE_LZMA=OFF -DBOOST_IOSTREAMS_ENABLE_BZIP2=OFF \
  -DBOOST_IOSTREAMS_ENABLE_ZLIB=ON -DZLIB_ROOT="$PS_STAGE" -DBOOST_LOG_WITHOUT_EVENT_LOG=ON \
  -DBOOST_LOG_WITHOUT_SYSLOG=ON -DBOOST_LOG_WITHOUT_IPC=ON -DBOOST_LOG_WITHOUT_ASIO=ON \
  -DIconv_INCLUDE_DIR="$GIMP_TOOLS/qrx/include" -DIconv_LIBRARY="$PS_STAGE/lib/libiconv.a" -DIconv_IS_BUILT_IN=OFF \
  -DBOOST_FILESYSTEM_HAS_FDOPENDIR_NOFOLLOW=0
for inc in "$S"/libs/*/include "$S"/libs/numeric/*/include; do
  [ -d "$inc/boost" ] && cp -r "$inc/boost/." "$PS_STAGE/include/boost/"
done
