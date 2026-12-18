/*
 * QRX OS One - qrx-win32: the part of CryptoAPI (advapi32) that programs use to check a
 * signature or a checksum: the Base/Enhanced RSA provider with MD5 and SHA-1 hashes, RSA public
 * keys imported from a PUBLICKEYBLOB and CryptVerifySignature (PKCS #1 v1.5), plus
 * CryptGenRandom.  The check is done for real: a signature that does not match fails with
 * NTE_BAD_SIGNATURE, as on Windows (ReflexiveArcade's game wrapper checks its files this way).
 * Private keys, encryption and key containers are not provided.
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "qrxwin.h"

#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define FN(name) static uint32_t name(qwin *w, uint32_t *a)

/* ---- MD5 (RFC 1321) and SHA-1 (FIPS 180-1) ---- */
typedef struct { uint32_t alg, h[5]; uint64_t len; uint8_t buf[64]; int used, done; uint8_t out[20]; } qhash;

static uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
static void md5_block(uint32_t *h, const uint8_t *p)
{
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
    static const int R[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };
    uint32_t m[16], A = h[0], B = h[1], Cc = h[2], D = h[3], f, t;
    int i, g;
    for (i = 0; i < 16; i++) m[i] = (uint32_t)p[i * 4] | (uint32_t)p[i * 4 + 1] << 8 | (uint32_t)p[i * 4 + 2] << 16 | (uint32_t)p[i * 4 + 3] << 24;
    for (i = 0; i < 64; i++) {
        if (i < 16) { f = (B & Cc) | (~B & D); g = i; }
        else if (i < 32) { f = (D & B) | (~D & Cc); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = B ^ Cc ^ D; g = (3 * i + 5) & 15; }
        else { f = Cc ^ (B | ~D); g = (7 * i) & 15; }
        t = D; D = Cc; Cc = B;
        B = B + rol(A + f + K[i] + m[g], R[(i / 16) * 4 + (i & 3)]);
        A = t;
    }
    h[0] += A; h[1] += B; h[2] += Cc; h[3] += D;
}
static void sha1_block(uint32_t *h, const uint8_t *p)
{
    uint32_t W[80], A = h[0], B = h[1], Cc = h[2], D = h[3], E = h[4], f, k, t;
    int i;
    for (i = 0; i < 16; i++) W[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (i = 16; i < 80; i++) W[i] = rol(W[i - 3] ^ W[i - 8] ^ W[i - 14] ^ W[i - 16], 1);
    for (i = 0; i < 80; i++) {
        if (i < 20) { f = (B & Cc) | (~B & D); k = 0x5A827999; }
        else if (i < 40) { f = B ^ Cc ^ D; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (B & Cc) | (B & D) | (Cc & D); k = 0x8F1BBCDC; }
        else { f = B ^ Cc ^ D; k = 0xCA62C1D6; }
        t = rol(A, 5) + f + E + k + W[i];
        E = D; D = Cc; Cc = rol(B, 30); B = A; A = t;
    }
    h[0] += A; h[1] += B; h[2] += Cc; h[3] += D; h[4] += E;
}
static int hash_size(const qhash *s) { return s->alg == 0x8003 ? 16 : 20; }
static void hash_init(qhash *s, uint32_t alg)
{
    memset(s, 0, sizeof(*s));
    s->alg = alg;
    s->h[0] = 0x67452301; s->h[1] = 0xEFCDAB89; s->h[2] = 0x98BADCFE; s->h[3] = 0x10325476; s->h[4] = 0xC3D2E1F0;
}
static void hash_block(qhash *s) { if (s->alg == 0x8003) md5_block(s->h, s->buf); else sha1_block(s->h, s->buf); }
static void hash_byte(qhash *s, uint8_t b) { s->buf[s->used++] = b; s->len++; if (s->used == 64) { hash_block(s); s->used = 0; } }
static void hash_final(qhash *s)
{
    uint64_t bits = s->len * 8;
    int i;
    if (s->done) return;
    s->buf[s->used++] = 0x80;
    if (s->used > 56) { while (s->used < 64) s->buf[s->used++] = 0; hash_block(s); s->used = 0; }
    while (s->used < 56) s->buf[s->used++] = 0;
    for (i = 0; i < 8; i++) s->buf[56 + i] = (uint8_t)(s->alg == 0x8003 ? bits >> (8 * i) : bits >> (56 - 8 * i));
    hash_block(s);
    for (i = 0; i < hash_size(s); i++)
        s->out[i] = (uint8_t)(s->alg == 0x8003 ? s->h[i / 4] >> (8 * (i & 3)) : s->h[i / 4] >> (24 - 8 * (i & 3)));
    s->done = 1;
}

/* ---- RSA public operation on little-endian numbers, moduli of up to 2048 bits ---- */
#define BN 130                                   /* 32-bit words, room for a product */
typedef struct { uint32_t d[BN]; } bn;
static int bn_bits(const bn *x) { int i, b; for (i = BN - 1; i >= 0; i--) if (x->d[i]) { for (b = 31; !(x->d[i] >> b); b--); return i * 32 + b + 1; } return 0; }
static int bn_cmp(const bn *x, const bn *y) { int i; for (i = BN - 1; i >= 0; i--) if (x->d[i] != y->d[i]) return x->d[i] < y->d[i] ? -1 : 1; return 0; }
static void bn_sub(bn *x, const bn *y) { uint64_t br = 0; int i; for (i = 0; i < BN; i++) { uint64_t t = (uint64_t)x->d[i] - y->d[i] - br; x->d[i] = (uint32_t)t; br = (t >> 63) & 1; } }
static void bn_shl1(bn *x) { int i; for (i = BN - 1; i > 0; i--) x->d[i] = x->d[i] << 1 | x->d[i - 1] >> 31; x->d[0] <<= 1; }
/* r = x mod m by shift and subtract, one bit of x at a time */
static void bn_mod(bn *r, const bn *x, const bn *m)
{
    int i, n = bn_bits(x);
    memset(r, 0, sizeof(*r));
    for (i = n - 1; i >= 0; i--) {
        bn_shl1(r);
        r->d[0] |= (x->d[i / 32] >> (i % 32)) & 1;
        if (bn_cmp(r, m) >= 0) bn_sub(r, m);
    }
}
static void bn_mulmod(bn *r, const bn *x, const bn *y, const bn *m)
{
    bn p;
    int i, j;
    memset(&p, 0, sizeof(p));
    for (i = 0; i < BN / 2; i++) {
        uint64_t c = 0;
        if (!x->d[i]) continue;
        for (j = 0; j < BN / 2; j++) { uint64_t t = (uint64_t)x->d[i] * y->d[j] + p.d[i + j] + c; p.d[i + j] = (uint32_t)t; c = t >> 32; }
        p.d[i + BN / 2] = (uint32_t)c;
    }
    bn_mod(r, &p, m);
}
static void bn_powmod(bn *r, const bn *b, uint32_t e, const bn *m)
{
    bn x = *b, t;
    int i;
    memset(r, 0, sizeof(*r)); r->d[0] = 1;
    for (i = 31; i >= 0; i--) {
        bn_mulmod(&t, r, r, m); *r = t;
        if ((e >> i) & 1) { bn_mulmod(&t, r, &x, m); *r = t; }
    }
}

/* ---- handles ---- */
typedef struct { int used; uint32_t bits, e; bn n; } qkey;
#define NHASH 16
#define NKEY 16
static qhash g_hash[NHASH];
static int g_hash_used[NHASH];
static qkey g_key[NKEY];
#define PROV_HANDLE 0x00C70001u
#define HASH_BASE 0x00C71000u
#define KEY_BASE 0x00C72000u
static qhash *hash_of(uint32_t h) { uint32_t i = h - HASH_BASE; return i < NHASH && g_hash_used[i] ? &g_hash[i] : NULL; }
static qkey *key_of(uint32_t h) { uint32_t i = h - KEY_BASE; return i < NKEY && g_key[i].used ? &g_key[i] : NULL; }
static uint32_t fail(qwin *w, uint32_t e) { w->last_error = e; return 0; }

/* CryptAcquireContext(phProv, container, provider, type, flags): one provider for everything */
FN(cr_AcquireContext) { if (!a[0]) return fail(w, 87); WR32(a[0], PROV_HANDLE); return 1; }
FN(cr_ReleaseContext) { (void)w; (void)a; return 1; }
/* CryptCreateHash(prov, alg, key, flags, phHash): CALG_MD5 0x8003, CALG_SHA1 0x8004 */
FN(cr_CreateHash) {
    int i;
    if (a[1] != 0x8003 && a[1] != 0x8004) return fail(w, 0x80090008u);           /* NTE_BAD_ALGID */
    for (i = 0; i < NHASH && g_hash_used[i]; i++);
    if (i == NHASH || !a[4]) return fail(w, 8);
    g_hash_used[i] = 1; hash_init(&g_hash[i], a[1]);
    WR32(a[4], HASH_BASE + (uint32_t)i);
    return 1;
}
FN(cr_HashData) {
    qhash *s = hash_of(a[0]);
    uint32_t i;
    if (!s) return fail(w, 6);
    if (s->done) return fail(w, 0x80090003u);                                       /* NTE_BAD_HASH_STATE */
    for (i = 0; i < a[2]; i++) hash_byte(s, x86_rd8(C, a[1] + i));
    if (getenv("QRX_CRYPT_DUMP")) { FILE *f = fopen(getenv("QRX_CRYPT_DUMP"), "ab"); if (f) { for (i = 0; i < a[2]; i++) fputc(x86_rd8(C, a[1] + i), f); fclose(f); } }
    return 1;
}
/* CryptGetHashParam(hash, param, data, plen, flags): HP_ALGID 1, HP_HASHVAL 2, HP_HASHSIZE 4 */
FN(cr_GetHashParam) {
    qhash *s = hash_of(a[0]);
    uint32_t n, i;
    if (!s || !a[3]) return fail(w, 6);
    if (a[1] == 2) {
        n = (uint32_t)hash_size(s);
        if (a[2]) { if (RD32(a[3]) < n) { WR32(a[3], n); return fail(w, 234); } hash_final(s); for (i = 0; i < n; i++) x86_wr8(C, a[2] + i, s->out[i]); }
        WR32(a[3], n);
        return 1;
    }
    if (a[1] == 1 || a[1] == 4) { if (a[2]) WR32(a[2], a[1] == 1 ? s->alg : (uint32_t)hash_size(s)); WR32(a[3], 4); return 1; }
    return fail(w, 87);
}
FN(cr_DestroyHash) { uint32_t i = a[0] - HASH_BASE; if (i < NHASH) g_hash_used[i] = 0; (void)w; return 1; }
/* CryptImportKey(prov, blob, len, pubkey, flags, phKey): PUBLICKEYBLOB (6) with an RSA1 key */
FN(cr_ImportKey) {
    uint32_t b = a[1], bits, i, bytes;
    int k;
    if (!b || a[2] < 20 || x86_rd8(C, b) != 6 || RD32(b + 8) != 0x31415352u) return fail(w, 0x80090005u);   /* NTE_BAD_DATA */
    bits = RD32(b + 12); bytes = (bits + 7) / 8;
    if (bits < 256 || bits > 2048 || a[2] < 20 + bytes || !a[5]) return fail(w, 0x80090005u);   /* bn_mulmod: up to 2048 bits */
    for (k = 0; k < NKEY && g_key[k].used; k++);
    if (k == NKEY) return fail(w, 8);
    memset(&g_key[k], 0, sizeof(g_key[k]));
    g_key[k].used = 1; g_key[k].bits = bits; g_key[k].e = RD32(b + 16);
    for (i = 0; i < bytes; i++) g_key[k].n.d[i / 4] |= (uint32_t)x86_rd8(C, b + 20 + i) << (8 * (i & 3));
    WR32(a[5], KEY_BASE + (uint32_t)k);
    return 1;
}
FN(cr_DestroyKey) { uint32_t i = a[0] - KEY_BASE; if (i < NKEY) g_key[i].used = 0; (void)w; return 1; }
/* CryptVerifySignature(hash, sig, siglen, pubkey, description, flags): the signature is a
 * little-endian number; s^e mod n, read big-endian, must be 00 01 FF..FF 00 [DigestInfo] hash
 * (CRYPT_NOHASHOID 1 leaves the DigestInfo out). */
static uint32_t verify_sig(qwin *w, uint32_t *a, int wide_desc);
/* The description, when there is one, goes into the hash first as the Base Provider does it: as
   UTF-16 without its end (the A form widens it). The Reflexive Arcade wrapper signs its DLL so. */
FN(cr_VerifySignatureA) {
    qhash *s = hash_of(a[0]);
    uint32_t i;
    uint8_t ch;
    if (s && a[4] && !s->done) for (i = 0; (ch = x86_rd8(C, a[4] + i)) != 0 && i < 4096; i++) { hash_byte(s, ch); hash_byte(s, 0); }
    return verify_sig(w, a, 0);
}
FN(cr_VerifySignatureW) {
    qhash *s = hash_of(a[0]);
    uint32_t i;
    uint16_t ch;
    if (s && a[4] && !s->done) for (i = 0; (ch = x86_rd16(C, a[4] + 2 * i)) != 0 && i < 4096; i++) { hash_byte(s, (uint8_t)ch); hash_byte(s, (uint8_t)(ch >> 8)); }
    return verify_sig(w, a, 1);
}
static uint32_t verify_sig(qwin *w, uint32_t *a, int wide_desc) {
    (void)wide_desc;
    static const uint8_t md5_oid[] = { 0x30, 0x20, 0x30, 0x0c, 0x06, 0x08, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x02, 0x05, 0x05, 0x00, 0x04, 0x10 };
    static const uint8_t sha1_oid[] = { 0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00, 0x04, 0x14 };
    qhash *s = hash_of(a[0]);
    qkey *k = key_of(a[3]);
    bn sig, m;
    uint8_t em[512], want[512];
    uint32_t i, bytes, hl, ol, p;
    const uint8_t *oid;
    if (!s || !k) return fail(w, 6);
    bytes = (k->bits + 7) / 8;
    if (a[2] != bytes) return fail(w, 0x80090006u);                                  /* NTE_BAD_SIGNATURE */
    memset(&sig, 0, sizeof(sig));
    for (i = 0; i < bytes; i++) sig.d[i / 4] |= (uint32_t)x86_rd8(C, a[1] + i) << (8 * (i & 3));
    if (bn_cmp(&sig, &k->n) >= 0) return fail(w, 0x80090006u);
    bn_powmod(&m, &sig, k->e, &k->n);
    for (i = 0; i < bytes; i++) em[bytes - 1 - i] = (uint8_t)(m.d[i / 4] >> (8 * (i & 3)));
    hash_final(s);
    hl = (uint32_t)hash_size(s);
    oid = s->alg == 0x8003 ? md5_oid : sha1_oid;
    ol = (a[5] & 1) ? 0 : (s->alg == 0x8003 ? sizeof(md5_oid) : sizeof(sha1_oid));
    if (bytes < hl + ol + 11) return fail(w, 0x80090006u);
    p = bytes - hl - ol;
    want[0] = 0; want[1] = 1;
    for (i = 2; i < p - 1; i++) want[i] = 0xFF;
    want[p - 1] = 0;
    memcpy(want + p, oid, ol);
    memcpy(want + p + ol, s->out, hl);
    if (memcmp(em, want, bytes)) {
        if (w->verbose) {
            char t[1100]; uint32_t j;
            qw_log(w, "CryptVerifySignature: the signature does not match (%u bits, alg %x)", k->bits, s->alg);
            for (j = 0; j < bytes && j < 512; j++) sprintf(t + 2 * (j % 64), "%02x", em[j]), (j % 64 == 63 || j == bytes - 1) ? qw_log(w, "  got  %s", t) : (void)0;
            for (j = 0; j < bytes && j < 512; j++) sprintf(t + 2 * (j % 64), "%02x", want[j]), (j % 64 == 63 || j == bytes - 1) ? qw_log(w, "  want %s", t) : (void)0;
        } return fail(w, 0x80090006u); }
    return 1;
}
/* CryptGenRandom(prov, len, buffer) */
FN(cr_GenRandom) {
    uint32_t i;
    FILE *f = fopen("/dev/urandom", "rb");
    for (i = 0; i < a[1]; i++) x86_wr8(C, a[2] + i, (uint8_t)(f ? fgetc(f) : rand()));
    if (f) fclose(f);
    return 1;
}

/* ---- NT security: one user, member of the Administrators group ----
 * Setup programs on NT ask whether they may install: OpenProcessToken, GetTokenInformation
 * (TokenGroups) and EqualSid against S-1-5-32-544, or CheckTokenMembership, or IsUserAnAdmin.
 * The answer is yes, as for the owner of a Windows 2000/XP machine. SIDs live in guest memory. */
#define TOKEN_H 0x00C7A000u
static uint32_t sid_new(qwin *w, uint8_t ia, const uint32_t *sub, int n)
{
    uint32_t p = qw_alloc(w, 8u + 4u * (uint32_t)n), i;
    x86_wr8(C, p, 1); x86_wr8(C, p + 1, (uint8_t)n);
    for (i = 0; i < 5; i++) x86_wr8(C, p + 2 + i, 0);
    x86_wr8(C, p + 7, ia);
    for (i = 0; i < (uint32_t)n; i++) WR32(p + 8 + 4 * i, sub[i]);
    return p;
}
static uint32_t sid_len(qwin *w, uint32_t p) { return p ? 8u + 4u * x86_rd8(C, p + 1) : 0; }
static uint32_t g_sid_admins, g_sid_users, g_sid_everyone, g_sid_user;
static void sids(qwin *w)
{
    static const uint32_t adm[2] = { 32, 544 }, usr[2] = { 32, 545 }, ev[1] = { 0 }, me[5] = { 21, 1004336348u, 1177238915u, 682003330u, 1000 };
    if (g_sid_admins) return;
    g_sid_admins = sid_new(w, 5, adm, 2); g_sid_users = sid_new(w, 5, usr, 2);
    g_sid_everyone = sid_new(w, 1, ev, 1); g_sid_user = sid_new(w, 5, me, 5);
}
FN(sec_OpenProcessToken) { WR32(a[2], TOKEN_H); return 1; }
FN(sec_OpenThreadToken) { WR32(a[3], TOKEN_H); return 1; }
FN(sec_DuplicateToken) { WR32(a[2], TOKEN_H); return 1; }                       /* (token, level, out) */
FN(sec_DuplicateTokenEx) { WR32(a[5], TOKEN_H); return 1; }                     /* (.., out) */
FN(sec_ok) { (void)a; w->last_error = 0; return 1; }
FN(sec_LookupPrivilegeValue) { if (a[2]) { WR32(a[2], 20); WR32(a[2] + 4, 0); } return 1; }   /* any LUID will do */
/* GetTokenInformation(token, class, buf, len, retlen) */
FN(sec_GetTokenInformation) {
    uint32_t cls = a[1], buf = a[2], len = a[3], need, i;
    sids(w);
    switch (cls) {
    case 1: need = 8u + sid_len(w, g_sid_user); break;                     /* TokenUser */
    case 2: case 5: need = 4u + 3u * 8u; break;                            /* TokenGroups, TokenPrimaryGroup-ish */
    case 3: need = 4u + 12u; break;                                        /* TokenPrivileges: one */
    case 4: case 6: need = 4u; break;                                      /* owner, primary group: the SID pointer */
    case 8: case 12: case 18: case 20: need = 4u; break;                   /* type, session, elevation type, elevation */
    default: w->last_error = 87; return 0;
    }
    if (a[4]) WR32(a[4], need);
    if (len < need || !buf) { w->last_error = 122; return 0; }             /* ERROR_INSUFFICIENT_BUFFER */
    switch (cls) {
    case 1: WR32(buf, buf + 8); WR32(buf + 4, 0); for (i = 0; i < sid_len(w, g_sid_user); i++) x86_wr8(C, buf + 8 + i, x86_rd8(C, g_sid_user + i)); break;
    case 2: case 5:
        WR32(buf, 3);
        WR32(buf + 4, g_sid_admins); WR32(buf + 8, 0xF);                 /* SE_GROUP_MANDATORY | ENABLED_BY_DEFAULT | ENABLED | OWNER */
        WR32(buf + 12, g_sid_users); WR32(buf + 16, 7);
        WR32(buf + 20, g_sid_everyone); WR32(buf + 24, 7);
        break;
    case 3: WR32(buf, 1); WR32(buf + 4, 20); WR32(buf + 8, 0); WR32(buf + 12, 2); break;
    case 4: WR32(buf, g_sid_admins); break;
    case 6: WR32(buf, g_sid_users); break;
    case 8: WR32(buf, 1); break;                                           /* TokenPrimary */
    case 12: WR32(buf, 0); break;
    case 18: WR32(buf, 1); break;                                          /* TokenElevationTypeDefault */
    case 20: WR32(buf, 1); break;                                          /* elevated */
    }
    return 1;
}
/* AllocateAndInitializeSid(authority*, count, s0..s7, out) */
FN(sec_AllocateAndInitializeSid) {
    uint32_t n = a[1] & 0xFF, p, i;
    if (n > 8) { w->last_error = 87; return 0; }
    p = qw_alloc(w, 8u + 4u * n);
    x86_wr8(C, p, 1); x86_wr8(C, p + 1, (uint8_t)n);
    for (i = 0; i < 6; i++) x86_wr8(C, p + 2 + i, x86_rd8(C, a[0] + i));
    for (i = 0; i < n; i++) WR32(p + 8 + 4 * i, a[2 + i]);
    WR32(a[10], p);
    return 1;
}
FN(sec_FreeSid) { (void)w; (void)a; return 0; }
FN(sec_EqualSid) {
    uint32_t n = sid_len(w, a[0]), i;
    if (!a[0] || !a[1] || n != sid_len(w, a[1])) { w->last_error = 0; return 0; }
    for (i = 0; i < n; i++) if (x86_rd8(C, a[0] + i) != x86_rd8(C, a[1] + i)) { w->last_error = 0; return 0; }
    w->last_error = 0;
    return 1;
}
FN(sec_IsValidSid) { (void)w; return a[0] && x86_rd8(C, a[0]) == 1 && x86_rd8(C, a[0] + 1) <= 15; }
FN(sec_GetLengthSid) { return sid_len(w, a[0]); }
FN(sec_CopySid) { uint32_t n = sid_len(w, a[2]), i; if (a[0] < n) { w->last_error = 122; return 0; } for (i = 0; i < n; i++) x86_wr8(C, a[1] + i, x86_rd8(C, a[2] + i)); return 1; }
FN(sec_GetSidSubAuthority) { return a[0] + 8u + 4u * a[1]; }
FN(sec_GetSidSubAuthorityCount) { return a[0] + 1u; }
FN(sec_GetSidIdentifierAuthority) { return a[0] + 2u; }
/* CheckTokenMembership(token, sid, *member): a member of everything the token lists */
FN(sec_CheckTokenMembership) {
    uint32_t n = sid_len(w, a[1]);
    int m = 0;
    sids(w);
    if (n) {
        uint32_t g[4], k, i;
        g[0] = g_sid_admins; g[1] = g_sid_users; g[2] = g_sid_everyone; g[3] = g_sid_user;
        for (k = 0; k < 4 && !m; k++) {
            if (sid_len(w, g[k]) != n) continue;
            for (i = 0; i < n && x86_rd8(C, a[1] + i) == x86_rd8(C, g[k] + i); i++);
            m = i == n;
        }
    }
    WR32(a[2], (uint32_t)m);
    return 1;
}
FN(sec_IsUserAnAdmin) { (void)w; (void)a; return 1; }

#define AD(n, f, c) { "advapi32", n, c, f }
const qhle qw_crypt[] = {
    AD("CryptAcquireContextA", cr_AcquireContext, 5), AD("CryptAcquireContextW", cr_AcquireContext, 5),
    AD("CryptReleaseContext", cr_ReleaseContext, 2), AD("CryptCreateHash", cr_CreateHash, 5),
    AD("CryptHashData", cr_HashData, 4), AD("CryptGetHashParam", cr_GetHashParam, 5),
    AD("CryptDestroyHash", cr_DestroyHash, 1), AD("CryptImportKey", cr_ImportKey, 6),
    AD("CryptDestroyKey", cr_DestroyKey, 1), AD("CryptVerifySignatureA", cr_VerifySignatureA, 6),
    AD("CryptVerifySignatureW", cr_VerifySignatureW, 6), AD("CryptGenRandom", cr_GenRandom, 3),
    AD("OpenProcessToken", sec_OpenProcessToken, 3), AD("DuplicateToken", sec_DuplicateToken, 3), AD("DuplicateTokenEx", sec_DuplicateTokenEx, 6), AD("ImpersonateSelf", sec_ok, 1), AD("RevertToSelf", sec_ok, 0), AD("OpenThreadToken", sec_OpenThreadToken, 4),
    AD("LookupPrivilegeValueA", sec_LookupPrivilegeValue, 3), AD("LookupPrivilegeValueW", sec_LookupPrivilegeValue, 3),
    AD("AdjustTokenPrivileges", sec_ok, 6), AD("GetTokenInformation", sec_GetTokenInformation, 5),
    AD("AllocateAndInitializeSid", sec_AllocateAndInitializeSid, 11), AD("FreeSid", sec_FreeSid, 1),
    AD("EqualSid", sec_EqualSid, 2), AD("IsValidSid", sec_IsValidSid, 1), AD("GetLengthSid", sec_GetLengthSid, 1),
    AD("CopySid", sec_CopySid, 3), AD("GetSidSubAuthority", sec_GetSidSubAuthority, 2),
    AD("GetSidSubAuthorityCount", sec_GetSidSubAuthorityCount, 1), AD("GetSidIdentifierAuthority", sec_GetSidIdentifierAuthority, 1),
    AD("CheckTokenMembership", sec_CheckTokenMembership, 3), { "shell32", "IsUserAnAdmin", 0, sec_IsUserAnAdmin },
    { NULL, NULL, 0, NULL }
};
