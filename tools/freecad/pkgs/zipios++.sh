# zipios++ 0.1.7 (FreeCAD's .FCStd documents are ZIP files), static. Its autotools build only
# writes zipios-config.h; that header is written here (standard iostreams, as Debian's build has).
rm -rf "$B"; mkdir -p "$B/zipios++" && cd "$B"
cat > zipios++/zipios-config.h <<'EOH'
#ifndef ZIPIOS_CONFIG_H
#define ZIPIOS_CONFIG_H
#define HAVE_STD_IOSTREAM 1
#define USE_STD_IOSTREAM 1
#define HAVE_SSTREAM 1
#define HAVE_UNISTD_H 1
#endif
EOH
for f in "$S"/src/*.cpp; do
  m68k64-aros-c++ $FC_OPT_CFLAGS -std=gnu++17 -I"$B" -I"$S" -I"$S/src" -I"$FC_STAGE/include" -c "$f" -o "$(basename "$f" .cpp).o"
done
m68k64-aros-ar rcs libzipios.a *.o
install -D -m644 libzipios.a "$FC_STAGE/lib/libzipios.a"
mkdir -p "$FC_STAGE/include/zipios++"
# FreeCAD includes one of the library's own headers (backbuffer.h, with outputstringstream.h)
cp "$S"/zipios++/*.h "$S"/src/backbuffer.h "$S"/src/outputstringstream.h "$S"/src/zipios_common.h zipios++/zipios-config.h "$FC_STAGE/include/zipios++/"
