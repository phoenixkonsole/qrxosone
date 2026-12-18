#ifndef QRX_D3DSH_H
#define QRX_D3DSH_H
/* Direct3D 9 shader programs (vs_1_1 to vs_3_0, ps_2_0 to ps_3_0) as token streams: decoded once,
 * then run per vertex (Direct3D on the guest's behalf) or per pixel (the software renderer). The
 * GL renderer translates the same decoded program to GLSL (qrx_d3dsh_glsl.h).
 *
 * Inputs and outputs are named by their semantics (usage, index). A program's inputs and outputs
 * get slots 0..n-1 in register order; a vertex carries a pixel program's inputs in that order.
 * Shader model 2 and older registers get the semantics they stand for: vs oPos POSITION0, oD#
 * COLOR#, oT# TEXCOORD#, oFog FOG0, oPts PSIZE0; ps v# COLOR#, t# TEXCOORD#.
 *
 * Header only, everything static: each user compiles its own copy. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { QSH_POSITION = 0, QSH_BLENDWEIGHT, QSH_BLENDINDICES, QSH_NORMAL, QSH_PSIZE, QSH_TEXCOORD, QSH_TANGENT,
       QSH_BINORMAL, QSH_TESSFACTOR, QSH_POSITIONT, QSH_COLOR, QSH_FOG, QSH_DEPTH, QSH_SAMPLE };
/* register types */
enum { QR_TEMP = 0, QR_INPUT = 1, QR_CONST = 2, QR_ADDR = 3, QR_TEXTURE = 3, QR_RASTOUT = 4, QR_ATTROUT = 5, QR_OUTPUT = 6,
       QR_CONSTINT = 7, QR_COLOROUT = 8, QR_DEPTHOUT = 9, QR_SAMPLER = 10, QR_CONST2 = 11, QR_CONST3 = 12, QR_CONST4 = 13,
       QR_CONSTBOOL = 14, QR_LOOP = 15, QR_TEMPF16 = 16, QR_MISC = 17, QR_LABEL = 18, QR_PRED = 19 };
/* opcodes */
enum { QO_NOP = 0, QO_MOV, QO_ADD, QO_SUB, QO_MAD, QO_MUL, QO_RCP, QO_RSQ, QO_DP3, QO_DP4, QO_MIN, QO_MAX, QO_SLT, QO_SGE,
       QO_EXP, QO_LOG, QO_LIT, QO_DST, QO_LRP, QO_FRC, QO_M4x4, QO_M4x3, QO_M3x4, QO_M3x3, QO_M3x2, QO_CALL, QO_CALLNZ,
       QO_LOOP, QO_RET, QO_ENDLOOP, QO_LABEL, QO_DCL, QO_POW, QO_CRS, QO_SGN, QO_ABS, QO_NRM, QO_SINCOS, QO_REP,
       QO_ENDREP, QO_IF, QO_IFC, QO_ELSE, QO_ENDIF, QO_BREAK, QO_BREAKC, QO_MOVA, QO_DEFB, QO_DEFI,
       QO_TEXCOORD = 64, QO_TEXKILL, QO_TEX, QO_TEXBEM, QO_TEXBEML, QO_TEXREG2AR, QO_TEXREG2GB, QO_TEXM3x2PAD,
       QO_TEXM3x2TEX, QO_TEXM3x3PAD, QO_TEXM3x3TEX, QO_RESERVED0, QO_TEXM3x3SPEC, QO_TEXM3x3VSPEC, QO_EXPP, QO_LOGP,
       QO_CND, QO_DEF, QO_TEXREG2RGB, QO_TEXDP3TEX, QO_TEXM3x2DEPTH, QO_TEXDP3, QO_TEXM3x3, QO_TEXDEPTH, QO_CMP,
       QO_BEM, QO_DP2ADD, QO_DSX, QO_DSY, QO_TEXLDD, QO_SETP, QO_TEXLDL, QO_BREAKP };

#define QSH_MAXINS 2048
#define QSH_MAXIO 16
typedef struct { uint32_t tok, rel; } QShParam;     /* a register token and its relative address token (0: none) */
typedef struct {
    uint16_t op, ctrl;          /* ctrl: texld 1 project 2 bias; comparisons 1 gt 2 eq 3 ge 4 lt 5 ne 6 le */
    uint8_t np;                 /* params: the destination (if any) first, then the sources */
    bool pred, has_dst;
    int16_t match;              /* if: its else or endif; else: its endif; loop/rep: the end; end: its start */
    QShParam p[6];
} QShIns;
typedef struct {
    uint8_t usage, index, reg, mask;
} QShIO;
typedef struct {
    bool ok, ps;
    int major, minor;
    unsigned nins;
    QShIns *ins;                         /* malloc'd */
    QShIO in[QSH_MAXIO], out[QSH_MAXIO];  /* register order */
    unsigned nin, nout;
    int8_t in_slot[32], out_slot[16];    /* register (ps < 3: v0 v1 at 0 1, t# at 8 + #) -> slot, -1 none */
    uint8_t samp_type[16];               /* 0 unused, 2 2D, 3 cube, 4 volume */
    float defc[256][4]; uint8_t defc_set[256];
    int32_t defi[16][4]; uint16_t defi_set;
    uint16_t defb, defb_set;
    bool vpos, vface, depth_out;
    unsigned ncolor_out;                 /* oC# written: highest + 1 */
    int pos_slot;                        /* vs: the POSITION output's slot */
    char err[64];
} QShader;

static unsigned qsh_regtype(uint32_t t) { return ((t >> 28) & 7u) | ((t >> 8) & 0x18u); }
static unsigned qsh_regnum(uint32_t t) { return t & 0x7FFu; }

/* SM1 parameter counts (sources; destination added below) */
static int qsh_sm1_nsrc(unsigned op)
{
    switch (op) {
    case QO_NOP: case QO_RET: case QO_ENDLOOP: case QO_ENDREP: case QO_ELSE: case QO_ENDIF: case QO_BREAK: return 0;
    case QO_MOV: case QO_RCP: case QO_RSQ: case QO_EXP: case QO_LOG: case QO_LIT: case QO_FRC: case QO_ABS: case QO_NRM:
    case QO_MOVA: case QO_SGN: case QO_EXPP: case QO_LOGP: case QO_DSX: case QO_DSY: return 1;
    case QO_ADD: case QO_SUB: case QO_MUL: case QO_DP3: case QO_DP4: case QO_MIN: case QO_MAX: case QO_SLT: case QO_SGE:
    case QO_DST: case QO_M4x4: case QO_M4x3: case QO_M3x4: case QO_M3x3: case QO_M3x2: case QO_POW: case QO_CRS:
    case QO_SETP: case QO_TEXLDL: return 2;
    case QO_MAD: case QO_LRP: case QO_CND: case QO_CMP: case QO_DP2ADD: return 3;
    case QO_SINCOS: return 3;
    case QO_TEXLDD: return 4;
    default: return -1;
    }
}

