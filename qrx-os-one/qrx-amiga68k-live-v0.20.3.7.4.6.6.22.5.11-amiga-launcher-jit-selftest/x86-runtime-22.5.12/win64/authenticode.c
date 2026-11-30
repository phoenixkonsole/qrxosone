/* QRX OS One - qrx-win64: Authenticode (see authenticode.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "authenticode.h"

/* ---- DER: tag, length, contents */
typedef struct { const uint8_t *p; size_t n; } der;
static int der_next(der *in, uint8_t *tag, der *val, der *whole)
{
    size_t len, hdr = 2, i;
    if (in->n < 2) return 0;
    *tag = in->p[0];
    len = in->p[1];
    if (len & 0x80) {
        size_t k = len & 0x7F;
        if (!k || k > 4 || in->n < 2 + k) return 0;
        for (len = 0, i = 0; i < k; i++) len = (len << 8) | in->p[2 + i];
        hdr = 2 + k;
    }
    if (in->n < hdr + len) return 0;
    if (whole) { whole->p = in->p; whole->n = hdr + len; }
    val->p = in->p + hdr; val->n = len;
    in->p += hdr + len; in->n -= hdr + len;
    return 1;
}
static int der_eq(der a, der b) { return a.n == b.n && !memcmp(a.p, b.p, a.n); }

uint8_t *ac_signer_cert(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t h[1024], *blob = NULL, *out = NULL, tag;
    uint32_t pe, dir_off, dir_size, opt;
    der ci, v, sd, it, certs, signers, si, sid, issuer, serial, whole;
    int found = 0;
    if (!f) return NULL;
    if (fread(h, 1, sizeof h, f) < 0x200 || h[0] != 'M' || h[1] != 'Z') goto done;
    pe = (uint32_t)h[60] | (uint32_t)h[61] << 8 | (uint32_t)h[62] << 16 | (uint32_t)h[63] << 24;
    if (pe + 0x100 > sizeof h) goto done;
    opt = pe + 24;
    {   int plus = h[opt] == 0x0B && h[opt + 1] == 0x02;
        uint32_t d = opt + (plus ? 112 : 96) + 4 * 8;               /* data directory 4: security (a file offset) */
        dir_off = (uint32_t)h[d] | (uint32_t)h[d + 1] << 8 | (uint32_t)h[d + 2] << 16 | (uint32_t)h[d + 3] << 24;
        dir_size = (uint32_t)h[d + 4] | (uint32_t)h[d + 5] << 8 | (uint32_t)h[d + 6] << 16 | (uint32_t)h[d + 7] << 24; }
    if (!dir_off || dir_size < 8 || dir_size > (16u << 20) || !(blob = (uint8_t *)malloc(dir_size))) goto done;
    if (fseek(f, (long)dir_off, SEEK_SET) || fread(blob, 1, dir_size, f) != dir_size) goto done;
    /* WIN_CERTIFICATE: length, revision, type (2 = PKCS#7), then ContentInfo */
    ci.p = blob + 8; ci.n = dir_size - 8;
    if (!der_next(&ci, &tag, &v, NULL) || tag != 0x30) goto done;    /* ContentInfo */
    ci = v;
    if (!der_next(&ci, &tag, &v, NULL) || tag != 0x06) goto done;    /* signedData OID */
    if (!der_next(&ci, &tag, &v, NULL) || tag != 0xA0) goto done;    /* [0] EXPLICIT */
    sd = v;
    if (!der_next(&sd, &tag, &v, NULL) || tag != 0x30) goto done;    /* SignedData */
    sd = v;
    der_next(&sd, &tag, &v, NULL);                                    /* version */
    der_next(&sd, &tag, &v, NULL);                                    /* digestAlgorithms */
    der_next(&sd, &tag, &v, NULL);                                    /* encapContentInfo */
    certs.p = NULL; certs.n = 0; signers.p = NULL; signers.n = 0;
    while (sd.n && der_next(&sd, &tag, &v, NULL)) {
        if (tag == 0xA0) certs = v;                                    /* certificates [0] IMPLICIT */
        else if (tag == 0x31) signers = v;                             /* signerInfos */
    }
    if (!certs.p || !signers.p) goto done;
    if (!der_next(&signers, &tag, &si, NULL) || tag != 0x30) goto done;
    der_next(&si, &tag, &v, NULL);                                    /* version */
    if (!der_next(&si, &tag, &sid, NULL) || tag != 0x30) goto done;  /* IssuerAndSerialNumber */
    if (!der_next(&sid, &tag, &issuer, &whole)) goto done;
    issuer = whole;
    if (!der_next(&sid, &tag, &serial, NULL) || tag != 0x02) goto done;
    it = certs;
    while (it.n && !found) {                                          /* the certificate with that issuer and serial */
        der cert, tbs, c_serial, c_issuer, x;
        uint8_t t2;
        if (!der_next(&it, &tag, &cert, &whole) || tag != 0x30) break;
        tbs = cert;
        if (!der_next(&tbs, &t2, &x, NULL) || t2 != 0x30) continue;
        tbs = x;
        if (tbs.n && tbs.p[0] == 0xA0) der_next(&tbs, &t2, &x, NULL); /* [0] version */
        if (!der_next(&tbs, &t2, &c_serial, NULL)) continue;
        der_next(&tbs, &t2, &x, NULL);                                /* signature algorithm */
        if (!der_next(&tbs, &t2, &x, &c_issuer)) continue;
        if (der_eq(c_serial, serial) && der_eq(c_issuer, issuer) && (out = (uint8_t *)malloc(whole.n))) {
            memcpy(out, whole.p, whole.n); *len = whole.n; found = 1;
        }
    }
done:
    free(blob);
    fclose(f);
    return out;
}

