/* The guest half of the GL 3.3 door: contexts with a command stream each, the board call, and the
 * functions the generated stubs in qgl3_gen.c leave to hand-written code (strings, shader text,
 * glGetError). QRX OS One 64 only: the 68100EC64 board's HOST_CALL register takes the block. */
#include "qgl3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BOARD_Q(off) (*(volatile uint64_t *)(0xFFFFFFFF00000000ull + (off)))
#define BOARD_L(off) (*(volatile uint32_t *)(0xFFFFFFFF00000000ull + (off)))
#define BOARD_MAGIC 0x5152584543363442ull
#define FEATURE_GL3 8u
#define FEATURE_GLES 4096u
#define SVC_GL3 13u
#define STREAM_WORDS (256u * 1024u)

static unsigned features(void)
{
    static unsigned f = ~0u;
    if (f == ~0u)
        f = BOARD_Q(0) == BOARD_MAGIC ? BOARD_L(0x408) : 0;
    return f;
}
int qgl3_available(void) { return (features() & FEATURE_GL3) != 0; }
int qgl3_es_available(void) { return (features() & FEATURE_GLES) != 0; }
static int door(void) { return (features() & (FEATURE_GL3 | FEATURE_GLES)) != 0; }

/* ---- the current context: one for the program, or where the program keeps it per thread */
static qgl3_context none;      /* calls without a context go here; the host refuses them */
static qgl3_context *global_cur;
static qgl3_context *get_global(void) { return global_cur; }
static void set_global(qgl3_context *c) { global_cur = c; }
qgl3_context *(*qgl3_tls_get)(void) = get_global;
static void (*tls_set)(qgl3_context *) = set_global;
static unsigned local_error;   /* raised by this library, given out first by glGetError */

void qgl3_set_tls(qgl3_context *(*get)(void), void (*set)(qgl3_context *))
{
    qgl3_tls_get = get ? get : get_global;
    tls_set = set ? set : set_global;
}

qgl3_context *qgl3_current(void)
{
    qgl3_context *c = qgl3_tls_get();
    return c ? c : &none;
}

/* runs what is in the context's stream; the host leaves the last call's result in the block */
static unsigned long long run(qgl3_context *c)
{
    unsigned long long r = 0;
    if (c->stream && c->cur != c->stream && door()) {
        uint32_t *b = c->block;
        b[0] = SVC_GL3; b[1] = 0; b[2] = 0; b[3] = 1;
        b[4] = (uint32_t)((unsigned long long)(unsigned long)c->stream >> 32);
        b[5] = (uint32_t)(unsigned long)c->stream;
        b[6] = (uint32_t)((char *)c->cur - (char *)c->stream);
        b[7] = c->id;
        b[8] = 0; b[9] = 0;
        __asm__ volatile("" ::: "memory");
        BOARD_Q(0x400) = (uint64_t)(unsigned long)b;
        __asm__ volatile("" ::: "memory");
        r = ((unsigned long long)b[8] << 32) | b[9];
    }
    c->cur = c->stream;
    return r;
}

uint32_t *qgl3_flush_for(qgl3_context *c, unsigned words)
{
    if (c->stream)
        run(c);
    if (!c->stream || words > c->words) {
        unsigned n = words > STREAM_WORDS ? words + 1024u : STREAM_WORDS;
        free(c->stream);
        c->stream = malloc(n * 4u);
        if (!c->stream) {
            fprintf(stderr, "qgl3: no memory for a stream of %u words\n", n);
            abort();
        }
        c->words = n;
    }
    c->cur = c->stream;
    c->lim = c->stream + c->words;
    return c->cur;
}

unsigned long long qgl3_sync(void) { return run(qgl3_current()); }
void qgl3_flush(void) { run(qgl3_current()); }

void qgl3_unsupported(const char *name)
{
    static const char *seen[64];
    static unsigned n;
    if (!local_error)
        local_error = 0x0502; /* GL_INVALID_OPERATION */
    for (unsigned i = 0; i < n; i++)
        if (seen[i] == name)
            return;
    if (n < 64)
        seen[n++] = name;
    fprintf(stderr, "qgl3: %s is not carried by the GL door\n", name);
}

static uint32_t *op(unsigned id, unsigned words)
{
    uint32_t *q = qgl3_put(words + 1);
    *q++ = ((uint32_t)id << 20) | words;
    return q;
}

