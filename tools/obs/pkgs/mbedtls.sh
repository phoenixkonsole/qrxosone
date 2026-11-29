# mbedTLS 3.6.7 (RTMPS in obs-outputs, HTTPS in curl): static, with the host's entropy
# (qrx/mbedtls: user config and mbedtls_hardware_poll). Apache-2.0 OR GPL-2.0-or-later.
Q="$OBS_TOOLS/qrx/mbedtls"
cmake_build -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
  -DUSE_STATIC_MBEDTLS_LIBRARY=ON -DMBEDTLS_FATAL_WARNINGS=OFF -DGEN_FILES=OFF \
  -DCMAKE_C_FLAGS="$OBS_OPT_CFLAGS -DMBEDTLS_USER_CONFIG_FILE='\"$Q/qrx-mbedtls-config.h\"'"
"$CROSS/m68k64-aros-cc" $OBS_OPT_CFLAGS -c "$Q/entropy_aros.c" -o "$B/entropy_aros.o"
"$CROSS/m68k64-aros-ar" rs "$OBS_STAGE/lib/libmbedcrypto.a" "$B/entropy_aros.o"
# every program including mbedtls/ must see the same configuration
cp "$Q/qrx-mbedtls-config.h" "$OBS_STAGE/include/mbedtls/qrx-mbedtls-config.h"
sed -i 's|^#ifndef MBEDTLS_BUILD_INFO_H$|#ifndef MBEDTLS_USER_CONFIG_FILE\n#define MBEDTLS_USER_CONFIG_FILE "mbedtls/qrx-mbedtls-config.h"\n#endif\n&|' "$OBS_STAGE/include/mbedtls/build_info.h"
