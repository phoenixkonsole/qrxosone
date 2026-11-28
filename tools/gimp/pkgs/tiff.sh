cmake_build -Dtiff-tools=OFF -Dtiff-tests=OFF -Dtiff-contrib=OFF -Dtiff-docs=OFF -Djbig=OFF -Dlerc=OFF \
  -Dlibdeflate=OFF -Dzstd=OFF -Dwebp=OFF -Djpeg12=OFF -Dtiff-cxx=OFF \
  -DZLIB_LIBRARY="$GIMP_STAGE/lib/libz.a" -DZLIB_INCLUDE_DIR="$GIMP_STAGE/include" \
  -DJPEG_LIBRARY="$GIMP_STAGE/lib/libjpeg.a" -DJPEG_INCLUDE_DIR="$GIMP_STAGE/include" \
  -DLIBLZMA_LIBRARY="$GIMP_STAGE/lib/liblzma.a" -DLIBLZMA_INCLUDE_DIR="$GIMP_STAGE/include"
