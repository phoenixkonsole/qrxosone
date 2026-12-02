# the Debian archive leaves out contrib/
[ -f "$S/contrib/CMakeLists.txt" ] || { mkdir -p "$S/contrib"; : > "$S/contrib/CMakeLists.txt"; }
sed -i "/doc\/rfc195[012].txt/d" "$S/CMakeLists.txt"   # left out of the Debian archive
cmake_build -DZLIB_BUILD_TESTING=OFF -DZLIB_BUILD_SHARED=OFF -DZLIB_BUILD_STATIC=ON -DZLIB_BUILD_MINIZIP=OFF
