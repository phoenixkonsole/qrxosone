/* QRXDarwin: the parts of the C++ runtime (libstdc++.6 / libgcc_s) that programs import, as native code,
 * plus the malloc zone API of libSystem.
 *
 * Written from the published C++ ABI (Itanium ABI as used by GCC 4 on Darwin PowerPC) and the documented
 * object layouts; no libstdc++ code. Objects stay in PowerPC memory because the programs' inline code
 * works on them directly:
 * - std::string (GCC's reference-counted string): the object is one pointer to the characters; the
 *   header before them is {length, capacity, refcount} (12 bytes), refcount -1 = leaked (unshareable),
 *   0 = one owner. The empty string uses _S_empty_rep_storage. Memory comes from operator new.
 * - red-black tree nodes (std::map/set): {color (0 red, 1 black), parent, left, right}; the header node
 *   holds root (parent), leftmost (left) and rightmost (right).
 * - list nodes: {next, prev}.
 * C++ exceptions cannot be unwound yet: __cxa_throw reports the type and ends the program. */
#include <stdlib.h>
#include <string.h>

#include "qd.h"

#define A(i) qd_arg(q, i)
#define NPOS 0xFFFFFFFFu

/* ---- memory ---- */
static void f_new(qd_t *q) { uint32_t n = A(0); qd_ret(q, qd_malloc(q, n ? n : 1)); }
static void f_delete(qd_t *q) { if (A(0)) qd_free(q, A(0)); }

static void cxx_fatal(qd_t *q, const char *what, const char *detail)
{
    fprintf(stderr, "qrx-darwin: C++ %s%s%s (called from %08x)\n", what, detail ? ": " : "", detail ? detail : "",
            q->p.cpu.lr);
    qd_exit(q, 134);
}

static void f_throw_logic(qd_t *q) { cxx_fatal(q, "logic_error", qd_str(q, A(0))); }
static void f_throw_length(qd_t *q) { cxx_fatal(q, "length_error", qd_str(q, A(0))); }
static void f_throw_range(qd_t *q) { cxx_fatal(q, "out_of_range", qd_str(q, A(0))); }
static void f_throw_bad_alloc(qd_t *q) { cxx_fatal(q, "bad_alloc", NULL); }
static void f_terminate(qd_t *q) { cxx_fatal(q, "terminate", NULL); }
static void f_unexpected(qd_t *q) { cxx_fatal(q, "unexpected exception", NULL); }
static void f_unwind_resume(qd_t *q) { cxx_fatal(q, "_Unwind_Resume", "exception unwinding is not implemented"); }
static void f_zero(qd_t *q) { qd_ret(q, 0); }
static void f_this(qd_t *q) { (void)q; }      /* returns its first argument (r3 unchanged) */

/* ---- std::string ---- */
static uint32_t empty_rep;

static uint32_t empty(qd_t *q)
{
    if (!empty_rep)
        empty_rep = qd_system_symbol(q, "__ZNSs4_Rep20_S_empty_rep_storageE");
    return empty_rep;
}

static uint32_t s_rep(qd_t *q, uint32_t s) { return qd_r32(q, s) - 12; }
static uint32_t s_len(qd_t *q, uint32_t s) { return qd_r32(q, s_rep(q, s)); }
static const char *s_chars(qd_t *q, uint32_t s) { return (const char *)qd_ptr(q, qd_r32(q, s)); }

static uint32_t rep_create(qd_t *q, uint32_t cap, uint32_t old_cap)
{
    if (cap > 0x3FFFFFFCu)
        cxx_fatal(q, "length_error", "basic_string::_S_create");
    if (cap > old_cap && cap < 2 * old_cap)
        cap = 2 * old_cap;
    uint32_t r = qd_malloc(q, cap + 13);
    qd_w32(q, r, 0);
    qd_w32(q, r + 4, cap);
    qd_w32(q, r + 8, 0);
    qd_ptr(q, r)[12] = 0;
    return r;
}

static void rep_dispose(qd_t *q, uint32_t r)
{
    if (r == empty(q))
        return;
    int32_t rc = (int32_t)qd_r32(q, r + 8);
    qd_w32(q, r + 8, (uint32_t)(rc - 1));
    if (rc <= 0)
        qd_free(q, r);
}

/* a new unshared representation with these bytes (n may be 0: the empty one) */
static uint32_t rep_from(qd_t *q, const char *bytes, uint32_t n, uint32_t old_cap)
{
    if (!n)
        return empty(q);
    uint32_t r = rep_create(q, n, old_cap);
    memcpy(qd_ptr(q, r + 12), bytes, n);
    qd_w32(q, r, n);
    qd_ptr(q, r + 12)[n] = 0;
    return r;
}

/* replace the string's contents (bytes may point into the old representation) */
static void s_set(qd_t *q, uint32_t s, const char *bytes, uint32_t n)
{
    uint32_t old = s_rep(q, s);
    char *tmp = malloc(n + 1);
    memcpy(tmp, bytes, n);
    uint32_t r = rep_from(q, tmp, n, old == empty(q) ? 0 : qd_r32(q, old + 4));
    free(tmp);
    qd_w32(q, s, r + 12);
    rep_dispose(q, old);
}

/* s[pos, pos+n1) := bytes[0, n2) */
static void s_replace(qd_t *q, uint32_t s, uint32_t pos, uint32_t n1, const char *bytes, uint32_t n2)
{
    uint32_t len = s_len(q, s);
    if (pos > len)
        cxx_fatal(q, "out_of_range", "basic_string::replace");
    if (n1 > len - pos)
        n1 = len - pos;
    uint32_t n = len - n1 + n2;
    char *tmp = malloc(n + 1);
    const char *c = s_chars(q, s);
    memcpy(tmp, c, pos);
    if (bytes)
        memcpy(tmp + pos, bytes, n2);
    else
        memset(tmp + pos, 0, n2);
    memcpy(tmp + pos + n2, c + pos + n1, len - pos - n1);
    s_set(q, s, tmp, n);
    free(tmp);
}

/* share o's representation (copy construction / assignment) */
static uint32_t rep_grab(qd_t *q, uint32_t o)
{
    uint32_t r = s_rep(q, o);
    if (r == empty(q))
        return r;
    int32_t rc = (int32_t)qd_r32(q, r + 8);
    if (rc < 0)
        return rep_from(q, s_chars(q, o), qd_r32(q, r), 0);
    qd_w32(q, r + 8, (uint32_t)(rc + 1));
    return r;
}

static void f_S_create(qd_t *q) { qd_ret(q, rep_create(q, A(0), A(1))); }
static void f_M_dispose(qd_t *q) { rep_dispose(q, A(0)); }
static void f_M_destroy(qd_t *q) { if (A(0) != empty(q)) qd_free(q, A(0)); }

static void f_ctor_cstr(qd_t *q)       /* (this, const char *, alloc) */
{
    uint32_t s = A(0), p = A(1);
    if (!p)
        cxx_fatal(q, "logic_error", "basic_string::_S_construct NULL not valid");
    const char *c = qd_str(q, p);
    qd_w32(q, s, rep_from(q, c, (uint32_t)strlen(c), 0) + 12);
    qd_ret(q, s);
}

static void f_ctor_cstr_n(qd_t *q)     /* (this, const char *, n, alloc) */
{
    uint32_t s = A(0), p = A(1), n = A(2);
    if (!p && n)
        cxx_fatal(q, "logic_error", "basic_string::_S_construct NULL not valid");
    qd_w32(q, s, rep_from(q, n ? qd_str(q, p) : "", n, 0) + 12);
    qd_ret(q, s);
}