/* ---- SHA-1 */
#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
void ac_sha1(const uint8_t *d, size_t n, uint8_t out[20])
{
    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    size_t total = ((n + 8) / 64 + 1) * 64, i, j;
    uint8_t *m = (uint8_t *)calloc(1, total);
    uint64_t bits = (uint64_t)n * 8;
    if (!m) { memset(out, 0, 20); return; }
    memcpy(m, d, n); m[n] = 0x80;
    for (i = 0; i < 8; i++) m[total - 1 - i] = (uint8_t)(bits >> (8 * i));
    for (i = 0; i < total; i += 64) {
        uint32_t w[80], a = h[0], b = h[1], c = h[2], dd = h[3], e = h[4], t;
        for (j = 0; j < 16; j++) w[j] = (uint32_t)m[i + j * 4] << 24 | (uint32_t)m[i + j * 4 + 1] << 16 | (uint32_t)m[i + j * 4 + 2] << 8 | m[i + j * 4 + 3];
        for (j = 16; j < 80; j++) w[j] = ROL(w[j - 3] ^ w[j - 8] ^ w[j - 14] ^ w[j - 16], 1);
        for (j = 0; j < 80; j++) {
            uint32_t f, k;
            if (j < 20) { f = (b & c) | (~b & dd); k = 0x5A827999; }
            else if (j < 40) { f = b ^ c ^ dd; k = 0x6ED9EBA1; }
            else if (j < 60) { f = (b & c) | (b & dd) | (c & dd); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ dd; k = 0xCA62C1D6; }
            t = ROL(a, 5) + f + e + k + w[j]; e = dd; dd = c; c = ROL(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += dd; h[4] += e;
    }
    for (i = 0; i < 5; i++) { out[i * 4] = (uint8_t)(h[i] >> 24); out[i * 4 + 1] = (uint8_t)(h[i] >> 16); out[i * 4 + 2] = (uint8_t)(h[i] >> 8); out[i * 4 + 3] = (uint8_t)h[i]; }
    free(m);
}
/* ---- SHA-256 */
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
void ac_sha256(const uint8_t *d, size_t n, uint8_t out[32])
{
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
        0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
    uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    size_t total = ((n + 8) / 64 + 1) * 64, i, j;
    uint8_t *m = (uint8_t *)calloc(1, total);
    uint64_t bits = (uint64_t)n * 8;
    if (!m) { memset(out, 0, 32); return; }
    memcpy(m, d, n); m[n] = 0x80;
    for (i = 0; i < 8; i++) m[total - 1 - i] = (uint8_t)(bits >> (8 * i));
    for (i = 0; i < total; i += 64) {
        uint32_t w[64], v[8], t1, t2;
        for (j = 0; j < 16; j++) w[j] = (uint32_t)m[i + j * 4] << 24 | (uint32_t)m[i + j * 4 + 1] << 16 | (uint32_t)m[i + j * 4 + 2] << 8 | m[i + j * 4 + 3];
        for (j = 16; j < 64; j++) w[j] = (ROR(w[j - 2], 17) ^ ROR(w[j - 2], 19) ^ (w[j - 2] >> 10)) + w[j - 7] + (ROR(w[j - 15], 7) ^ ROR(w[j - 15], 18) ^ (w[j - 15] >> 3)) + w[j - 16];
        for (j = 0; j < 8; j++) v[j] = h[j];
        for (j = 0; j < 64; j++) {
            t1 = v[7] + (ROR(v[4], 6) ^ ROR(v[4], 11) ^ ROR(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[j] + w[j];
            t2 = (ROR(v[0], 2) ^ ROR(v[0], 13) ^ ROR(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1; v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
        }
        for (j = 0; j < 8; j++) h[j] += v[j];
    }
    for (i = 0; i < 8; i++) { out[i * 4] = (uint8_t)(h[i] >> 24); out[i * 4 + 1] = (uint8_t)(h[i] >> 16); out[i * 4 + 2] = (uint8_t)(h[i] >> 8); out[i * 4 + 3] = (uint8_t)h[i]; }
    free(m);
}
