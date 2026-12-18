/*
 * QRXOS3: the Amiga's own display (OCS, ECS, AGA) for programs that take the machine over.
 *
 * A program that writes its copper list to COP1LC ($DFF080) and switches copper and bitplane DMA
 * on (DMACON as qrx_amiga_chips.h keeps it at $DFD400) is shown as the chips would show it: once a
 * frame the copper list runs line by line from the registers the program wrote (the chip area is
 * plain RAM, see qrx_os3.c) and the palette at $DFD000, and every line of the display window is
 * fetched from the bitplanes: 1-8 planes, lores, hires and superhires, the scroll delays of
 * BPLCON1, the modulos, dual playfield, EHB, HAM6 and HAM8, AGA's colour banks and BPLCON4's XOR,
 * FMODE's wider fetches. A copper instruction takes effect from the next line when it waits for a
 * position past the start of the display (raster bars that change at the right border do, a
 * colour change in the middle of a line moves to its end). Sprites are not shown.
 *
 * The picture (ARGB, one pixel per hires pixel, lores doubled across, lines doubled without
 * interlace) goes to the program's screen like SAGA's (qrx_mos_gui_argb).
 */
#include "qrx_mos.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define CUST  0x00DFF000u
#define PAL   0x00DFD000u
#define DMAC  0x00DFD400u

typedef struct {
    const uint8_t *mem;
    uint32_t size;
    uint16_t reg[256];          /* the custom registers, $DFF000-$DFF1FE */
    uint32_t pal[256];          /* 00RRGGBB */
    uint32_t cop1, cop2, pc;
    int ended, waiting, seen;
    int ptw, ptw_last;
    uint32_t dma;               /* DMACON as the copper changes it during the frame */
    struct { uint32_t ptr, vstart, vstop, hstart, a, b; int state, attach, show; } spr[8];          /* the copper set a bitplane pointer in this frame, in the last one */
    uint16_t ram_reg[256];      /* the chip RAM's registers and palette as the last frame found them */
    uint32_t ram_pal[256];
} ocs_t;

static inline uint32_t rw(const ocs_t *o, uint32_t a)
{
    a &= ~1u;
    return a + 2 <= o->size ? (uint32_t)o->mem[a] << 8 | o->mem[a + 1] : 0;
}

static void set_color(ocs_t *o, unsigned n, uint32_t v)
{
    uint32_t con3 = o->reg[0x106 / 2], idx = ((con3 >> 13) & 7u) * 32u + n, rgb = o->pal[idx];
    uint32_t r4 = (v >> 8) & 15u, g4 = (v >> 4) & 15u, b4 = v & 15u;
    if (con3 & 0x200u)
        rgb = (rgb & 0xF0F0F0u) | r4 << 16 | g4 << 8 | b4;
    else
        rgb = (r4 * 17u) << 16 | (g4 * 17u) << 8 | b4 * 17u;
    o->pal[idx] = rgb;
}

/* a copper MOVE (or a register the frame changes itself) */
static void set_reg(ocs_t *o, uint32_t off, uint32_t v)
{
    off &= 0x1FEu;
    o->reg[off / 2] = (uint16_t)v;
    if (off >= 0xE0u && off < 0x100u)
        o->ptw = 1;
    if (off == 0x096u)
        o->dma = (v & 0x8000u) ? (o->dma | (v & 0x7FFFu)) : (o->dma & ~v);
    if (off >= 0x120u && off < 0x140u && (off & 2u)) {   /* SPRxPTL: the sprite starts there */
        unsigned n = (off - 0x120u) / 4u;
        o->spr[n].ptr = ((uint32_t)o->reg[(0x120u + 4u * n) / 2] << 16 | o->reg[(0x122u + 4u * n) / 2]) & ~1u;
        o->spr[n].state = 0;
    }
    if (off >= 0x180u && off < 0x1C0u)
        set_color(o, (off - 0x180u) / 2u, v);
    else if (off == 0x088u) {               /* COPJMP1 */
        o->pc = (uint32_t)o->reg[0x80 / 2] << 16 | o->reg[0x82 / 2];
        o->waiting = 0;
    } else if (off == 0x08Au) {             /* COPJMP2 */
        o->pc = (uint32_t)o->reg[0x84 / 2] << 16 | o->reg[0x86 / 2];
        o->waiting = 0;
    }
}