static void f_ctor_copy(qd_t *q) { qd_w32(q, A(0), rep_grab(q, A(1)) + 12); qd_ret(q, A(0)); }

static void f_ctor_sub(qd_t *q)        /* (this, const string &, pos, n) */
{
    uint32_t s = A(0), o = A(1), pos = A(2), n = A(3), len = s_len(q, o);
    if (pos > len)
        cxx_fatal(q, "out_of_range", "basic_string::basic_string");
    if (n > len - pos)
        n = len - pos;
    qd_w32(q, s, rep_from(q, s_chars(q, o) + pos, n, 0) + 12);
    qd_ret(q, s);
}

static void f_ctor_fill(qd_t *q)       /* (this, n, c, alloc) */
{
    uint32_t s = A(0), n = A(1);
    char *tmp = malloc(n + 1);
    memset(tmp, (int)(A(2) & 0xFF), n);
    qd_w32(q, s, rep_from(q, tmp, n, 0) + 12);
    free(tmp);
    qd_ret(q, s);
}

static void f_ctor_range(qd_t *q)      /* template ctor from [begin, end) of chars */
{
    uint32_t s = A(0), b = A(1), e = A(2);
    qd_w32(q, s, rep_from(q, e > b ? qd_str(q, b) : "", e > b ? e - b : 0, 0) + 12);
    qd_ret(q, s);
}

static void f_ctor_empty(qd_t *q) { qd_w32(q, A(0), empty(q) + 12); qd_ret(q, A(0)); }
static void f_dtor(qd_t *q) { rep_dispose(q, s_rep(q, A(0))); }

static void f_M_mutate(qd_t *q)        /* (this, pos, len1, len2): room for len2 chars at pos */
{
    s_replace(q, A(0), A(1), A(2), NULL, A(3));
}

static void f_M_leak_hard(qd_t *q)
{
    uint32_t s = A(0), r = s_rep(q, s);
    if (r == empty(q))
        return;
    if ((int32_t)qd_r32(q, r + 8) > 0)
        s_set(q, s, s_chars(q, s), qd_r32(q, r));
    qd_w32(q, s_rep(q, s) + 8, NPOS);
}

static void f_reserve(qd_t *q)
{
    uint32_t s = A(0), n = A(1), r = s_rep(q, s), len = qd_r32(q, r);
    if (r != empty(q) && n <= qd_r32(q, r + 4) && (int32_t)qd_r32(q, r + 8) <= 0)
        return;
    if (n < len)
        n = len;
    if (!n)
        return;
    uint32_t nr = rep_create(q, n, r == empty(q) ? 0 : qd_r32(q, r + 4));
    memcpy(qd_ptr(q, nr + 12), s_chars(q, s), len);
    qd_w32(q, nr, len);
    qd_ptr(q, nr + 12)[len] = 0;
    qd_w32(q, s, nr + 12);
    rep_dispose(q, r);
}

static void f_assign_str(qd_t *q)
{
    uint32_t s = A(0), o = A(1);
    if (s_rep(q, s) != s_rep(q, o)) {
        uint32_t old = s_rep(q, s);
        qd_w32(q, s, rep_grab(q, o) + 12);
        rep_dispose(q, old);
    }
    qd_ret(q, s);
}

static void f_assign_cstr(qd_t *q) { const char *c = qd_str(q, A(1)); s_set(q, A(0), c, (uint32_t)strlen(c)); qd_ret(q, A(0)); }
static void f_assign_cstr_n(qd_t *q) { s_set(q, A(0), qd_str(q, A(1)), A(2)); qd_ret(q, A(0)); }

static void f_assign_fill(qd_t *q)     /* (this, n, c) */
{
    uint32_t n = A(1);
    char *tmp = malloc(n + 1);
    memset(tmp, (int)(A(2) & 0xFF), n);
    s_set(q, A(0), tmp, n);
    free(tmp);
    qd_ret(q, A(0));
}

static void f_assign_sub(qd_t *q)      /* (this, const string &, pos, n) */
{
    uint32_t o = A(1), pos = A(2), n = A(3), len = s_len(q, o);
    if (pos > len)
        cxx_fatal(q, "out_of_range", "basic_string::assign");
    if (n > len - pos)
        n = len - pos;
    s_set(q, A(0), s_chars(q, o) + pos, n);
    qd_ret(q, A(0));
}

static void append_bytes(qd_t *q, uint32_t s, const char *b, uint32_t n)
{
    s_replace(q, s, s_len(q, s), 0, b, n);
}

static void f_append_cstr(qd_t *q) { const char *c = qd_str(q, A(1)); append_bytes(q, A(0), c, (uint32_t)strlen(c)); qd_ret(q, A(0)); }
static void f_append_cstr_n(qd_t *q) { append_bytes(q, A(0), qd_str(q, A(1)), A(2)); qd_ret(q, A(0)); }
static void f_append_str(qd_t *q) { uint32_t o = A(1); append_bytes(q, A(0), s_chars(q, o), s_len(q, o)); qd_ret(q, A(0)); }

static void f_append_sub(qd_t *q)
{
    uint32_t o = A(1), pos = A(2), n = A(3), len = s_len(q, o);
    if (pos > len)
        cxx_fatal(q, "out_of_range", "basic_string::append");
    if (n > len - pos)
        n = len - pos;
    append_bytes(q, A(0), s_chars(q, o) + pos, n);
    qd_ret(q, A(0));
}

static void f_append_fill(qd_t *q)
{
    uint32_t n = A(1);
    char *tmp = malloc(n + 1);
    memset(tmp, (int)(A(2) & 0xFF), n);
    append_bytes(q, A(0), tmp, n);
    free(tmp);
    qd_ret(q, A(0));
}

static void f_push_back(qd_t *q) { char c = (char)A(1); append_bytes(q, A(0), &c, 1); }

static void f_resize(qd_t *q)          /* (this, n, c) */
{
    uint32_t s = A(0), n = A(1), len = s_len(q, s);
    if (n > len) {
        char *tmp = malloc(n - len);
        memset(tmp, (int)(A(2) & 0xFF), n - len);
        append_bytes(q, s, tmp, n - len);
        free(tmp);
    } else if (n < len) {
        s_replace(q, s, n, len - n, "", 0);
    }
}

static void f_erase(qd_t *q) { s_replace(q, A(0), A(1), A(2), "", 0); qd_ret(q, A(0)); }

static void f_erase_it(qd_t *q)        /* erase(iterator first, iterator last) -> iterator */
{
    uint32_t s = A(0), b = A(1), e = A(2), pos = b - qd_r32(q, s);
    s_replace(q, s, pos, e - b, "", 0);
    qd_ret(q, qd_r32(q, s) + pos);
}

static void f_erase_it1(qd_t *q)       /* erase(iterator) -> iterator */
{
    uint32_t s = A(0), pos = A(1) - qd_r32(q, s);
    s_replace(q, s, pos, 1, "", 0);
    qd_ret(q, qd_r32(q, s) + pos);
}

static void f_replace_it_range(qd_t *q)   /* replace(iterator i1, iterator i2, const char *k1, const char *k2) */
{
    uint32_t s = A(0), i1 = A(1), i2 = A(2), k1 = A(3), k2 = A(4), p = qd_r32(q, s);
    s_replace(q, s, i1 - p, i2 - i1, k2 > k1 ? qd_str(q, k1) : "", k2 > k1 ? k2 - k1 : 0);
    qd_ret(q, s);
}

