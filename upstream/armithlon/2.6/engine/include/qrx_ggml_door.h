/* Service 14 of the 68100EC64 board: ggml's matrix products on the host (llama.cpp on QRX OS One 64,
 * tools/llama). The guest's ggml hands over one column of a matrix product at a time: the dot products
 * of a run of rows of a weight matrix with one quantized activation row, written as floats into the
 * guest's result. The data stays in guest RAM, in the guest's byte order (big endian): fp16 scales,
 * floats and halves are read swapped, the packed quants are bytes. With several EC64 cores, each core's
 * host thread computes its own calls, so ggml's threads stay parallel.
 *
 * Request block (big endian 32-bit words, as the other services): [0] 14, [3] the operation,
 *  op 1 (INFO):   [12] the version (2), [13] a mask of the supported weight types (1 << ggml_type)
 *  op 2 (MATVEC): [4] the weight type (ggml_type), [5] the type of the activation row (ggml_type),
 *                 [6] K, the elements of a row, [7..8] the weight rows' address (high, low word),
 *                 [9] the bytes from one weight row to the next, [10] first row, [11] end row,
 *                 [12..13] the activation row's address, [14..15] the result's address (float [row]),
 *                 [16] result: 0 done, else not done (the guest computes it itself)
 * Pairs: weights Q4_0, Q5_0, Q8_0 with Q8_0; Q4_1, Q5_1 with Q8_1; F16 with F32; F32 with F32.
 * Version 2: the quantized weights also take an F32 activation row, which the host quantizes itself
 * (as ggml's quantize_row_q8_0_ref / q8_1_ref): the guest no longer quantizes activations. */
#ifndef QRX_GGML_DOOR_H
#define QRX_GGML_DOOR_H
#include <stdint.h>
#define QRX_GGML_SERVICE 14u
#define QRX_GGML_OP_INFO 1u
#define QRX_GGML_OP_MATVEC 2u
#define QRX_GGML_REQUEST_WORDS 17u
void qrx_ggml_door_call(uint8_t *ram, uint64_t ram_size, uint8_t *q);
int qrx_ggml_door_available(void);
#endif