static void qsh_free(QShader *s) { free(s->ins); s->ins = NULL; }

/* Decode tokens (version first, up to the end token, at most max). */
static bool qsh_parse(QShader *s, const uint32_t *t, unsigned max)
{
    unsigned pc = 1, n = 0;
    int stack[64], sp = 0;
    memset(s, 0, sizeof *s);
    memset(s->in_slot, -1, sizeof s->in_slot);
    memset(s->out_slot, -1, sizeof s->out_slot);
    s->pos_slot = -1;
    if (!max) return false;
    uint32_t ver = t[0];
    s->ps = (ver >> 16) == 0xFFFFu;
    if (!s->ps && (ver >> 16) != 0xFFFEu) { strcpy(s->err, "no version token"); return false; }
    s->major = (ver >> 8) & 0xFF; s->minor = ver & 0xFF;
    if (s->major > 3 || (s->ps && s->major < 2)) { strcpy(s->err, "unsupported version"); return false; }
    s->ins = calloc(QSH_MAXINS, sizeof(QShIns));
    if (!s->ins) return false;
    while (pc < max) {
        uint32_t it = t[pc++], op = it & 0xFFFFu;
        if (op == 0xFFFFu) break;
        if (op == 0xFFFEu) { pc += (it >> 16) & 0x7FFFu; continue; }
        if (op == 0xFFFDu) continue;                           /* phase */
        unsigned len;
        if (s->major >= 2) len = (it >> 24) & 0xFu;
        else if (op == QO_DCL) len = 2;
        else if (op == QO_DEF) len = 5;
        else {
            int ns = qsh_sm1_nsrc(op);
            if (op == QO_LOOP) len = 2; else if (op == QO_CALL || op == QO_LABEL || op == QO_REP || op == QO_IF) len = 1;
            else if (op == QO_CALLNZ || op == QO_IFC || op == QO_BREAKC) len = 2;
            else if (ns < 0) { snprintf(s->err, sizeof s->err, "op %u in shader model 1", (unsigned)op); goto bad; }
            else len = (unsigned)ns + (ns || op == QO_NOP ? 1u : 0u);
            if (op == QO_NOP) len = 0;
        }
        if (pc + len > max) { strcpy(s->err, "truncated"); goto bad; }
        const uint32_t *p = t + pc;
        pc += len;
        if (op == QO_DCL) {
            uint32_t d = p[0], r = p[1];
            unsigned ty = qsh_regtype(r), rn = qsh_regnum(r), mask = (r >> 16) & 0xF;
            if (ty == QR_SAMPLER) { if (rn < 16) s->samp_type[rn] = (uint8_t)((d >> 27) & 0xF); continue; }
            if (ty == QR_MISC) { if (rn == 0) s->vpos = true; else s->vface = true; continue; }
            uint8_t usage = (uint8_t)(d & 0x1F), index = (uint8_t)((d >> 16) & 0xF);
            if (s->ps && s->major < 3) {                       /* v#: colours, t#: texture coordinates */
                if (ty == QR_INPUT) { usage = QSH_COLOR; index = (uint8_t)rn; }
                else if (ty == QR_TEXTURE) { usage = QSH_TEXCOORD; index = (uint8_t)rn; rn += 8; }
                else continue;
            } else if (ty == QR_OUTPUT && !s->ps) {
                if (rn < 16 && s->nout < QSH_MAXIO) {
                    s->out_slot[rn] = (int8_t)s->nout;
                    s->out[s->nout++] = (QShIO){ usage, index, (uint8_t)rn, (uint8_t)mask };
                    if (usage == QSH_POSITION && index == 0) s->pos_slot = s->out_slot[rn];
                }
                continue;
            } else if (ty != QR_INPUT) continue;
            if (rn < 32 && s->in_slot[rn] < 0 && s->nin < QSH_MAXIO) {
                s->in_slot[rn] = (int8_t)s->nin;
                s->in[s->nin++] = (QShIO){ usage, index, (uint8_t)rn, (uint8_t)mask };
            }
            continue;
        }
        if (op == QO_DEF) { unsigned rn = qsh_regnum(p[0]); if (rn < 256) { memcpy(s->defc[rn], p + 1, 16); s->defc_set[rn] = 1; } continue; }
        if (op == QO_DEFI) { unsigned rn = qsh_regnum(p[0]); if (rn < 16) { memcpy(s->defi[rn], p + 1, 16); s->defi_set |= (uint16_t)(1u << rn); } continue; }
        if (op == QO_DEFB) { unsigned rn = qsh_regnum(p[0]); if (rn < 16) { if (p[1]) s->defb |= (uint16_t)(1u << rn); s->defb_set |= (uint16_t)(1u << rn); } continue; }
        if (n >= QSH_MAXINS) { strcpy(s->err, "too long"); goto bad; }
        QShIns *in = &s->ins[n];
        in->op = (uint16_t)op; in->ctrl = (uint16_t)((it >> 16) & 0xFF); in->pred = (it >> 28) & 1; in->match = -1;
        /* split the params, with their relative address tokens */
        {
            unsigned k = 0, np = 0;
            bool rel_tok = s->major >= 2;
            while (k < len && np < 6) {
                uint32_t pt = p[k++], rel = 0;
                if ((pt & (1u << 13)) && rel_tok && k < len) rel = p[k++];
                else if ((pt & (1u << 13))) rel = 0xB0000000u;     /* vs_1_1: a0.x */
                in->p[np++] = (QShParam){ pt, rel };
            }
            in->np = (uint8_t)np;
        }
        switch (op) {
        case QO_NOP: case QO_CALL: case QO_CALLNZ: case QO_LOOP: case QO_RET: case QO_ENDLOOP: case QO_LABEL: case QO_REP:
        case QO_ENDREP: case QO_IF: case QO_IFC: case QO_ELSE: case QO_ENDIF: case QO_BREAK: case QO_BREAKC: case QO_BREAKP:
            in->has_dst = false; break;
        default: in->has_dst = in->np > 0; break;
        }
        /* where a predicate token sits: after the destination */
        if (in->has_dst) {
            unsigned ty = qsh_regtype(in->p[0].tok), rn = qsh_regnum(in->p[0].tok);
            if (ty == QR_OUTPUT && !s->ps && s->major < 3) {             /* vs_2: oT# */
                unsigned r = 8 + rn;
                if (rn < 8 && s->out_slot[r] < 0 && s->nout < QSH_MAXIO) { s->out_slot[r] = (int8_t)s->nout; s->out[s->nout++] = (QShIO){ QSH_TEXCOORD, (uint8_t)rn, (uint8_t)r, 15 }; }
            } else if (ty == QR_ATTROUT && rn < 2) {                     /* oD# */
                unsigned r = 4 + rn;
                if (s->out_slot[r] < 0 && s->nout < QSH_MAXIO) { s->out_slot[r] = (int8_t)s->nout; s->out[s->nout++] = (QShIO){ QSH_COLOR, (uint8_t)rn, (uint8_t)r, 15 }; }
            } else if (ty == QR_RASTOUT && rn < 3) {                     /* oPos, oFog, oPts */
                unsigned r = rn;
                if (s->out_slot[r] < 0 && s->nout < QSH_MAXIO) {
                    s->out_slot[r] = (int8_t)s->nout;
                    s->out[s->nout++] = (QShIO){ (uint8_t)(rn == 0 ? QSH_POSITION : rn == 1 ? QSH_FOG : QSH_PSIZE), 0, (uint8_t)r, 15 };
                    if (rn == 0) s->pos_slot = s->out_slot[r];
                }
            } else if (ty == QR_COLOROUT && s->ps) { if (rn + 1 > s->ncolor_out) s->ncolor_out = rn + 1; }
            else if (ty == QR_DEPTHOUT) s->depth_out = true;
        }
        /* SM1 vertex programs and ps_2 programs without dcl for inputs they read */
        for (unsigned k = in->has_dst ? 1 : 0; k < in->np; k++) {
            unsigned ty = qsh_regtype(in->p[k].tok), rn = qsh_regnum(in->p[k].tok);
            if (s->ps && s->major < 3 && (ty == QR_INPUT || ty == QR_TEXTURE) && rn < 8) {
                unsigned r = ty == QR_TEXTURE ? 8 + rn : rn;
                if (s->in_slot[r] < 0 && s->nin < QSH_MAXIO) { s->in_slot[r] = (int8_t)s->nin; s->in[s->nin++] = (QShIO){ (uint8_t)(ty == QR_TEXTURE ? QSH_TEXCOORD : QSH_COLOR), (uint8_t)rn, (uint8_t)r, 15 }; }
            }
            if (ty == QR_MISC) { if (rn == 0) s->vpos = true; else s->vface = true; }
        }
        /* structure */
        if (op == QO_IF || op == QO_IFC || op == QO_LOOP || op == QO_REP) { if (sp < 64) stack[sp++] = (int)n; }
        else if (op == QO_ELSE) { if (sp) { s->ins[stack[sp - 1]].match = (int16_t)n; stack[sp - 1] = (int)n; } }
        else if (op == QO_ENDIF || op == QO_ENDLOOP || op == QO_ENDREP) {
            if (sp) { int o = stack[--sp]; s->ins[o].match = (int16_t)n; in->match = (int16_t)o; }
        }
        n++;
    }
    s->nins = n;
    /* an else's match was overwritten with its endif; ifs keep their else */
    for (unsigned i = 0; i < n; i++) if (s->ins[i].op == QO_ELSE && s->ins[i].match >= 0) {
        /* find the if that points here: nothing to do, else.match is the endif */
    }
    if (!s->ps && s->major < 2 && s->pos_slot < 0) { /* SM1 without oPos: keep going */ }
    s->ok = true;
    return true;
bad:
    free(s->ins); s->ins = NULL;
    return false;
}

