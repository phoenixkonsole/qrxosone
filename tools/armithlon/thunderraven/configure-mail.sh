#!/bin/sh
# configure (or build with "build") ThunderRaven for QRX OS One 64
. "$(cd "$(dirname "$0")" && pwd)/env.sh"
cd "${QRX_TB_SRC:-$O/gecko/thunderbird-153.8.0}"
exec ./mach ${1:-configure}
