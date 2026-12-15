#ifndef QRX_D3DSH_GLSL_H
#define QRX_D3DSH_GLSL_H
/* Direct3D 9 pixel programs (qrx_d3dsh.h) as GLSL 1.20 fragment shaders, for the GL renderer.
 *
 * Names: varying vec4 v0..v(n-1) are the program's input slots; uniform vec4 c[N] the float
 * constants (the program's def values are folded in as literals); ivec4 ci[16] and int cb (bits)
 * the integer and boolean ones; sampler2D s0..s15. vPos comes from gl_FragCoord (the renderer's
 * rows count from the top, as Direct3D's do). Alpha test: uniform int afunc, float aref.
 * Unsupported (returns false): subroutines (call/label), shader model 1 texture ops. */
#include "qrx_d3dsh.h"
#include <stdarg.h>

typedef struct { char *b; size_t n, len; bool ok; } QGBuf;
static void qg_put(QGBuf *g, const char *fmt, ...)
{
    va_list ap;
    if (!g->ok) return;
    va_start(ap, fmt);
    int k = vsnprintf(g->b + g->len, g->n - g->len, fmt, ap);
    va_end(ap);
    if (k < 0 || (size_t)k >= g->n - g->len) { g->ok = false; return; }
    g->len += (size_t)k;
}
static const char qg_comp[4] = { 'x', 'y', 'z', 'w' };
static int qg_maxc;   /* constants used: highest + 1 */
static char qg_step[16][96];   /* loop steps by nesting depth */

static const char *qg_f(float v, char *o)
{
    if (v != v) v = 0;
    if (v > 1e30f) v = 1e30f;
    if (v < -1e30f) v = -1e30f;
    snprintf(o, 32, "%.9g", v);
    if (!strpbrk(o, ".e")) strcat(o, ".0");
    return o;
}
/* a register's name as a vec4 expression, without swizzle */
static void qg_reg(QGBuf *g, const QShader *s, uint32_t t, uint32_t rel, char *o, size_t on)
{
    unsigned ty = qsh_regtype(t), rn = qsh_regnum(t);
    char idx[48];
    if (t & (1u << 13)) {
        unsigned rty = qsh_regtype(rel), comp = (rel >> 16) & 3u;
        if (rty == QR_LOOP) snprintf(idx, sizeof idx, "%u+aL", rn);
        else snprintf(idx, sizeof idx, "%u+a0.%c", rn, qg_comp[comp]);
    } else snprintf(idx, sizeof idx, "%u", rn);
    switch (ty) {
    case QR_TEMP: snprintf(o, on, "r%u", rn); break;
    case QR_INPUT: case QR_TEXTURE: {
        unsigned r = ty == QR_TEXTURE ? 8 + rn : rn;
        if (r < 32 && s->in_slot[r] >= 0) snprintf(o, on, "v%d", s->in_slot[r]); else snprintf(o, on, "vec4(0.0)");
        break;
    }
    case QR_CONST:
        if (!(t & (1u << 13)) && rn < 256 && s->defc_set[rn])
            { char f0[40], f1[40], f2[40], f3[40]; snprintf(o, on, "vec4(%s,%s,%s,%s)", qg_f(s->defc[rn][0], f0), qg_f(s->defc[rn][1], f1), qg_f(s->defc[rn][2], f2), qg_f(s->defc[rn][3], f3)); }
        else { snprintf(o, on, "c[%s]", idx); if (t & (1u << 13)) qg_maxc = 224; else if ((int)rn + 1 > qg_maxc) qg_maxc = (int)rn + 1; }
        break;
    case QR_CONSTINT:
        if (rn < 16 && ((s->defi_set >> rn) & 1)) snprintf(o, on, "vec4(%d.0,%d.0,%d.0,%d.0)", s->defi[rn][0], s->defi[rn][1], s->defi[rn][2], s->defi[rn][3]);
        else snprintf(o, on, "vec4(ci[%u])", rn);
        break;
    case QR_CONSTBOOL:
        if (rn < 16 && ((s->defb_set >> rn) & 1)) snprintf(o, on, "vec4(%s)", (s->defb >> rn) & 1 ? "1.0" : "0.0");
        else snprintf(o, on, "vec4(float(mod(floor(float(cb)/%u.0),2.0)))", 1u << rn);
        break;
    case QR_LOOP: snprintf(o, on, "vec4(float(aL))"); break;
    case QR_MISC: snprintf(o, on, rn == 0 ? "vec4(gl_FragCoord.xy-0.5,0.0,0.0)" : "vec4(gl_FrontFacing?1.0:-1.0)"); break;
    case QR_PRED: snprintf(o, on, "vec4(p0)"); break;
    default: g->ok = false; snprintf(o, on, "vec4(0.0)"); break;
    }
}
static void qg_src(QGBuf *g, const QShader *s, const QShParam *p, char *o, size_t on)
{
    char r[128], sw[8];
    uint32_t t = p->tok;
    qg_reg(g, s, t, p->rel, r, sizeof r);
    unsigned w = (t >> 16) & 0xFF;
    snprintf(sw, sizeof sw, "%c%c%c%c", qg_comp[w & 3], qg_comp[(w >> 2) & 3], qg_comp[(w >> 4) & 3], qg_comp[(w >> 6) & 3]);
    char e[200];
    snprintf(e, sizeof e, "(%s).%s", r, sw);
    switch ((t >> 24) & 0xF) {
    case 0: snprintf(o, on, "%s", e); break;
    case 1: snprintf(o, on, "(-%s)", e); break;
    case 2: snprintf(o, on, "(%s-0.5)", e); break;
    case 3: snprintf(o, on, "(0.5-%s)", e); break;
    case 4: snprintf(o, on, "(2.0*(%s-0.5))", e); break;
    case 5: snprintf(o, on, "(-2.0*(%s-0.5))", e); break;
    case 6: snprintf(o, on, "(1.0-%s)", e); break;
    case 7: snprintf(o, on, "(2.0*%s)", e); break;
    case 8: snprintf(o, on, "(-2.0*%s)", e); break;
    case 11: snprintf(o, on, "abs(%s)", e); break;
    case 12: snprintf(o, on, "(-abs(%s))", e); break;
    case 13: snprintf(o, on, "vec4(equal(%s,vec4(0.0)))", e); break;
    default: g->ok = false; snprintf(o, on, "%s", e); break;
    }
}
static void qg_cmp(QGBuf *g, unsigned c, const char *a, const char *b)
{
    static const char *op[7] = { "", ">", "==", ">=", "<", "!=", "<=" };
    qg_put(g, "(%s %s %s)", a, c >= 1 && c <= 6 ? op[c] : "==", b);
}

