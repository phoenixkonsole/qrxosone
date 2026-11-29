/*
 * A small backtracking matcher for the part of JavaScript's regular expressions that searches
 * in an editor use: literals, ., classes ([a-z], [^...], \d \w \s and their negations), anchors
 * (^ $ \b \B), groups ((...), (?:...), (?<name>...)), lookahead ((?=...), (?!...)), alternation
 * and the quantifiers * + ? {m} {m,} {m,n} with their lazy forms. Matching is per line (^ and $
 * are the line's ends). Not supported: backreferences, lookbehind; rx_compile reports them.
 * Every search has a step budget, so a pathological pattern ends instead of hanging the server.
 *
 * Text is UTF-8: "." and negated classes consume one whole UTF-8 character.
 */
#include "qrxcode.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

enum { N_CHAR, N_ANY, N_CLASS, N_BOL, N_EOL, N_WB, N_NWB, N_GROUP, N_LOOK, N_NLOOK };

struct alt;
typedef struct node {
    unsigned char type, greedy, neg;
    int min, max;                 /* max < 0: unbounded */
    int c;
    unsigned char *cls;           /* 256-bit set */
    struct alt *alt;
} node;
typedef struct seq { node *n; int cnt, cap; } seq;
typedef struct alt { seq *s; int cnt, cap; } alt;

struct rx {
    alt *root;
    int icase;
    int first;                    /* a byte every match starts with, or -1 */
};

/* ---------------------------------------------------------------- compiler ---------------- */
typedef struct { const char *p; int icase; const char *err; } P;

static alt *p_alt(P *ps);

static node *seq_push(seq *s)
{
    if (s->cnt == s->cap) {
        int c = s->cap ? s->cap * 2 : 4;
        node *n = realloc(s->n, sizeof *n * c);
        if (!n) return NULL;
        s->n = n; s->cap = c;
    }
    node *n = &s->n[s->cnt++];
    memset(n, 0, sizeof *n);
    n->min = n->max = 1; n->greedy = 1;
    return n;
}

static void cls_set(unsigned char *cls, int c, int icase)
{
    cls[c >> 3] |= (unsigned char)(1 << (c & 7));
    if (icase && c < 128 && isalpha(c)) {
        int o = islower(c) ? toupper(c) : tolower(c);
        cls[o >> 3] |= (unsigned char)(1 << (o & 7));
    }
}

static void cls_shorthand(unsigned char *cls, int k)
{
    unsigned char t[32] = { 0 };
    int neg = isupper(k);
    for (int c = 0; c < 128; c++) {
        int in = 0;
        switch (tolower(k)) {
        case 'd': in = c >= '0' && c <= '9'; break;
        case 'w': in = isalnum(c) || c == '_'; break;
        case 's': in = c == ' ' || (c >= 9 && c <= 13); break;
        }
        if (in) t[c >> 3] |= (unsigned char)(1 << (c & 7));
    }
    if (neg) for (int i = 0; i < 32; i++) t[i] = (unsigned char)~t[i];
    else if (tolower(k) == 's') { /* NBSP and the like: UTF-8 lead bytes are not spaces here */ }
    for (int i = 0; i < 32; i++) cls[i] |= t[i];
}

static int hexval(int c) { return isdigit(c) ? c - '0' : isxdigit(c) ? (tolower(c) - 'a' + 10) : -1; }

/* an escaped character outside or inside a class: returns its code point, or -2 for a class
 * shorthand (written to *sh), -3 for an error */
static long p_escape(P *ps, int *sh)
{
    int c = (unsigned char)*ps->p++;
    switch (c) {
    case 0: ps->err = "\\ at end of pattern"; return -3;
    case 'd': case 'D': case 'w': case 'W': case 's': case 'S': *sh = c; return -2;
    case 'n': return '\n';
    case 't': return '\t';
    case 'r': return '\r';
    case 'f': return '\f';
    case 'v': return '\v';
    case '0': return 0;
    case 'x': {
        int a = hexval((unsigned char)ps->p[0]), b = a >= 0 ? hexval((unsigned char)ps->p[1]) : -1;
        if (b < 0) return 'x';
        ps->p += 2;
        return a * 16 + b;
    }
    case 'u': {
        long v = 0;
        if (ps->p[0] == '{') {
            const char *q = ps->p + 1;
            while (hexval((unsigned char)*q) >= 0) v = v * 16 + hexval((unsigned char)*q++);
            if (*q != '}') return 'u';
            ps->p = q + 1;
            return v;
        }
        for (int i = 0; i < 4; i++) {
            int h = hexval((unsigned char)ps->p[i]);
            if (h < 0) return 'u';
            v = v * 16 + h;
        }
        ps->p += 4;
        return v;
    }
    default:
        if (c >= '1' && c <= '9') { ps->err = "backreferences are not supported"; return -3; }
        return c;
    }
}

