/* QRX OS One - qrx-x64: an in-process D-Bus session bus.
 *
 * Linux desktop programs (GLib/GDBus, libdbus, Chromium/CEF, Spotify) connect to the session bus at
 * startup and some wait for it. qrx-x64 serves it itself: a connect to the bus path (see qrx64linux.c)
 * gets a connection here, on every host and on QRX OS One 64 (AROS), with no daemon and nothing on the
 * host. It does what programs ask the bus while they start:
 *   SASL: AUTH EXTERNAL (with or without initial response), NEGOTIATE_UNIX_FD (no: ERROR), BEGIN
 *   org.freedesktop.DBus: Hello, RequestName, ReleaseName, AddMatch, RemoveMatch, GetNameOwner,
 *     NameHasOwner, ListNames, ListActivatableNames, StartServiceByName (ServiceUnknown), GetId,
 *     GetConnectionUnixProcessID, GetConnectionUnixUser, GetConnectionCredentials, UpdateActivationEnvironment
 *   org.freedesktop.DBus.Peer: Ping, GetMachineId
 *   method calls, returns and errors to a name a connection owns: delivered to it, with SENDER set
 *   method calls to anything else: org.freedesktop.DBus.Error.ServiceUnknown
 *   signals: NameAcquired to the connection that got a name; others are dropped (nobody listens here)
 * Little-endian messages only (what x86-64 programs send). */
#include "qrx_dbus.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QDB_MAXCONN 64
#define QDB_MAXNAMES 256
#define QDB_LIMIT (8u << 20)

struct qdb {
    int id, used, auth_done, refs;
    unsigned char *in, *out;
    size_t ni, no, ci, co;
    char unique[32];
    uint32_t serial;
};
static qdb *g_conn[QDB_MAXCONN];
static int g_nextid = 1, g_pid = 1;
static struct { char name[200]; qdb *owner; } g_names[QDB_MAXNAMES];
static int g_nnames;
static const char g_guid[] = "71727830734f6e65446275733132330a";   /* "qrx0sOneDbus123\n" in hex */

void qdb_set_pid(int pid) { g_pid = pid; }

/* ---- output buffers */
static int grow(unsigned char **b, size_t *cap, size_t need)
{
    if (need <= *cap) return 1;
    {   size_t n = *cap ? *cap * 2 : 4096; unsigned char *nb;
        while (n < need) n *= 2;
        if (n > QDB_LIMIT) return 0;
        if (!(nb = (unsigned char *)realloc(*b, n))) return 0;
        *b = nb; *cap = n; }
    return 1;
}
static void out_raw(qdb *c, const void *p, size_t n)
{
    if (!grow(&c->out, &c->co, c->no + n)) return;
    memcpy(c->out + c->no, p, n); c->no += n;
}

/* ---- a message under construction (little endian) */
typedef struct { unsigned char b[65536]; size_t n; int bad; } mb;
static void mb_pad(mb *m, size_t a) { while (m->n % a) { if (m->n >= sizeof m->b) { m->bad = 1; return; } m->b[m->n++] = 0; } }
static void mb_u8(mb *m, unsigned v) { if (m->n >= sizeof m->b) { m->bad = 1; return; } m->b[m->n++] = (unsigned char)v; }
static void mb_u32(mb *m, uint32_t v) { mb_pad(m, 4); if (m->n + 4 > sizeof m->b) { m->bad = 1; return; } m->b[m->n] = (unsigned char)v; m->b[m->n + 1] = (unsigned char)(v >> 8); m->b[m->n + 2] = (unsigned char)(v >> 16); m->b[m->n + 3] = (unsigned char)(v >> 24); m->n += 4; }
static void mb_put32(mb *m, size_t at, uint32_t v) { m->b[at] = (unsigned char)v; m->b[at + 1] = (unsigned char)(v >> 8); m->b[at + 2] = (unsigned char)(v >> 16); m->b[at + 3] = (unsigned char)(v >> 24); }
static void mb_str(mb *m, const char *s)
{
    size_t L = strlen(s);
    mb_u32(m, (uint32_t)L);
    if (m->n + L + 1 > sizeof m->b) { m->bad = 1; return; }
    memcpy(m->b + m->n, s, L + 1); m->n += L + 1;
}
static void mb_sig(mb *m, const char *s)
{
    size_t L = strlen(s);
    mb_u8(m, (unsigned)L);
    if (m->n + L + 1 > sizeof m->b) { m->bad = 1; return; }
    memcpy(m->b + m->n, s, L + 1); m->n += L + 1;
}

