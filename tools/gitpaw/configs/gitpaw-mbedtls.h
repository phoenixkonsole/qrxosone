/* mbedTLS configuration additions for GitPaw (MBEDTLS_USER_CONFIG_FILE): a TLS client for git
 * over https and the GitHub API. Smaller and faster on the 68100EC64: no server side, no DTLS,
 * no SSL session cache server, no self tests. Entropy comes from the host (qrx_host_random) on
 * QRX OS One 64, see server/tls_platform.c. */
#undef MBEDTLS_SSL_SRV_C
#undef MBEDTLS_SSL_PROTO_DTLS
#undef MBEDTLS_SSL_DTLS_ANTI_REPLAY
#undef MBEDTLS_SSL_DTLS_HELLO_VERIFY
#undef MBEDTLS_SSL_DTLS_CLIENT_PORT_REUSE
#undef MBEDTLS_SSL_DTLS_CONNECTION_ID
#undef MBEDTLS_SSL_COOKIE_C
#undef MBEDTLS_SSL_CACHE_C
#undef MBEDTLS_SELF_TEST
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_NET_C
#if defined(__QRX_AROS64__)
/* no /dev/urandom and no getrandom(): the platform entropy source is the host door */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
/* AROS does not define __unix__: mbedtls_ms_time comes from server/tls_platform.c */
#define MBEDTLS_PLATFORM_MS_TIME_ALT
#endif
