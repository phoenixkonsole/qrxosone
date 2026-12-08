/* qrx-verify: checks an Ed25519 signature, for QRX OS One's system updates (qrx-update).
 *   qrx-verify PUBKEY.pem FILE FILE.sig      exit 0 when FILE.sig (64 raw bytes) is PUBKEY's
 *                                            signature of FILE, else 1
 * The update manifest comes over plain HTTPS through BusyBox wget, which does not check TLS
 * certificates: this signature is what makes a manifest trustworthy; the manifest then pins the
 * update archive by SHA-256. Signing on the Mac (or any computer with OpenSSL 3):
 *   openssl genpkey -algorithm ed25519 -out qrx-update.key
 *   openssl pkey -in qrx-update.key -pubout -out qrx-update.pub
 *   openssl pkeyutl -sign -inkey qrx-update.key -rawin -in manifest.txt -out manifest.sig
 * Built for the Pi against the image's libcrypto.so.3 (OpenSSL 3.0):
 *   aarch64-linux-gnu-gcc -O2 -o qrx-verify qrx-verify.c -lcrypto */
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <stdio.h>
#include <stdlib.h>

static unsigned char *slurp(const char *path, long *n, long max)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return NULL; }
    fseek(f, 0, SEEK_END); *n = ftell(f); fseek(f, 0, SEEK_SET);
    if (*n < 0 || *n > max) { fprintf(stderr, "%s: too large\n", path); fclose(f); return NULL; }
    unsigned char *b = malloc((size_t)*n + 1);
    if (!b || fread(b, 1, (size_t)*n, f) != (size_t)*n) { fclose(f); free(b); return NULL; }
    fclose(f);
    return b;
}

int main(int argc, char **argv)
{
    if (argc != 4) { fprintf(stderr, "usage: qrx-verify PUBKEY.pem FILE FILE.sig\n"); return 2; }
    FILE *kf = fopen(argv[1], "r");
    if (!kf) { perror(argv[1]); return 1; }
    EVP_PKEY *key = PEM_read_PUBKEY(kf, NULL, NULL, NULL);
    fclose(kf);
    if (!key || EVP_PKEY_get_id(key) != EVP_PKEY_ED25519) { fprintf(stderr, "%s: no Ed25519 public key\n", argv[1]); return 1; }
    long n, sn;
    unsigned char *msg = slurp(argv[2], &n, 16L << 20), *sig = slurp(argv[3], &sn, 4096);
    if (!msg || !sig) return 1;
    if (sn != 64) { fprintf(stderr, "%s: not a 64-byte Ed25519 signature\n", argv[3]); return 1; }
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    int ok = ctx && EVP_DigestVerifyInit(ctx, NULL, NULL, NULL, key) == 1 &&
             EVP_DigestVerify(ctx, sig, (size_t)sn, msg, (size_t)n) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(key);
    if (!ok) { fprintf(stderr, "qrx-verify: signature WRONG\n"); return 1; }
    puts("signature ok");
    return 0;
}