/* ---- a parsed message */
typedef struct {
    int type, flags;
    uint32_t serial, reply_serial, unix_fds;
    const char *path, *iface, *member, *errname, *dest, *sender, *sig;
    const unsigned char *body; size_t blen;
    char store[8][256];
} msg;
static uint32_t g32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
/* the length of the whole message at p (n bytes there), 0 if not complete yet, -1 if unusable */
static long msg_len(const unsigned char *p, size_t n)
{
    uint32_t fl, bl; size_t h;
    if (n < 16) return 0;
    if (p[0] != 'l' || p[3] != 1) return -1;
    bl = g32(p + 4); fl = g32(p + 12);
    if (fl > (1u << 26) || bl > (1u << 27)) return -1;
    h = 16 + fl; h = (h + 7) & ~(size_t)7;
    return n >= h + bl ? (long)(h + bl) : 0;
}
static int msg_parse(const unsigned char *p, size_t n, msg *m)
{
    size_t off = 16, end, k = 0;
    uint32_t fl = g32(p + 12);
    memset(m, 0, sizeof *m);
    m->type = p[1]; m->flags = p[2]; m->serial = g32(p + 8);
    end = 16 + fl;
    while (off < end) {
        int code; char vs[8]; unsigned sl;
        off = (off + 7) & ~(size_t)7;
        if (off >= end) break;
        code = p[off++];
        sl = p[off++]; if (sl > 6 || off + sl + 1 > end) return 0;
        memcpy(vs, p + off, sl); vs[sl] = 0; off += sl + 1;
        if (vs[0] == 's' || vs[0] == 'o') {
            uint32_t L; off = (off + 3) & ~(size_t)3;
            if (off + 4 > end) return 0;
            L = g32(p + off); off += 4;
            if (off + L + 1 > end) return 0;
            if (k < 8) {
                size_t c = L < 255 ? L : 255;
                memcpy(m->store[k], p + off, c); m->store[k][c] = 0;
                switch (code) {
                case 1: m->path = m->store[k]; break; case 2: m->iface = m->store[k]; break; case 3: m->member = m->store[k]; break;
                case 4: m->errname = m->store[k]; break; case 6: m->dest = m->store[k]; break; case 7: m->sender = m->store[k]; break;
                }
                k++;
            }
            off += L + 1;
        } else if (vs[0] == 'g') {
            unsigned L = p[off++];
            if (off + L + 1 > end) return 0;
            if (code == 8 && k < 8) { memcpy(m->store[k], p + off, L); m->store[k][L] = 0; m->sig = m->store[k]; k++; }
            off += L + 1;
        } else if (vs[0] == 'u') {
            off = (off + 3) & ~(size_t)3;
            if (off + 4 > end) return 0;
            if (code == 5) m->reply_serial = g32(p + off);
            if (code == 9) m->unix_fds = g32(p + off);
            off += 4;
        } else return 0;
    }
    off = (end + 7) & ~(size_t)7;
    m->body = p + off; m->blen = n - off;
    return 1;
}
/* the first string argument of the body (or NULL) and the uint32 after it */
static const char *arg_str(const msg *m, char *buf, size_t max, size_t *after)
{
    uint32_t L;
    if (m->blen < 5) return NULL;
    L = g32(m->body);
    if (4 + (size_t)L + 1 > m->blen) return NULL;
    { size_t c = L < max - 1 ? L : max - 1; memcpy(buf, m->body + 4, c); buf[c] = 0; }
    if (after) *after = 4 + L + 1;
    return buf;
}