static int utf8_enc(long cp, unsigned char *o)
{
    if (cp < 0x80) { o[0] = (unsigned char)cp; return 1; }
    if (cp < 0x800) { o[0] = (unsigned char)(0xc0 | cp >> 6); o[1] = (unsigned char)(0x80 | (cp & 63)); return 2; }
    if (cp < 0x10000) {
        o[0] = (unsigned char)(0xe0 | cp >> 12); o[1] = (unsigned char)(0x80 | ((cp >> 6) & 63));
        o[2] = (unsigned char)(0x80 | (cp & 63)); return 3;
    }
    o[0] = (unsigned char)(0xf0 | cp >> 18); o[1] = (unsigned char)(0x80 | ((cp >> 12) & 63));
    o[2] = (unsigned char)(0x80 | ((cp >> 6) & 63)); o[3] = (unsigned char)(0x80 | (cp & 63));
    return 4;
}

static int p_class(P *ps, node *n)
{
    n->type = N_CLASS;
    n->cls = calloc(32, 1);
    if (!n->cls) { ps->err = "out of memory"; return -1; }
    if (*ps->p == '^') { n->neg = 1; ps->p++; }
    int first = 1;
    while (*ps->p && (*ps->p != ']' || first)) {
        first = 0;
        long lo;
        int sh = 0;
        if (*ps->p == '\\') {
            ps->p++;
            if (*ps->p == 'b') { ps->p++; lo = '\b'; }
            else lo = p_escape(ps, &sh);
            if (lo == -3) return -1;
            if (lo == -2) { cls_shorthand(n->cls, sh); continue; }
        } else lo = (unsigned char)*ps->p++;
        long hi = lo;
        if (ps->p[0] == '-' && ps->p[1] && ps->p[1] != ']') {
            ps->p++;
            if (*ps->p == '\\') {
                ps->p++;
                hi = p_escape(ps, &sh);
                if (hi < 0) { ps->err = "bad range in class"; return -1; }
            } else hi = (unsigned char)*ps->p++;
        }
        if (hi < lo) { ps->err = "range out of order in class"; return -1; }
        /* code points above 0x7f: their UTF-8 bytes go in the set, which matches the
         * character's first byte; good enough for search */
        for (long c = lo; c <= hi && c < 256; c++) {
            if (c < 0x80) cls_set(n->cls, (int)c, ps->icase);
            else { unsigned char u[4]; utf8_enc(c, u); cls_set(n->cls, u[0], 0); }
        }
        if (hi >= 256) { unsigned char u[4]; utf8_enc(hi, u); for (int b = 0xc2; b <= u[0]; b++) cls_set(n->cls, b, 0); }
    }
    if (*ps->p != ']') { ps->err = "missing ]"; return -1; }
    ps->p++;
    return 0;
}

static int p_quant(P *ps, node *n)
{
    int mn, mx;
    char c = *ps->p;
    if (c == '*') { mn = 0; mx = -1; ps->p++; }
    else if (c == '+') { mn = 1; mx = -1; ps->p++; }
    else if (c == '?') { mn = 0; mx = 1; ps->p++; }
    else if (c == '{' && isdigit((unsigned char)ps->p[1])) {
        const char *q = ps->p + 1;
        mn = (int)strtol(q, (char **)&q, 10);
        mx = mn;
        if (*q == ',') { q++; mx = isdigit((unsigned char)*q) ? (int)strtol(q, (char **)&q, 10) : -1; }
        if (*q != '}') return 0;          /* a literal { as in JS without the u flag */
        ps->p = q + 1;
        if (mx >= 0 && mx < mn) { ps->err = "numbers out of order in {} quantifier"; return -1; }
    } else return 0;
    if (n->type == N_BOL || n->type == N_EOL || n->type == N_WB || n->type == N_NWB) {
        ps->err = "nothing to repeat"; return -1;
    }
    n->min = mn; n->max = mx;
    if (*ps->p == '?') { n->greedy = 0; ps->p++; }
    return 0;
}

