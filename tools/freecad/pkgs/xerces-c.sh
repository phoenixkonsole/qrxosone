# XML for FreeCAD's documents: our iconv-free transcoder (gnuiconv needs nl_langinfo/wchar
# conversions AROS lacks; xerces' own "inmemory" message loader and the plain transcoder suffice)
cmake_build -Dnetwork=OFF -Dtranscoder=iconv -Dmessage-loader=inmemory -Dthreads=ON -DBUILD_SHARED_LIBS=OFF \
  -DCMAKE_DISABLE_FIND_PACKAGE_ICU=ON -DCMAKE_DISABLE_FIND_PACKAGE_CURL=ON
