# Boost 1.88: all headers (FreeCAD uses many header-only parts: signals2, graph, geometry, ...)
# and the four compiled libraries FreeCAD links (cMake/FreeCAD_Helpers/SetupBoost.cmake), static
cmake_build -DBOOST_INCLUDE_LIBRARIES="program_options;regex;thread;date_time" -DBUILD_SHARED_LIBS=OFF \
  -DBUILD_TESTING=OFF -DBOOST_INSTALL_LAYOUT=system -DBOOST_ENABLE_PYTHON=OFF -DBOOST_ENABLE_MPI=OFF \
  -DBOOST_LOCALE_ENABLE_ICU=OFF -DBOOST_IOSTREAMS_ENABLE_ZSTD=OFF
rm -rf "$FC_STAGE/include/boost"; cp -r "$S/boost" "$FC_STAGE/include/boost"