/* The fragment shader for program s with n input slots. */
static bool qsh_glsl_fs(const QShader *s, char *buf, size_t bn)
{
    QGBuf body = { malloc(65536), 65536, 0, true }, *g = &body;
    if (!body.b) return false;
    char a[256], b[256], c[256];
    int depth = 1;
    qg_maxc = 0;
    for (unsigned i = 0; i < s->nins && g->ok; i++) {
        const QShIns *in = &s->ins[i];
        unsigned op = in->op;
        int sb = in->has_dst ? (in->pred ? 2 : 1) : 0, ns = in->np - sb;
        for (int k = 0; k < depth; k++) qg_put(g, "  ");
        switch (op) {
        case QO_NOP: qg_put(g, "\n"); continue;
        case QO_IF:
            if (qsh_regtype(in->p[0].tok) == QR_PRED) {
                unsigned sw = (in->p[0].tok >> 16) & 3; bool neg = ((in->p[0].tok >> 24) & 0xF) == 13;
                qg_put(g, "if(%sp0.%c){\n", neg ? "!" : "", qg_comp[sw]);
            } else { qg_src(g, s, &in->p[0], a, sizeof a); qg_put(g, "if(%s.x!=0.0){\n", a); }
            depth++; continue;
        case QO_IFC: qg_src(g, s, &in->p[0], a, sizeof a); qg_src(g, s, &in->p[1], b, sizeof b);
            { char aa[280], bb[280]; snprintf(aa, sizeof aa, "%s.x", a); snprintf(bb, sizeof bb, "%s.x", b);
              qg_put(g, "if"); qg_cmp(g, in->ctrl & 7, aa, bb); qg_put(g, "{\n"); }
            depth++; continue;
        case QO_ELSE: g->len -= 2; qg_put(g, "}else{\n"); continue;
        case QO_ENDIF: case QO_ENDLOOP: case QO_ENDREP:
            if (op == QO_ENDLOOP && depth - 1 < 16) qg_put(g, "aL+=%s;\n", qg_step[depth - 1]);
            else g->len -= 2;
            if (op == QO_ENDLOOP) for (int k = 0; k < depth - 1; k++) qg_put(g, "  ");
            qg_put(g, "}\n"); depth--;
            if (op == QO_ENDLOOP) { for (int k = 0; k < depth; k++) qg_put(g, "  "); qg_put(g, "aL=aLs%d;\n", depth); }
            continue;
        case QO_REP: case QO_LOOP: {
            unsigned ir = qsh_regnum(in->p[op == QO_LOOP ? 1 : 0].tok);
            char cnt[96], init[96], step[96];
            if ((s->defi_set >> ir) & 1) { snprintf(cnt, sizeof cnt, "%d", s->defi[ir][0]); snprintf(init, sizeof init, "%d", s->defi[ir][1]); snprintf(step, sizeof step, "%d", s->defi[ir][2]); }
            else { snprintf(cnt, sizeof cnt, "ci[%u].x", ir); snprintf(init, sizeof init, "ci[%u].y", ir); snprintf(step, sizeof step, "ci[%u].z", ir); }
            if (op == QO_LOOP) qg_put(g, "int aLs%d=aL; aL=%s; for(int i%d=0;i%d<255;i%d++){ if(i%d>=%s) break;\n", depth, init, depth, depth, depth, depth, cnt);
            else qg_put(g, "for(int i%d=0;i%d<255;i%d++){ if(i%d>=%s) break;\n", depth, depth, depth, depth, cnt);
            if (depth < 16) snprintf(qg_step[depth], sizeof qg_step[depth], "%s", step);
            depth++;
            continue;
        }
        case QO_BREAK: qg_put(g, "break;\n"); continue;
        case QO_BREAKC: qg_src(g, s, &in->p[0], a, sizeof a); qg_src(g, s, &in->p[1], b, sizeof b);
            { char aa[280], bb[280]; snprintf(aa, sizeof aa, "%s.x", a); snprintf(bb, sizeof bb, "%s.x", b);
              qg_put(g, "if"); qg_cmp(g, in->ctrl & 7, aa, bb); qg_put(g, " break;\n"); }
            continue;
        case QO_BREAKP: { unsigned sw = (in->p[0].tok >> 16) & 3; bool neg = ((in->p[0].tok >> 24) & 0xF) == 13;
            qg_put(g, "if(%sp0.%c) break;\n", neg ? "!" : "", qg_comp[sw]); continue; }
        case QO_RET: qg_put(g, "\n"); continue;     /* the main program's end */
        case QO_TEXKILL: {
            QShParam p = in->p[0];
            unsigned mask = (p.tok >> 16) & 0xF;
            p.tok = (p.tok & ~(0xFFu << 16)) | (0xE4u << 16);
            qg_src(g, s, &p, a, sizeof a);
            qg_put(g, "if(");
            bool first = true;
            for (int k = 0; k < 4; k++) if (!mask || (mask & (1u << k))) { qg_put(g, "%s%s.%c<0.0", first ? "" : "||", a, qg_comp[k]); first = false; }
            qg_put(g, ") discard;\n");
            continue;
        }
        case QO_CALL: case QO_CALLNZ: case QO_LABEL: default: break;
        }
        /* value instructions: compute a vec4 t, then write it */
        if (ns > 0) qg_src(g, s, &in->p[sb], a, sizeof a);
        if (ns > 1 && op != QO_TEX && op != QO_TEXLDL && op != QO_TEXLDD) qg_src(g, s, &in->p[sb + 1], b, sizeof b);
        if (ns > 2 && op != QO_SINCOS && op != QO_TEXLDD) qg_src(g, s, &in->p[sb + 2], c, sizeof c);
        qg_put(g, "t=");
        switch (op) {
        case QO_MOV: qg_put(g, "%s", a); break;
        case QO_ADD: qg_put(g, "%s+%s", a, b); break;
        case QO_SUB: qg_put(g, "%s-%s", a, b); break;
        case QO_MAD: qg_put(g, "%s*%s+%s", a, b, c); break;
        case QO_MUL: qg_put(g, "%s*%s", a, b); break;
        case QO_RCP: qg_put(g, "vec4(1.0/%s.x)", a); break;
        case QO_RSQ: qg_put(g, "vec4(inversesqrt(abs(%s.x)))", a); break;
        case QO_DP3: qg_put(g, "vec4(dot(%s.xyz,%s.xyz))", a, b); break;
        case QO_DP4: qg_put(g, "vec4(dot(%s,%s))", a, b); break;
        case QO_MIN: qg_put(g, "min(%s,%s)", a, b); break;
        case QO_MAX: qg_put(g, "max(%s,%s)", a, b); break;
        case QO_SLT: qg_put(g, "vec4(lessThan(%s,%s))", a, b); break;
        case QO_SGE: qg_put(g, "vec4(greaterThanEqual(%s,%s))", a, b); break;
        case QO_EXP: case QO_EXPP: qg_put(g, "vec4(exp2(%s.x))", a); break;
        case QO_LOG: case QO_LOGP: qg_put(g, "vec4(log2(abs(%s.x)))", a); break;
        case QO_LRP: qg_put(g, "mix(%s,%s,%s)", c, b, a); break;
        case QO_FRC: qg_put(g, "fract(%s)", a); break;
        case QO_POW: qg_put(g, "vec4(pow(abs(%s.x),%s.x))", a, b); break;
        case QO_CRS: qg_put(g, "vec4(cross(%s.xyz,%s.xyz),0.0)", a, b); break;
        case QO_SGN: qg_put(g, "sign(%s)", a); break;
        case QO_ABS: qg_put(g, "abs(%s)", a); break;
        case QO_NRM: qg_put(g, "%s*inversesqrt(dot(%s.xyz,%s.xyz))", a, a, a); break;
        case QO_SINCOS: qg_put(g, "vec4(cos(%s.%c),sin(%s.%c),0.0,0.0)", a, s->major >= 3 ? 'x' : 'w', a, s->major >= 3 ? 'x' : 'w'); break;
        case QO_CND: qg_put(g, "mix(%s,%s,vec4(greaterThan(%s,vec4(0.5))))", c, b, a); break;
        case QO_CMP: qg_put(g, "mix(%s,%s,vec4(greaterThanEqual(%s,vec4(0.0))))", c, b, a); break;
        case QO_DP2ADD: qg_put(g, "vec4(dot(%s.xy,%s.xy)+%s.x)", a, b, c); break;
        case QO_DSX: qg_put(g, "vec4(0.0)"); break;     /* GLSL 1.20 fragment shaders have dFdx; V3D too */
        case QO_DSY: qg_put(g, "vec4(0.0)"); break;
        case QO_SETP: qg_put(g, "vec4(0.0)"); g->ok = false; break;
        case QO_M4x4: case QO_M4x3: case QO_M3x4: case QO_M3x3: case QO_M3x2: {
            int rows = op == QO_M4x4 || op == QO_M3x4 ? 4 : op == QO_M3x2 ? 2 : 3, len = op == QO_M4x4 || op == QO_M4x3 ? 4 : 3;
            qg_put(g, "vec4(");
            for (int r = 0; r < 4; r++) {
                if (r >= rows) { qg_put(g, ",0.0"); continue; }
                QShParam p = in->p[sb + 1];
                p.tok = (p.tok & ~0x7FFu) | ((qsh_regnum(p.tok) + (unsigned)r) & 0x7FFu);
                qg_src(g, s, &p, b, sizeof b);
                qg_put(g, "%sdot(%s.%s,%s.%s)", r ? "," : "", a, len == 4 ? "xyzw" : "xyz", b, len == 4 ? "xyzw" : "xyz");
            }
            qg_put(g, ")");
            break;
        }
        case QO_TEX: case QO_TEXLDL: case QO_TEXLDD: {
            unsigned smp = qsh_regnum(in->p[sb + 1].tok), sw = (in->p[sb + 1].tok >> 16) & 0xFF;
            int mode = op == QO_TEX ? (in->ctrl & 3) : 0;
            if (mode == 1) qg_put(g, "texture2DProj(s%u,%s)", smp, a);
            else if (mode == 2) qg_put(g, "texture2D(s%u,%s.xy,%s.w)", smp, a, a);
            else qg_put(g, "texture2D(s%u,%s.xy)", smp, a);
            qg_put(g, ".%c%c%c%c", qg_comp[sw & 3], qg_comp[(sw >> 2) & 3], qg_comp[(sw >> 4) & 3], qg_comp[(sw >> 6) & 3]);
            break;
        }
        default: g->ok = false; break;
        }
        qg_put(g, ";\n");
        if (!in->has_dst) continue;
        /* the destination */
        uint32_t t = in->p[0].tok;
        unsigned ty = qsh_regtype(t), rn = qsh_regnum(t), mask = (t >> 16) & 0xF, mod = (t >> 20) & 0xF, shift = (t >> 24) & 0xF;
        char d[64];
        if (ty == QR_TEMP) snprintf(d, sizeof d, "r%u", rn);
        else if (ty == QR_COLOROUT && rn == 0) snprintf(d, sizeof d, "oC0");
        else if (ty == QR_COLOROUT) snprintf(d, sizeof d, "oCx");
        else if (ty == QR_DEPTHOUT) snprintf(d, sizeof d, "oD");
        else { g->ok = false; continue; }
        for (int k = 0; k < depth; k++) qg_put(g, "  ");
        if (shift) { char f0[40]; qg_put(g, "t*=%s; ", qg_f(shift < 8 ? (float)(1 << shift) : 1.f / (float)(1 << (16 - shift)), f0)); }
        if (mod & 1) qg_put(g, "t=clamp(t,0.0,1.0); ");
        char m[5]; int mk = 0;
        for (int k = 0; k < 4; k++) if (mask & (1u << k)) m[mk++] = qg_comp[k];
        m[mk] = 0;
        if (in->pred) {
            uint32_t pt = in->p[1].tok; unsigned sw = (pt >> 16) & 0xFF; bool neg = ((pt >> 24) & 0xF) == 13;
            for (int k = 0; k < 4; k++) if (mask & (1u << k))
                qg_put(g, "if(%sp0.%c) %s.%c=t.%c; ", neg ? "!" : "", qg_comp[(sw >> (2 * k)) & 3], d, qg_comp[k], qg_comp[k]);
            qg_put(g, "\n");
        } else qg_put(g, "%s.%s=t.%s;\n", d, m, m);
    }
    if (!g->ok || depth != 1) { free(body.b); return false; }
    /* the frame around it */
    QGBuf o = { buf, bn, 0, true };
    qg_put(&o, "#version 120\n");
    if (qg_maxc) qg_put(&o, "uniform vec4 c[%d];\n", qg_maxc);
    qg_put(&o, "uniform ivec4 ci[16]; uniform int cb; uniform int afunc; uniform float aref;\n");
    for (unsigned k = 0; k < 16; k++) if (s->samp_type[k]) qg_put(&o, "uniform sampler2D s%u;\n", k);
    for (unsigned k = 0; k < s->nin; k++) qg_put(&o, "varying vec4 v%u;\n", k);
    qg_put(&o, "void main(){\n  vec4 t=vec4(0.0), oC0=vec4(0.0,0.0,0.0,1.0), oCx=vec4(0.0), oD=vec4(gl_FragCoord.z); int aL=0; bvec4 p0=bvec4(false); ivec4 a0=ivec4(0);\n");
    qg_put(&o, "  vec4 r0=vec4(0.0)");
    for (int k = 1; k < 32; k++) qg_put(&o, ",r%d=vec4(0.0)", k);
    qg_put(&o, ";\n");
    if (o.ok && o.len + body.len + 1 < o.n) { memcpy(o.b + o.len, body.b, body.len); o.len += body.len; o.b[o.len] = 0; }
    else o.ok = false;
    free(body.b);
    qg_put(&o, "  oC0=clamp(oC0,0.0,1.0);\n"
               "  if(afunc==0) discard;\n"
               "  else if(afunc==1){ if(!(oC0.a<aref)) discard; }\n"
               "  else if(afunc==2){ if(oC0.a!=aref) discard; }\n"
               "  else if(afunc==3){ if(!(oC0.a<=aref)) discard; }\n"
               "  else if(afunc==4){ if(!(oC0.a>aref)) discard; }\n"
               "  else if(afunc==5){ if(oC0.a==aref) discard; }\n"
               "  else if(afunc==6){ if(!(oC0.a>=aref)) discard; }\n");
    if (s->depth_out) qg_put(&o, "  gl_FragDepth=oD.x;\n");
    qg_put(&o, "  gl_FragColor=oC0;\n}\n");
    return o.ok;
}
#endif
