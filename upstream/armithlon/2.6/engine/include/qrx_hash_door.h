/* Service 15 of the 68100EC64 board: the block functions of MD5, SHA-1, SHA-256 and SHA-512 on the host
 * (OpenSSL's md5/sha1/sha256/sha512_block_data_order on QRX OS One 64; ARES AV hashes every file it scans,
 * tools/aresav). The guest keeps its hash state; the host reads it from guest RAM, runs the compression
 * function over whole 64- or 128-byte blocks of the guest's data and writes the state back. The state is
 * the start of OpenSSL's context in the guest's byte order (big endian): MD5 A..D and SHA-1 h0..h4 and
 * SHA-256 h[8] as 32-bit words, SHA-512 h[8] as 64-bit words. Each EC64 core's host thread computes its
 * own calls, so the guest's threads stay parallel.
 *
 * Request block (big endian 32-bit words, as the other services): [0] 15, [3] the operation,
 *  op 1 (INFO):   [12] the version (1), [13] a mask of the algorithms (1 << alg)
 *  op 2 (BLOCKS): [4] alg (1 MD5, 2 SHA-1, 3 SHA-256, 4 SHA-512), [5..6] the state's address (high, low
 *                 word), [7..8] the data's address, [9] the number of blocks, [12] result: 0 done, else
 *                 not done (the guest computes it itself) */
#ifndef QRX_HASH_DOOR_H
#define QRX_HASH_DOOR_H
#include <stdint.h>
#define QRX_HASH_SERVICE 15u
#define QRX_HASH_OP_INFO 1u
#define QRX_HASH_OP_BLOCKS 2u
#define QRX_HASH_MD5 1u
#define QRX_HASH_SHA1 2u
#define QRX_HASH_SHA256 3u
#define QRX_HASH_SHA512 4u
#define QRX_HASH_REQUEST_WORDS 16u
void qrx_hash_door_call(uint8_t *ram, uint64_t ram_size, uint8_t *q);
int qrx_hash_door_available(void);
/* the compression functions on host-order state words (also for the tests) */
void qrx_md5_blocks(uint32_t s[4], const uint8_t *p, uint64_t n);
void qrx_sha1_blocks(uint32_t s[5], const uint8_t *p, uint64_t n);
void qrx_sha256_blocks(uint32_t s[8], const uint8_t *p, uint64_t n);
void qrx_sha512_blocks(uint64_t s[8], const uint8_t *p, uint64_t n);
#endif