/* has the beam (line v, horizontal position h in copper units) reached the WAIT/SKIP w1, w2? */
static int reached(uint32_t line, uint32_t h, uint32_t w1, uint32_t w2)
{
    uint32_t vm = ((w2 >> 8) & 0x7Fu) | 0x80u, hm = w2 & 0xFEu;
    uint32_t vp = (w1 >> 8) & vm, hp = w1 & hm, v = line & 0xFFu & vm;
    if (v != vp)
        return v > vp;
    return (h & hm) >= hp;
}

/* runs the copper until it waits for a position after (line, h) */
static void copper_run(ocs_t *o, uint32_t line, uint32_t h, unsigned *budget)
{
    while (!o->ended && *budget) {
        uint32_t w1 = rw(o, o->pc), w2 = rw(o, o->pc + 2);
        if (w1 & 1u) {
            if (!reached(line, h, w1, w2))
                return;                     /* WAIT (or SKIP) for later */
            o->pc += 4;
            if (w2 & 1u)                    /* SKIP: the next instruction is passed over */
                o->pc += 4;
        } else {
            o->pc += 4;
            set_reg(o, w1, w2);
        }
        if (w1 == 0xFFFFu && w2 == 0xFFFEu) {
            o->ended = 1;
            return;
        }
        --*budget;
    }
}

/* one line of the display window into out[0..ow) at hires resolution (superhires halved) */
static uint8_t pfm[2048];       /* per pixel of the last line: bit 0 playfield 1 (or the single one), bit 1 playfield 2 */