static void f_replace_pos_cstr_n(qd_t *q) /* replace(pos, n1, const char *, n2) */
{
    s_replace(q, A(0), A(1), A(2), qd_str(q, A(3)), A(4));
    qd_ret(q, A(0));
}

static void f_replace_pos_str(qd_t *q)    /* replace(pos, n, const string &) */
{
    uint32_t o = A(3);
    s_replace(q, A(0), A(1), A(2), s_chars(q, o), s_len(q, o));
    qd_ret(q, A(0));
}

static void f_insert_cstr_n(qd_t *q)   /* insert(pos, const char *, n) */
{
    s_replace(q, A(0), A(1), 0, qd_str(q, A(2)), A(3));
    qd_ret(q, A(0));
}

static void f_insert_fill(qd_t *q)     /* insert(pos, n, c) */
{
    uint32_t n = A(2);
    char *tmp = malloc(n + 1);
    memset(tmp, (int)(A(3) & 0xFF), n);
    s_replace(q, A(0), A(1), 0, tmp, n);
    free(tmp);
    qd_ret(q, A(0));
}

static void f_swap(qd_t *q)
{
    uint32_t a = A(0), b = A(1), pa = qd_r32(q, a), pb = qd_r32(q, b);
    /* a leaked representation must not be shared by the swap: make both shareable again */
    if (pa - 12 != empty(q) && (int32_t)qd_r32(q, pa - 4) < 0) qd_w32(q, pa - 4, 0);
    if (pb - 12 != empty(q) && (int32_t)qd_r32(q, pb - 4) < 0) qd_w32(q, pb - 4, 0);
    qd_w32(q, a, pb);
    qd_w32(q, b, pa);
}

static void f_find_char(qd_t *q)       /* (this, c, pos) */
{
    uint32_t s = A(0), pos = A(2), len = s_len(q, s);
    const char *c = s_chars(q, s);
    for (uint32_t i = pos; i < len; i++)
        if (c[i] == (char)A(1)) { qd_ret(q, i); return; }
    qd_ret(q, NPOS);
}

static uint32_t find_bytes(const char *h, uint32_t hl, const char *n, uint32_t nl, uint32_t pos)
{
    if (nl == 0)
        return pos <= hl ? pos : NPOS;
    for (uint32_t i = pos; nl <= hl && i <= hl - nl; i++)
        if (!memcmp(h + i, n, nl))
            return i;
    return NPOS;
}

static uint32_t rfind_bytes(const char *h, uint32_t hl, const char *n, uint32_t nl, uint32_t pos)
{
    if (nl > hl)
        return NPOS;
    uint32_t i = hl - nl < pos ? hl - nl : pos;
    for (;; i--) {
        if (!memcmp(h + i, n, nl))
            return i;
        if (!i)
            return NPOS;
    }
}

static void f_find_cstr_n(qd_t *q)     /* (this, const char *, pos, n) */
{
    uint32_t s = A(0);
    qd_ret(q, find_bytes(s_chars(q, s), s_len(q, s), qd_str(q, A(1)), A(3), A(2)));
}

static void f_find_cstr(qd_t *q)       /* (this, const char *, pos) */
{
    uint32_t s = A(0);
    const char *n = qd_str(q, A(1));
    qd_ret(q, find_bytes(s_chars(q, s), s_len(q, s), n, (uint32_t)strlen(n), A(2)));
}

static void f_find_str(qd_t *q)        /* (this, const string &, pos) */
{
    uint32_t s = A(0), o = A(1);
    qd_ret(q, find_bytes(s_chars(q, s), s_len(q, s), s_chars(q, o), s_len(q, o), A(2)));
}

static void f_rfind_char(qd_t *q)
{
    uint32_t s = A(0), pos = A(2), len = s_len(q, s);
    const char *c = s_chars(q, s);
    if (!len) { qd_ret(q, NPOS); return; }
    if (pos > len - 1)
        pos = len - 1;
    for (uint32_t i = pos + 1; i-- > 0;)
        if (c[i] == (char)A(1)) { qd_ret(q, i); return; }
    qd_ret(q, NPOS);
}

static void f_rfind_cstr_n(qd_t *q)
{
    uint32_t s = A(0);
    qd_ret(q, rfind_bytes(s_chars(q, s), s_len(q, s), qd_str(q, A(1)), A(3), A(2)));
}

static void f_rfind_str(qd_t *q)
{
    uint32_t s = A(0), o = A(1);
    qd_ret(q, rfind_bytes(s_chars(q, s), s_len(q, s), s_chars(q, o), s_len(q, o), A(2)));
}

/* find_first_of / find_last_of / find_first_not_of / find_last_not_of (this, const char *, pos, n) */
static uint32_t find_set(const char *h, uint32_t hl, const char *set, uint32_t sl, uint32_t pos, int last, int not)
{
    if (!hl)
        return NPOS;
    if (!last) {
        for (uint32_t i = pos; i < hl; i++)
            if ((memchr(set, h[i], sl) != NULL) != not)
                return i;
        return NPOS;
    }
    if (pos > hl - 1)
        pos = hl - 1;
    for (uint32_t i = pos + 1; i-- > 0;)
        if ((memchr(set, h[i], sl) != NULL) != not)
            return i;
    return NPOS;
}

#define FINDSET(nm, last, not) \
    static void nm(qd_t *q) { uint32_t s = A(0); \
        qd_ret(q, find_set(s_chars(q, s), s_len(q, s), qd_str(q, A(1)), A(3), A(2), last, not)); }
FINDSET(f_ffo, 0, 0)
FINDSET(f_flo, 1, 0)
FINDSET(f_ffno, 0, 1)
FINDSET(f_flno, 1, 1)

static void f_ffno_char(qd_t *q)       /* find_first_not_of(char, pos) */
{
    uint32_t s = A(0);
    char c = (char)A(1);
    qd_ret(q, find_set(s_chars(q, s), s_len(q, s), &c, 1, A(2), 0, 1));
}

static void f_substr(qd_t *q)          /* (ret, this, pos, n) */
{
    uint32_t ret = A(0), s = A(1), pos = A(2), n = A(3), len = s_len(q, s);
    if (pos > len)
        cxx_fatal(q, "out_of_range", "basic_string::substr");
    if (n > len - pos)
        n = len - pos;
    qd_w32(q, ret, rep_from(q, s_chars(q, s) + pos, n, 0) + 12);
    qd_ret(q, ret);
}

static int cmp_bytes(const char *a, uint32_t al, const char *b, uint32_t bl)
{
    int r = memcmp(a, b, al < bl ? al : bl);
    return r ? r : (int)(al - bl);
}

static void f_compare_cstr(qd_t *q)
{
    uint32_t s = A(0);
    const char *c = qd_str(q, A(1));
    qd_ret(q, (uint32_t)cmp_bytes(s_chars(q, s), s_len(q, s), c, (uint32_t)strlen(c)));
}

static void f_compare_str(qd_t *q)
{
    uint32_t s = A(0), o = A(1);
    qd_ret(q, (uint32_t)cmp_bytes(s_chars(q, s), s_len(q, s), s_chars(q, o), s_len(q, o)));
}

static void f_compare_sub_str(qd_t *q)    /* (this, pos, n, const string &) */
{
    uint32_t s = A(0), pos = A(1), n = A(2), o = A(3), len = s_len(q, s);
    if (pos > len)
        cxx_fatal(q, "out_of_range", "basic_string::compare");
    if (n > len - pos)
        n = len - pos;
    qd_ret(q, (uint32_t)cmp_bytes(s_chars(q, s) + pos, n, s_chars(q, o), s_len(q, o)));
}

