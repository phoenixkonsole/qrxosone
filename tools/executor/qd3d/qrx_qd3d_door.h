/* QuickDraw 3D door: the request block of board service 20 (QEC64_HOST_QD3D), shared by the guest
 * client (qrx_qd3d_executor.cpp built for QRX OS One 64) and the host (qrx_qd3d_host.cpp in the engine).
 *
 * The guest writes the block's address to QEC64_HOST_CALL; the host runs the bridge (Quesa) on a worker
 * thread of its own and returns when the call is done.  All words are big-endian 32-bit.
 *
 *   word 0  service (20)          word 1  QRX_QD3D_VERSION       word 2  status out (0 = done)
 *   word 3  operation
 *   LOOKUP  words 4-5   guest address of the function's name (C string, hi:lo)
 *           word 6      out: its id + 1, 0 when the bridge does not have it
 *   CALL    word 4      id + 1 (from LOOKUP)
 *           words 5-6   guest address of the 4 big-endian 64-bit offsets of Executor's 68k memory
 *                       (ROMlib_offsets), words 7-8 the same for the 4 sizes (ROMlib_sizes):
 *                       Mac address m is guest address m + offsets[m >> 30]
 *           word 9      r1 (sp; the parameter area is at sp + 24)
 *           words 10-17 r3-r10
 *           word 18     out: r3
 *           words 20-45 f1-f13 (big-endian IEEE doubles)
 *           words 46-47 out: f1 */
#pragma once

#define QRX_QD3D_SERVICE        20u
#define QRX_QD3D_VERSION        1u
#define QRX_QD3D_LOOKUP         1u
#define QRX_QD3D_CALL           2u
#define QRX_QD3D_WORDS          48u

#define QRX_QD3D_W_STATUS       2
#define QRX_QD3D_W_OP           3
#define QRX_QD3D_W_NAME         4
#define QRX_QD3D_W_ID_OUT       6
#define QRX_QD3D_W_ID           4
#define QRX_QD3D_W_OFFSETS      5
#define QRX_QD3D_W_SIZES        7
#define QRX_QD3D_W_SP           9
#define QRX_QD3D_W_R3           10
#define QRX_QD3D_W_R3_OUT       18
#define QRX_QD3D_W_F1           20
#define QRX_QD3D_W_F1_OUT       46

#define QRX_QD3D_ST_DONE        0u
#define QRX_QD3D_ST_BADID       1u
#define QRX_QD3D_ST_BADMEM      2u
#define QRX_QD3D_ST_NOGL        3u