static void render_line(ocs_t *o, uint32_t *out, uint32_t hstart, uint32_t ow)
{
    uint32_t con0 = o->reg[0x100 / 2], con1 = o->reg[0x102 / 2], con2 = o->reg[0x104 / 2];
    uint32_t con3 = o->reg[0x106 / 2], con4 = o->reg[0x10C / 2], fmode = o->reg[0x1FC / 2] & 3u;
    unsigned planes = ((con0 >> 12) & 7u) | ((con0 & 0x10u) ? 8u : 0u), p, x;
    int hires = (con0 & 0x8000u) != 0, shres = (con0 & 0x40u) != 0;
    int ham = (con0 & 0x800u) != 0, dpf = (con0 & 0x400u) != 0;
    uint32_t ddfstrt = o->reg[0x92 / 2] & 0xFEu, ddfstop = o->reg[0x94 / 2] & 0xFEu, nw, unit, first;
    static uint16_t data[8][256];
    uint32_t hold = o->pal[0];
    if (planes > 8)
        planes = 8;
    if (ddfstop < ddfstrt)
        ddfstop = ddfstrt;
    if (shres)
        nw = ((ddfstop - ddfstrt) >> 1) + 4;
    else if (hires)
        nw = ((ddfstop - ddfstrt) >> 2) + 2;
    else
        nw = ((ddfstop - ddfstrt) >> 3) + 1;
    unit = fmode == 0 ? 1u : fmode == 3 ? 4u : 2u;
    nw = (nw + unit - 1) / unit * unit;
    if (nw > 256)
        nw = 256;
    /* the planes' words of this line, and the pointers on to the next */
    for (p = 0; p < planes; p++) {
        uint32_t off = 0xE0u + 4u * p, pt = ((uint32_t)o->reg[off / 2] << 16 | o->reg[off / 2 + 1]) & ~1u, i;
        int32_t mod = (int16_t)o->reg[(p & 1u) ? 0x10A / 2 : 0x108 / 2];
        for (i = 0; i < nw; i++)
            data[p][i] = (uint16_t)rw(o, pt + 2u * i);
        pt += 2u * nw + (uint32_t)mod;
        o->reg[off / 2] = (uint16_t)(pt >> 16);
        o->reg[off / 2 + 1] = (uint16_t)pt;
    }
    /* the first fetched pixel's position, in hires pixels from horizontal position 0 */
    first = ddfstrt * 4u + (hires || shres ? 18u : 34u);
    for (x = 0; x < ow; x++) {
        /* superhires: both pixels of a hires one go through HAM's hold, the two shown blended as a
         * monitor shows them (BlockQuest's HAM7 sets one colour component on each) */
        uint32_t sub, nsub = shres ? 2u : 1u, sr = 0, sg = 0, sb = 0;
        for (sub = 0; sub < nsub; sub++) {
        uint32_t pos = hstart * 2u + x, c = 0, rgb;
        for (p = 0; p < planes; p++) {
            uint32_t delay = (p & 1u) ? (con1 >> 4) & 15u : con1 & 15u, idx;
            int32_t rel = (int32_t)pos - (int32_t)first - (int32_t)(delay * 2u);
            if (rel < 0)
                continue;
            idx = shres ? (uint32_t)rel * 2u + sub : hires ? (uint32_t)rel : (uint32_t)rel / 2u;
            if (idx >= nw * 16u)
                continue;
            c |= ((data[p][idx >> 4] >> (15u - (idx & 15u))) & 1u) << p;
        }
        if (dpf) {
            uint32_t pf1 = (c & 1u) | ((c >> 1) & 2u) | ((c >> 2) & 4u) | ((c >> 3) & 8u);
            uint32_t pf2 = ((c >> 1) & 1u) | ((c >> 2) & 2u) | ((c >> 3) & 4u) | ((c >> 4) & 8u);
            uint32_t ofs = (con3 >> 10) & 7u, pf2of = ofs ? 1u << ofs : 8u;   /* never written: OCS' 8 */
            pfm[x] = (uint8_t)((pf1 ? 1u : 0u) | (pf2 ? 2u : 0u));
            if ((con2 & 0x40u) ? (pf2 != 0) : (pf1 == 0))
                c = pf2 ? (pf2 + pf2of) & 0xFFu : 0;
            else
                c = pf1;
            rgb = o->pal[c];
        } else if (ham && planes == 6) {
            uint32_t v = (c & 15u) * 17u;
            switch (c >> 4) {
            case 0: hold = o->pal[(c & 15u) ^ (con4 >> 8)]; break;
            case 1: hold = (hold & 0xFFFF00u) | v; break;
            case 2: hold = (hold & 0x00FFFFu) | v << 16; break;
            default: hold = (hold & 0xFF00FFu) | v << 8; break;
            }
            rgb = hold;
        } else if (ham && planes == 8) {
            uint32_t v = (c >> 2) << 2 | (c >> 6);
            switch (c & 3u) {
            case 0: hold = o->pal[((c >> 2) ^ (con4 >> 8)) & 0xFFu]; break;
            case 1: hold = (hold & 0xFFFF00u) | v; break;
            case 2: hold = (hold & 0x00FFFFu) | v << 16; break;
            default: hold = (hold & 0xFF00FFu) | v << 8; break;
            }
            rgb = hold;
        } else if (planes == 6 && !(con2 & 0x200u) && (c & 32u)) {
            rgb = (o->pal[(c & 31u) ^ ((con4 >> 8) & 31u)] >> 1) & 0x7F7F7Fu;   /* extra half-brite */
        } else {
            rgb = o->pal[(c ^ (con4 >> 8)) & 0xFFu];
        }
        if (!dpf)
            pfm[x] = (uint8_t)(c ? 2u : 0u);             /* a single playfield's priority is PF2P's */
        sr += (rgb >> 16) & 0xFFu;
        sg += (rgb >> 8) & 0xFFu;
        sb += rgb & 0xFFu;
        }
        out[x] = 0xFF000000u | (sr / nsub) << 16 | (sg / nsub) << 8 | sb / nsub;
    }
}

/* the sprites' DMA for this line: a sprite reads its position and control words, waits for its
 * first line, reads two data words a line until its last, then the next pair of control words */
static void sprites_line(ocs_t *o, uint32_t line)
{
    unsigned n;
    for (n = 0; n < 8; n++) {
        int guard = 2;
        o->spr[n].show = 0;
        while (guard-- > 0) {
            uint32_t pos, ctl;
            switch (o->spr[n].state) {
            case 0:
                if (!o->spr[n].ptr || o->spr[n].ptr + 4 > o->size)
                    { o->spr[n].state = 3; break; }
                pos = rw(o, o->spr[n].ptr);
                ctl = rw(o, o->spr[n].ptr + 2);
                o->spr[n].ptr += 4;
                if (!pos && !ctl) { o->spr[n].state = 3; break; }
                o->spr[n].vstart = (pos >> 8) | ((ctl & 4u) << 6);
                o->spr[n].vstop = (ctl >> 8) | ((ctl & 2u) << 7);
                o->spr[n].hstart = (pos & 0xFFu) << 1 | (ctl & 1u);
                o->spr[n].attach = (ctl & 0x80u) != 0;
                o->spr[n].state = 1;
                /* fall through */
            case 1:
                if (line < o->spr[n].vstart)
                    break;
                if (line >= o->spr[n].vstop) { o->spr[n].state = 0; continue; }
                o->spr[n].state = 2;
                /* fall through */
            case 2:
                if (line >= o->spr[n].vstop) { o->spr[n].state = 0; continue; }
                o->spr[n].a = rw(o, o->spr[n].ptr);
                o->spr[n].b = rw(o, o->spr[n].ptr + 2);
                o->spr[n].ptr += 4;
                o->spr[n].show = 1;
                break;
            default:
                break;
            }
            break;
        }
    }
}