/* ---------------------------------------------------------------- running */
typedef void (*QShSample)(void *user, unsigned sampler, const float coord[4], int mode, float lod, float out[4]);
typedef struct {
    float r[32][4];
    float in[QSH_MAXIO][4];          /* by input slot */
    float out[QSH_MAXIO][4];         /* by output slot (vertex programs) */
    float oc[4][4], odepth;          /* pixel programs */
    float vpos[4], vface;
    const float (*c)[4];             /* 256 (vs) or 224 (ps) */
    unsigned nc;
    const int32_t (*ci)[4];
    uint32_t cb;
    QShSample sample; void *user;
    bool discard;
} QShCtx;

static const float qsh_zero4[4] = { 0, 0, 0, 0 };

static const float *qsh_reg(const QShader *s, QShCtx *x, unsigned ty, int rn, int aL, float tmp[4])
{
    switch (ty) {
    case QR_TEMP: return rn >= 0 && rn < 32 ? x->r[rn] : qsh_zero4;
    case QR_INPUT: {
        int r = rn;
        if (r < 0 || r >= 32) return qsh_zero4;
        int sl = s->in_slot[r];
        return sl >= 0 ? x->in[sl] : qsh_zero4;
    }
    case QR_TEXTURE:
        if (s->ps) { if (rn < 0 || rn >= 8) return qsh_zero4; int sl = s->in_slot[8 + rn]; return sl >= 0 ? x->in[sl] : qsh_zero4; }
        return qsh_zero4;                                   /* a0 as a source: not supported */
    case QR_CONST: case QR_CONST2: case QR_CONST3: case QR_CONST4: {
        int r = rn + (ty == QR_CONST2 ? 2048 : ty == QR_CONST3 ? 4096 : ty == QR_CONST4 ? 6144 : 0);
        if (r < 0 || r >= 256) return qsh_zero4;
        if (s->defc_set[r]) return s->defc[r];
        return (unsigned)r < x->nc ? x->c[r] : qsh_zero4;
    }
    case QR_CONSTINT:
        if (rn < 0 || rn >= 16) return qsh_zero4;
        { const int32_t *v = (s->defi_set >> rn) & 1 ? s->defi[rn] : x->ci ? x->ci[rn] : NULL;
          for (int k = 0; k < 4; k++) tmp[k] = v ? (float)v[k] : 0; }
        return tmp;
    case QR_CONSTBOOL:
        tmp[0] = tmp[1] = tmp[2] = tmp[3] = (((s->defb_set >> rn) & 1 ? s->defb : x->cb) >> rn) & 1 ? 1.f : 0.f;
        return tmp;
    case QR_LOOP: tmp[0] = tmp[1] = tmp[2] = tmp[3] = (float)aL; return tmp;
    case QR_MISC: return rn == 0 ? x->vpos : (tmp[0] = tmp[1] = tmp[2] = tmp[3] = x->vface, tmp);
    case QR_OUTPUT: { int sl = rn >= 0 && rn < 16 ? s->out_slot[rn] : -1; return sl >= 0 ? x->out[sl] : qsh_zero4; }
    default: return qsh_zero4;
    }
}

