# oneTBB 2022.3: PrusaSlicer's parallel loops (slicing, support, infill per layer) on all cores of the
# SMP machine. Static; tbbmalloc too (PrusaSlicer links it). The worker count comes from
# qrx_usable_cores() of the GIMP port's POSIX additions (patch: governor on AROS).
cmake_build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG -DCMAKE_C_FLAGS_RELEASE=-DNDEBUG \
  -DBUILD_SHARED_LIBS=OFF -DTBB_TEST=OFF -DTBB_EXAMPLES=OFF -DTBB_STRICT=OFF -DTBBMALLOC_BUILD=ON \
  -DTBBMALLOC_PROXY_BUILD=OFF -DTBB_ENABLE_IPO=OFF -DTBB_DISABLE_HWLOC_AUTOMATIC_SEARCH=ON