/* the sprites shown on this line over row (hires pixels from horizontal position h0*2) */
static void sprites_draw(ocs_t *o, uint32_t *row, uint32_t h0, uint32_t w)
{
    uint32_t con2 = o->reg[0x104 / 2], p1 = con2 & 7u, p2 = (con2 >> 3) & 7u;
    int n;
    for (n = 7; n >= 0; n--) {
        uint32_t k, hs, g = (uint32_t)n / 2u;
        int att = (n & 1) && o->spr[n].attach && o->spr[n - 1].show;
        if (!o->spr[n].show)
            continue;
        if (!(n & 1) && n + 1 < 8 && o->spr[n + 1].show && o->spr[n + 1].attach)
            continue;                                   /* drawn with its attached partner */
        hs = o->spr[n].hstart + 1u;
        for (k = 0; k < 16; k++) {
            uint32_t bit = 15u - k, v, col, x, r;
            v = ((o->spr[n].a >> bit) & 1u) | ((o->spr[n].b >> bit) & 1u) << 1;
            if (att) {
                v = v << 2 | ((o->spr[n - 1].a >> bit) & 1u) | ((o->spr[n - 1].b >> bit) & 1u) << 1;
                col = 16u + v;
            } else
                col = 16u + 4u * g + v;
            if (!v || hs + k < h0)
                continue;
            x = (hs + k - h0) * 2u;
            if (x + 1 >= w)
                break;
            for (r = 0; r < 2; r++) {
                uint8_t f = pfm[x + r];
                if (((f & 1u) && g >= p1) || ((f & 2u) && g >= p2))
                    continue;                           /* a playfield in front */
                row[x + r] = 0xFF000000u | o->pal[col & 0xFFu];
            }
        }
    }
}

/* the display window of the line as the registers are now: vertical lines [v0, v1), horizontal
 * positions [h0, h1) in lores pixels */
static void diw(const ocs_t *o, uint32_t *v0, uint32_t *v1, uint32_t *h0, uint32_t *h1)
{
    uint32_t ds = o->reg[0x8E / 2], de = o->reg[0x90 / 2], hi = o->reg[0x1E4 / 2];
    *v0 = ds >> 8;
    *h0 = ds & 0xFFu;
    *v1 = (de >> 8) | ((de & 0x8000u) ? 0u : 0x100u);
    *h1 = (de & 0xFFu) | 0x100u;
    if (hi && (o->reg[0x100 / 2] & 1u)) {       /* ECS' DIWHIGH */
        *v0 |= (hi & 7u) << 8;
        *v1 = (de >> 8) | ((hi >> 8) & 7u) << 8;
        *h0 |= ((hi >> 5) & 1u) << 8;
        *h1 = (de & 0xFFu) | ((hi >> 13) & 1u) << 8;
    }
    /* a stop before the start never matches in this frame: the window stays open to the end of
     * the frame or line (Maldita Castilla sets DIWSTOP 2ba0 with DIWHIGH 3010) */
    if (*v1 <= *v0)
        *v1 = 0x200u;
    if (*h1 <= *h0)
        *h1 = 0x1E0u;
}

#define FIRSTLINE 0x1Au
#define LASTLINE  0x138u
#define HMIN      0x40u
#define HMAX      0x1E0u
#define CW        ((HMAX - HMIN) * 2u)