typedef struct { int a0[4]; int aL; bool p0[4]; } QShAddr;

static int qsh_reladdr(const QShAddr *A, uint32_t rel)
{
    if (!rel) return 0;
    unsigned ty = qsh_regtype(rel), comp = (rel >> 16) & 3u;
    if (ty == QR_LOOP) return A->aL;
    return A->a0[comp];
}

static void qsh_src(const QShader *s, QShCtx *x, const QShAddr *A, const QShParam *p, float o[4])
{
    uint32_t t = p->tok;
    unsigned ty = qsh_regtype(t);
    int rn = (int)qsh_regnum(t);
    float tmp[4];
    if (t & (1u << 13)) rn += qsh_reladdr(A, p->rel);
    const float *v;
    if (ty == QR_ADDR && !s->ps) { for (int k = 0; k < 4; k++) tmp[k] = (float)A->a0[k]; v = tmp; }
    else if (ty == QR_PRED) { for (int k = 0; k < 4; k++) tmp[k] = A->p0[k] ? 1.f : 0.f; v = tmp; }
    else v = qsh_reg(s, x, ty, rn, A->aL, tmp);
    unsigned sw = (t >> 16) & 0xFF;
    float a[4] = { v[sw & 3], v[(sw >> 2) & 3], v[(sw >> 4) & 3], v[(sw >> 6) & 3] };
    switch ((t >> 24) & 0xF) {
    case 1: for (int k = 0; k < 4; k++) a[k] = -a[k]; break;
    case 2: for (int k = 0; k < 4; k++) a[k] = a[k] - 0.5f; break;
    case 3: for (int k = 0; k < 4; k++) a[k] = 0.5f - a[k]; break;
    case 4: for (int k = 0; k < 4; k++) a[k] = 2.f * (a[k] - 0.5f); break;
    case 5: for (int k = 0; k < 4; k++) a[k] = -2.f * (a[k] - 0.5f); break;
    case 6: for (int k = 0; k < 4; k++) a[k] = 1.f - a[k]; break;
    case 7: for (int k = 0; k < 4; k++) a[k] = 2.f * a[k]; break;
    case 8: for (int k = 0; k < 4; k++) a[k] = -2.f * a[k]; break;
    case 9: { float d = a[2] != 0 ? 1.f / a[2] : 0; a[0] *= d; a[1] *= d; break; }
    case 10: { float d = a[3] != 0 ? 1.f / a[3] : 0; a[0] *= d; a[1] *= d; break; }
    case 11: for (int k = 0; k < 4; k++) a[k] = fabsf(a[k]); break;
    case 12: for (int k = 0; k < 4; k++) a[k] = -fabsf(a[k]); break;
    case 13: for (int k = 0; k < 4; k++) a[k] = a[k] != 0 ? 0.f : 1.f; break;
    }
    memcpy(o, a, 16);
}

static void qsh_dst(const QShader *s, QShCtx *x, QShAddr *A, const QShIns *in, const float d[4])
{
    uint32_t t = in->p[0].tok;
    unsigned ty = qsh_regtype(t), mask = (t >> 16) & 0xF, mod = (t >> 20) & 0xF, shift = (t >> 24) & 0xF;
    int rn = (int)qsh_regnum(t);
    if (t & (1u << 13)) rn += qsh_reladdr(A, in->p[0].rel);
    float v[4];
    memcpy(v, d, 16);
    if (shift) { float f = shift < 8 ? (float)(1 << shift) : 1.f / (float)(1 << (16 - shift)); for (int k = 0; k < 4; k++) v[k] *= f; }
    if (mod & 1) for (int k = 0; k < 4; k++) v[k] = v[k] < 0 ? 0 : v[k] > 1 ? 1 : v[k] != v[k] ? 0 : v[k];
    if (in->pred) {                         /* (p0) / (!p0) with its swizzle */
        uint32_t pt = in->p[1].tok;
        unsigned sw = (pt >> 16) & 0xFF;
        bool neg = ((pt >> 24) & 0xF) == 13;
        for (int k = 0; k < 4; k++) if (A->p0[(sw >> (2 * k)) & 3] == neg) mask &= ~(1u << k);
    }
    float *o = NULL;
    switch (ty) {
    case QR_TEMP: if (rn >= 0 && rn < 32) o = x->r[rn]; break;
    case QR_ADDR:
        if (!s->ps) {
            for (int k = 0; k < 4; k++) if (mask & (1u << k))
                A->a0[k] = in->op == QO_MOVA && s->major >= 2 ? (int)floorf(v[k] + 0.5f) : (int)floorf(v[k]);
            return;
        }
        break;                              /* ps: t# as a destination (ps_1_x) */
    case QR_OUTPUT: if (rn >= 0 && rn < 16) { int sl = !s->ps && s->major < 3 ? (rn < 8 ? s->out_slot[8 + rn] : -1) : s->out_slot[rn]; if (sl >= 0) o = x->out[sl]; } break;
    case QR_ATTROUT: if (rn < 2) { int sl = s->out_slot[4 + rn]; if (sl >= 0) o = x->out[sl]; } break;
    case QR_RASTOUT: if (rn < 3) { int sl = s->out_slot[rn]; if (sl >= 0) { o = x->out[sl]; if (rn) { o[0] = v[0]; return; } } } break;
    case QR_COLOROUT: if (rn < 4) o = x->oc[rn]; break;
    case QR_DEPTHOUT: x->odepth = v[0]; return;
    case QR_PRED: for (int k = 0; k < 4; k++) if (mask & (1u << k)) A->p0[k] = v[k] != 0; return;
    default: break;
    }
    if (!o) return;
    for (int k = 0; k < 4; k++) if (mask & (1u << k)) o[k] = v[k];
}

static bool qsh_cmp(unsigned c, float a, float b)
{
    switch (c) { case 1: return a > b; case 2: return a == b; case 3: return a >= b; case 4: return a < b; case 5: return a != b; case 6: return a <= b; default: return false; }
}