static seq *p_seq(P *ps)
{
    seq *s = calloc(1, sizeof *s);
    if (!s) { ps->err = "out of memory"; return NULL; }
    while (*ps->p && *ps->p != '|' && *ps->p != ')') {
        unsigned char c = (unsigned char)*ps->p++;
        node *n = seq_push(s);
        if (!n) { ps->err = "out of memory"; return s; }
        switch (c) {
        case '.': n->type = N_ANY; break;
        case '^': n->type = N_BOL; break;
        case '$': n->type = N_EOL; break;
        case '[': if (p_class(ps, n)) return s; break;
        case '(':
            n->type = N_GROUP;
            if (ps->p[0] == '?') {
                if (ps->p[1] == ':') ps->p += 2;
                else if (ps->p[1] == '=') { ps->p += 2; n->type = N_LOOK; }
                else if (ps->p[1] == '!') { ps->p += 2; n->type = N_NLOOK; }
                else if (ps->p[1] == '<' && (ps->p[2] == '=' || ps->p[2] == '!')) { ps->err = "lookbehind is not supported"; return s; }
                else if (ps->p[1] == '<') {
                    const char *q = strchr(ps->p, '>');
                    if (!q) { ps->err = "bad group name"; return s; }
                    ps->p = q + 1;
                } else { ps->err = "unknown group"; return s; }
            }
            n->alt = p_alt(ps);
            if (ps->err) return s;
            if (*ps->p != ')') { ps->err = "missing )"; return s; }
            ps->p++;
            break;
        case '*': case '+': case '?': ps->err = "nothing to repeat"; return s;
        case '\\':
            if (*ps->p == 'b') { ps->p++; n->type = N_WB; break; }
            if (*ps->p == 'B') { ps->p++; n->type = N_NWB; break; }
            {
                int sh = 0;
                long v = p_escape(ps, &sh);
                if (v == -3) return s;
                if (v == -2) {
                    n->type = N_CLASS;
                    n->cls = calloc(32, 1);
                    if (!n->cls) { ps->err = "out of memory"; return s; }
                    if (isupper(sh)) { cls_shorthand(n->cls, tolower(sh)); n->neg = 1; }
                    else cls_shorthand(n->cls, sh);
                    break;
                }
                unsigned char u[4];
                int k = utf8_enc(v, u);
                n->type = N_CHAR; n->c = ps->icase && u[0] < 128 ? tolower(u[0]) : u[0];
                for (int j = 1; j < k; j++) {      /* the remaining bytes of a multibyte char */
                    node *m = seq_push(s);
                    if (!m) { ps->err = "out of memory"; return s; }
                    m->type = N_CHAR; m->c = u[j];
                }
                /* a quantifier after a multibyte character applies to its last byte only;
                 * rare enough in search patterns */
                n = &s->n[s->cnt - 1];
            }
            break;
        default:
            n->type = N_CHAR; n->c = ps->icase && c < 128 ? tolower(c) : c;
        }
        if (p_quant(ps, &s->n[s->cnt - 1])) return s;
    }
    return s;
}

static alt *p_alt(P *ps)
{
    alt *a = calloc(1, sizeof *a);
    if (!a) { ps->err = "out of memory"; return NULL; }
    for (;;) {
        if (a->cnt == a->cap) {
            int c = a->cap ? a->cap * 2 : 2;
            seq *s = realloc(a->s, sizeof *s * c);
            if (!s) { ps->err = "out of memory"; return a; }
            a->s = s; a->cap = c;
        }
        seq *s = p_seq(ps);
        if (!s) return a;
        a->s[a->cnt++] = *s;
        free(s);
        if (ps->err || *ps->p != '|') return a;
        ps->p++;
    }
}

