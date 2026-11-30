/* mbedtls_hardware_poll for QRX OS One 64: random bytes of the host (the 68100EC64 board's host
 * door, through libqrxaroscompat's arc4random_buf). Apache-2.0 OR GPL-2.0-or-later, as mbedTLS. */
#include <stddef.h>
#include <string.h>

extern void arc4random_buf(void *buf, size_t n);

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
	(void)data;
	arc4random_buf(output, len);
	*olen = len;
	return 0;
}

/* mbedtls_ms_time: the 68100EC64 board's monotonic microsecond clock ($300) */
#include <stdint.h>
typedef int64_t mbedtls_ms_time_t;
mbedtls_ms_time_t mbedtls_ms_time(void)
{
	return (mbedtls_ms_time_t)(*(volatile uint64_t *)(0xFFFFFFFF00000000UL + 0x300) / 1000u);
}