/* Run the program: x->in (and x->c etc.) filled by the caller. */
static void qsh_run(const QShader *s, QShCtx *x)
{
    QShAddr A;
    memset(&A, 0, sizeof A);
    struct { int pc, count, step, kind, saved_aL; } ls[8];     /* loops and reps */
    int lsp = 0, cs[8], csp = 0;
    const QShIns *I = s->ins;
    int n = (int)s->nins;
    x->discard = false;
    for (int pc = 0; pc < n; pc++) {
        const QShIns *in = &I[pc];
        unsigned op = in->op;
        int sb = in->has_dst ? (in->pred ? 2 : 1) : 0;    /* first source */
        float a[4], b[4], c[4], d[4] = { 0, 0, 0, 0 };
        switch (op) {
        case QO_NOP: case QO_LABEL: continue;
        case QO_RET:
            if (csp) { pc = cs[--csp]; continue; }
            return;
        case QO_CALL: case QO_CALLNZ: {
            if (op == QO_CALLNZ) {
                qsh_src(s, x, &A, &in->p[1], a);
                bool neg = ((in->p[1].tok >> 24) & 0xF) == 13;
                if (qsh_regtype(in->p[1].tok) == QR_CONSTBOOL) { if (neg ? a[0] != 0 : a[0] == 0) continue; }
                else if (a[0] == 0) continue;
            }
            unsigned lbl = qsh_regnum(in->p[0].tok);
            int t = -1;
            for (int k = 0; k < n; k++) if (I[k].op == QO_LABEL && qsh_regnum(I[k].p[0].tok) == lbl) { t = k; break; }
            if (t < 0 || csp >= 8) continue;
            cs[csp++] = pc; pc = t;
            continue;
        }
        case QO_IF: case QO_IFC: {
            bool cond;
            if (op == QO_IF) {
                qsh_src(s, x, &A, &in->p[0], a);
                cond = a[0] != 0;
                if (qsh_regtype(in->p[0].tok) == QR_PRED) { unsigned sw = (in->p[0].tok >> 16) & 3; cond = A.p0[sw]; if (((in->p[0].tok >> 24) & 0xF) == 13) cond = !cond; }
            } else { qsh_src(s, x, &A, &in->p[0], a); qsh_src(s, x, &A, &in->p[1], b); cond = qsh_cmp(in->ctrl & 7, a[0], b[0]); }
            if (!cond) { if (in->match >= 0) pc = in->match; }   /* to the else (runs after it) or the endif */
            continue;
        }
        case QO_ELSE: if (in->match >= 0) pc = in->match; continue;   /* reached from the true branch */
        case QO_ENDIF: continue;
        case QO_LOOP: case QO_REP: {
            float tmp[4];
            const float *iv = qsh_reg(s, x, QR_CONSTINT, (int)qsh_regnum(in->p[op == QO_LOOP ? 1 : 0].tok), 0, tmp);
            int count = (int)iv[0], init = (int)iv[1], step = (int)iv[2];
            if (count <= 0 || lsp >= 8) { if (in->match >= 0) pc = in->match; continue; }
            if (count > 255) count = 255;
            ls[lsp].pc = pc; ls[lsp].count = count; ls[lsp].step = step; ls[lsp].kind = op; ls[lsp].saved_aL = A.aL;
            if (op == QO_LOOP) A.aL = init;
            lsp++;
            continue;
        }
        case QO_ENDLOOP: case QO_ENDREP:
            if (!lsp) continue;
            if (--ls[lsp - 1].count > 0) { if (ls[lsp - 1].kind == QO_LOOP) A.aL += ls[lsp - 1].step; pc = ls[lsp - 1].pc; }
            else { if (ls[lsp - 1].kind == QO_LOOP) A.aL = ls[lsp - 1].saved_aL; lsp--; }
            continue;
        case QO_BREAK: case QO_BREAKC: case QO_BREAKP: {
            bool brk = true;
            if (op == QO_BREAKC) { qsh_src(s, x, &A, &in->p[0], a); qsh_src(s, x, &A, &in->p[1], b); brk = qsh_cmp(in->ctrl & 7, a[0], b[0]); }
            else if (op == QO_BREAKP) { unsigned sw = (in->p[0].tok >> 16) & 3; brk = A.p0[sw]; if (((in->p[0].tok >> 24) & 0xF) == 13) brk = !brk; }
            if (!brk || !lsp) continue;
            int start = ls[lsp - 1].pc;
            if (ls[lsp - 1].kind == QO_LOOP) A.aL = ls[lsp - 1].saved_aL;
            lsp--;
            pc = I[start].match;               /* the end: continue after it */
            continue;
        }
        case QO_TEXKILL: {
            uint32_t t = in->p[0].tok;
            unsigned mask = (t >> 16) & 0xF;
            QShParam p = in->p[0];
            p.tok = (t & ~(0xFFu << 16)) | (0xE4u << 16);
            qsh_src(s, x, &A, &p, a);
            if (!mask) mask = 15;
            for (int k = 0; k < 4; k++) if ((mask & (1u << k)) && a[k] < 0) { x->discard = true; return; }
            continue;
        }
        default: break;
        }
        int ns = in->np - sb;
        if (ns > 0) qsh_src(s, x, &A, &in->p[sb], a);
        if (ns > 1 && op != QO_TEX && op != QO_TEXLDL && op != QO_TEXLDD) qsh_src(s, x, &A, &in->p[sb + 1], b);
        if (ns > 2 && op != QO_SINCOS && op != QO_TEXLDD) qsh_src(s, x, &A, &in->p[sb + 2], c);
        switch (op) {
        case QO_MOV: case QO_MOVA: memcpy(d, a, 16); break;
        case QO_ADD: for (int k = 0; k < 4; k++) d[k] = a[k] + b[k]; break;
        case QO_SUB: for (int k = 0; k < 4; k++) d[k] = a[k] - b[k]; break;
        case QO_MAD: for (int k = 0; k < 4; k++) d[k] = a[k] * b[k] + c[k]; break;
        case QO_MUL: for (int k = 0; k < 4; k++) d[k] = a[k] * b[k]; break;
        case QO_RCP: { float v = a[0]; v = v == 1.f ? 1.f : v == 0.f ? INFINITY : 1.f / v; d[0] = d[1] = d[2] = d[3] = v; break; }
        case QO_RSQ: { float v = fabsf(a[0]); v = v == 1.f ? 1.f : v == 0.f ? INFINITY : 1.f / sqrtf(v); d[0] = d[1] = d[2] = d[3] = v; break; }
        case QO_DP3: d[0] = d[1] = d[2] = d[3] = a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; break;
        case QO_DP4: d[0] = d[1] = d[2] = d[3] = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; break;
        case QO_MIN: for (int k = 0; k < 4; k++) d[k] = a[k] < b[k] ? a[k] : b[k]; break;
        case QO_MAX: for (int k = 0; k < 4; k++) d[k] = a[k] >= b[k] ? a[k] : b[k]; break;
        case QO_SLT: for (int k = 0; k < 4; k++) d[k] = a[k] < b[k] ? 1.f : 0.f; break;
        case QO_SGE: for (int k = 0; k < 4; k++) d[k] = a[k] >= b[k] ? 1.f : 0.f; break;
        case QO_EXP: d[0] = d[1] = d[2] = d[3] = exp2f(a[0]); break;
        case QO_EXPP: d[0] = exp2f(floorf(a[0])); d[1] = a[0] - floorf(a[0]); d[2] = exp2f(a[0]); d[3] = 1; if (s->major >= 2) d[0] = d[1] = d[3] = d[2]; break;
        case QO_LOG: { float v = fabsf(a[0]); d[0] = d[1] = d[2] = d[3] = v == 0 ? -INFINITY : log2f(v); break; }
        case QO_LOGP: { float v = fabsf(a[0]); float l = v == 0 ? -INFINITY : log2f(v); d[0] = d[1] = d[2] = d[3] = l;
                        if (s->major < 2 && v != 0) { int e; float m = frexpf(v, &e); d[0] = (float)(e - 1); d[1] = m * 2.f; d[3] = 1; } break; }
        case QO_LIT: { float nl = a[0], nh = a[1], pw = a[3]; if (pw < -127.9961f) pw = -127.9961f; if (pw > 127.9961f) pw = 127.9961f;
                       d[0] = 1; d[1] = nl > 0 ? nl : 0; d[2] = nl > 0 && nh > 0 ? powf(nh, pw) : 0; d[3] = 1; break; }
        case QO_DST: d[0] = 1; d[1] = a[1] * b[1]; d[2] = a[2]; d[3] = b[3]; break;
        case QO_LRP: for (int k = 0; k < 4; k++) d[k] = a[k] * (b[k] - c[k]) + c[k]; break;
        case QO_FRC: for (int k = 0; k < 4; k++) d[k] = a[k] - floorf(a[k]); break;
        case QO_M4x4: case QO_M4x3: case QO_M3x4: case QO_M3x3: case QO_M3x2: {
            int rows = op == QO_M4x4 || op == QO_M3x4 ? 4 : op == QO_M3x2 ? 2 : 3, len = op == QO_M4x4 || op == QO_M4x3 ? 4 : 3;
            for (int r = 0; r < rows; r++) {
                QShParam p = in->p[sb + 1];
                p.tok = (p.tok & ~0x7FFu) | ((qsh_regnum(p.tok) + (unsigned)r) & 0x7FFu);
                qsh_src(s, x, &A, &p, b);
                float v = 0; for (int k = 0; k < len; k++) v += a[k] * b[k];
                d[r] = v;
            }
            break;
        }
        case QO_POW: { float v = powf(fabsf(a[0]), b[0]); d[0] = d[1] = d[2] = d[3] = v; break; }
        case QO_CRS: d[0] = a[1] * b[2] - a[2] * b[1]; d[1] = a[2] * b[0] - a[0] * b[2]; d[2] = a[0] * b[1] - a[1] * b[0]; break;
        case QO_SGN: for (int k = 0; k < 4; k++) d[k] = a[k] > 0 ? 1.f : a[k] < 0 ? -1.f : 0.f; break;
        case QO_ABS: for (int k = 0; k < 4; k++) d[k] = fabsf(a[k]); break;
        case QO_NRM: { float l = a[0] * a[0] + a[1] * a[1] + a[2] * a[2]; l = l > 0 ? 1.f / sqrtf(l) : INFINITY; for (int k = 0; k < 4; k++) d[k] = a[k] * l; break; }
        case QO_SINCOS: d[0] = cosf(a[s->major >= 3 ? 0 : 3]); d[1] = sinf(a[s->major >= 3 ? 0 : 3]); if (s->major < 3) { d[0] = cosf(a[3]); d[1] = sinf(a[3]); } break;
        case QO_CND: for (int k = 0; k < 4; k++) d[k] = a[k] > 0.5f ? b[k] : c[k]; break;
        case QO_CMP: for (int k = 0; k < 4; k++) d[k] = a[k] >= 0 ? b[k] : c[k]; break;
        case QO_DP2ADD: d[0] = d[1] = d[2] = d[3] = a[0] * b[0] + a[1] * b[1] + c[0]; break;
        case QO_DSX: case QO_DSY: break;
        case QO_SETP: for (int k = 0; k < 4; k++) d[k] = qsh_cmp(in->ctrl & 7, a[k], b[k]) ? 1.f : 0.f; break;
        case QO_TEX: case QO_TEXLDL: case QO_TEXLDD: {
            unsigned smp = qsh_regnum(in->p[sb + 1].tok);
            int mode = op == QO_TEXLDL ? 3 : op == QO_TEXLDD ? 0 : (in->ctrl & 3);
            float co[4]; memcpy(co, a, 16);
            if (mode == 1 && co[3] != 0) { float q = 1.f / co[3]; co[0] *= q; co[1] *= q; co[2] *= q; }
            float t[4] = { 0, 0, 0, 1 };
            if (x->sample) x->sample(x->user, smp, co, mode, co[3], t);
            unsigned sw = (in->p[sb + 1].tok >> 16) & 0xFF;          /* ps_3: the sampler's swizzle */
            d[0] = t[sw & 3]; d[1] = t[(sw >> 2) & 3]; d[2] = t[(sw >> 4) & 3]; d[3] = t[(sw >> 6) & 3];
            break;
        }
        default: continue;                       /* ps_1_x texture ops and the like: not here */
        }
        if (in->has_dst) qsh_dst(s, x, &A, in, d);
    }
}
/* ---------------------------------------------------------------- fast pixel programs
 * Straight-line pixel programs (no flow control, predicates or relative addressing; nearly all
 * of them) are compiled once more, with every register resolved to a row of one register file:
 * the per pixel loop then reads no tokens. qsh_fast_compile fails for the rest: they run by
 * qsh_run. The constants are a separate array of 256 (the program's def values merged in:
 * qsh_fast_consts). */
