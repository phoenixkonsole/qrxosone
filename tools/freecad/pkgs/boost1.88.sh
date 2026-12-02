# Boost 1.88: all headers (FreeCAD uses many header-only parts: signals2, graph, geometry, ...)
# and the four compiled libraries FreeCAD links (cMake/FreeCAD_Helpers/SetupBoost.cmake), static.
# The Debian archive has the git layout (libs/<lib>/include/boost/...) without the assembled boost/
# directory: the headers are merged here as b2's "headers" step would.
cmake_build -DBOOST_INCLUDE_LIBRARIES="program_options;regex;thread;date_time" -DBUILD_SHARED_LIBS=OFF \
  -DBUILD_TESTING=OFF -DBOOST_INSTALL_LAYOUT=system -DBOOST_ENABLE_PYTHON=OFF -DBOOST_ENABLE_MPI=OFF \
  -DBOOST_LOCALE_ENABLE_ICU=OFF -DBOOST_IOSTREAMS_ENABLE_ZSTD=OFF
for inc in "$S"/libs/*/include "$S"/libs/numeric/*/include; do
  [ -d "$inc/boost" ] && cp -r "$inc/boost/." "$FC_STAGE/include/boost/"
done