static void free_alt(alt *a);
static void free_seq(seq *s)
{
    for (int i = 0; i < s->cnt; i++) {
        free(s->n[i].cls);
        if (s->n[i].alt) free_alt(s->n[i].alt);
    }
    free(s->n);
}
static void free_alt(alt *a)
{
    for (int i = 0; i < a->cnt; i++) free_seq(&a->s[i]);
    free(a->s);
    free(a);
}

void rx_free(rx_t *r)
{
    if (!r) return;
    if (r->root) free_alt(r->root);
    free(r);
}

rx_t *rx_compile(const char *pattern, int icase, const char **err)
{
    P ps = { pattern, icase, NULL };
    rx_t *r = calloc(1, sizeof *r);
    if (!r) { *err = "out of memory"; return NULL; }
    r->icase = icase;
    r->root = p_alt(&ps);
    if (!ps.err && *ps.p) ps.err = "unmatched )";
    if (ps.err) { *err = ps.err; rx_free(r); return NULL; }
    r->first = -1;
    if (r->root->cnt == 1 && r->root->s[0].cnt && r->root->s[0].n[0].type == N_CHAR && r->root->s[0].n[0].min >= 1)
        r->first = r->root->s[0].n[0].c;
    return r;
}

/* ---------------------------------------------------------------- matcher ----------------- */
typedef struct cont {
    int rep;                      /* 0: continue seq s at i; 1: one more iteration of node r */
    const seq *s;
    int i;
    const node *r;
    int cnt;
    size_t start;
    const struct cont *next;
} cont;

typedef struct {
    const unsigned char *s;
    size_t n;
    int icase;
    long steps;
    size_t *stk;                  /* positions of greedy single-atom loops */
    size_t sp, scap;
} M;

#define FAIL ((size_t)-1)
#define STEP_LIMIT 2000000L

static size_t m_seq(M *m, const seq *s, int i, size_t p, const cont *k);

static int is_word(int c) { return c < 128 && (isalnum(c) || c == '_'); }

static size_t utf8_len_at(M *m, size_t p)
{
    unsigned c = m->s[p];
    size_t l = c < 0xc0 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
    if (p + l > m->n) l = 1;
    for (size_t j = 1; j < l; j++) if ((m->s[p + j] & 0xc0) != 0x80) return 1;
    return l;
}

/* length of one atom at p, 0 when it does not match */
static size_t atom_at(M *m, const node *n, size_t p)
{
    if (p >= m->n) return 0;
    unsigned c = m->s[p];
    switch (n->type) {
    case N_CHAR:
        if (m->icase && c < 128) c = (unsigned)tolower((int)c);
        return c == (unsigned)n->c;
    case N_ANY:
        return c == '\n' || c == '\r' ? 0 : utf8_len_at(m, p);
    case N_CLASS: {
        int in = (n->cls[c >> 3] >> (c & 7)) & 1;
        if (n->neg) return in ? 0 : (c == '\n' ? 0 : utf8_len_at(m, p));
        return in;
    }
    }
    return 0;
}

static size_t m_cont(M *m, size_t p, const cont *k);

static size_t m_rep(M *m, const node *n, int cnt, size_t p, const seq *s, int i, const cont *k)
{
    cont c = { 1, s, i, n, cnt + 1, p, k };
    int can_more = n->max < 0 || cnt < n->max;
    if (!n->greedy && cnt >= n->min) {
        size_t r = m_seq(m, s, i + 1, p, k);
        if (r != FAIL) return r;
    }
    if (can_more) {
        for (int a = 0; a < n->alt->cnt; a++) {
            size_t r = m_seq(m, &n->alt->s[a], 0, p, &c);
            if (r != FAIL) return r;
        }
    }
    if (n->greedy && cnt >= n->min) return m_seq(m, s, i + 1, p, k);
    return FAIL;
}

static size_t m_cont(M *m, size_t p, const cont *k)
{
    if (!k) return p;
    if (!k->rep) return m_seq(m, k->s, k->i, p, k->next);
    /* an iteration of k->r ended at p */
    if (p == k->start && k->cnt > k->r->min) return FAIL;     /* empty iteration: stop looping */
    return m_rep(m, k->r, k->cnt, p, k->s, k->i, k->next);
}