int qrx_os3_ocs_frame(qrx_mos_t *m, const uint8_t **buf, uint32_t *bw, uint32_t *bh)
{
    static ocs_t o;
    static uint32_t *canvas, *pix;
    static uint8_t drawn[LASTLINE];
    uint32_t dma, i, line, bx0 = CW, bx1 = 0, by0 = LASTLINE, by1 = 0, ow, oh, yrep, y;
    unsigned budget = 40000;
    int anyhires = 0, lace = 0, dbg = 0;
    uint32_t lastkey = 0xFFFFFFFFu;
    static unsigned frames;
    if (m->mem_size < 0x00E00000u)
        return 0;
    o.mem = m->mem;
    o.size = m->mem_size;
    dma = rw(&o, DMAC);
    o.cop1 = rw(&o, CUST + 0x80) << 16 | rw(&o, CUST + 0x82);
    if ((dma & 0x0380u) != 0x0380u || !o.cop1 || o.cop1 >= o.size) {
        static unsigned idle;
        if (idle++ % 200u == 0 && qrx_mos_env_on("QRX_OCSDEBUG"))
            qrx_mos_log(m, "ocs: off: cop1 %08x cop2 %08x dmacon %04x", o.cop1,
                        rw(&o, CUST + 0x84) << 16 | rw(&o, CUST + 0x86), dma);
        return 0;
    }
    if (!canvas && !(canvas = (uint32_t *)malloc((size_t)CW * LASTLINE * 4)))
        return 0;
    if (!pix && !(pix = (uint32_t *)malloc((size_t)CW * LASTLINE * 2 * 4)))
        return 0;
    /* the registers keep what the copper wrote last frame, unless the program wrote them since */
    for (i = 0; i < 256; i++) {
        uint16_t r = (uint16_t)rw(&o, CUST + 2u * i);
        uint32_t c = (uint32_t)m->mem[PAL + 4u * i + 1] << 16 | (uint32_t)m->mem[PAL + 4u * i + 2] << 8 | m->mem[PAL + 4u * i + 3];
        if (!o.seen || r != o.ram_reg[i])
            o.reg[i] = o.ram_reg[i] = r;
        if (!o.seen || c != o.ram_pal[i])
            o.pal[i] = o.ram_pal[i] = c;
    }
    o.seen = 1;
    o.pc = o.cop1;
    o.ended = 0;
    o.ptw_last = o.ptw;
    o.ptw = 0;
    o.dma = dma;
    for (i = 0; i < 8; i++) {
        o.spr[i].ptr = ((uint32_t)o.reg[(0x120u + 4u * i) / 2] << 16 | o.reg[(0x122u + 4u * i) / 2]) & ~1u;
        o.spr[i].state = 0;
    }
    dbg = frames++ % 100u == 5u && qrx_mos_env_on("QRX_OCSDEBUG");
    memset(drawn, 0, sizeof drawn);
    if (dbg && qrx_mos_env_on("QRX_OCSLIST")) {
        uint32_t a = o.cop1, k;
        char ln[200];
        for (k = 0; k < 400; k += 8, a += 32) {
            unsigned j, n = 0;
            for (j = 0; j < 8; j++)
                n += (unsigned)snprintf(ln + n, sizeof ln - n, " %04x,%04x", rw(&o, a + 4 * j), rw(&o, a + 4 * j + 2));
            qrx_mos_log(m, "ocs: list %08x:%s", a, ln);
            if (strstr(ln, "ffff,fffe"))
                break;
        }
    }
    copper_run(&o, 0, 0x10, &budget);
    for (line = 1; line < LASTLINE; line++) {
        uint32_t v0, v1, h0, h1, con0;
        copper_run(&o, line - 1, 0xE2, &budget);        /* the rest of the line before */
        copper_run(&o, line, 0x20, &budget);            /* up to the start of the display */
        diw(&o, &v0, &v1, &h0, &h1);
        if (line >= 25u && (o.dma & 0x220u) == 0x220u)
            sprites_line(&o, line);
        else
            for (i = 0; i < 8; i++)
                o.spr[i].show = 0;
        if (dbg) {
            uint32_t key = o.reg[0x8E / 2] ^ o.reg[0x90 / 2] << 3 ^ o.reg[0x92 / 2] << 7 ^ o.reg[0x94 / 2] << 11 ^
                           o.reg[0x100 / 2] << 15 ^ o.reg[0x102 / 2] << 2 ^ o.reg[0x1E4 / 2] << 17 ^ o.reg[0x1FC / 2] << 21;
            if (key != lastkey)
                qrx_mos_log(m, "ocs:  line %u: diw %04x-%04x high %04x ddf %04x-%04x con0 %04x con1 %04x fmode %04x mod %04x/%04x",
                            line, o.reg[0x8E / 2], o.reg[0x90 / 2], o.reg[0x1E4 / 2], o.reg[0x92 / 2], o.reg[0x94 / 2],
                            o.reg[0x100 / 2], o.reg[0x102 / 2], o.reg[0x1FC / 2], o.reg[0x108 / 2], o.reg[0x10A / 2]);
            lastkey = key;
        }
        if (line < v0 || line >= v1)
            continue;
        con0 = o.reg[0x100 / 2];
        if (h0 < HMIN) h0 = HMIN;
        if (h1 > HMAX) h1 = HMAX;
        if (h1 <= h0 || line < FIRSTLINE) {
            if ((con0 & 0x7010u) && (o.dma & 0x300u) == 0x300u) {   /* fetched all the same: the pointers move on */
                static uint32_t scratch[CW];
                render_line(&o, scratch, HMIN, 2);
            }
            continue;
        }
        {
            uint32_t *row = canvas + (size_t)line * CW, x0 = (h0 - HMIN) * 2u, x1 = (h1 - HMIN) * 2u;
            for (i = 0; i < CW; i++)
                row[i] = 0xFF000000u | o.pal[0];
            /* a copper list that sets the pointers further down shows no planes above that (they
             * would be the last frame's leftovers) */
            memset(pfm, 0, x1 - x0 < sizeof pfm ? x1 - x0 : sizeof pfm);
            if ((con0 & 0x7010u) && (o.ptw || !o.ptw_last) && (o.dma & 0x300u) == 0x300u)
                render_line(&o, row + x0, h0, x1 - x0);
            sprites_draw(&o, row + x0, h0, x1 - x0);
            drawn[line] = 1;
            if (x0 < bx0) bx0 = x0;
            if (x1 > bx1) bx1 = x1;
            if (line < by0) by0 = line;
            if (line + 1 > by1) by1 = line + 1;
            if (con0 & 0x8040u) anyhires = 1;
            if (con0 & 4u) lace = 1;
        }
    }
    if (by1 <= by0 || bx1 <= bx0)
        return 0;
    ow = bx1 - bx0;
    yrep = lace ? 1u : 2u;                       /* a line is two hires pixels high, as on a monitor */
    (void)anyhires;
    oh = (by1 - by0) * yrep;
    for (line = by0, y = 0; line < by1; line++, y += yrep) {
        uint32_t r, *d = pix + (size_t)y * ow;
        if (drawn[line])
            memcpy(d, canvas + (size_t)line * CW + bx0, ow * 4u);
        else
            for (i = 0; i < ow; i++)
                d[i] = 0xFF000000u;
        for (r = 1; r < yrep; r++)
            memcpy(d + (size_t)r * ow, d, ow * 4u);
    }
    if (qrx_mos_env_on("QRX_OCSDEBUG")) {
        static unsigned n;
        if (n++ % 50u == 0)
            qrx_mos_log(m, "ocs: cop1 %08x dma %04x diw %04x-%04x ddf %04x-%04x con0 %04x con1 %04x con2 %04x "
                        "con3 %04x fmode %04x mod %04x/%04x -> %ux%u (lines %u-%u), copper %u left, %u blits",
                        o.cop1, dma, o.reg[0x8E / 2], o.reg[0x90 / 2], o.reg[0x92 / 2], o.reg[0x94 / 2],
                        o.reg[0x100 / 2], o.reg[0x102 / 2], o.reg[0x104 / 2], o.reg[0x106 / 2], o.reg[0x1FC / 2],
                        o.reg[0x108 / 2], o.reg[0x10A / 2], ow, oh, by0, by1, budget, rw(&o, 0xDFD404u) << 16 | rw(&o, 0xDFD406u));
    }
    {   /* QRX_OCS_PPM=file: every 50th frame as a PPM (the display without a screen to show it) */
        const char *f = getenv("QRX_OCS_PPM");
        static unsigned shots;
        if (f && shots++ % 50u == 0) {
            FILE *fp = fopen(f, "wb");
            if (fp) {
                fprintf(fp, "P6\n%u %u\n255\n", ow, oh);
                for (i = 0; i < ow * oh; i++) {
                    uint8_t rgb[3] = { (uint8_t)(pix[i] >> 16), (uint8_t)(pix[i] >> 8), (uint8_t)pix[i] };
                    fwrite(rgb, 1, 3, fp);
                }
                fclose(fp);
            }
        }
    }
    *buf = (const uint8_t *)pix;
    *bw = ow;
    *bh = oh;
    return 1;
}
