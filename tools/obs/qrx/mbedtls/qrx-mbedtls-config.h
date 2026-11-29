/* mbedTLS 3.6 for QRX OS One 64 (MBEDTLS_USER_CONFIG_FILE, after include/mbedtls/mbedtls_config.h):
 * entropy from the host (arc4random_buf of libqrxaroscompat, entropy_aros.c), no /dev/urandom. */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
/* no x86 or Arm assembly on m68k64 */
#undef MBEDTLS_AESNI_C
#undef MBEDTLS_AESCE_C
#undef MBEDTLS_PADLOCK_C
#undef MBEDTLS_HAVE_ASM
/* no PSA storage of keys in files */
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C
/* milliseconds from the board's clock (entropy_aros.c) */
#define MBEDTLS_PLATFORM_MS_TIME_ALT