/* ---- contexts */
qgl3_context *qgl3_create_context_flags(qgl3_context *share, unsigned flags)
{
    if (flags & QGL3_CREATE_ES ? !qgl3_es_available() : !qgl3_available())
        return NULL;
    qgl3_context *c = calloc(1, sizeof *c);
    if (!c)
        return NULL;
    c->flags = flags;
    /* sent on the new context's own stream, with no context in the block */
    qgl3_context *was = qgl3_tls_get();
    tls_set(c);
    uint32_t *q = op(QGL3_OP_CREATE, flags ? 2 : 1);
    q[0] = share ? share->id : 0;
    if (flags)
        q[1] = flags;
    c->id = (unsigned)qgl3_sync();
    tls_set(was);
    if (!c->id) {
        free(c->stream);
        free(c);
        return NULL;
    }
    return c;
}
qgl3_context *qgl3_create_context(qgl3_context *share) { return qgl3_create_context_flags(share, 0); }

void qgl3_destroy_context(qgl3_context *c)
{
    if (!c)
        return;
    qgl3_context *was = qgl3_tls_get();
    tls_set(c);
    run(c);
    uint32_t *q = op(QGL3_OP_DESTROY, 1);
    q[0] = c->id;
    c->id = 0;          /* the stream runs without a context */
    qgl3_sync();
    tls_set(was == c ? NULL : was);
    free(c->stream);
    free(c);
}

int qgl3_make_current(qgl3_context *c)
{
    qgl3_context *was = qgl3_tls_get();
    if (was && was != c)
        run(was);       /* what it has queued is drawn before another context takes over */
    tls_set(c);
    return 1;
}

int qgl3_resize(int width, int height)
{
    uint32_t *q = op(QGL3_OP_RESIZE, 2);
    q[0] = (uint32_t)width; q[1] = (uint32_t)height;
    return (int)qgl3_sync();
}

static void read_frame(void *dst, int bytes_per_row, int width, int height, unsigned order)
{
    uint32_t *q = op(QGL3_OP_READFRAME, 6);
    q = qgl3_64(q, (unsigned long long)(unsigned long)dst);
    q[0] = (uint32_t)bytes_per_row; q[1] = (uint32_t)width; q[2] = (uint32_t)height; q[3] = order;
    qgl3_sync();
}
void qgl3_read_frame(void *dst, int bytes_per_row, int width, int height) { read_frame(dst, bytes_per_row, width, height, 0); }
void qgl3_read_frame_bgra(void *dst, int bytes_per_row, int width, int height) { read_frame(dst, bytes_per_row, width, height, 1); }

/* Entry points of the fixed-function pipeline a core context does not have. Desktop drivers export
 * them anyway, and Gecko loads them for every desktop context (GLContext::InitImpl, for Skia/GL);
 * calling one is an error, as in a core context. */
static void legacy_call(void) { qgl3_unsupported("a fixed-function call"); }
static const char *const legacy[] = {
    "glClientActiveTexture", "glDisableClientState", "glEnableClientState", "glLoadIdentity",
    "glLoadMatrixf", "glMatrixMode", "glTexGenf", "glTexGenfv", "glTexGeni", "glVertexPointer",
};

/* ---- mapped buffers of an ES context: memory of the guest's own, read from the host with
 * QGL3_OP_BUFREAD and given back with glBufferSubData (in the guest's byte order with
 * QGL3_CREATE_BE: the door converts both ways) */
#define MAP_READ 0x0001u
#define MAP_WRITE 0x0002u
#define MAP_INVALIDATE_RANGE 0x0004u
#define MAP_INVALIDATE_BUFFER 0x0008u
#define MAP_FLUSH_EXPLICIT 0x0010u
typedef struct { qgl3_context *ctx; unsigned name; long offset, length; unsigned access; void *ptr; } Mapping;
static Mapping maps[64];

