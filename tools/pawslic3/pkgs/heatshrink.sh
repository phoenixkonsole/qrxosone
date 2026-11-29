# heatshrink 0.4.1: the compression of binary G-code (libbgcode). No build system of its own for a
# library: the two C files as libheatshrink_dynamic.a with headers, as Debian and libbgcode expect.
rm -rf "$B"; mkdir -p "$B" && cd "$B"
for f in heatshrink_encoder heatshrink_decoder; do m68k64-aros-cc $FC_OPT_CFLAGS -DHEATSHRINK_DYNAMIC_ALLOC=1 -I"$S" -c "$S/$f.c" -o $f.o; done
m68k64-aros-ar rcs libheatshrink_dynamic.a heatshrink_encoder.o heatshrink_decoder.o
install -D -m644 libheatshrink_dynamic.a "$PS_STAGE/lib/libheatshrink_dynamic.a"
mkdir -p "$PS_STAGE/include/libheatshrink" "$PS_STAGE/include/heatshrink"
cp "$S"/heatshrink_common.h "$S"/heatshrink_config.h "$S"/heatshrink_encoder.h "$S"/heatshrink_decoder.h "$PS_STAGE/include/libheatshrink/"
cp "$S"/heatshrink_common.h "$S"/heatshrink_config.h "$S"/heatshrink_encoder.h "$S"/heatshrink_decoder.h "$PS_STAGE/include/heatshrink/"
cp "$S"/heatshrink_common.h "$S"/heatshrink_config.h "$S"/heatshrink_encoder.h "$S"/heatshrink_decoder.h "$PS_STAGE/include/"
mkdir -p "$PS_STAGE/lib/cmake/heatshrink"
cat > "$PS_STAGE/lib/cmake/heatshrink/heatshrinkConfig.cmake" <<'EOC'
# heatshrink as libbgcode looks for it (find_package(heatshrink))
get_filename_component(_hs_prefix "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT TARGET heatshrink::heatshrink_dynamic)
  add_library(heatshrink::heatshrink_dynamic STATIC IMPORTED)
  set_target_properties(heatshrink::heatshrink_dynamic PROPERTIES IMPORTED_LOCATION "${_hs_prefix}/lib/libheatshrink_dynamic.a"
    INTERFACE_INCLUDE_DIRECTORIES "${_hs_prefix}/include")
endif()
foreach(_hs heatshrink heatshrink_dynalloc)   # names libbgcode and Debian use
  if(NOT TARGET heatshrink::${_hs})
    add_library(heatshrink::${_hs} INTERFACE IMPORTED)
    set_target_properties(heatshrink::${_hs} PROPERTIES INTERFACE_LINK_LIBRARIES heatshrink::heatshrink_dynamic)
  endif()
endforeach()
set(heatshrink_FOUND TRUE)
EOC
cat > "$PS_STAGE/lib/cmake/heatshrink/heatshrinkConfigVersion.cmake" <<'EOC'
set(PACKAGE_VERSION 0.4.1)
if(PACKAGE_FIND_VERSION VERSION_GREATER PACKAGE_VERSION)
  set(PACKAGE_VERSION_COMPATIBLE FALSE)
else()
  set(PACKAGE_VERSION_COMPATIBLE TRUE)
  if(PACKAGE_FIND_VERSION STREQUAL PACKAGE_VERSION)
    set(PACKAGE_VERSION_EXACT TRUE)
  endif()
endif()
EOC