static void f_compare_sub_cstr(qd_t *q)   /* (this, pos, n, const char *) */
{
    uint32_t s = A(0), pos = A(1), n = A(2), len = s_len(q, s);
    const char *c = qd_str(q, A(3));
    if (pos > len)
        cxx_fatal(q, "out_of_range", "basic_string::compare");
    if (n > len - pos)
        n = len - pos;
    qd_ret(q, (uint32_t)cmp_bytes(s_chars(q, s) + pos, n, c, (uint32_t)strlen(c)));
}

static void f_copy(qd_t *q)            /* copy(char *dst, n, pos) const */
{
    uint32_t s = A(0), d = A(1), n = A(2), pos = A(3), len = s_len(q, s);
    if (pos > len)
        cxx_fatal(q, "out_of_range", "basic_string::copy");
    if (n > len - pos)
        n = len - pos;
    memcpy(qd_ptr(q, d), s_chars(q, s) + pos, n);
    qd_ret(q, n);
}

/* operator+(const char *, const string &) and friends: results by hidden pointer */
static void f_plus_cstr_str(qd_t *q)
{
    uint32_t ret = A(0), o = A(2);
    const char *c = qd_str(q, A(1));
    qd_w32(q, ret, rep_from(q, c, (uint32_t)strlen(c), 0) + 12);
    append_bytes(q, ret, s_chars(q, o), s_len(q, o));
    qd_ret(q, ret);
}

static void f_plus_char_str(qd_t *q)
{
    uint32_t ret = A(0), o = A(2);
    char c = (char)A(1);
    qd_w32(q, ret, rep_from(q, &c, 1, 0) + 12);
    append_bytes(q, ret, s_chars(q, o), s_len(q, o));
    qd_ret(q, ret);
}

/* ---- red-black trees ---- */
#define COL(x) qd_r32(q, (x))
#define PAR(x) qd_r32(q, (x) + 4)
#define LFT(x) qd_r32(q, (x) + 8)
#define RGT(x) qd_r32(q, (x) + 12)
#define SCOL(x, v) qd_w32(q, (x), (v))
#define SPAR(x, v) qd_w32(q, (x) + 4, (v))
#define SLFT(x, v) qd_w32(q, (x) + 8, (v))
#define SRGT(x, v) qd_w32(q, (x) + 12, (v))
enum { RED = 0, BLACK = 1 };

static uint32_t rb_increment(qd_t *q, uint32_t x)
{
    if (RGT(x)) {
        x = RGT(x);
        while (LFT(x))
            x = LFT(x);
    } else {
        uint32_t y = PAR(x);
        while (x == RGT(y)) {
            x = y;
            y = PAR(y);
        }
        if (RGT(x) != y)
            x = y;
    }
    return x;
}

static uint32_t rb_decrement(qd_t *q, uint32_t x)
{
    if (COL(x) == RED && PAR(PAR(x)) == x) {
        x = RGT(x);
    } else if (LFT(x)) {
        uint32_t y = LFT(x);
        while (RGT(y))
            y = RGT(y);
        x = y;
    } else {
        uint32_t y = PAR(x);
        while (x == LFT(y)) {
            x = y;
            y = PAR(y);
        }
        x = y;
    }
    return x;
}

static void f_rb_increment(qd_t *q) { qd_ret(q, rb_increment(q, A(0))); }
static void f_rb_decrement(qd_t *q) { qd_ret(q, rb_decrement(q, A(0))); }

/* root is the word at root_a (the header's parent field) */
static void rot_left(qd_t *q, uint32_t x, uint32_t root_a)
{
    uint32_t y = RGT(x);
    SRGT(x, LFT(y));
    if (LFT(y))
        SPAR(LFT(y), x);
    SPAR(y, PAR(x));
    if (x == qd_r32(q, root_a))
        qd_w32(q, root_a, y);
    else if (x == LFT(PAR(x)))
        SLFT(PAR(x), y);
    else
        SRGT(PAR(x), y);
    SLFT(y, x);
    SPAR(x, y);
}

static void rot_right(qd_t *q, uint32_t x, uint32_t root_a)
{
    uint32_t y = LFT(x);
    SLFT(x, RGT(y));
    if (RGT(y))
        SPAR(RGT(y), x);
    SPAR(y, PAR(x));
    if (x == qd_r32(q, root_a))
        qd_w32(q, root_a, y);
    else if (x == RGT(PAR(x)))
        SRGT(PAR(x), y);
    else
        SLFT(PAR(x), y);
    SRGT(y, x);
    SPAR(x, y);
}

static void f_rb_insert(qd_t *q)       /* (bool insert_left, x, p, header) */
{
    int left = (A(0) & 0xFF) != 0;
    uint32_t x = A(1), p = A(2), h = A(3), root_a = h + 4;
    SPAR(x, p);
    SLFT(x, 0);
    SRGT(x, 0);
    SCOL(x, RED);
    if (left) {
        SLFT(p, x);
        if (p == h) {
            SPAR(h, x);
            SRGT(h, x);
        } else if (p == LFT(h)) {
            SLFT(h, x);
        }
    } else {
        SRGT(p, x);
        if (p == RGT(h))
            SRGT(h, x);
    }
    while (x != qd_r32(q, root_a) && COL(PAR(x)) == RED) {
        uint32_t xpp = PAR(PAR(x));
        if (PAR(x) == LFT(xpp)) {
            uint32_t y = RGT(xpp);
            if (y && COL(y) == RED) {
                SCOL(PAR(x), BLACK);
                SCOL(y, BLACK);
                SCOL(xpp, RED);
                x = xpp;
            } else {
                if (x == RGT(PAR(x))) {
                    x = PAR(x);
                    rot_left(q, x, root_a);
                }
                SCOL(PAR(x), BLACK);
                SCOL(xpp, RED);
                rot_right(q, xpp, root_a);
            }
        } else {
            uint32_t y = LFT(xpp);
            if (y && COL(y) == RED) {
                SCOL(PAR(x), BLACK);
                SCOL(y, BLACK);
                SCOL(xpp, RED);
                x = xpp;
            } else {
                if (x == LFT(PAR(x))) {
                    x = PAR(x);
                    rot_right(q, x, root_a);
                }
                SCOL(PAR(x), BLACK);
                SCOL(xpp, RED);
                rot_left(q, xpp, root_a);
            }
        }
    }
    SCOL(qd_r32(q, root_a), BLACK);
}

static int is_black(qd_t *q, uint32_t x) { return !x || COL(x) == BLACK; }

