# libbgcode: Prusa's binary G-code (core, binarize, convert); heatshrink from our step
cmake_build -DCMAKE_BUILD_TYPE=Release -DLibBGCode_BUILD_TESTS=OFF -DLibBGCode_BUILD_CMD_TOOL=OFF \
  -DLibBGCode_BUILD_COMPONENT_Binarize=ON -DLibBGCode_BUILD_COMPONENT_Convert=ON -DBUILD_SHARED_LIBS=OFF \
  -Dheatshrink_DIR="$PS_STAGE/lib/cmake/heatshrink" -DBoost_USE_STATIC_LIBS=ON
