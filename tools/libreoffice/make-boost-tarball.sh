#!/usr/bin/env bash
# Makes LibreOffice's internal Boost archive from Ubuntu's unchanged boost1.90 orig archive.
#
# LibreOffice 26.8.3.1 wants boost_1_91_0.tar.xz from TDF's own server (not reachable from the
# build environment, and Boost 1.91 is in no Ubuntu release yet). Ubuntu's orig archive is Boost's
# modular source tree: the headers live in libs/*/include/boost. This script does what Boost's
# `b2 headers` does (one boost/ tree, copied instead of linked) and drops docs, tests and examples
# like LibreOffice's external/boost/repack_tarball.sh. The result is reproducible.
#   make-boost-tarball.sh ORIG.tar.xz OUTDIR      ->  OUTDIR/boost_1_90_0.tar.xz
set -Eeuo pipefail
orig=${1:?usage: make-boost-tarball.sh boost1.90_1.90.0.orig.tar.xz OUTDIR}; out=${2:?}
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
mkdir -p "$t/boost_1_90_0"
tar -xJf "$orig" -C "$t/boost_1_90_0" --strip-components=1
cd "$t/boost_1_90_0"
mkdir -p boost
for inc in libs/*/include/boost libs/*/*/include/boost; do
  [ -d "$inc" ] && cp -a "$inc"/. boost/
done
find . \( -name doc -o -name test -o -name example -o -name examples -o -name bench \) -type d -prune -exec rm -rf {} +
cd "$t"
LC_ALL=C tar -c --format=gnu --sort=name --owner=0 --group=0 --mode=go=rX,u=rwX \
  --mtime='2025-12-01 00:00Z' boost_1_90_0 | xz -6 -T1 > "$out/boost_1_90_0.tar.xz"
sha256sum "$out/boost_1_90_0.tar.xz"
