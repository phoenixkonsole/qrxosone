#!/bin/bash
# Prepares the sources of ARES AV in $ARES_WORK:
#  - checks the archives in upstream/clamav against upstream/clamav/SHA256SUMS,
#  - unpacks ClamAV 1.5.4 and OpenSSL 3.5.5 to $ARES_WORK/src, keeps unpatched copies (*.orig) for
#    make-patches.sh and applies patches/*.patch,
#  - puts the four Rust crates that need AROS support into $ARES_WORK/crates (libc 0.2.189, getrandom
#    0.3.4, errno 0.3.14 from upstream/clamav/crates, rustix 1.1.2 as vendored by ClamAV) and applies
#    the AROS changes that already exist in this repository:
#    libc from tools/armithlon/rust/libc-0.2.189-aros.patch, rustix, getrandom and errno from the
#    ThunderRaven patch (tools/armithlon/thunderraven), extracted with crates/extract-hunks.py,
#  - writes the Rust target spec with this machine's paths and the cargo configuration.
set -eu
. "$(dirname "$0")/env.sh"
U=$QRX_REPO/upstream/clamav
(cd "$U" && sha256sum --quiet -c SHA256SUMS) || { echo "upstream/clamav: checksum wrong or missing"; exit 1; }
mkdir -p "$ARES_WORK/src" "$ARES_WORK/crates" "$ARES_RUST_TARGET_DIR"
cd "$ARES_WORK/src"
rm -rf "clamav-$CLAMAV_VERSION" "clamav-$CLAMAV_VERSION.orig" "openssl-$OPENSSL_VERSION" "openssl-$OPENSSL_VERSION.orig"
tar xjf "$U/clamav_$CLAMAV_VERSION+dfsg.orig.tar.bz2"
tar xzf "$U/openssl_$OPENSSL_VERSION.orig.tar.gz"
cp -a "clamav-$CLAMAV_VERSION" "clamav-$CLAMAV_VERSION.orig"
cp -a "openssl-$OPENSSL_VERSION" "openssl-$OPENSSL_VERSION.orig"
for p in "$ARES_TOOLS"/patches/clamav-*.patch; do [ -f "$p" ] && patch -s -p1 -d "clamav-$CLAMAV_VERSION" < "$p"; done
for p in "$ARES_TOOLS"/patches/openssl-*.patch; do [ -f "$p" ] && patch -s -p1 -d "openssl-$OPENSSL_VERSION" < "$p"; done

cd "$ARES_WORK/crates"
rm -rf ./*/
for c in "$U"/crates/*.crate; do tar xzf "$c"; done
cp -a "$CLAMAV_SRC/.cargo/vendor/rustix" rustix-1.1.2
patch -s -p2 -d libc-0.2.189 < "$QRX_REPO/tools/armithlon/rust/libc-0.2.189-aros.patch"
TR=$QRX_REPO/tools/armithlon/thunderraven/thunderraven-153.8.0-aros.patch
# libc's AROS module: the fuller one of the Gecko/ThunderRaven port (flock, AT_*, O_DIRECTORY, ...,
# which rustix needs) in place of the first one of the Rust port
rm libc-0.2.189/src/unix/aros/mod.rs
python3 -I "$ARES_TOOLS/crates/extract-hunks.py" "$TR" comm/third_party/rust libc src/unix/aros/mod.rs | patch -s -p1 -d libc-0.2.189
# (written for Gecko's older libc: in 0.2.189 the functions of safe_f! are "pub const safe fn",
# those of f! "pub unsafe fn")
sed -i -E -e 's/^(    pub const) fn (CMSG_|W[A-Z]+\()/\1 safe fn \2/' \
    -e 's/^(    pub) fn (.*\{)$/\1 unsafe fn \2/' libc-0.2.189/src/unix/aros/mod.rs
for c in rustix-1.1.2 getrandom-0.3.4 errno-0.3.14; do
  python3 -I "$ARES_TOOLS/crates/extract-hunks.py" "$TR" comm/third_party/rust "${c%-*}" | patch -s -p1 -d "$c"
done

# vendored crates with our own small AROS patches (crates/<name>-<version>-aros.patch)
PATCHED=""
for p in "$ARES_TOOLS"/crates/*-aros.patch; do
  nv=$(basename "$p" -aros.patch); n=${nv%-*}
  rm -rf "$nv"; cp -a "$CLAMAV_SRC/.cargo/vendor/$n" "$nv"; patch -s -p1 -d "$nv" < "$p"
  PATCHED="$PATCHED$n = { path = \"$ARES_WORK/crates/$nv\" }
"
done

# The target spec of the Rust port with the paths of this machine (linker, SDK, libraries)
sed -e "s|/opt/qrx-os-one/aros64/tc/bin/clang|$QRX_LLVM/bin/clang|" \
    -e "s|/opt/qrx-os-one/aros64/build-qrx/bin/native-m68k64/AROS/Development|$QRX_SDK|" \
    -e "s|/opt/qrx-os-one/ec64llvm/build/lib|$QRX_LLVM/lib|" \
    "$QRX_REPO/tools/armithlon/rust/m68k64-unknown-aros.json" > "$ARES_RUST_TARGET_DIR/m68k64-unknown-aros.json"

# cargo: the AROS crates in place of the vendored ones (ClamAV vendors everything in .cargo/vendor),
# release profile for speed. The standard library for the target comes from the toolchain's sysroot
# (build-clamav.sh runs tools/armithlon/rust/build-target-std.sh once).
mkdir -p "$ARES_WORK/cargo-home"
cat > "$ARES_WORK/cargo-home/config.toml" <<EOF
[patch.crates-io]
libc = { path = "$ARES_WORK/crates/libc-0.2.189" }
rustix = { path = "$ARES_WORK/crates/rustix-1.1.2" }
getrandom = { path = "$ARES_WORK/crates/getrandom-0.3.4" }
errno = { path = "$ARES_WORK/crates/errno-0.3.14" }
$PATCHED
[unstable]
json-target-spec = true

[profile.release]
opt-level = 3
codegen-units = 1
debug = false
EOF
# Cargo.lock to the patched crates (libc and getrandom are newer than the vendored ones)
(cd "$CLAMAV_SRC" && CARGO_HOME="$ARES_WORK/cargo-home" RUSTC_BOOTSTRAP=1 \
   cargo update --offline -p libc@0.2.177 -p getrandom@0.3.3 >/dev/null 2>&1)
grep -q '^version = "0.2.189"' "$CLAMAV_SRC/Cargo.lock" || { echo "Cargo.lock: libc 0.2.189 not taken"; exit 1; }
echo "sources ready in $ARES_WORK/src, crates in $ARES_WORK/crates"
