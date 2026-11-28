# compiler-rt's soft float as the 68100EC64's host floating point instruction $AFnn
# (tools/armithlon/aros-qrx/qrxhostfp): cross/m68k64-aros-cc links hostfp.o into every program
rm -rf "$B"; mkdir -p "$B" && cd "$B"
m68k64-aros-cc -c "$QRX_REPO/tools/armithlon/aros-qrx/qrxhostfp/hostfp.S" -o hostfp.o
install -D -m644 hostfp.o "$GIMP_STAGE/lib/qrx-hostfp.o"
