/*
 * The Amiga's blitter and colour registers for the 32-bit mode of the 68100EC64 (QRXOS3).
 *
 * QRXOS3 keeps $BF0000-$DFFFFF of a classic AmigaOS program's memory as plain RAM: the program's
 * writes to the custom chips land there and are read from there (qrx_os3.c, chipset_tick). Two
 * things cannot wait for the next look at that RAM, and are done here when the core writes them
 * (qec64_cpu.amiga_chips):
 *
 * - The blitter. A write of BLTSIZE ($DFF058) or, ECS, BLTSIZH ($DFF05E, with BLTSIZV $DFF05C)
 *   runs the whole blit at once, from the registers the program wrote before: copy mode with the
 *   four channels, A's masks and the A and B shifts, ascending and descending, inclusive and
 *   exclusive fill, and line mode with its octants, texture and one dot per line. The pointers
 *   are left where the blit ended, as the chip leaves them; BZERO in DMACONR ($DFF002) and BLIT
 *   in INTREQR ($DFF01E) are set. A program that waits for the blitter finds it done.
 * - The palette. COLOR00-COLOR31 ($DFF180-$DFF1BE) are written with AGA's bank (BPLCON3 bits
 *   15-13) and LOCT (bit 9) into 256 entries at $DFD000 (big-endian 00RRGGBB), which the display
 *   (qrx_os3_ocs.c) starts each frame from; the chip RAM keeps only a register's last write.
 *   DMACON's set and clear writes ($DFF096) are kept the same way, at $DFD400.
 * - INTENA and INTREQ: their set and clear writes show in INTENAR and INTREQR at once.
 * - The CIAs' ICRs ($BFED01, $BFDD00) clear when read (qrx68100ec64.c, rd).
 * - The beam: VPOSR and VHPOSR read the position at the moment of the read (amiga_clock), so that
 *   a program that waits for a line in a loop sees it come within one slice of the CPU.
 */
#ifndef QRX_AMIGA_CHIPS_H
#define QRX_AMIGA_CHIPS_H

#include <stdint.h>

#define QRX_AMIGA_CUSTOM   0x00DFF000u
#define QRX_AMIGA_PALETTE  0x00DFD000u
#define QRX_AMIGA_DMACON   0x00DFD400u   /* DMACON as all writes left it (the display reads it) */

static inline uint32_t qac_rd16(const uint8_t *r, uint64_t sz, uint32_t a)
{
    a &= ~1u;
    return a + 2 <= sz ? (uint32_t)r[a] << 8 | r[a + 1] : 0;
}
static inline void qac_wr16(uint8_t *r, uint64_t sz, uint32_t a, uint32_t v)
{
    a &= ~1u;
    if (a + 2 <= sz) { r[a] = (uint8_t)(v >> 8); r[a + 1] = (uint8_t)v; }
}
static inline uint32_t qac_reg(const uint8_t *r, uint32_t off) { return (uint32_t)r[QRX_AMIGA_CUSTOM + off] << 8 | r[QRX_AMIGA_CUSTOM + off + 1]; }
static inline uint32_t qac_ptr(const uint8_t *r, uint32_t off) { return (qac_reg(r, off) << 16 | qac_reg(r, off + 2)) & ~1u; }
static inline void qac_setreg(uint8_t *r, uint32_t off, uint32_t v) { r[QRX_AMIGA_CUSTOM + off] = (uint8_t)(v >> 8); r[QRX_AMIGA_CUSTOM + off + 1] = (uint8_t)v; }
static inline void qac_setptr(uint8_t *r, uint32_t off, uint32_t v) { qac_setreg(r, off, v >> 16); qac_setreg(r, off + 2, v & 0xFFFFu); }

static inline uint32_t qac_minterm(uint32_t a, uint32_t b, uint32_t c, unsigned mt)
{
    uint32_t d = 0;
    if (mt & 0x80) d |= a & b & c;
    if (mt & 0x40) d |= a & b & ~c;
    if (mt & 0x20) d |= a & ~b & c;
    if (mt & 0x10) d |= a & ~b & ~c;
    if (mt & 0x08) d |= ~a & b & c;
    if (mt & 0x04) d |= ~a & b & ~c;
    if (mt & 0x02) d |= ~a & ~b & c;
    if (mt & 0x01) d |= ~a & ~b & ~c;
    return d & 0xFFFFu;
}

