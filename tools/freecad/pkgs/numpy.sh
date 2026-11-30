# NumPy 2.2.4 (FreeCAD's FEM reads and post-processes results with it): numpy's own meson, crossed
# with the build machine's python3 answering for the target (qrx/crosspython). No BLAS/LAPACK (its
# lapack_lite), no SIMD dispatch or SVML/Highway (x86/ARM only); long double is a big-endian IEEE
# double on m68k64. The extension modules come out as relocatable objects (the wrapper's -shared);
# each is archived next to its package as <name>.cpython-313.a and becomes a built-in module.
export QRX_CROSS_PYTHON_STAGE="$FC_STAGE"
X="$FC_WORK/numpy-cross.ini"
cat > "$X" <<EOI
[binaries]
python = '$FC_TOOLS/qrx/crosspython/python3'
cython = '$(command -v cython)'

[properties]
longdouble_format = 'IEEE_DOUBLE_BE'
EOI
rm -rf "$B"
python3 "$S/vendored-meson/meson/meson.py" setup "$B" "$S" --cross-file "$MESON_CROSS" --cross-file "$X" \
  --prefix="$FC_PREFIX" --libdir=lib --buildtype=release -Db_ndebug=true -Ddefault_library=static \
  -Dpython.platlibdir="$FC_PREFIX/lib/python3.13/site-packages" \
  -Dpython.purelibdir="$FC_PREFIX/lib/python3.13/site-packages" \
  -Dblas=none -Dlapack=none -Dallow-noblas=true -Ddisable-svml=true -Ddisable-highway=true \
  -Dcpu-baseline=none -Dcpu-dispatch=none -Ddisable-optimization=false
ninja -C "$B"
DESTDIR="$FC_DESTDIR" python3 "$S/vendored-meson/meson/meson.py" install -C "$B" --no-rebuild --skip-subprojects
# the modules: relocatable objects named *.cpython-313.so -> archives the relink takes whole
SP="$FC_STAGE/lib/python3.13/site-packages"
find "$SP/numpy" -name '*.cpython-313.so' | while read -r m; do
  "$CROSS/m68k64-aros-ar" rcs "${m%.so}.a" "$m" && rm -f "$m"
done