static void f_rb_erase(qd_t *q)        /* (z, header) -> the node to free */
{
    uint32_t z = A(0), h = A(1), root_a = h + 4, left_a = h + 8, right_a = h + 12;
    uint32_t y = z, x, xp;
    if (!LFT(y)) {
        x = RGT(y);
    } else if (!RGT(y)) {
        x = LFT(y);
    } else {
        y = RGT(y);
        while (LFT(y))
            y = LFT(y);
        x = RGT(y);
    }
    if (y != z) {
        SPAR(LFT(z), y);
        SLFT(y, LFT(z));
        if (y != RGT(z)) {
            xp = PAR(y);
            if (x)
                SPAR(x, PAR(y));
            SLFT(PAR(y), x);
            SRGT(y, RGT(z));
            SPAR(RGT(z), y);
        } else {
            xp = y;
        }
        if (qd_r32(q, root_a) == z)
            qd_w32(q, root_a, y);
        else if (LFT(PAR(z)) == z)
            SLFT(PAR(z), y);
        else
            SRGT(PAR(z), y);
        SPAR(y, PAR(z));
        uint32_t c = COL(y);
        SCOL(y, COL(z));
        SCOL(z, c);
        y = z;
    } else {
        xp = PAR(y);
        if (x)
            SPAR(x, PAR(y));
        if (qd_r32(q, root_a) == z)
            qd_w32(q, root_a, x);
        else if (LFT(PAR(z)) == z)
            SLFT(PAR(z), x);
        else
            SRGT(PAR(z), x);
        if (qd_r32(q, left_a) == z) {
            if (!RGT(z)) {
                qd_w32(q, left_a, PAR(z));
            } else {
                uint32_t m = x;
                while (LFT(m))
                    m = LFT(m);
                qd_w32(q, left_a, m);
            }
        }
        if (qd_r32(q, right_a) == z) {
            if (!LFT(z)) {
                qd_w32(q, right_a, PAR(z));
            } else {
                uint32_t m = x;
                while (RGT(m))
                    m = RGT(m);
                qd_w32(q, right_a, m);
            }
        }
    }
    if (COL(y) != RED) {
        while (x != qd_r32(q, root_a) && is_black(q, x)) {
            if (x == LFT(xp)) {
                uint32_t w = RGT(xp);
                if (COL(w) == RED) {
                    SCOL(w, BLACK);
                    SCOL(xp, RED);
                    rot_left(q, xp, root_a);
                    w = RGT(xp);
                }
                if (is_black(q, LFT(w)) && is_black(q, RGT(w))) {
                    SCOL(w, RED);
                    x = xp;
                    xp = PAR(xp);
                } else {
                    if (is_black(q, RGT(w))) {
                        SCOL(LFT(w), BLACK);
                        SCOL(w, RED);
                        rot_right(q, w, root_a);
                        w = RGT(xp);
                    }
                    SCOL(w, COL(xp));
                    SCOL(xp, BLACK);
                    if (RGT(w))
                        SCOL(RGT(w), BLACK);
                    rot_left(q, xp, root_a);
                    break;
                }
            } else {
                uint32_t w = LFT(xp);
                if (COL(w) == RED) {
                    SCOL(w, BLACK);
                    SCOL(xp, RED);
                    rot_right(q, xp, root_a);
                    w = LFT(xp);
                }
                if (is_black(q, RGT(w)) && is_black(q, LFT(w))) {
                    SCOL(w, RED);
                    x = xp;
                    xp = PAR(xp);
                } else {
                    if (is_black(q, LFT(w))) {
                        SCOL(RGT(w), BLACK);
                        SCOL(w, RED);
                        rot_left(q, w, root_a);
                        w = LFT(xp);
                    }
                    SCOL(w, COL(xp));
                    SCOL(xp, BLACK);
                    if (LFT(w))
                        SCOL(LFT(w), BLACK);
                    rot_right(q, xp, root_a);
                    break;
                }
            }
        }
        if (x)
            SCOL(x, BLACK);
    }
    qd_ret(q, y);
}

static void f_rb_count(qd_t *q)        /* _Rb_tree_black_count(node, root) */
{
    uint32_t n = A(0), root = A(1), c = 0;
    if (!n) { qd_ret(q, 0); return; }
    for (;;) {
        if (COL(n) == BLACK)
            c++;
        if (n == root)
            break;
        n = PAR(n);
    }
    qd_ret(q, c);
}

/* ---- lists ---- */
static void f_list_hook(qd_t *q)       /* this->hook(pos): insert this before pos */
{
    uint32_t t = A(0), pos = A(1), prev = qd_r32(q, pos + 4);
    qd_w32(q, t, pos);
    qd_w32(q, t + 4, prev);
    qd_w32(q, prev, t);
    qd_w32(q, pos + 4, t);
}

static void f_list_unhook(qd_t *q)
{
    uint32_t t = A(0), next = qd_r32(q, t), prev = qd_r32(q, t + 4);
    qd_w32(q, prev, next);
    qd_w32(q, next + 4, prev);
}

static void f_list_reverse(qd_t *q)
{
    uint32_t t = A(0), n = t;
    do {
        uint32_t next = qd_r32(q, n);
        qd_w32(q, n, qd_r32(q, n + 4));
        qd_w32(q, n + 4, next);
        n = next;
    } while (n != t);
}

static void f_list_transfer(qd_t *q)   /* this->transfer(first, last): move [first, last) before this */
{
    uint32_t pos = A(0), first = A(1), last = A(2);
    if (pos == last)
        return;
    uint32_t last_prev = qd_r32(q, last + 4), first_prev = qd_r32(q, first + 4), pos_prev = qd_r32(q, pos + 4);
    qd_w32(q, last_prev, pos);
    qd_w32(q, first_prev, last);
    qd_w32(q, pos_prev, first);
    qd_w32(q, pos + 4, last_prev);
    qd_w32(q, last + 4, first_prev);
    qd_w32(q, first + 4, pos_prev);
}

/* ---- exception classes, type_info ---- */
/* object: {vptr, std::string message} for logic_error and runtime_error, {vptr} for the others */
static uint32_t str_exception, str_bad_alloc;

static void f_exc_what(qd_t *q)
{
    if (!str_exception)
        str_exception = qd_strdup(q, "std::exception");
    qd_ret(q, str_exception);
}

static void f_bad_alloc_what(qd_t *q)
{
    if (!str_bad_alloc)
        str_bad_alloc = qd_strdup(q, "std::bad_alloc");
    qd_ret(q, str_bad_alloc);
}

static void f_exc_d0(qd_t *q) { qd_free(q, A(0)); }

static void f_msg_what(qd_t *q) { qd_ret(q, qd_r32(q, A(0) + 4)); }
static void f_msg_d1(qd_t *q) { rep_dispose(q, s_rep(q, A(0) + 4)); }
static void f_msg_d0(qd_t *q) { uint32_t t = A(0); rep_dispose(q, s_rep(q, t + 4)); qd_free(q, t); }

static void set_vptr(qd_t *q, uint32_t obj, const char *vtable)
{
    qd_w32(q, obj, qd_system_symbol(q, vtable) + 8);
}

static void msg_ctor(qd_t *q, const char *vtable)
{
    uint32_t t = A(0);
    set_vptr(q, t, vtable);
    qd_w32(q, t + 4, rep_grab(q, A(1)) + 12);
    qd_ret(q, t);
}

static void f_logic_ctor(qd_t *q) { msg_ctor(q, "__ZTVSt11logic_error"); }
static void f_runtime_ctor(qd_t *q) { msg_ctor(q, "__ZTVSt13runtime_error"); }
static void f_length_ctor(qd_t *q) { msg_ctor(q, "__ZTVSt12length_error"); }
static void f_range_ctor(qd_t *q) { msg_ctor(q, "__ZTVSt12out_of_range"); }
static void f_invalid_ctor(qd_t *q) { msg_ctor(q, "__ZTVSt16invalid_argument"); }

static void f_typeinfo_virtual(qd_t *q) { qd_ret(q, 0); }

/* the type_info class vtables: enough slots for the C++ ABI's virtual functions, all answering 0 */
static void init_ti_vtable(qd_t *q, uint32_t a)
{
    uint32_t stub = qd_stub_for(q, "type_info virtual", f_typeinfo_virtual);
    for (int i = 2; i < 16; i++)
        qd_w32(q, a + 4 * i, stub);
}

static void typeinfo(qd_t *q, uint32_t a, const char *name, const char *base)
{
    qd_w32(q, a, qd_system_symbol(q, base ? "__ZTVN10__cxxabiv120__si_class_type_infoE"
                                         : "__ZTVN10__cxxabiv117__class_type_infoE") + 8);
    qd_w32(q, a + 4, qd_strdup(q, name));
    if (base)
        qd_w32(q, a + 8, qd_system_symbol(q, base));
}