enum { QF_R = 0, QF_IN = 32, QF_OC = 48, QF_VPOS = 52, QF_VFACE = 53, QF_DEPTH = 54, QF_ZERO = 55, QF_NREG = 56,
       QF_CONST = 0x8000 };
typedef struct { uint16_t r; uint8_t sw, mod; } QShFSrc;
typedef struct {
    uint16_t op, d;            /* d: register file row */
    uint8_t mask, sat, ns, smp, ssw, mode;
    float scale;               /* destination shift */
    QShFSrc s[3];
} QShF;
typedef struct { QShF *f; unsigned n; } QShFast;

static void qsh_fast_free(QShFast *F) { free(F->f); F->f = NULL; F->n = 0; }

static bool qsh_fast_src(const QShader *s, uint32_t t, QShFSrc *o)
{
    unsigned ty = qsh_regtype(t), rn = qsh_regnum(t);
    if (t & (1u << 13)) return false;
    o->sw = (uint8_t)((t >> 16) & 0xFF); o->mod = (uint8_t)((t >> 24) & 0xF);
    switch (ty) {
    case QR_TEMP: if (rn >= 32) return false; o->r = (uint16_t)(QF_R + rn); return true;
    case QR_INPUT: { int sl = rn < 32 ? s->in_slot[rn] : -1; o->r = (uint16_t)(sl >= 0 ? QF_IN + sl : QF_ZERO); return true; }
    case QR_TEXTURE: { int sl = rn < 8 ? s->in_slot[8 + rn] : -1; o->r = (uint16_t)(sl >= 0 ? QF_IN + sl : QF_ZERO); return true; }
    case QR_CONST: if (rn >= 256) return false; o->r = (uint16_t)(QF_CONST | rn); return true;
    case QR_MISC: o->r = (uint16_t)(rn == 0 ? QF_VPOS : QF_VFACE); return true;
    default: return false;
    }
}

