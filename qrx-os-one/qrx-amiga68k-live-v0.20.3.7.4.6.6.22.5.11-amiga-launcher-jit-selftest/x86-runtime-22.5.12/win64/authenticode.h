/* QRX OS One - qrx-win64: Authenticode signatures of PE files, as far as programs read them:
 * the signer's certificate out of the PKCS#7 SignedData in the security directory, and
 * SHA-1/SHA-256 for certificate hashes. The signature itself is not verified cryptographically. */
#ifndef QRX_AUTHENTICODE_H
#define QRX_AUTHENTICODE_H
#include <stdint.h>
#include <stddef.h>

/* the DER of the signer's certificate of the PE file at host path; malloc'd, NULL if unsigned */
uint8_t *ac_signer_cert(const char *path, size_t *len);
void ac_sha1(const uint8_t *d, size_t n, uint8_t out[20]);
void ac_sha256(const uint8_t *d, size_t n, uint8_t out[32]);

#endif
