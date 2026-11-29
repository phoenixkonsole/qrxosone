/*
 * mbedTLS platform functions for QRX OS One 64 (configs/pawhub-mbedtls.h):
 *  - entropy from the host (qrx_host_random, the board's host door; libqrxaroscompat)
 *  - mbedtls_ms_time from the AROS clock (AROS does not define __unix__)
 */
#ifdef __AROS__
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <sys/time.h>
#include <mbedtls/platform_time.h>

int qrx_host_random(void *buf, size_t n);

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    (void)data;
    if (qrx_host_random(output, len)) { *olen = 0; return -1; }
    *olen = len;
    return 0;
}

mbedtls_ms_time_t mbedtls_ms_time(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (mbedtls_ms_time_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}
#endif