static void ti_exception(qd_t *q, uint32_t a) { typeinfo(q, a, "St9exception", NULL); }
static void ti_bad_alloc(qd_t *q, uint32_t a) { typeinfo(q, a, "St9bad_alloc", "__ZTISt9exception"); }
static void ti_logic(qd_t *q, uint32_t a) { typeinfo(q, a, "St11logic_error", "__ZTISt9exception"); }
static void ti_runtime(qd_t *q, uint32_t a) { typeinfo(q, a, "St13runtime_error", "__ZTISt9exception"); }
static void ti_length(qd_t *q, uint32_t a) { typeinfo(q, a, "St12length_error", "__ZTISt11logic_error"); }
static void ti_range(qd_t *q, uint32_t a) { typeinfo(q, a, "St12out_of_range", "__ZTISt11logic_error"); }
static void ti_invalid(qd_t *q, uint32_t a) { typeinfo(q, a, "St16invalid_argument", "__ZTISt11logic_error"); }

/* vtable: {offset to top, typeinfo, complete destructor, deleting destructor, what} */
static void vtable(qd_t *q, uint32_t a, const char *ti, int msg, qd_fn what)
{
    qd_w32(q, a, 0);
    qd_w32(q, a + 4, qd_system_symbol(q, ti));
    qd_w32(q, a + 8, qd_stub_for(q, "exception::~exception", msg ? f_msg_d1 : f_this));
    qd_w32(q, a + 12, qd_stub_for(q, "exception::~exception deleting", msg ? f_msg_d0 : f_exc_d0));
    qd_w32(q, a + 16, qd_stub_for(q, "exception::what", what));
}

static void vt_exception(qd_t *q, uint32_t a) { vtable(q, a, "__ZTISt9exception", 0, f_exc_what); }
static void vt_bad_alloc(qd_t *q, uint32_t a) { vtable(q, a, "__ZTISt9bad_alloc", 0, f_bad_alloc_what); }
static void vt_logic(qd_t *q, uint32_t a) { vtable(q, a, "__ZTISt11logic_error", 1, f_msg_what); }
static void vt_runtime(qd_t *q, uint32_t a) { vtable(q, a, "__ZTISt13runtime_error", 1, f_msg_what); }
static void vt_length(qd_t *q, uint32_t a) { vtable(q, a, "__ZTISt12length_error", 1, f_msg_what); }
static void vt_range(qd_t *q, uint32_t a) { vtable(q, a, "__ZTISt12out_of_range", 1, f_msg_what); }
static void vt_invalid(qd_t *q, uint32_t a) { vtable(q, a, "__ZTISt16invalid_argument", 1, f_msg_what); }

static void f_ti_name(qd_t *q) { qd_ret(q, qd_r32(q, A(0) + 4)); }

/* ---- exceptions (__cxa_*) ---- */
#define EXC_HEADER 64u
static int uncaught;

static void f_cxa_alloc(qd_t *q)
{
    uint32_t a = qd_malloc(q, A(0) + EXC_HEADER);
    memset(qd_ptr(q, a), 0, EXC_HEADER);
    qd_ret(q, a + EXC_HEADER);
}

static void f_cxa_free(qd_t *q) { if (A(0)) qd_free(q, A(0) - EXC_HEADER); }

static void f_cxa_throw(qd_t *q)       /* (object, type_info, destructor) */
{
    uint32_t obj = A(0), ti = A(1);
    const char *name = ti ? qd_str(q, qd_r32(q, ti + 4)) : "?";
    char detail[256];
    snprintf(detail, sizeof detail, "exception of type %s thrown (unwinding is not implemented)", name ? name : "?");
    (void)obj;
    uncaught++;
    cxx_fatal(q, "throw", detail);
}

static void f_cxa_rethrow(qd_t *q) { cxx_fatal(q, "rethrow", "unwinding is not implemented"); }
static void f_cxa_begin_catch(qd_t *q) { if (uncaught) uncaught--; qd_ret(q, A(0)); }
static void f_cxa_get_exc_ptr(qd_t *q) { qd_ret(q, A(0)); }
static void f_uncaught(qd_t *q) { qd_ret(q, uncaught != 0); }

/* function-local statics: the first byte of the 64-bit guard says "initialized" */
static void f_guard_acquire(qd_t *q) { qd_ret(q, qd_ptr(q, A(0))[0] ? 0 : 1); }
static void f_guard_release(qd_t *q) { qd_ptr(q, A(0))[0] = 1; }

static void f_cxa_demangle(qd_t *q)    /* (mangled, buf, len *, status *): not available */
{
    if (A(3))
        qd_w32(q, A(3), (uint32_t)-2);
    qd_ret(q, 0);
}

/* ---- malloc zones ---- */
/* malloc_zone_t: reserved1, reserved2, size, malloc, calloc, valloc, free, realloc, destroy, zone_name,
 * batch_malloc, batch_free, introspect, version, memalign, free_definite_size */
static uint32_t default_zone;

static void z_size(qd_t *q) { qd_ret(q, A(1) ? qd_malloc_size(q, A(1)) : 0); }
static void z_malloc(qd_t *q) { qd_ret(q, qd_malloc(q, A(1) ? A(1) : 1)); }

static void z_calloc(qd_t *q)
{
    uint32_t n = A(1) * A(2), a = qd_malloc(q, n ? n : 1);
    memset(qd_ptr(q, a), 0, n);
    qd_ret(q, a);
}

static void z_valloc(qd_t *q) { qd_ret(q, qd_vm_alloc(q, A(1) ? A(1) : 1)); }
static void z_free(qd_t *q) { if (A(1)) qd_free(q, A(1)); }
static void z_realloc(qd_t *q) { qd_ret(q, qd_realloc(q, A(1), A(2))); }

static void z_memalign(qd_t *q)        /* (zone, alignment, size) */
{
    uint32_t al = A(1), n = A(2);
    qd_ret(q, al <= 16 ? qd_malloc(q, n ? n : 1) : qd_vm_alloc(q, n ? n : 1));
}

static void z_noop(qd_t *q) { qd_ret(q, 0); }

static uint32_t zone_new(qd_t *q, const char *name)
{
    uint32_t z = qd_data_alloc(q, 64, 16);
    static const struct { int off; const char *n; qd_fn fn; } f[] = {
        { 8, "zone size", z_size }, { 12, "zone malloc", z_malloc }, { 16, "zone calloc", z_calloc },
        { 20, "zone valloc", z_valloc }, { 24, "zone free", z_free }, { 28, "zone realloc", z_realloc },
        { 32, "zone destroy", z_noop }, { 40, "zone batch_malloc", z_noop }, { 44, "zone batch_free", z_noop },
        { 56, "zone memalign", z_memalign },
    };
    for (size_t i = 0; i < sizeof f / sizeof f[0]; i++)
        qd_w32(q, z + f[i].off, qd_stub_for(q, f[i].n, f[i].fn));
    qd_w32(q, z + 36, qd_strdup(q, name));
    qd_w32(q, z + 52, 5);
    return z;
}

static uint32_t zone_default(qd_t *q)
{
    if (!default_zone)
        default_zone = zone_new(q, "DefaultMallocZone");
    return default_zone;
}

