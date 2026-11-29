# XML for FreeCAD's documents. Transcoder: iconv (the GIMP port's qrx-iconv); messages built in.
mkdir -p "$S/doc/html"   # the Debian archive leaves out the HTML documentation the install step copies
cmake_build -Dnetwork=OFF -Dtranscoder=iconv -Dmessage-loader=inmemory -Dthreads=ON -DBUILD_SHARED_LIBS=OFF \
  -DCMAKE_DISABLE_FIND_PACKAGE_ICU=ON -DCMAKE_DISABLE_FIND_PACKAGE_CURL=ON \
  -DHAVE_STRICMP=1 -DHAVE_STRNICMP=1   # AROS has them as inline functions in <string.h>
