# Mbed TLS 3.6 (LTS): the TLS of curl (preset updates, Prusa Connect, printer hosts over HTTPS).
# Entropy: the host's (arc4random_buf of libqrxaroscompat) through MBEDTLS_ENTROPY_HARDWARE_ALT
# (patch). Root certificates from APPS:pawslic3/share/ca-certificates (package-appstore.sh).
cmake_build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE=-DNDEBUG -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF \
  -DUSE_SHARED_MBEDTLS_LIBRARY=OFF -DUSE_STATIC_MBEDTLS_LIBRARY=ON -DMBEDTLS_FATAL_WARNINGS=OFF