/* w words by h rows; r is the program's memory (the chip registers at $DFF000 in it) */
static inline void qrx_amiga_blit(uint8_t *r, uint64_t sz, uint32_t w, uint32_t h)
{
    uint32_t con0 = qac_reg(r, 0x40), con1 = qac_reg(r, 0x42);
    uint32_t afwm = qac_reg(r, 0x44), alwm = qac_reg(r, 0x46);
    uint32_t cpt = qac_ptr(r, 0x48), bpt = qac_ptr(r, 0x4C), apt = qac_ptr(r, 0x50), dpt = qac_ptr(r, 0x54);
    /* the modulos are words: the chip has no bit 0 (Maldita Castilla's cookie cuts set -1) */
    int32_t cmod = (int16_t)(qac_reg(r, 0x60) & ~1u), bmod = (int16_t)(qac_reg(r, 0x62) & ~1u);
    int32_t amod = (int16_t)(qac_reg(r, 0x64) & ~1u), dmod = (int16_t)(qac_reg(r, 0x66) & ~1u);
    uint32_t cdat = qac_reg(r, 0x70), bdat = qac_reg(r, 0x72), adat = qac_reg(r, 0x74);
    unsigned ash = con0 >> 12, bsh = con1 >> 12, mt = con0 & 0xFFu;
    uint32_t zero = 1, d = 0, x, y;
    if (sz < QRX_AMIGA_CUSTOM + 0x200u)
        return;
    if (con1 & 1u) {
        /* line mode: h pixels, a step along the major axis each, the minor one when the error
         * term (BLTAPT's low word) was not negative */
        int32_t err = (int16_t)qac_reg(r, 0x52);
        int sign = (con1 >> 6) & 1, sing = (con1 >> 1) & 1, dot = 0;
        unsigned shift = ash, tex = bsh;
        uint32_t p = cpt, first = 1;
        for (y = 0; y < h; y++) {
            uint32_t a = (adat >> shift) & 0xFFFFu, b = (bdat >> tex) & 1u ? 0xFFFFu : 0;
            uint32_t c = (con0 & 0x200u) ? qac_rd16(r, sz, p) : cdat;
            if (sing && dot) a = 0;
            d = qac_minterm(a, b, c, mt);
            if (d) zero = 0;
            if ((con0 & 0x100u) && (!sing || !dot || first))
                qac_wr16(r, sz, first ? dpt : p, d);
            first = 0;
            dot = 1;
            tex = (tex - 1u) & 15u;
            err += sign ? bmod : amod;
#define QAC_INCX() do { if (++shift == 16) { shift = 0; p += 2; } } while (0)
#define QAC_DECX() do { if (shift-- == 0) { shift = 15; p -= 2; } } while (0)
#define QAC_INCY() do { p += (uint32_t)cmod; dot = 0; } while (0)
#define QAC_DECY() do { p -= (uint32_t)cmod; dot = 0; } while (0)
            if (!sign) {
                if (con1 & 0x10u) { if (con1 & 0x8u) QAC_DECY(); else QAC_INCY(); }
                else { if (con1 & 0x8u) QAC_DECX(); else QAC_INCX(); }
            }
            if (con1 & 0x10u) { if (con1 & 0x4u) QAC_DECX(); else QAC_INCX(); }
            else { if (con1 & 0x4u) QAC_DECY(); else QAC_INCY(); }
#undef QAC_INCX
#undef QAC_DECX
#undef QAC_INCY
#undef QAC_DECY
            sign = (int16_t)err < 0;
        }
        qac_setreg(r, 0x52, (uint32_t)err & 0xFFFFu);
        qac_setptr(r, 0x48, p);
        qac_setptr(r, 0x54, p);
        con1 = (con1 & ~0x40u) | (uint32_t)sign << 6;
        qac_setreg(r, 0x42, con1);
        qac_setreg(r, 0x40, (con0 & 0x0FFFu) | shift << 12);
    } else {
        int desc = (con1 >> 1) & 1, ife = (con1 >> 3) & 1, efe = (con1 >> 4) & 1;
        int32_t step = desc ? -2 : 2;
        uint32_t aold = 0, bold = 0;
        for (y = 0; y < h; y++) {
            uint32_t fc = (con1 >> 2) & 1u;
            for (x = 0; x < w; x++) {
                uint32_t a = adat, b = bdat, c = cdat, as, bs;
                if (con0 & 0x800u) { a = qac_rd16(r, sz, apt); apt += (uint32_t)step; }
                if (con0 & 0x400u) { b = qac_rd16(r, sz, bpt); bpt += (uint32_t)step; }
                if (con0 & 0x200u) { c = qac_rd16(r, sz, cpt); cpt += (uint32_t)step; }
                if (x == 0) a &= afwm;
                if (x == w - 1) a &= alwm;
                if (!desc) {
                    as = ((aold << 16 | a) >> ash) & 0xFFFFu;
                    bs = (con0 & 0x400u) ? ((bold << 16 | b) >> bsh) & 0xFFFFu : b;
                } else {
                    as = ((a << 16 | aold) >> (16 - ash)) & 0xFFFFu;
                    bs = (con0 & 0x400u) ? ((b << 16 | bold) >> (16 - bsh)) & 0xFFFFu : b;
                }
                aold = a;
                if (con0 & 0x400u) bold = b;
                d = qac_minterm(as, bs, c, mt);
                if (ife || efe) {
                    uint32_t o = 0, i;
                    for (i = 0; i < 16; i++) {
                        uint32_t bit = (d >> i) & 1u;
                        fc ^= bit;
                        o |= (efe ? fc : (fc | bit)) << i;
                    }
                    d = o;
                }
                if (d) zero = 0;
                if ((con0 & 0x100u) && !(con1 & 0x80u)) { qac_wr16(r, sz, dpt, d); }
                if (con0 & 0x100u) dpt += (uint32_t)step;
            }
            if (con0 & 0x800u) apt += desc ? (uint32_t)-amod : (uint32_t)amod;
            if (con0 & 0x400u) bpt += desc ? (uint32_t)-bmod : (uint32_t)bmod;
            if (con0 & 0x200u) cpt += desc ? (uint32_t)-cmod : (uint32_t)cmod;
            if (con0 & 0x100u) dpt += desc ? (uint32_t)-dmod : (uint32_t)dmod;
        }
        qac_setptr(r, 0x48, cpt);
        qac_setptr(r, 0x4C, bpt);
        qac_setptr(r, 0x50, apt);
        qac_setptr(r, 0x54, dpt);
    }
    {   /* the number of blits at $DFD404 (QRX_OCSDEBUG shows it) */
        uint32_t k = (uint32_t)r[0xDFD404u] << 24 | (uint32_t)r[0xDFD405u] << 16 | (uint32_t)r[0xDFD406u] << 8 | r[0xDFD407u];
        k++;
        r[0xDFD404u] = (uint8_t)(k >> 24); r[0xDFD405u] = (uint8_t)(k >> 16); r[0xDFD406u] = (uint8_t)(k >> 8); r[0xDFD407u] = (uint8_t)k;
    }
    qac_setreg(r, 0x00, d);                                             /* BLTDDAT */
    qac_setreg(r, 0x02, (qac_reg(r, 0x02) & ~0x6000u) | (zero ? 0x2000u : 0));   /* DMACONR: BZERO, not busy */
    qac_setreg(r, 0x1E, qac_reg(r, 0x1E) | 0x0040u);                   /* INTREQR: BLIT */
}

