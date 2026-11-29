# GMP 6.3 for CGAL's exact arithmetic (mesh booleans, cut, support volumes). Generic C code: GMP
# has no m68k64 assembler (--disable-assembly); with C++ (gmpxx). Debian's dfsg archive has no doc/:
# configure must not ask for doc/Makefile.
sed -i "s| doc/Makefile||; s|^SUBDIRS = \(.*\) doc\b|SUBDIRS = \1|" "$S/configure" "$S/Makefile.in"
auto_build --disable-assembly --enable-cxx
grep -q 'GMP_LIMB_BITS *64' "$PS_STAGE/include/gmp.h"   # 64-bit limbs on the 64-bit machine