static void f_default_zone(qd_t *q) { qd_ret(q, zone_default(q)); }
static void f_create_zone(qd_t *q) { qd_ret(q, zone_new(q, "")); }
static void f_zone_from_ptr(qd_t *q) { qd_ret(q, A(0) ? zone_default(q) : 0); }
static void f_set_zone_name(qd_t *q) { if (A(0)) qd_w32(q, A(0) + 36, A(1) ? qd_strdup(q, qd_str(q, A(1))) : 0); }
static void f_zone_name(qd_t *q) { qd_ret(q, A(0) ? qd_r32(q, A(0) + 36) : 0); }

static void f_zone_statistics(qd_t *q)    /* (zone, malloc_statistics_t *): blocks, size in use, max, allocated */
{
    if (A(1))
        memset(qd_ptr(q, A(1)), 0, 16);
}

/* malloc_zone_malloc(zone, size) and friends: the zone argument is ignored, all zones share the heap */
static void f_zone_malloc(qd_t *q) { z_malloc(q); }
static void f_zone_calloc(qd_t *q) { z_calloc(q); }
static void f_zone_valloc(qd_t *q) { z_valloc(q); }
static void f_zone_free(qd_t *q) { z_free(q); }
static void f_zone_realloc(qd_t *q) { z_realloc(q); }
static void f_zone_memalign(qd_t *q) { z_memalign(q); }
static void init_npos(qd_t *q, uint32_t a) { qd_w32(q, a, NPOS); }
static void init_max_size(qd_t *q, uint32_t a) { qd_w32(q, a, 0x3FFFFFFCu); }
static void f_good_size(qd_t *q) { qd_ret(q, (A(0) + 15) & ~15u); }

