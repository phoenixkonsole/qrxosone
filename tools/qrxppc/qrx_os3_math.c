/*
 * QRXOS3: the IEEE math libraries' vectors as 68881 code (see qrx_os3_math.h).
 */
#include "qrx_os3_math.h"

/* ---- the IEEE math libraries on the 68881
 * mathieeedoubbas/-doubtrans and mathieeesingbas/-singtrans are HLE functions; a program without
 * an FPU calls them for every operation (befehl's 3D: millions of IEEEDPFloor, -Fieee, -Tieee a
 * second), and every call leaves the 68k code for the HLE. With the 68881 of QRXOS3 their vectors
 * jump to a few 68k instructions instead (FP0 saved and restored around them), which the 68k door
 * runs like the program's own code. Doubles go in D0/D1 (and D2/D3), singles in D0 (and D1), as
 * the libraries' ABI has it. Not done: Pow, Sincos and the single libraries' Tieee/Fieee (HLE). */
const struct mfast qrx_os3_mf_dbas[] = {
    { -30, MF_FIX, 0x03, 0 }, { -36, MF_FLT, 0, 0 }, { -42, MF_CMP, 0x38, 0 }, { -48, MF_TST, 0x3A, 0 },
    { -54, MF_UN, 0x18, 0 }, { -60, MF_UN, 0x1A, 0 }, { -66, MF_BIN, 0x22, 0 }, { -72, MF_BIN, 0x28, 0 },
    { -78, MF_BIN, 0x23, 0 }, { -84, MF_BIN, 0x20, 0 }, { -90, MF_UN, 0x01, 0x20 }, { -96, MF_UN, 0x01, 0x30 },
};
const struct mfast qrx_os3_mf_dtrans[] = {
    { -30, MF_UN, 0x0A, 0 }, { -36, MF_UN, 0x0E, 0 }, { -42, MF_UN, 0x1D, 0 }, { -48, MF_UN, 0x0F, 0 },
    { -60, MF_UN, 0x02, 0 }, { -66, MF_UN, 0x19, 0 }, { -72, MF_UN, 0x09, 0 }, { -78, MF_UN, 0x10, 0 },
    { -84, MF_UN, 0x14, 0 }, { -96, MF_UN, 0x04, 0 }, { -102, MF_TIEEE, 0, 0 }, { -108, MF_FIEEE, 0, 0 },
    { -114, MF_UN, 0x0C, 0 }, { -120, MF_UN, 0x1C, 0 }, { -126, MF_UN, 0x15, 0 },
};
/* the single libraries: the same operations on D0 (and D1) */
const struct mfast qrx_os3_mf_sbas[] = {
    { -30, MF_FIX, 0x03, 0 }, { -36, MF_FLT, 0, 0 }, { -42, MF_CMP, 0x38, 0 }, { -48, MF_TST, 0x3A, 0 },
    { -54, MF_UN, 0x18, 0 }, { -60, MF_UN, 0x1A, 0 }, { -66, MF_BIN, 0x22, 0 }, { -72, MF_BIN, 0x28, 0 },
    { -78, MF_BIN, 0x23, 0 }, { -84, MF_BIN, 0x20, 0 }, { -90, MF_UN, 0x01, 0x20 }, { -96, MF_UN, 0x01, 0x30 },
};
const struct mfast qrx_os3_mf_strans[] = {
    { -30, MF_UN, 0x0A, 0 }, { -36, MF_UN, 0x0E, 0 }, { -42, MF_UN, 0x1D, 0 }, { -48, MF_UN, 0x0F, 0 },
    { -60, MF_UN, 0x02, 0 }, { -66, MF_UN, 0x19, 0 }, { -72, MF_UN, 0x09, 0 }, { -78, MF_UN, 0x10, 0 },
    { -84, MF_UN, 0x14, 0 }, { -96, MF_UN, 0x04, 0 }, { -114, MF_UN, 0x0C, 0 }, { -120, MF_UN, 0x1C, 0 },
    { -126, MF_UN, 0x15, 0 },
};
/* one routine into w[]; returns its length in words */
unsigned qrx_os3_mf_emit(uint16_t *w, const struct mfast *f, int dbl)
{
    unsigned n = 0, beq, bgt;
    w[n++] = 0xF227; w[n++] = 0xE001;                            /* fmovem.x fp0,-(sp) */
    if (dbl && (f->kind == MF_BIN || f->kind == MF_CMP)) {
        w[n++] = 0x2F03; w[n++] = 0x2F02;                        /* move.l d3/d2,-(sp): the 2nd argument */
    }
    /* load the (first) argument into FP0 */
    if (f->kind == MF_FLT) { w[n++] = 0xF200; w[n++] = 0x4000; }            /* fmove.l d0,fp0 */
    else if (f->kind == MF_FIEEE || !dbl) { w[n++] = 0xF200; w[n++] = 0x4400; }   /* fmove.s d0,fp0 */
    else {
        w[n++] = 0x2F01; w[n++] = 0x2F00;                        /* move.l d1,-(sp); move.l d0,-(sp) */
        w[n++] = 0xF21F; w[n++] = 0x5400;                        /* fmove.d (sp)+,fp0 */
    }
    switch (f->kind) {
    case MF_UN:
        if (f->rnd) {
            w[n++] = 0xF227; w[n++] = 0xB000;                    /* fmove.l fpcr,-(sp) */
            w[n++] = 0xF23C; w[n++] = 0x9000; w[n++] = 0; w[n++] = f->rnd;   /* fmove.l #rnd,fpcr */
        }
        w[n++] = 0xF200; w[n++] = f->op;                         /* fop.x fp0,fp0 */
        if (f->rnd) { w[n++] = 0xF21F; w[n++] = 0x9000; }        /* fmove.l (sp)+,fpcr */
        break;
    case MF_BIN:
        if (dbl) { w[n++] = 0xF21F; w[n++] = (uint16_t)(0x5400 | f->op); }   /* fop.d (sp)+,fp0 */
        else { w[n++] = 0xF201; w[n++] = (uint16_t)(0x4400 | f->op); }       /* fop.s d1,fp0 */
        break;
    case MF_CMP: case MF_TST:
        if (f->kind == MF_CMP && dbl) { w[n++] = 0xF21F; w[n++] = 0x5438; }  /* fcmp.d (sp)+,fp0 */
        else if (f->kind == MF_CMP) { w[n++] = 0xF201; w[n++] = 0x4438; }    /* fcmp.s d1,fp0 */
        else { w[n++] = 0xF200; w[n++] = 0x003A; }                           /* ftst.x fp0 */
        w[n++] = 0x7000;                                         /* moveq #0,d0 */
        beq = n; w[n++] = 0xF281; w[n++] = 0;                    /* fbeq .done */
        w[n++] = 0x7001;                                         /* moveq #1,d0 */
        bgt = n; w[n++] = 0xF292; w[n++] = 0;                    /* fbgt .done */
        w[n++] = 0x70FF;                                         /* moveq #-1,d0 */
        w[beq + 1] = (uint16_t)((n - (beq + 1)) * 2);
        w[bgt + 1] = (uint16_t)((n - (bgt + 1)) * 2);
        w[n++] = 0xF21F; w[n++] = 0xD080;                        /* fmovem.x (sp)+,fp0 */
        w[n++] = 0x4A80;                                         /* tst.l d0 */
        w[n++] = 0x4E75;
        return n;
    case MF_FIX:
        w[n++] = 0xF200; w[n++] = 0x0003;                        /* fintrz.x fp0 */
        w[n++] = 0xF200; w[n++] = 0x6000;                        /* fmove.l fp0,d0 */
        w[n++] = 0xF21F; w[n++] = 0xD080;
        w[n++] = 0x4E75;
        return n;
    default:
        break;
    }
    if (f->kind == MF_TIEEE || !dbl) {
        w[n++] = 0xF200; w[n++] = 0x6400;                        /* fmove.s fp0,d0 */
    } else {
        w[n++] = 0xF227; w[n++] = 0x7400;                        /* fmove.d fp0,-(sp) */
        w[n++] = 0x201F; w[n++] = 0x221F;                        /* move.l (sp)+,d0; move.l (sp)+,d1 */
    }
    w[n++] = 0xF21F; w[n++] = 0xD080;                            /* fmovem.x (sp)+,fp0 */
    w[n++] = 0x4E75;                                             /* rts */
    return n;
}
const unsigned qrx_os3_mf_counts[4] = {
    sizeof(qrx_os3_mf_dbas) / sizeof(qrx_os3_mf_dbas[0]), sizeof(qrx_os3_mf_dtrans) / sizeof(qrx_os3_mf_dtrans[0]),
    sizeof(qrx_os3_mf_sbas) / sizeof(qrx_os3_mf_sbas[0]), sizeof(qrx_os3_mf_strans) / sizeof(qrx_os3_mf_strans[0]),
};

