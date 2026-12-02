/* Service 15 (qrx_hash_door.c): the compression functions against standard test vectors (RFC 1321,
 * FIPS 180-4 examples) and a 1999-byte message, whole digests with padding done here; then the service
 * itself on a state in guest byte order. The expected digests come from Python's hashlib. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "qrx_hash_door.h"

static const char *msg(int i, size_t *len)
{
    static char big[1999];
    switch (i) {
    case 0: *len = 0; return "";
    case 1: *len = 3; return "abc";
    case 2: *len = 56; return "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    default: memset(big, 'a', 1000); memset(big + 1000, 'b', 999); *len = 1999; return big;
    }
}
static const struct { int m; size_t len; const char *hex[4]; } want[] = {
    { 0, 0, { "d41d8cd98f00b204e9800998ecf8427e", "da39a3ee5e6b4b0d3255bfef95601890afd80709", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e" } },
    { 1, 3, { "900150983cd24fb0d6963f7d28e17f72", "a9993e364706816aba3e25717850c26c9cd0d89d", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f" } },
    { 2, 56, { "8215ef0796a20bcaaae116d3876c664a", "84983e441c3bd26ebaae4aa1f95129e5e54670f1", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", "204a8fc6dda82f0a0ced7beb8e08a41657c16ef468b228a8279be331a703c33596fd15c13b1b07f9aa1d3bea57789ca031ad85c7a71dd70354ec631238ca3445" } },
    { 3, 1999, { "97c7bc586e85dc610424650b33d4874e", "698c5b26dd8d3f218b194ac393a05107cdc5d566", "7c810db14830c665f3fe96ce548d04fa5ed8b1965455c39af96eecc9b94ef7a2", "d99a69442224940c274cd3a46bcd2dab9d7cb297144a9fb4f9a9d36261cb5a7bcf14cd9c247dad5d430c241c016192b8616b0282b325ae0e79e5cad1a39948d8" } },
};
/* full digest: padding as each algorithm wants it, then the block function */
static void digest(int alg, const unsigned char *m, size_t len, char *hex)
{
    unsigned char buf[4096];
    size_t bs = alg == 3 ? 128 : 64, lenfield = alg == 3 ? 16 : 8;
    size_t n = len + 1 + lenfield; n = (n + bs - 1) / bs * bs;
    memset(buf, 0, n); memcpy(buf, m, len); buf[len] = 0x80;
    unsigned long long bits = (unsigned long long)len * 8;
    for (int i = 0; i < 8; i++) {
        if (alg == 0) buf[n - 8 + i] = (unsigned char)(bits >> (8 * i));          /* MD5: little endian */
        else buf[n - 1 - i] = (unsigned char)(bits >> (8 * i));
    }
    if (alg == 0) {
        uint32_t s[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
        qrx_md5_blocks(s, buf, n / 64);
        for (int i = 0; i < 16; i++) sprintf(hex + 2 * i, "%02x", (unsigned)(s[i / 4] >> (8 * (i % 4))) & 255);
    } else if (alg == 1) {
        uint32_t s[5] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 };
        qrx_sha1_blocks(s, buf, n / 64);
        for (int i = 0; i < 5; i++) sprintf(hex + 8 * i, "%08x", s[i]);
    } else if (alg == 2) {
        uint32_t s[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
        qrx_sha256_blocks(s, buf, n / 64);
        for (int i = 0; i < 8; i++) sprintf(hex + 8 * i, "%08x", s[i]);
    } else {
        uint64_t s[8] = { 0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                          0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL };
        qrx_sha512_blocks(s, buf, n / 128);
        for (int i = 0; i < 8; i++) sprintf(hex + 16 * i, "%016llx", (unsigned long long)s[i]);
    }
}
static void be32w(unsigned char *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
int main(void)
{
    int bad = 0;
    for (size_t t = 0; t < sizeof want / sizeof want[0]; t++)
        for (int a = 0; a < 4; a++) {
            size_t len; const char *m = msg(want[t].m, &len);
            char hex[129] = {0};
            digest(a, (const unsigned char *)m, len, hex);
            if (strcmp(hex, want[t].hex[a])) { printf("FAIL msg %d alg %d: %s\n", want[t].m, a, hex); bad++; }
        }
    /* the service: SHA-256 of "abc" (one padded block) with the state in guest order */
    unsigned char ram[1024] = {0}, q[64] = {0};
    static const uint32_t iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    for (int i = 0; i < 8; i++) be32w(ram + 256 + 4 * i, iv[i]);
    memcpy(ram + 512, "abc", 3); ram[515] = 0x80; ram[512 + 63] = 24;
    be32w(q, QRX_HASH_SERVICE); be32w(q + 12, QRX_HASH_OP_BLOCKS); be32w(q + 16, QRX_HASH_SHA256);
    be32w(q + 24, 256); be32w(q + 32, 512); be32w(q + 36, 1);
    qrx_hash_door_call(ram, sizeof ram, q);
    char hex[65];
    for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", ram[256 + i]);
    if (q[51] != 0 || strcmp(hex, want[1].hex[2])) { printf("FAIL service: %s\n", hex); bad++; }
    /* out of range: refused, nothing written */
    be32w(q + 36, 100);
    qrx_hash_door_call(ram, sizeof ram, q);
    if (q[51] == 0) { printf("FAIL: a request past the end of RAM was done\n"); bad++; }
    printf(bad ? "hash door: %d failures\n" : "hash door: all MD5, SHA-1, SHA-256, SHA-512 vectors and the service pass\n", bad);
    return bad != 0;
}
