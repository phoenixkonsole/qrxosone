/* Checks the host side of the ggml door (the engine's full68k/qrx_ggml_door.c) against ggml itself:
 * random weights and activations, quantized with ggml, converted to the guest's byte order with
 * gguf_bswap_tensor_data() (the port's patch), put into a fake guest RAM with a request block, and
 * the door's results compared with ggml's vec_dot. Built and run on the host by run-door-test.sh. */
#include "ggml.h"
#include "ggml-cpu.h"
#include "gguf.h"
#include "qrx_ggml_door.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static int check(enum ggml_type type, int K, int R)
{
    const struct ggml_type_traits_cpu *tc = ggml_get_type_traits_cpu(type);
    enum ggml_type vt = tc->vec_dot_type;
    size_t rs0 = ggml_row_size(type, K), rs1 = ggml_row_size(vt, K);
    float *w = malloc(sizeof(float) * K * R), *a = malloc(sizeof(float) * K), *expect = malloc(sizeof(float) * R);
    for (int i = 0; i < K * R; i++) w[i] = (float)rand() / RAND_MAX * 2 - 1;
    for (int i = 0; i < K; i++) a[i] = (float)rand() / RAND_MAX * 2 - 1;
    uint8_t *wq = malloc(rs0 * R), *aq = malloc(rs1);
    ggml_quantize_chunk(type, w, wq, 0, R, K, NULL);
    if (vt == GGML_TYPE_F32) memcpy(aq, a, rs1);
    else ggml_get_type_traits_cpu(vt)->from_float(a, aq, K);   /* as ggml quantizes activations */
    for (int r = 0; r < R; r++) tc->vec_dot(K, &expect[r], 0, wq + r * rs0, 0, aq, 0, 1);

    /* guest RAM: weights, activation, results, request block */
    size_t off_w = 4096, off_a = off_w + rs0 * R + 64, off_d = off_a + rs1 + 64, off_q = off_d + R * 4 + 64, size = off_q + 256;
    uint8_t *ram = calloc(1, size);
    memcpy(ram + off_w, wq, rs0 * R);
    memcpy(ram + off_a, aq, rs1);
    if (!gguf_bswap_tensor_data(type, ram + off_w, rs0 * R) || !gguf_bswap_tensor_data(vt, ram + off_a, rs1)) { printf("%s: no swap\n", ggml_type_name(type)); return 1; }
    uint8_t *q = ram + off_q;
    int r0 = 1, r1 = R;                     /* row 0 stays untouched */
    put_be32(q + 0, QRX_GGML_SERVICE); put_be32(q + 12, QRX_GGML_OP_MATVEC);
    put_be32(q + 16, type); put_be32(q + 20, vt); put_be32(q + 24, K);
    put_be32(q + 28, 0); put_be32(q + 32, off_w); put_be32(q + 36, rs0);
    put_be32(q + 40, r0); put_be32(q + 44, r1);
    put_be32(q + 48, 0); put_be32(q + 52, off_a); put_be32(q + 56, 0); put_be32(q + 60, off_d);
    put_be32(q + 64, 7);
    qrx_ggml_door_call(ram, size, q);
    if (be32(q + 64) != 0) { printf("%-5s K=%d: door refused\n", ggml_type_name(type), K); return 1; }
    double maxrel = 0;
    int bad = 0;
    for (int r = 0; r < R; r++) {
        uint32_t bits = be32(ram + off_d + r * 4);
        float got;
        memcpy(&got, &bits, 4);
        if (r < r0) { if (bits) bad++; continue; }
        double rel = fabs(got - expect[r]) / (fabs(expect[r]) + 1e-3);
        if (rel > maxrel) maxrel = rel;
        if (rel > 1e-4) bad++;    /* the host's ggml sums in SIMD order */
    }
    printf("%-5s x %-5s K=%-5d rows %d: max relative difference %.2e %s\n", ggml_type_name(type), ggml_type_name(vt), K, R, maxrel, bad ? "FAIL" : "ok");
    free(w); free(a); free(expect); free(wq); free(aq); free(ram);
    return bad != 0;
}

int main(void)
{
    srand(1);
    ggml_cpu_init();
    enum ggml_type types[] = { GGML_TYPE_Q4_0, GGML_TYPE_Q4_1, GGML_TYPE_Q5_0, GGML_TYPE_Q5_1, GGML_TYPE_Q8_0, GGML_TYPE_F16, GGML_TYPE_F32 };
    int fails = 0;
    for (unsigned i = 0; i < sizeof types / sizeof types[0]; i++)
        for (int K = 64; K <= 4096; K *= 4) fails += check(types[i], K, 37);
    /* INFO */
    uint8_t q[128] = {0};
    put_be32(q, QRX_GGML_SERVICE); put_be32(q + 12, QRX_GGML_OP_INFO);
    qrx_ggml_door_call(q, sizeof q, q);
    printf("INFO: version %u, types 0x%08x\n", be32(q + 48), be32(q + 52));
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