/* ---- messages out */
typedef struct {
    int type, flags;
    uint32_t serial, reply_serial;
    const char *path, *iface, *member, *errname, *dest, *sender, *sig;
} hdr;
static void put_field_s(mb *m, int code, const char *sig, const char *v)
{
    mb_pad(m, 8); mb_u8(m, (unsigned)code); mb_sig(m, sig);
    if (sig[0] == 'g') mb_sig(m, v); else mb_str(m, v);
}
/* a whole message from a header and a body that starts at offset 0 (aligned 8) */
static void send_msg(qdb *to, const hdr *h, const unsigned char *body, size_t blen)
{
    static mb m;
    size_t flen_at;
    m.n = 0; m.bad = 0;
    mb_u8(&m, 'l'); mb_u8(&m, (unsigned)h->type); mb_u8(&m, (unsigned)h->flags); mb_u8(&m, 1);
    mb_u32(&m, (uint32_t)blen); mb_u32(&m, h->serial);
    flen_at = m.n; mb_u32(&m, 0);
    if (h->path) put_field_s(&m, 1, "o", h->path);
    if (h->iface) put_field_s(&m, 2, "s", h->iface);
    if (h->member) put_field_s(&m, 3, "s", h->member);
    if (h->errname) put_field_s(&m, 4, "s", h->errname);
    if (h->reply_serial) { mb_pad(&m, 8); mb_u8(&m, 5); mb_sig(&m, "u"); mb_u32(&m, h->reply_serial); }
    if (h->dest) put_field_s(&m, 6, "s", h->dest);
    if (h->sender) put_field_s(&m, 7, "s", h->sender);
    if (h->sig && h->sig[0]) put_field_s(&m, 8, "g", h->sig);
    mb_put32(&m, flen_at, (uint32_t)(m.n - flen_at - 4));
    mb_pad(&m, 8);
    if (m.bad || !to) return;
    out_raw(to, m.b, m.n);
    if (blen) out_raw(to, body, blen);
}
static uint32_t g_bus_serial = 1;
static void bus_reply(qdb *c, const msg *rq, const char *sig, const unsigned char *body, size_t blen)
{
    hdr h;
    if (rq->flags & 1) return;                                          /* NO_REPLY_EXPECTED */
    memset(&h, 0, sizeof h);
    h.type = 2; h.flags = 1; h.serial = g_bus_serial++; h.reply_serial = rq->serial;
    h.dest = c->unique[0] ? c->unique : NULL; h.sender = "org.freedesktop.DBus"; h.sig = sig;
    send_msg(c, &h, body, blen);
}
static void bus_error(qdb *c, const msg *rq, const char *name, const char *text)
{
    static mb b; hdr h;
    if (rq->flags & 1) return;
    b.n = 0; b.bad = 0; mb_str(&b, text);
    memset(&h, 0, sizeof h);
    h.type = 3; h.flags = 1; h.serial = g_bus_serial++; h.reply_serial = rq->serial;
    h.errname = name; h.dest = c->unique[0] ? c->unique : NULL; h.sender = "org.freedesktop.DBus"; h.sig = "s";
    send_msg(c, &h, b.b, b.n);
}
static void bus_signal_name(qdb *c, const char *member, const char *name)
{
    static mb b; hdr h;
    b.n = 0; b.bad = 0; mb_str(&b, name);
    memset(&h, 0, sizeof h);
    h.type = 4; h.flags = 1; h.serial = g_bus_serial++;
    h.path = "/org/freedesktop/DBus"; h.iface = "org.freedesktop.DBus"; h.member = member;
    h.dest = c->unique; h.sender = "org.freedesktop.DBus"; h.sig = "s";
    send_msg(c, &h, b.b, b.n);
}
static qdb *owner_of(const char *name)
{
    int i;
    if (!name) return NULL;
    if (name[0] == ':') { for (i = 0; i < QDB_MAXCONN; i++) if (g_conn[i] && !strcmp(g_conn[i]->unique, name)) return g_conn[i]; return NULL; }
    for (i = 0; i < g_nnames; i++) if (g_names[i].owner && !strcmp(g_names[i].name, name)) return g_names[i].owner;
    return NULL;
}

