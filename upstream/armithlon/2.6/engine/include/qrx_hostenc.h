/* Service 16 of the 68100EC64 board: video encoding on the host (PawCast, tools/obs). The guest's
 * encoder hands over one NV12 frame at a time; the host encodes it with its own libavcodec (a hardware
 * encoder where there is one: VideoToolbox on the Mac, V4L2 on the Raspberry Pi, VA-API; else libx264
 * with its SIMD code) and writes the coded packet into a guest buffer. The planes are read straight
 * from guest RAM (NV12 is bytes: no byte order to mind). Low-latency settings: one packet out for each
 * frame in, no B-frames.
 *
 * Request block (big endian 32-bit words, as the other services): [0] 16, [3] the operation,
 *  op 1 (INFO):   -> [16] version (1), [17] codecs the host can encode (bit 0 H.264)
 *  op 2 (OPEN):   [4] codec (1 H.264), [5] width, [6] height, [7] fps numerator, [8] fps denominator,
 *                 [9] bitrate in kbit/s, [10] keyframe interval in frames (0: 2 s), [11] rate control
 *                 (0 CBR, 1 VBR, 2 CRF in [12]), [12] CRF, [13] preset (0 fastest .. 9 slowest)
 *                 -> [16] handle (0: failed), [17..] the encoder's name (up to 28 bytes, NUL ended)
 *  op 3 ENCODE:   [4] handle, [5..6] address of the Y plane, [7] its bytes per row, [8..9] address of the
 *                 interleaved UV plane, [10] its bytes per row, [11..12] pts, [13] flags (1 keyframe
 *                 wanted, 2 no frame: drain), [14..15] address of the packet buffer, [16] its size
 *                 -> [16] packet bytes (0: none yet, 0xFFFFFFFF: error), [17] 1 if a keyframe,
 *                    [18..19] pts, [20..21] dts
 *  op 4 HEADER:   [4] handle, [5..6] buffer address, [7] its size -> [16] bytes (SPS and PPS, Annex B)
 *  op 5 CLOSE:    [4] handle
 * The block is 24 words. */
#ifndef QRX_HOSTENC_H
#define QRX_HOSTENC_H
#include <stdint.h>
#define QRX_HOSTENC_SERVICE 16u
#define QRX_HOSTENC_OP_INFO 1u
#define QRX_HOSTENC_OP_OPEN 2u
#define QRX_HOSTENC_OP_ENCODE 3u
#define QRX_HOSTENC_OP_HEADER 4u
#define QRX_HOSTENC_OP_CLOSE 5u
#define QRX_HOSTENC_REQUEST_WORDS 24u
void qrx_hostenc_call(uint8_t *ram, uint64_t ram_size, uint8_t *q);
int qrx_hostenc_available(void);
#endif