static unsigned binding_of(unsigned target)
{
    switch (target) {
    case 0x8892: return 0x8894;   /* ARRAY_BUFFER */
    case 0x8893: return 0x8895;   /* ELEMENT_ARRAY_BUFFER */
    case 0x8F36: return 0x8F36;   /* COPY_READ_BUFFER */
    case 0x8F37: return 0x8F37;   /* COPY_WRITE_BUFFER */
    case 0x88EB: return 0x88ED;   /* PIXEL_PACK_BUFFER */
    case 0x88EC: return 0x88EF;   /* PIXEL_UNPACK_BUFFER */
    case 0x8A11: return 0x8A28;   /* UNIFORM_BUFFER */
    case 0x8C8E: return 0x8C8F;   /* TRANSFORM_FEEDBACK_BUFFER */
    case 0x8F3F: return 0x8F43;   /* DRAW_INDIRECT_BUFFER */
    case 0x90EE: return 0x90EF;   /* DISPATCH_INDIRECT_BUFFER */
    case 0x90D2: return 0x90D3;   /* SHADER_STORAGE_BUFFER */
    case 0x92C0: return 0x92C1;   /* ATOMIC_COUNTER_BUFFER */
    case 0x8C2A: return 0x8C2C;   /* TEXTURE_BUFFER */
    default: return 0;
    }
}
static unsigned bound(unsigned target)
{
    void (*get)(unsigned, int *) = (void (*)(unsigned, int *))qgl3_GetProcAddress("glGetIntegerv");
    int n = 0;
    unsigned b = binding_of(target);
    if (b) get(b, &n);
    return (unsigned)n;
}
static Mapping *mapping(unsigned target)
{
    qgl3_context *c = qgl3_current();
    unsigned name = bound(target);
    for (unsigned i = 0; name && i < 64; i++)
        if (maps[i].ptr && maps[i].ctx == c && maps[i].name == name)
            return &maps[i];
    return NULL;
}
static void sub_data(unsigned target, long offset, long size, const void *data)
{
    void (*sub)(unsigned, long, long, const void *) =
        (void (*)(unsigned, long, long, const void *))qgl3_GetProcAddress("glBufferSubData");
    sub(target, offset, size, data);
}
void qgl3_buffer_read(unsigned name, unsigned long long offset, unsigned long long length, void *dst)
{
    uint32_t *q = op(QGL3_OP_BUFREAD, 7);
    q[0] = name;
    q = qgl3_64(q + 1, offset);
    q = qgl3_64(q, length);
    qgl3_64(q, (unsigned long long)(unsigned long)dst);
    qgl3_sync();
}
static void *q3_glMapBufferRange(unsigned int target, long offset, long length, unsigned int access)
{
    qgl3_context *c = qgl3_current();
    if (!(c->flags & QGL3_CREATE_ES)) {
        qgl3_unsupported("glMapBufferRange");
        return NULL;
    }
    unsigned name = bound(target);
    if (!name || length <= 0 || offset < 0 || !(access & (MAP_READ | MAP_WRITE)) || mapping(target)) {
        local_error = local_error ? local_error : 0x0502;
        return NULL;
    }
    Mapping *m = NULL;
    for (unsigned i = 0; i < 64 && !m; i++)
        if (!maps[i].ptr) m = &maps[i];
    void *p = m ? malloc((size_t)length + 16) : NULL;
    if (!p) {
        local_error = local_error ? local_error : 0x0505;  /* OUT_OF_MEMORY */
        return NULL;
    }
    /* what is not invalidated keeps the buffer's bytes */
    if ((access & MAP_READ) || !(access & (MAP_INVALIDATE_RANGE | MAP_INVALIDATE_BUFFER)))
        qgl3_buffer_read(name, (unsigned long long)offset, (unsigned long long)length, p);
    *m = (Mapping){c, name, offset, length, access, p};
    return p;
}
static void q3_glFlushMappedBufferRange(unsigned int target, long offset, long length)
{
    Mapping *m = mapping(target);
    if (!m || offset < 0 || length < 0 || offset + length > m->length) {
        local_error = local_error ? local_error : 0x0502;
        return;
    }
    if (m->access & MAP_WRITE)
        sub_data(target, m->offset + offset, length, (char *)m->ptr + offset);
}
static unsigned char q3_glUnmapBuffer(unsigned int target)
{
    Mapping *m = mapping(target);
    if (!m) {
        if (!(qgl3_current()->flags & QGL3_CREATE_ES))
            qgl3_unsupported("glUnmapBuffer");
        else if (!local_error)
            local_error = 0x0502;
        return 0;
    }
    if ((m->access & MAP_WRITE) && !(m->access & MAP_FLUSH_EXPLICIT))
        sub_data(target, m->offset, m->length, m->ptr);
    free(m->ptr);
    m->ptr = NULL;
    return 1;
}
static void *q3_glMapBuffer(unsigned int target, unsigned int access)
{
    void (*get)(unsigned, unsigned, int *) = (void (*)(unsigned, unsigned, int *))qgl3_GetProcAddress("glGetBufferParameteriv");
    int size = 0;
    get(target, 0x8764 /* BUFFER_SIZE */, &size);
    unsigned a = access == 0x88B8 ? MAP_READ : access == 0x88B9 ? MAP_WRITE : MAP_READ | MAP_WRITE;
    return q3_glMapBufferRange(target, 0, size, a);
}
static void q3_glGetBufferPointerv(unsigned int target, unsigned int pname, void **params)
{
    Mapping *m = pname == 0x88BD /* BUFFER_MAP_POINTER */ ? mapping(target) : NULL;
    if (params) *params = m ? m->ptr : NULL;
}
static const struct qgl3_name own_fns[] = {
    {"glFlushMappedBufferRange", (void *)q3_glFlushMappedBufferRange},
    {"glGetBufferPointerv", (void *)q3_glGetBufferPointerv},
    {"glMapBuffer", (void *)q3_glMapBuffer},
    {"glMapBufferOES", (void *)q3_glMapBuffer},
    {"glMapBufferRange", (void *)q3_glMapBufferRange},
    {"glUnmapBuffer", (void *)q3_glUnmapBuffer},
    {"glUnmapBufferOES", (void *)q3_glUnmapBuffer},
};

