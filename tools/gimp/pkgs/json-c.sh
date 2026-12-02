# json-c and json-glib both have json_object_get_type and json_object_equal; statically linked
# into one program they clash. json-c's two get other names, for it and everything using it
# (the defines go into json-c.pc).
RENAME="-Djson_object_get_type=jsonc_object_get_type -Djson_object_equal=jsonc_object_equal"
cmake_build -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF -DBUILD_APPS=OFF -DDISABLE_EXTRA_LIBS=ON \
  -DCMAKE_C_FLAGS="$GIMP_OPT_CFLAGS $RENAME"
sed -i "s|^Cflags: \(.*\)|Cflags: \1 $RENAME|" "$GIMP_STAGE/lib/pkgconfig/json-c.pc"