/* COLORn written with v: into the palette with BPLCON3's bank and LOCT */
static inline void qrx_amiga_color(uint8_t *r, uint64_t sz, unsigned n, uint32_t v)
{
    uint32_t con3 = qac_reg(r, 0x106), idx = ((con3 >> 13) & 7u) * 32u + n, a, rgb;
    uint32_t r4 = (v >> 8) & 15u, g4 = (v >> 4) & 15u, b4 = v & 15u;
    if (sz < QRX_AMIGA_PALETTE + 1024u)
        return;
    a = QRX_AMIGA_PALETTE + idx * 4u;
    rgb = (uint32_t)r[a + 1] << 16 | (uint32_t)r[a + 2] << 8 | r[a + 3];
    if (con3 & 0x200u)          /* LOCT: the low nibbles */
        rgb = (rgb & 0xF0F0F0u) | r4 << 16 | g4 << 8 | b4;
    else                        /* the high nibbles, copied into the low ones as OCS colours are */
        rgb = (r4 * 17u) << 16 | (g4 * 17u) << 8 | b4 * 17u;
    r[a] = 0;
    r[a + 1] = (uint8_t)(rgb >> 16);
    r[a + 2] = (uint8_t)(rgb >> 8);
    r[a + 3] = (uint8_t)rgb;
}

/* the beam at t microseconds (PAL: 313 lines of 227 colour clocks in 20 ms): VPOSR (LOF, V8)
 * and VHPOSR (V7-V0, H8-H1) as bytes 0-3 from $DFF004 */
