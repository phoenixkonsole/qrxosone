#!/usr/bin/env bash
# Writes patches/libreoffice-26.8.3.1-aros64.patch from a work tree. The tree must be a git
# repository whose first commit is the unpacked original (prepare.sh, then
#   git init && git add -A && git commit -m orig).
# Only the files of the port go into the patch, never build output: the changed tracked files and
# the new files below the paths in NEW.
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
cd "$LO_SRC"
NEW=(bridges/source/cpp_uno/gcc3_aros_m68k64 vcl/aros vcl/vcl.common.component.aros
     solenv/gbuild/platform/AROS_M68K64_GCC.mk solenv/gbuild/platform/aros
     external/boost/boost-aros.patch.0 external/epoxy/epoxy-aros.patch
     external/icu/icu4c-aros.patch.1 external/liborcus/orcus-aros.patch.1
     external/redland/raptor/raptor-aros.patch.1 sal/osl/unx/arosexe.c)
git add -N "${NEW[@]}"
# tracked changes, minus what configure and autogen write
git diff --no-color --no-ext-diff -- . ':(exclude)configure' ':(exclude)config_host*' \
    ':(exclude)config_build*' ':(exclude)autogen.lastrun*' > "$LO_TOOLS/patches/libreoffice-$LO_VERSION-aros64.patch"
git reset -q -- "${NEW[@]}"
grep -c '^diff --git' "$LO_TOOLS/patches/libreoffice-$LO_VERSION-aros64.patch" | sed 's/$/ files in the patch/'