static bool qsh_fast_compile(const QShader *s, QShFast *F)
{
    memset(F, 0, sizeof *F);
    if (!s->ok || !s->ps || !s->nins) return false;
    QShF *f = calloc(s->nins, sizeof *f);
    if (!f) return false;
    unsigned n = 0;
    for (unsigned i = 0; i < s->nins; i++) {
        const QShIns *in = &s->ins[i];
        unsigned op = in->op;
        if (op == QO_NOP) continue;
        if (in->pred) goto no;
        QShF *g = &f[n];
        g->op = (uint16_t)op; g->scale = 1.f;
        if (op == QO_TEXKILL) {
            if (!in->np || !qsh_fast_src(s, (in->p[0].tok & ~(0xFFu << 16)) | (0xE4u << 16), &g->s[0])) goto no;
            g->s[0].mod = 0;
            g->mask = (uint8_t)((in->p[0].tok >> 16) & 0xF); if (!g->mask) g->mask = 15;
            g->ns = 1; n++; continue;
        }
        int ns;
        switch (op) {
        case QO_MOV: case QO_RCP: case QO_RSQ: case QO_EXP: case QO_LOG: case QO_FRC: case QO_ABS: case QO_NRM: case QO_SGN:
        case QO_DSX: case QO_DSY: case QO_SINCOS: ns = 1; break;
        case QO_ADD: case QO_SUB: case QO_MUL: case QO_DP3: case QO_DP4: case QO_MIN: case QO_MAX: case QO_SLT: case QO_SGE:
        case QO_POW: case QO_CRS: ns = 2; break;
        case QO_MAD: case QO_LRP: case QO_CMP: case QO_CND: case QO_DP2ADD: ns = 3; break;
        case QO_TEX: case QO_TEXLDL: case QO_TEXLDD: ns = 1; break;
        default: goto no;
        }
        if (!in->has_dst || in->np < 1 + ns) goto no;
        for (int k = 0; k < ns; k++) if (!qsh_fast_src(s, in->p[1 + k].tok, &g->s[k])) goto no;
        if (op == QO_TEX || op == QO_TEXLDL || op == QO_TEXLDD) {
            if (in->np < 3) goto no;
            uint32_t st = in->p[2].tok;
            g->smp = (uint8_t)qsh_regnum(st); g->ssw = (uint8_t)((st >> 16) & 0xFF);
            g->mode = (uint8_t)(op == QO_TEXLDL ? 3 : op == QO_TEXLDD ? 0 : (in->ctrl & 3));
        }
        if (op == QO_SINCOS && s->major < 3) g->s[0].sw = (uint8_t)((g->s[0].sw >> 6) * 0x55u);   /* .w */
        g->ns = (uint8_t)ns;
        uint32_t t = in->p[0].tok;
        unsigned ty = qsh_regtype(t), rn = qsh_regnum(t), shift = (t >> 24) & 0xF;
        if (t & (1u << 13)) goto no;
        g->mask = (uint8_t)((t >> 16) & 0xF); g->sat = (uint8_t)(((t >> 20) & 1));
        if (shift) g->scale = shift < 8 ? (float)(1 << shift) : 1.f / (float)(1 << (16 - shift));
        if (ty == QR_TEMP && rn < 32) g->d = (uint16_t)(QF_R + rn);
        else if (ty == QR_COLOROUT && rn < 4) g->d = (uint16_t)(QF_OC + rn);
        else if (ty == QR_DEPTHOUT) { g->d = QF_DEPTH; g->mask = 1; }
        else goto no;
        n++;
    }
    F->f = f; F->n = n;
    return true;
no:
    free(f);
    return false;
}

/* the constants a fast program reads: c (nc of them) with the program's def values merged in */
static void qsh_fast_consts(const QShader *s, const float (*c)[4], unsigned nc, float out[256][4])
{
    for (unsigned r = 0; r < 256; r++) {
        if (s->defc_set[r]) memcpy(out[r], s->defc[r], 16);
        else if (r < nc) memcpy(out[r], c[r], 16);
        else memset(out[r], 0, 16);
    }
}

static inline void qsh_fast_fetch(const QShFSrc *p, float (*R)[4], const float (*C)[4], float o[4])
{
    const float *v = p->r & QF_CONST ? C[p->r & 0xFF] : R[p->r];
    unsigned sw = p->sw;
    if (sw == 0xE4) memcpy(o, v, 16);
    else { o[0] = v[sw & 3]; o[1] = v[(sw >> 2) & 3]; o[2] = v[(sw >> 4) & 3]; o[3] = v[(sw >> 6) & 3]; }
    switch (p->mod) {
    case 0: break;
    case 1: for (int k = 0; k < 4; k++) o[k] = -o[k]; break;
    case 2: for (int k = 0; k < 4; k++) o[k] = o[k] - 0.5f; break;
    case 3: for (int k = 0; k < 4; k++) o[k] = 0.5f - o[k]; break;
    case 4: for (int k = 0; k < 4; k++) o[k] = 2.f * (o[k] - 0.5f); break;
    case 5: for (int k = 0; k < 4; k++) o[k] = -2.f * (o[k] - 0.5f); break;
    case 6: for (int k = 0; k < 4; k++) o[k] = 1.f - o[k]; break;
    case 7: for (int k = 0; k < 4; k++) o[k] = 2.f * o[k]; break;
    case 8: for (int k = 0; k < 4; k++) o[k] = -2.f * o[k]; break;
    case 9: { float d = o[2] != 0 ? 1.f / o[2] : 0; o[0] *= d; o[1] *= d; break; }
    case 10: { float d = o[3] != 0 ? 1.f / o[3] : 0; o[0] *= d; o[1] *= d; break; }
    case 11: for (int k = 0; k < 4; k++) o[k] = fabsf(o[k]); break;
    case 12: for (int k = 0; k < 4; k++) o[k] = -fabsf(o[k]); break;
    case 13: for (int k = 0; k < 4; k++) o[k] = o[k] != 0 ? 0.f : 1.f; break;
    }
}