void *qgl3_GetProcAddress(const char *name)
{
    for (unsigned i = 0; i < sizeof legacy / sizeof *legacy; i++)
        if (!strcmp(name, legacy[i]))
            return (void *)legacy_call;
    for (unsigned i = 0; i < sizeof own_fns / sizeof *own_fns; i++)
        if (!strcmp(name, own_fns[i].name))
            return own_fns[i].fn;
    unsigned lo = 0, hi = qgl3_nnames;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        int c = strcmp(name, qgl3_names[mid].name);
        if (!c)
            return qgl3_names[mid].fn;
        if (c < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return NULL;
}

/* ---- strings: kept, as GL promises pointers that stay valid. One host, so one set for all contexts. */
static char *fetch_string(unsigned name, unsigned index)
{
    unsigned size = 256;
    char *s = NULL;
    for (;;) {
        char *n = realloc(s, size);
        if (!n) {
            free(s);
            return NULL;
        }
        s = n;
        uint32_t *q = op(QGL3_OP_GETSTRING, 5);
        q[0] = name; q[1] = index;
        q = qgl3_64(q + 2, (unsigned long long)(unsigned long)s);
        q[0] = size;
        unsigned len = (unsigned)qgl3_sync();
        if (len == 0xFFFFFFFFu) {
            free(s);
            if (!local_error)
                local_error = 0x0500; /* GL_INVALID_ENUM */
            return NULL;
        }
        if (len < size)
            return s;
        size = len + 1;
    }
}

const unsigned char *q3_glGetString(unsigned int name)
{
    /* per API: an ES context gives other strings */
    static struct { unsigned name, es; char *s; } cache[16];
    unsigned i, es = (qgl3_current()->flags & QGL3_CREATE_ES) != 0;
    for (i = 0; i < 16 && cache[i].s; i++)
        if (cache[i].name == name && cache[i].es == es)
            return (const unsigned char *)cache[i].s;
    char *s = fetch_string(name, 0xFFFFFFFFu);
    if (s && i < 16) {
        cache[i].name = name;
        cache[i].es = es;
        cache[i].s = s;
    }
    return (const unsigned char *)s;
}

const unsigned char *q3_glGetStringi(unsigned int name, unsigned int index)
{
    /* GL_EXTENSIONS and GL_SHADING_LANGUAGE_VERSION have lists; each entry is asked for once */
    static struct { unsigned name, n; char **s; } lists[4];
    unsigned k = (name == 0x1F03 ? 0 : 1) + ((qgl3_current()->flags & QGL3_CREATE_ES) ? 2 : 0);
    if (lists[k].name != name) {
        if (lists[k].s && lists[k].name)
            return (const unsigned char *)fetch_string(name, index);  /* a third list: not kept */
        lists[k].name = name;
    }
    if (index >= lists[k].n) {
        unsigned n = index + 64;
        char **s = realloc(lists[k].s, n * sizeof *s);
        if (!s)
            return NULL;
        memset(s + lists[k].n, 0, (n - lists[k].n) * sizeof *s);
        lists[k].s = s;
        lists[k].n = n;
    }
    if (!lists[k].s[index])
        lists[k].s[index] = fetch_string(name, index);
    return (const unsigned char *)lists[k].s[index];
}

/* ---- shader text: all strings joined, sent inline */
void q3_glShaderSource(unsigned int shader, int count, const char **string, const int *length)
{
    unsigned total = 0;
    for (int i = 0; i < count; i++)
        total += length && length[i] >= 0 ? (unsigned)length[i] : (unsigned)strlen(string[i]);
    uint32_t *q = op(QGL3_OP_SHADERSOURCE, 2 + QGL3_W(total));
    q[0] = shader; q[1] = total;
    char *d = (char *)(q + 2);
    if (QGL3_W(total))
        q[2 + QGL3_W(total) - 1] = 0;
    for (int i = 0; i < count; i++) {
        unsigned l = length && length[i] >= 0 ? (unsigned)length[i] : (unsigned)strlen(string[i]);
        memcpy(d, string[i], l);
        d += l;
    }
}

unsigned int q3_glGetError(void)
{
    if (local_error) {
        unsigned e = local_error;
        local_error = 0;
        return e;
    }
    op(QGL3_OP_GETERROR, 0);
    return (unsigned)qgl3_sync();
}