/* ---- the bus itself */
static void bus_call(qdb *c, const msg *m)
{
    static mb b;
    char a[256];
    const char *mem = m->member ? m->member : "";
    b.n = 0; b.bad = 0;
    if (m->iface && !strcmp(m->iface, "org.freedesktop.DBus.Peer")) {
        if (!strcmp(mem, "Ping")) { bus_reply(c, m, NULL, NULL, 0); return; }
        if (!strcmp(mem, "GetMachineId")) { mb_str(&b, g_guid); bus_reply(c, m, "s", b.b, b.n); return; }
    }
    if (!strcmp(mem, "Hello")) {
        if (!c->unique[0]) snprintf(c->unique, sizeof c->unique, ":1.%d", c->id);
        mb_str(&b, c->unique); bus_reply(c, m, "s", b.b, b.n);
        bus_signal_name(c, "NameAcquired", c->unique);
        return;
    }
    if (!strcmp(mem, "RequestName")) {
        int i; qdb *o;
        if (!arg_str(m, a, sizeof a, NULL)) { bus_error(c, m, "org.freedesktop.DBus.Error.InvalidArgs", "RequestName needs a name"); return; }
        o = owner_of(a);
        if (o && o != c) { mb_u32(&b, 3); bus_reply(c, m, "u", b.b, b.n); return; }   /* EXISTS */
        if (!o && g_nnames < QDB_MAXNAMES) { snprintf(g_names[g_nnames].name, sizeof g_names[0].name, "%s", a); g_names[g_nnames].owner = c; g_nnames++; }
        mb_u32(&b, o == c ? 4 : 1); bus_reply(c, m, "u", b.b, b.n);   /* ALREADY_OWNER / PRIMARY_OWNER */
        if (o != c) bus_signal_name(c, "NameAcquired", a);
        for (i = 0; i < 0; i++) ;
        return;
    }
    if (!strcmp(mem, "ReleaseName")) {
        int i, r = 2;                                                    /* NON_EXISTENT */
        if (arg_str(m, a, sizeof a, NULL)) for (i = 0; i < g_nnames; i++) if (!strcmp(g_names[i].name, a)) { r = g_names[i].owner == c ? 1 : 3; if (r == 1) g_names[i] = g_names[--g_nnames]; break; }
        mb_u32(&b, (uint32_t)r); bus_reply(c, m, "u", b.b, b.n);
        return;
    }
    if (!strcmp(mem, "AddMatch") || !strcmp(mem, "RemoveMatch") || !strcmp(mem, "UpdateActivationEnvironment")) { bus_reply(c, m, NULL, NULL, 0); return; }
    if (!strcmp(mem, "GetNameOwner")) {
        qdb *o;
        if (arg_str(m, a, sizeof a, NULL) && !strcmp(a, "org.freedesktop.DBus")) { mb_str(&b, "org.freedesktop.DBus"); bus_reply(c, m, "s", b.b, b.n); return; }
        o = arg_str(m, a, sizeof a, NULL) ? owner_of(a) : NULL;
        if (!o) { bus_error(c, m, "org.freedesktop.DBus.Error.NameHasNoOwner", "Could not get owner of name: no such name"); return; }
        mb_str(&b, o->unique); bus_reply(c, m, "s", b.b, b.n);
        return;
    }
    if (!strcmp(mem, "NameHasOwner")) {
        int has = arg_str(m, a, sizeof a, NULL) && (owner_of(a) || !strcmp(a, "org.freedesktop.DBus"));
        mb_u32(&b, (uint32_t)has); bus_reply(c, m, "b", b.b, b.n);
        return;
    }
    if (!strcmp(mem, "ListNames") || !strcmp(mem, "ListActivatableNames") || !strcmp(mem, "ListQueuedOwners")) {
        size_t at; int i;
        mb_u32(&b, 0); at = b.n;
        mb_str(&b, "org.freedesktop.DBus");
        if (!strcmp(mem, "ListNames")) {
            for (i = 0; i < QDB_MAXCONN; i++) if (g_conn[i] && g_conn[i]->unique[0]) mb_str(&b, g_conn[i]->unique);
            for (i = 0; i < g_nnames; i++) mb_str(&b, g_names[i].name);
        }
        mb_put32(&b, at - 4, (uint32_t)(b.n - at));
        bus_reply(c, m, "as", b.b, b.n);
        return;
    }
    if (!strcmp(mem, "StartServiceByName")) {
        arg_str(m, a, sizeof a, NULL);
        {   char t[400]; snprintf(t, sizeof t, "The name %s was not provided by any .service files", a);
            bus_error(c, m, "org.freedesktop.DBus.Error.ServiceUnknown", t); }
        return;
    }
    if (!strcmp(mem, "GetId")) { mb_str(&b, g_guid); bus_reply(c, m, "s", b.b, b.n); return; }
    if (!strcmp(mem, "GetConnectionUnixProcessID")) { mb_u32(&b, (uint32_t)g_pid); bus_reply(c, m, "u", b.b, b.n); return; }
    if (!strcmp(mem, "GetConnectionUnixUser")) { mb_u32(&b, 0); bus_reply(c, m, "u", b.b, b.n); return; }
    if (!strcmp(mem, "GetConnectionCredentials")) { mb_u32(&b, 0); mb_pad(&b, 8); bus_reply(c, m, "a{sv}", b.b, b.n); return; }
    if (!strcmp(mem, "GetAdtAuditSessionData") || !strcmp(mem, "GetConnectionSELinuxSecurityContext")) {
        bus_error(c, m, "org.freedesktop.DBus.Error.NotSupported", "not supported here"); return; }
    {   char t[300]; snprintf(t, sizeof t, "Method \"%s\" doesn't exist on the bus", mem);
        bus_error(c, m, "org.freedesktop.DBus.Error.UnknownMethod", t); }
}
static void route(qdb *c, const unsigned char *raw, size_t n)
{
    msg m;
    qdb *to;
    if (!msg_parse(raw, n, &m)) return;
    if (m.dest && !strcmp(m.dest, "org.freedesktop.DBus")) { if (m.type == 1) bus_call(c, &m); return; }
    to = owner_of(m.dest);
    if (to) {                                                            /* to a connection: SENDER is set */
        hdr h;
        memset(&h, 0, sizeof h);
        h.type = m.type; h.flags = m.flags; h.serial = m.serial; h.reply_serial = m.reply_serial;
        h.path = m.path; h.iface = m.iface; h.member = m.member; h.errname = m.errname;
        h.dest = m.dest; h.sender = c->unique[0] ? c->unique : NULL; h.sig = m.sig;
        send_msg(to, &h, m.body, m.blen);
        return;
    }
    if (m.type == 1 && m.dest) {
        char t[400]; snprintf(t, sizeof t, "The name %s was not provided by any .service files", m.dest);
        bus_error(c, &m, "org.freedesktop.DBus.Error.ServiceUnknown", t);
    }
    /* signals without a destination and anything else: nobody listens */
}