static size_t m_seq(M *m, const seq *s, int i, size_t p, const cont *k)
{
    if (++m->steps > STEP_LIMIT) return FAIL;
    if (i == s->cnt) return m_cont(m, p, k);
    const node *n = &s->n[i];
    switch (n->type) {
    case N_BOL: return p == 0 ? m_seq(m, s, i + 1, p, k) : FAIL;
    case N_EOL: return p == m->n ? m_seq(m, s, i + 1, p, k) : FAIL;
    case N_WB: case N_NWB: {
        int a = p > 0 && is_word(m->s[p - 1]), b = p < m->n && is_word(m->s[p]);
        return ((a != b) == (n->type == N_WB)) ? m_seq(m, s, i + 1, p, k) : FAIL;
    }
    case N_LOOK: case N_NLOOK: {
        int found = 0;
        for (int a = 0; a < n->alt->cnt && !found; a++) found = m_seq(m, &n->alt->s[a], 0, p, NULL) != FAIL;
        return found == (n->type == N_LOOK) ? m_seq(m, s, i + 1, p, k) : FAIL;
    }
    case N_GROUP:
        if (n->min == 1 && n->max == 1) {
            cont c = { 0, s, i + 1, NULL, 0, 0, k };
            for (int a = 0; a < n->alt->cnt; a++) {
                size_t r = m_seq(m, &n->alt->s[a], 0, p, &c);
                if (r != FAIL) return r;
            }
            return FAIL;
        }
        return m_rep(m, n, 0, p, s, i, k);
    default: break;
    }
    /* a single atom, possibly repeated */
    if (n->min == 1 && n->max == 1) {
        size_t l = atom_at(m, n, p);
        return l ? m_seq(m, s, i + 1, p + l, k) : FAIL;
    }
    if (!n->greedy) {
        size_t q = p;
        for (int cnt = 0;; cnt++) {
            if (cnt >= n->min) {
                size_t r = m_seq(m, s, i + 1, q, k);
                if (r != FAIL) return r;
            }
            if (n->max >= 0 && cnt >= n->max) return FAIL;
            size_t l = atom_at(m, n, q);
            if (!l) return FAIL;
            q += l;
        }
    }
    /* greedy: run as far as possible, remember the positions, then back off */
    size_t base = m->sp, q = p;
    int cnt = 0;
    while ((n->max < 0 || cnt < n->max)) {
        size_t l = atom_at(m, n, q);
        if (!l) break;
        if (m->sp == m->scap) {
            size_t c = m->scap ? m->scap * 2 : 256;
            size_t *t = realloc(m->stk, sizeof *t * c);
            if (!t) break;
            m->stk = t; m->scap = c;
        }
        m->stk[m->sp++] = q;
        q += l;
        cnt++;
    }
    for (;;) {
        if (cnt < n->min) break;
        size_t r = m_seq(m, s, i + 1, q, k);
        if (r != FAIL) { m->sp = base; return r; }
        if (cnt == 0) break;
        q = m->stk[base + --cnt];
    }
    m->sp = base;
    return FAIL;
}

int rx_search(rx_t *r, const char *s, size_t n, size_t start, size_t *mstart, size_t *mend)
{
    M m = { (const unsigned char *)s, n, r->icase, 0, NULL, 0, 0 };
    int found = 0;
    for (size_t p = start; p <= n; p++) {
        if (r->first >= 0) {
            if (!r->icase || !isalpha(r->first)) {
                const void *q = p < n ? memchr(s + p, r->first, n - p) : NULL;
                if (!q) break;
                p = (size_t)((const char *)q - s);
            } else {
                while (p < n && tolower((unsigned char)s[p]) != r->first) p++;
                if (p >= n) break;
            }
        }
        for (int a = 0; a < r->root->cnt; a++) {
            size_t e = m_seq(&m, &r->root->s[a], 0, p, NULL);
            if (e != FAIL) { *mstart = p; *mend = e; found = 1; goto done; }
        }
        if (m.steps > STEP_LIMIT) break;
        /* do not start inside a UTF-8 character */
        while (p + 1 < n && (((unsigned char)s[p + 1]) & 0xc0) == 0x80) p++;
    }
done:
    free(m.stk);
    return found;
}