static inline void qrx_amiga_beam(uint64_t t, uint8_t b[4])
{
    uint32_t f = (uint32_t)(t % 20000u) * 313u, line = f / 20000u, h = (f % 20000u) * 227u / 20000u;
    b[0] = 0x80u | 0x23u;      /* LOF, the Alice ID of an AGA PAL machine */
    b[1] = (uint8_t)(line >> 8);
    b[2] = (uint8_t)line;
    b[3] = (uint8_t)h;
}

/* CIA-A's port A ($BFE001): a bit its DDRA ($BFE201) makes an input reads the pin, an output
 * the program's last write. The pins (the fire buttons /FIR1 /FIR0 low when pressed) are at
 * $DFD408, which QRXOS3 sets from the keyboard and mouse, the last write at $DFD409. Maldita
 * Castilla reads a CD32 pad by driving /FIR1 as an output and then reads the fire button as an
 * input again. */
#define QRX_AMIGA_CIAA_PINS  0x00DFD408u
#define QRX_AMIGA_CIAA_LATCH 0x00DFD409u
static inline void qrx_amiga_ciaa_port(uint8_t *r, uint64_t sz)
{
    uint8_t ddr, pins, latch;
    if (sz < QRX_AMIGA_PALETTE + 0x410u)
        return;
    ddr = r[0xBFE201u];
    pins = r[QRX_AMIGA_CIAA_PINS];
    latch = r[QRX_AMIGA_CIAA_LATCH];
    r[0xBFE001u] = (uint8_t)((latch & ddr) | (pins & ~ddr));
}

/* after the core wrote n bytes at a (32-bit mode, amiga_chips) */
static inline void qrx_amiga_chips_written(uint8_t *r, uint64_t sz, uint64_t a, unsigned n)
{
    uint64_t e = a + n, w;
    if (a <= 0xBFE201u && e > 0xBFE001u && sz >= QRX_AMIGA_PALETTE + 0x410u) {
        if (a <= 0xBFE001u && e > 0xBFE001u)
            r[QRX_AMIGA_CIAA_LATCH] = r[0xBFE001u];
        if ((a <= 0xBFE001u && e > 0xBFE001u) || (a <= 0xBFE201u && e > 0xBFE201u))
            qrx_amiga_ciaa_port(r, sz);
        return;
    }
    if (e <= QRX_AMIGA_CUSTOM + 0x058u || a >= QRX_AMIGA_CUSTOM + 0x1C0u || sz < QRX_AMIGA_CUSTOM + 0x200u)
        return;
    for (w = (a & ~1u); w < e; w += 2) {
        uint32_t off = (uint32_t)(w - QRX_AMIGA_CUSTOM);
        if (off == 0x058u) {
            uint32_t s = qac_reg(r, 0x58), h = s >> 6, wd = s & 63u;
            qrx_amiga_blit(r, sz, wd ? wd : 64u, h ? h : 1024u);
        } else if (off == 0x05Eu) {
            uint32_t h = qac_reg(r, 0x5C) & 0x7FFFu, wd = qac_reg(r, 0x5E) & 0x7FFu;
            qrx_amiga_blit(r, sz, wd ? wd : 2048u, h ? h : 32768u);
        } else if (off == 0x09Au || off == 0x09Cu) {
            /* INTENA, INTREQ: INTENAR ($DFF01C) and INTREQR ($DFF01E) at once, for a program that
             * clears a request and then polls it (QRXOS3 keeps its own copy from the same words) */
            uint32_t v = qac_reg(r, off), ro = off == 0x09Au ? 0x01Cu : 0x01Eu, cur = qac_reg(r, ro);
            if (v)
                qac_setreg(r, ro, (v & 0x8000u) ? (cur | (v & 0x7FFFu)) : (cur & ~v));
        } else if (off == 0x096u) {
            uint32_t v = qac_reg(r, 0x96), st = (uint32_t)r[QRX_AMIGA_DMACON] << 8 | r[QRX_AMIGA_DMACON + 1];
            st = (v & 0x8000u) ? (st | (v & 0x7FFFu)) : (st & ~v);
            r[QRX_AMIGA_DMACON] = (uint8_t)(st >> 8);
            r[QRX_AMIGA_DMACON + 1] = (uint8_t)st;
        } else if (off >= 0x180u && off < 0x1C0u) {
            qrx_amiga_color(r, sz, (off - 0x180u) / 2u, qac_reg(r, off));
        }
    }
}

#endif /* QRX_AMIGA_CHIPS_H */