/* ---- the SASL lines before BEGIN */
static void auth_line(qdb *c, const char *line)
{
    char r[96];
    if (!strncmp(line, "AUTH EXTERNAL ", 14) || !strcmp(line, "DATA") || !strncmp(line, "DATA ", 5)) {
        snprintf(r, sizeof r, "OK %s\r\n", g_guid); out_raw(c, r, strlen(r)); return; }
    if (!strcmp(line, "AUTH EXTERNAL")) { out_raw(c, "DATA\r\n", 6); return; }
    if (!strncmp(line, "AUTH", 4) || !strcmp(line, "CANCEL")) { out_raw(c, "REJECTED EXTERNAL\r\n", 19); return; }
    if (!strcmp(line, "NEGOTIATE_UNIX_FD")) { out_raw(c, "ERROR \"no descriptors through this bus\"\r\n", 41); return; }
    if (!strcmp(line, "BEGIN")) { c->auth_done = 1; return; }
    out_raw(c, "ERROR \"unknown command\"\r\n", 25);
}

/* ---- the connection API */
qdb *qdb_new(void)
{
    int i;
    qdb *c;
    for (i = 0; i < QDB_MAXCONN && g_conn[i]; i++) ;
    if (i == QDB_MAXCONN || !(c = (qdb *)calloc(1, sizeof *c))) return NULL;
    c->id = g_nextid++; c->refs = 1;
    g_conn[i] = c;
    return c;
}
void qdb_ref(qdb *c) { if (c) c->refs++; }
void qdb_free(qdb *c)
{
    int i;
    if (!c || --c->refs > 0) return;
    for (i = 0; i < QDB_MAXCONN; i++) if (g_conn[i] == c) g_conn[i] = NULL;
    for (i = 0; i < g_nnames; ) if (g_names[i].owner == c) g_names[i] = g_names[--g_nnames]; else i++;
    free(c->in); free(c->out); free(c);
}
int qdb_write(qdb *c, const void *data, size_t n)
{
    size_t k = 0;
    if (!grow(&c->in, &c->ci, c->ni + n)) return -1;
    memcpy(c->in + c->ni, data, n); c->ni += n;
    for (;;) {
        if (!c->auth_done) {                                            /* the NUL byte, then lines */
            size_t e;
            if (k < c->ni && c->in[k] == 0 && !c->used) { k++; c->used = 1; continue; }
            for (e = k; e + 1 < c->ni && !(c->in[e] == '\r' && c->in[e + 1] == '\n'); e++) ;
            if (e + 1 >= c->ni) break;
            {   char line[512]; size_t L = e - k < sizeof line - 1 ? e - k : sizeof line - 1;
                memcpy(line, c->in + k, L); line[L] = 0;
                auth_line(c, line); }
            k = e + 2;
            continue;
        }
        {   long L = msg_len(c->in + k, c->ni - k);
            if (L < 0) return -1;
            if (!L) break;
            route(c, c->in + k, (size_t)L);
            k += (size_t)L; }
    }
    memmove(c->in, c->in + k, c->ni - k); c->ni -= k;
    return (int)n;
}
int qdb_read(qdb *c, void *data, size_t n)
{
    if (!c->no) return 0;
    if (n > c->no) n = c->no;
    memcpy(data, c->out, n);
    memmove(c->out, c->out + n, c->no - n); c->no -= n;
    return (int)n;
}
int qdb_ready(qdb *c) { return (int)c->no; }
