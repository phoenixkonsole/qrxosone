#!/bin/bash
# OpenSSL 3.5 as a static libcrypto for the Pi's engines (cross-compiled for AArch64): the users and
# their encrypted homes (qrx_vault.c: ML-KEM, Argon2id) need 3.5; Ubuntu 24.04 has only 3.0.
#   build-openssl.sh PREFIX   then: cmake ... -DQRX_OPENSSL_ROOT=PREFIX
# Checked: qrx_vault_tests for AArch64 under qemu-aarch64 ("vault: ... all ok").
set -euo pipefail
PREFIX=$(realpath -m "${1:?usage: build-openssl.sh PREFIX}")
TAG=${OPENSSL_TAG:-openssl-3.5.9}
SRC=$(mktemp -d)
trap 'rm -rf "$SRC"' EXIT
git clone -q --depth 1 -b "$TAG" https://github.com/openssl/openssl "$SRC/openssl"
cd "$SRC/openssl"
cross=aarch64-linux-gnu-; [ "$(uname -m)" = aarch64 ] && cross=
./Configure linux-aarch64 ${cross:+--cross-compile-prefix=$cross} no-shared no-tests no-docs no-apps -fPIC \
    --prefix="$PREFIX" --libdir=lib
make -j"$(nproc)" build_libs
make install_dev
echo "OpenSSL $TAG in $PREFIX: cmake -DQRX_OPENSSL_ROOT=$PREFIX"
