# HDF5 1.14's installed CMake package links ZLIB::ZLIB without finding it; projects that use it
# (med-fichier) include this after project() (CMAKE_PROJECT_INCLUDE)
find_package(ZLIB REQUIRED)
