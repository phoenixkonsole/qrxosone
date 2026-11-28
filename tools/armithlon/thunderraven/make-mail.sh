#!/bin/sh
# make in ThunderRaven's objdir (configure-mail.sh) with the toolchain environment
. "$(cd "$(dirname "$0")" && pwd)/env.sh"
cd "$O/gecko/obj-mail"
exec make -j"$(nproc)" -k "$@"