const qd_export_t qd_cxx[] = {
    /* operator new/delete */
    { "__Znwm", f_new }, { "__Znam", f_new }, { "__ZdlPv", f_delete }, { "__ZdaPv", f_delete },
    { "__ZnwmRKSt9nothrow_t", f_new }, { "__ZnamRKSt9nothrow_t", f_new },
    { "__ZdlPvRKSt9nothrow_t", f_delete }, { "__ZdaPvRKSt9nothrow_t", f_delete },
    { "__ZSt7nothrow", NULL, 4 },
    /* std::string */
    { "__ZNSs4_Rep20_S_empty_rep_storageE", NULL, 16 },
    { "__ZNSs4_Rep11_S_max_sizeE", NULL, 4, init_max_size },
    { "__ZNSs4npos", NULL, 4, init_npos },
    { "__ZNSs4_Rep9_S_createEmmRKSaIcE", f_S_create },
    { "__ZNSs4_Rep10_M_disposeERKSaIcE", f_M_dispose },
    { "__ZNSs4_Rep10_M_destroyERKSaIcE", f_M_destroy },
    { "__ZNSsC1EPKcRKSaIcE", f_ctor_cstr }, { "__ZNSsC2EPKcRKSaIcE", f_ctor_cstr },
    { "__ZNSsC1EPKcmRKSaIcE", f_ctor_cstr_n }, { "__ZNSsC2EPKcmRKSaIcE", f_ctor_cstr_n },
    { "__ZNSsC1ERKSs", f_ctor_copy }, { "__ZNSsC2ERKSs", f_ctor_copy },
    { "__ZNSsC1ERKSsmm", f_ctor_sub }, { "__ZNSsC2ERKSsmm", f_ctor_sub },
    { "__ZNSsC1EmcRKSaIcE", f_ctor_fill }, { "__ZNSsC2EmcRKSaIcE", f_ctor_fill },
    { "__ZNSsC1IPcEET_S1_RKSaIcE", f_ctor_range }, { "__ZNSsC1IPKcEET_S2_RKSaIcE", f_ctor_range },
    { "__ZNSsC1Ev", f_ctor_empty }, { "__ZNSsC2Ev", f_ctor_empty },
    { "__ZNSsC1ERKSaIcE", f_ctor_empty }, { "__ZNSsC2ERKSaIcE", f_ctor_empty },
    { "__ZNSsD1Ev", f_dtor }, { "__ZNSsD2Ev", f_dtor },
    { "__ZNSs9_M_mutateEmmm", f_M_mutate }, { "__ZNSs12_M_leak_hardEv", f_M_leak_hard },
    { "__ZNSs7reserveEm", f_reserve },
    { "__ZNSs6assignERKSs", f_assign_str }, { "__ZNSsaSERKSs", f_assign_str },
    { "__ZNSs6assignEPKc", f_assign_cstr }, { "__ZNSsaSEPKc", f_assign_cstr },
    { "__ZNSs6assignEPKcm", f_assign_cstr_n }, { "__ZNSs6assignEmc", f_assign_fill },
    { "__ZNSs6assignERKSsmm", f_assign_sub },
    { "__ZNSs6appendEPKc", f_append_cstr }, { "__ZNSspLEPKc", f_append_cstr },
    { "__ZNSs6appendEPKcm", f_append_cstr_n }, { "__ZNSs6appendERKSs", f_append_str }, { "__ZNSspLERKSs", f_append_str },
    { "__ZNSs6appendERKSsmm", f_append_sub }, { "__ZNSs6appendEmc", f_append_fill },
    { "__ZNSs9push_backEc", f_push_back },
    { "__ZNSs6resizeEmc", f_resize }, { "__ZNSs5eraseEmm", f_erase },
    { "__ZNSs5eraseEN9__gnu_cxx17__normal_iteratorIPcSsEES2_", f_erase_it },
    { "__ZNSs5eraseEN9__gnu_cxx17__normal_iteratorIPcSsEE", f_erase_it1 },
    { "__ZNSs7replaceEN9__gnu_cxx17__normal_iteratorIPcSsEES2_PKcS4_", f_replace_it_range },
    { "__ZNSs7replaceEN9__gnu_cxx17__normal_iteratorIPcSsEES2_S1_S1_", f_replace_it_range },
    { "__ZNSs7replaceEmmPKcm", f_replace_pos_cstr_n }, { "__ZNSs7replaceEmmRKSs", f_replace_pos_str },
    { "__ZNSs6insertEmPKcm", f_insert_cstr_n }, { "__ZNSs6insertEmmc", f_insert_fill },
    { "__ZNSs4swapERSs", f_swap },
    { "__ZNKSs4findEcm", f_find_char }, { "__ZNKSs4findEPKcmm", f_find_cstr_n },
    { "__ZNKSs4findEPKcm", f_find_cstr }, { "__ZNKSs4findERKSsm", f_find_str },
    { "__ZNKSs5rfindEcm", f_rfind_char }, { "__ZNKSs5rfindEPKcmm", f_rfind_cstr_n }, { "__ZNKSs5rfindERKSsm", f_rfind_str },
    { "__ZNKSs13find_first_ofEPKcmm", f_ffo }, { "__ZNKSs12find_last_ofEPKcmm", f_flo },
    { "__ZNKSs17find_first_not_ofEPKcmm", f_ffno }, { "__ZNKSs16find_last_not_ofEPKcmm", f_flno },
    { "__ZNKSs17find_first_not_ofEcm", f_ffno_char },
    { "__ZNKSs6substrEmm", f_substr },
    { "__ZNKSs7compareEPKc", f_compare_cstr }, { "__ZNKSs7compareERKSs", f_compare_str },
    { "__ZNKSs7compareEmmRKSs", f_compare_sub_str }, { "__ZNKSs7compareEmmPKc", f_compare_sub_cstr },
    { "__ZNKSs4copyEPcmm", f_copy },
    { "__ZStplIcSt11char_traitsIcESaIcEESbIT_T0_T1_EPKS3_RKS6_", f_plus_cstr_str },
    { "__ZStplIcSt11char_traitsIcESaIcEESbIT_T0_T1_ES3_RKS6_", f_plus_char_str },
    { "__ZNSaIcEC1Ev", f_this }, { "__ZNSaIcEC2Ev", f_this }, { "__ZNSaIcED1Ev", f_this }, { "__ZNSaIcED2Ev", f_this },
    { "__ZNSaIcEC1ERKS_", f_this }, { "__ZNSaIcEC2ERKS_", f_this },
    /* trees and lists */
    { "__ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base", f_rb_increment },
    { "__ZSt18_Rb_tree_incrementPKSt18_Rb_tree_node_base", f_rb_increment },
    { "__ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base", f_rb_decrement },
    { "__ZSt18_Rb_tree_decrementPKSt18_Rb_tree_node_base", f_rb_decrement },
    { "__ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_", f_rb_insert },
    { "__ZSt28_Rb_tree_rebalance_for_erasePSt18_Rb_tree_node_baseRS_", f_rb_erase },
    { "__ZSt20_Rb_tree_black_countPKSt18_Rb_tree_node_baseS1_", f_rb_count },
    { "__ZNSt15_List_node_base4hookEPS_", f_list_hook },
    { "__ZNSt15_List_node_base6unhookEv", f_list_unhook },
    { "__ZNSt15_List_node_base7reverseEv", f_list_reverse },
    { "__ZNSt15_List_node_base8transferEPS_S0_", f_list_transfer },
    /* errors */
    { "__ZSt17__throw_bad_allocv", f_throw_bad_alloc },
    { "__ZSt19__throw_logic_errorPKc", f_throw_logic },
    { "__ZSt20__throw_length_errorPKc", f_throw_length },
    { "__ZSt20__throw_out_of_rangePKc", f_throw_range },
    { "__ZSt24__throw_invalid_argumentPKc", f_throw_logic },
    { "__ZSt9terminatev", f_terminate }, { "__ZSt10unexpectedv", f_unexpected },
    { "__ZSt18uncaught_exceptionv", f_uncaught },
    { "__ZNSt9exceptionD0Ev", f_exc_d0 }, { "__ZNSt9exceptionD1Ev", f_this }, { "__ZNSt9exceptionD2Ev", f_this },
    { "__ZNKSt9exception4whatEv", f_exc_what },
    { "__ZNSt9bad_allocD0Ev", f_exc_d0 }, { "__ZNSt9bad_allocD1Ev", f_this }, { "__ZNSt9bad_allocD2Ev", f_this },
    { "__ZNKSt9bad_alloc4whatEv", f_bad_alloc_what },
    { "__ZNSt11logic_errorC1ERKSs", f_logic_ctor }, { "__ZNSt11logic_errorC2ERKSs", f_logic_ctor },
    { "__ZNSt11logic_errorD0Ev", f_msg_d0 }, { "__ZNSt11logic_errorD1Ev", f_msg_d1 }, { "__ZNSt11logic_errorD2Ev", f_msg_d1 },
    { "__ZNKSt11logic_error4whatEv", f_msg_what },
    { "__ZNSt13runtime_errorC1ERKSs", f_runtime_ctor }, { "__ZNSt13runtime_errorC2ERKSs", f_runtime_ctor },
    { "__ZNSt13runtime_errorD0Ev", f_msg_d0 }, { "__ZNSt13runtime_errorD1Ev", f_msg_d1 }, { "__ZNSt13runtime_errorD2Ev", f_msg_d1 },
    { "__ZNKSt13runtime_error4whatEv", f_msg_what },
    { "__ZNSt12length_errorC1ERKSs", f_length_ctor }, { "__ZNSt12length_errorD1Ev", f_msg_d1 },
    { "__ZNSt12out_of_rangeC1ERKSs", f_range_ctor }, { "__ZNSt12out_of_rangeD1Ev", f_msg_d1 },
    { "__ZNSt16invalid_argumentC1ERKSs", f_invalid_ctor }, { "__ZNSt16invalid_argumentD1Ev", f_msg_d1 },
    { "__ZNKSt9type_info4nameEv", f_ti_name },
    { "__ZTISt9exception", NULL, 8, ti_exception }, { "__ZTISt9bad_alloc", NULL, 12, ti_bad_alloc },
    { "__ZTISt11logic_error", NULL, 12, ti_logic }, { "__ZTISt13runtime_error", NULL, 12, ti_runtime },
    { "__ZTISt12length_error", NULL, 12, ti_length }, { "__ZTISt12out_of_range", NULL, 12, ti_range },
    { "__ZTISt16invalid_argument", NULL, 12, ti_invalid },
    { "__ZTVSt9exception", NULL, 20, vt_exception }, { "__ZTVSt9bad_alloc", NULL, 20, vt_bad_alloc },
    { "__ZTVSt11logic_error", NULL, 20, vt_logic }, { "__ZTVSt13runtime_error", NULL, 20, vt_runtime },
    { "__ZTVSt12length_error", NULL, 20, vt_length }, { "__ZTVSt12out_of_range", NULL, 20, vt_range },
    { "__ZTVSt16invalid_argument", NULL, 20, vt_invalid },
    { "__ZTVN10__cxxabiv117__class_type_infoE", NULL, 64, init_ti_vtable },
    { "__ZTVN10__cxxabiv120__si_class_type_infoE", NULL, 64, init_ti_vtable },
    { "__ZTVN10__cxxabiv121__vmi_class_type_infoE", NULL, 64, init_ti_vtable },
    { "__ZTVN10__cxxabiv119__pointer_type_infoE", NULL, 64, init_ti_vtable },
    { "__ZTVN10__cxxabiv123__fundamental_type_infoE", NULL, 64, init_ti_vtable },
    /* C++ ABI */
    { "___cxa_allocate_exception", f_cxa_alloc }, { "___cxa_free_exception", f_cxa_free },
    { "___cxa_throw", f_cxa_throw }, { "___cxa_rethrow", f_cxa_rethrow },
    { "___cxa_begin_catch", f_cxa_begin_catch }, { "___cxa_end_catch", f_zero },
    { "___cxa_get_exception_ptr", f_cxa_get_exc_ptr }, { "___cxa_call_unexpected", f_unexpected },
    { "___cxa_guard_acquire", f_guard_acquire }, { "___cxa_guard_release", f_guard_release },
    { "___cxa_guard_abort", f_zero }, { "___cxa_demangle", f_cxa_demangle },
    { "___gxx_personality_v0", f_zero }, { "__Unwind_Resume", f_unwind_resume },
    { "__Unwind_Resume_or_Rethrow", f_unwind_resume },
    /* malloc zones */
    { "_malloc_default_zone", f_default_zone }, { "_malloc_create_zone", f_create_zone },
    { "_malloc_destroy_zone", f_zero }, { "_malloc_zone_register", f_zero }, { "_malloc_zone_unregister", f_zero },
    { "_malloc_set_zone_name", f_set_zone_name }, { "_malloc_get_zone_name", f_zone_name },
    { "_malloc_zone_from_ptr", f_zone_from_ptr }, { "_malloc_zone_statistics", f_zone_statistics },
    { "_malloc_zone_malloc", f_zone_malloc }, { "_malloc_zone_calloc", f_zone_calloc },
    { "_malloc_zone_valloc", f_zone_valloc }, { "_malloc_zone_free", f_zone_free },
    { "_malloc_zone_realloc", f_zone_realloc }, { "_malloc_zone_memalign", f_zone_memalign },
    { "_malloc_printf", f_zero }, { "_malloc_good_size", f_good_size },
    { "_malloc_zone_check", f_zero }, { "_malloc_zone_print", f_zero },
    { NULL, NULL }
};