#ifndef QRX_OS3_MATH_NO_MOS
void qrx_os3_math_init(qrx_mos_t *m)
{
    static const struct { const char *name; const struct mfast *f; unsigned n; int dbl; } libs[] = {
        { "mathieeedoubbas.library", qrx_os3_mf_dbas, sizeof(qrx_os3_mf_dbas) / sizeof(qrx_os3_mf_dbas[0]), 1 },
        { "mathieeedoubtrans.library", qrx_os3_mf_dtrans, sizeof(qrx_os3_mf_dtrans) / sizeof(qrx_os3_mf_dtrans[0]), 1 },
        { "mathieeesingbas.library", qrx_os3_mf_sbas, sizeof(qrx_os3_mf_sbas) / sizeof(qrx_os3_mf_sbas[0]), 0 },
        { "mathieeesingtrans.library", qrx_os3_mf_strans, sizeof(qrx_os3_mf_strans) / sizeof(qrx_os3_mf_strans[0]), 0 },
    };
    unsigned l, k, i, n;
    uint16_t w[64];
    for (l = 0; l < sizeof(libs) / sizeof(libs[0]); l++) {
        uint32_t base = qrx_mos_find_lib(m, libs[l].name, 0);
        if (!base)
            continue;
        for (k = 0; k < libs[l].n; k++) {
            uint32_t code;
            n = qrx_os3_mf_emit(w, &libs[l].f[k], libs[l].dbl);
            code = qrx_mos_perm(m, n * 2u, 4);
            if (!code)
                return;
            for (i = 0; i < n; i++)
                qrx_mos_wr16(m, code + 2u * i, w[i]);
            qrx_mos_wr16(m, base + (uint32_t)libs[l].f[k].lvo, 0x4EF9);       /* jmp code */
            qrx_mos_wr32(m, base + (uint32_t)libs[l].f[k].lvo + 2u, code);
        }
    }
}
#endif