/* Run a fast program on the register file R (inputs at QF_IN.., vPos, vFace, oC0 and oDepth set
 * by the caller); false: texkill discarded the pixel. */
static bool qsh_fast_run(const QShFast *F, float (*R)[4], const float (*C)[4], QShSample sample, void *user)
{
    const QShF *f = F->f, *end = f + F->n;
    for (; f < end; f++) {
        float a[4], b[4], c[4], d[4];
        qsh_fast_fetch(&f->s[0], R, C, a);
        if (f->ns > 1) qsh_fast_fetch(&f->s[1], R, C, b);
        if (f->ns > 2) qsh_fast_fetch(&f->s[2], R, C, c);
        switch (f->op) {
        case QO_TEXKILL:
            for (int k = 0; k < 4; k++) if ((f->mask & (1u << k)) && a[k] < 0) return false;
            continue;
        case QO_MOV: memcpy(d, a, 16); break;
        case QO_ADD: for (int k = 0; k < 4; k++) d[k] = a[k] + b[k]; break;
        case QO_SUB: for (int k = 0; k < 4; k++) d[k] = a[k] - b[k]; break;
        case QO_MAD: for (int k = 0; k < 4; k++) d[k] = a[k] * b[k] + c[k]; break;
        case QO_MUL: for (int k = 0; k < 4; k++) d[k] = a[k] * b[k]; break;
        case QO_RCP: { float v = a[0]; v = v == 1.f ? 1.f : v == 0.f ? INFINITY : 1.f / v; d[0] = d[1] = d[2] = d[3] = v; break; }
        case QO_RSQ: { float v = fabsf(a[0]); v = v == 1.f ? 1.f : v == 0.f ? INFINITY : 1.f / sqrtf(v); d[0] = d[1] = d[2] = d[3] = v; break; }
        case QO_DP3: d[0] = d[1] = d[2] = d[3] = a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; break;
        case QO_DP4: d[0] = d[1] = d[2] = d[3] = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; break;
        case QO_MIN: for (int k = 0; k < 4; k++) d[k] = a[k] < b[k] ? a[k] : b[k]; break;
        case QO_MAX: for (int k = 0; k < 4; k++) d[k] = a[k] >= b[k] ? a[k] : b[k]; break;
        case QO_SLT: for (int k = 0; k < 4; k++) d[k] = a[k] < b[k] ? 1.f : 0.f; break;
        case QO_SGE: for (int k = 0; k < 4; k++) d[k] = a[k] >= b[k] ? 1.f : 0.f; break;
        case QO_EXP: d[0] = d[1] = d[2] = d[3] = exp2f(a[0]); break;
        case QO_LOG: { float v = fabsf(a[0]); d[0] = d[1] = d[2] = d[3] = v == 0 ? -INFINITY : log2f(v); break; }
        case QO_LRP: for (int k = 0; k < 4; k++) d[k] = a[k] * (b[k] - c[k]) + c[k]; break;
        case QO_FRC: for (int k = 0; k < 4; k++) d[k] = a[k] - floorf(a[k]); break;
        case QO_POW: { float v = powf(fabsf(a[0]), b[0]); d[0] = d[1] = d[2] = d[3] = v; break; }
        case QO_CRS: d[0] = a[1] * b[2] - a[2] * b[1]; d[1] = a[2] * b[0] - a[0] * b[2]; d[2] = a[0] * b[1] - a[1] * b[0]; d[3] = 0; break;
        case QO_SGN: for (int k = 0; k < 4; k++) d[k] = a[k] > 0 ? 1.f : a[k] < 0 ? -1.f : 0.f; break;
        case QO_ABS: for (int k = 0; k < 4; k++) d[k] = fabsf(a[k]); break;
        case QO_NRM: { float l = a[0] * a[0] + a[1] * a[1] + a[2] * a[2]; l = l > 0 ? 1.f / sqrtf(l) : INFINITY; for (int k = 0; k < 4; k++) d[k] = a[k] * l; break; }
        case QO_SINCOS: d[0] = cosf(a[0]); d[1] = sinf(a[0]); d[2] = d[3] = 0; break;
        case QO_CND: for (int k = 0; k < 4; k++) d[k] = a[k] > 0.5f ? b[k] : c[k]; break;
        case QO_CMP: for (int k = 0; k < 4; k++) d[k] = a[k] >= 0 ? b[k] : c[k]; break;
        case QO_DP2ADD: d[0] = d[1] = d[2] = d[3] = a[0] * b[0] + a[1] * b[1] + c[0]; break;
        case QO_DSX: case QO_DSY: d[0] = d[1] = d[2] = d[3] = 0; break;
        default: {                                   /* texld and friends */
            float co[4], t[4] = { 0, 0, 0, 1 };
            memcpy(co, a, 16);
            if (f->mode == 1 && co[3] != 0) { float q = 1.f / co[3]; co[0] *= q; co[1] *= q; co[2] *= q; }
            if (sample) sample(user, f->smp, co, f->mode, co[3], t);
            unsigned sw = f->ssw;
            d[0] = t[sw & 3]; d[1] = t[(sw >> 2) & 3]; d[2] = t[(sw >> 4) & 3]; d[3] = t[(sw >> 6) & 3];
            break;
        }
        }
        if (f->scale != 1.f) for (int k = 0; k < 4; k++) d[k] *= f->scale;
        if (f->sat) for (int k = 0; k < 4; k++) d[k] = d[k] < 0 ? 0 : d[k] > 1 ? 1 : d[k] != d[k] ? 0 : d[k];
        float *o = R[f->d];
        unsigned m = f->mask;
        if (m == 15) memcpy(o, d, 16);
        else for (int k = 0; k < 4; k++) if (m & (1u << k)) o[k] = d[k];
    }
    return true;
}
#endif
