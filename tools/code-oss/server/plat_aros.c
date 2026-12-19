/*
 * qrxcode-server on QRX OS One 64 (AROS 64, m68k64-unknown-aros).
 *
 * Paths: the workbench's URI paths name volumes and assigns as their first segment,
 * "/Work/src/main.c" is "Work:src/main.c", "/" lists the volumes and assigns. Names on AROS's
 * file systems are ISO-8859-1; URIs are UTF-8; both directions are converted here.
 *
 * Directories are read with Examine/ExNext (type, size and date in one packet per entry, no
 * Lock per entry as stat() would need). Sockets, pipes, processes and the core count come from
 * libqrxaroscompat (the board's host door for the network, pipes); shells are started the way
 * NewShell starts them (SystemTags with an empty command).
 */
#ifdef __AROS__
#include "qrxcode.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/dostags.h>

int qrx_host_random(void *buf, size_t n);                                   /* libqrxaroscompat */

void plat_init(void) {}

static int err_of(LONG e)
{
    switch (e) {
    case ERROR_OBJECT_NOT_FOUND: case ERROR_DIR_NOT_FOUND: case ERROR_DEVICE_NOT_MOUNTED:
    case ERROR_NO_DISK: case ERROR_NOT_A_DOS_DISK: return ENOENT;
    case ERROR_OBJECT_EXISTS: return EEXIST;
    case ERROR_DIRECTORY_NOT_EMPTY: return ENOTEMPTY;
    case ERROR_OBJECT_WRONG_TYPE: return ENOTDIR;
    case ERROR_DELETE_PROTECTED: case ERROR_WRITE_PROTECTED: case ERROR_DISK_WRITE_PROTECTED:
    case ERROR_READ_PROTECTED: return EACCES;
    case ERROR_OBJECT_IN_USE: return EBUSY;
    case ERROR_DISK_FULL: return ENOSPC;
    case ERROR_NO_FREE_STORE: return ENOMEM;
    case ERROR_NOT_IMPLEMENTED: case ERROR_ACTION_NOT_KNOWN: return ENOSYS;
    default: return EIO;
    }
}

/* UTF-8 → ISO-8859-1; characters beyond Latin-1 cannot be named on these file systems */
static int utf8_to_latin1(const char *s, char *out, size_t cap)
{
    size_t o = 0;
    const unsigned char *u = (const unsigned char *)s;
    while (*u) {
        unsigned c = *u++;
        if (c >= 0x80) {
            if ((c & 0xe0) == 0xc0 && (*u & 0xc0) == 0x80) { c = ((c & 0x1f) << 6) | (*u++ & 0x3f); }
            else return -1;
            if (c > 0xff) return -1;
        }
        if (o + 1 >= cap) return -1;
        out[o++] = (char)c;
    }
    out[o] = 0;
    return 0;
}

size_t name_to_utf8(const char *name, char *out, size_t cap)
{
    size_t o = 0;
    for (const unsigned char *u = (const unsigned char *)name; *u && o + 3 < cap; u++) {
        if (*u < 0x80) out[o++] = (char)*u;
        else { out[o++] = (char)(0xc0 | (*u >> 6)); out[o++] = (char)(0x80 | (*u & 0x3f)); }
    }
    out[o] = 0;
    return o;
}

int path_to_native(const char *uri_path, char *out, size_t cap)
{
    char l1[1024];
    if (utf8_to_latin1(uri_path, l1, sizeof l1)) return -1;
    const char *p = l1;
    while (*p == '/') p++;
    if (!*p) { out[0] = 0; return 0; }
    /* no "..", no ":" inside the path (it would name another volume), no "/" runs */
    for (const char *q = p; *q; q++) if (*q == ':') return -1;
    for (const char *q = p; (q = strstr(q, "..")); q += 2)
        if ((q == p || q[-1] == '/') && (q[2] == 0 || q[2] == '/')) return -1;
    const char *slash = strchr(p, '/');
    size_t vl = slash ? (size_t)(slash - p) : strlen(p);
    const char *rest = slash ? slash + 1 : "";
    size_t rl = strlen(rest);
    while (rl && rest[rl - 1] == '/') rl--;
    if (vl + 1 + rl + 1 > cap) return -1;
    memcpy(out, p, vl);
    out[vl] = ':';
    memcpy(out + vl + 1, rest, rl);
    out[vl + 1 + rl] = 0;
    return 0;
}

void path_join(char *out, size_t cap, const char *dir, const char *name)
{
    size_t l = strlen(dir);
    if (!l) snprintf(out, cap, "%s:", name);                       /* the root: a volume */
    else if (dir[l - 1] == ':' || dir[l - 1] == '/') snprintf(out, cap, "%s%s", dir, name);
    else snprintf(out, cap, "%s/%s", dir, name);
}

/* DateStamp (local time since 1978) to milliseconds since 1970 */
static int64_t ds_ms(const struct DateStamp *d)
{
    int64_t s = (int64_t)252460800 + (int64_t)d->ds_Days * 86400 + (int64_t)d->ds_Minute * 60 + d->ds_Tick / TICKS_PER_SECOND;
    return s * 1000 + (int64_t)(d->ds_Tick % TICKS_PER_SECOND) * (1000 / TICKS_PER_SECOND);
}

static void fib_fill(fstat_t *st, const struct FileInfoBlock *fib)
{
    LONG t = fib->fib_DirEntryType;
    st->type = t > 0 ? FT_DIR : FT_FILE;
    if (t == ST_SOFTLINK || t == ST_LINKDIR) st->type |= FT_SYMLINK;
    if (t == ST_LINKDIR) st->type = FT_DIR | FT_SYMLINK;
    st->size = st->type & FT_DIR ? 0 : (uint64_t)fib->fib_Size;
    st->mtime_ms = st->ctime_ms = ds_ms(&fib->fib_Date);
    st->readonly = (fib->fib_Protection & FIBF_WRITE) != 0;      /* the RWED bits are "denied" bits */
}

int plat_stat(const char *native, fstat_t *st)
{
    memset(st, 0, sizeof *st);
    if (!*native) { st->type = FT_DIR; return 0; }
    BPTR l = Lock((CONST_STRPTR)native, SHARED_LOCK);
    if (!l) return -err_of(IoErr());
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
    int r = 0;
    if (!fib) r = -ENOMEM;
    else if (!Examine(l, fib)) r = -err_of(IoErr());
    else fib_fill(st, fib);
    /* a volume's root reports the volume's date; that is right for "changed" checks */
    if (fib) FreeDosObject(DOS_FIB, fib);
    UnLock(l);
    return r;
}

static int list_root(dir_cb cb, void *ctx)
{
    /* names first, callbacks after: the DOS list stays locked only briefly */
    char *names = NULL;
    size_t n = 0, cap = 0;
    struct DosList *dl = LockDosList(LDF_VOLUMES | LDF_ASSIGNS | LDF_READ);
    while ((dl = NextDosEntry(dl, LDF_VOLUMES | LDF_ASSIGNS))) {
        const char *nm = (const char *)AROS_BSTR_ADDR(dl->dol_Name);
        size_t l = strlen(nm);
        if (!l) continue;
        if (n + l + 2 > cap) {
            size_t c = cap ? cap * 2 : 1024;
            while (c < n + l + 2) c *= 2;
            char *p = realloc(names, c);
            if (!p) break;
            names = p; cap = c;
        }
        memcpy(names + n, nm, l); names[n + l] = 0;
        n += l + 1;
    }
    UnLockDosList(LDF_VOLUMES | LDF_ASSIGNS | LDF_READ);
    fstat_t st = { FT_DIR, 0, 0, 0, 0 };
    for (size_t o = 0; o < n; ) {
        const char *nm = names + o;
        o += strlen(nm) + 1;
        int dup = 0;
        for (size_t k = 0; k < o - strlen(nm) - 1; ) {          /* a volume and an assign of one name */
            if (!strcasecmp(names + k, nm)) { dup = 1; break; }
            k += strlen(names + k) + 1;
        }
        if (!dup && cb(ctx, nm, &st)) break;
    }
    free(names);
    return 0;
}

/* Names already reported in one listing. The afs-handler of the AROS 64 build of the prebuilt
 * toolchains starts again at the directory's first entries after the last one (ExNext never
 * reports ERROR_NO_MORE_ENTRIES there, seen in the guest with tests/fs-test.c); a name that comes
 * a second time ends the listing. */
typedef struct { char **v; size_t n, cap; } seen_t;
static int seen_add(seen_t *s, const char *name)
{
    for (size_t i = 0; i < s->n; i++) if (!strcmp(s->v[i], name)) return 1;
    if (s->n == s->cap) {
        size_t c = s->cap ? s->cap * 2 : 64;
        char **v = realloc(s->v, sizeof *v * c);
        if (!v) return 1;
        s->v = v; s->cap = c;
    }
    s->v[s->n++] = strdup(name);
    return 0;
}
static void seen_free(seen_t *s) { for (size_t i = 0; i < s->n; i++) free(s->v[i]); free(s->v); }

static void ead_fill(fstat_t *st, const struct ExAllData *ed)
{
    LONG t = ed->ed_Type;
    st->type = t > 0 ? FT_DIR : FT_FILE;
    if (t == ST_SOFTLINK) st->type |= FT_SYMLINK;
    if (t == ST_LINKDIR) st->type = FT_DIR | FT_SYMLINK;
    st->size = st->type & FT_DIR ? 0 : (uint64_t)ed->ed_Size;
    struct DateStamp d = { ed->ed_Days, ed->ed_Mins, ed->ed_Ticks };
    st->mtime_ms = st->ctime_ms = ds_ms(&d);
    st->readonly = (ed->ed_Prot & FIBF_WRITE) != 0;
}

/* ExAll: many entries per packet, with type, size and date */
static int list_exall(BPTR l, dir_cb cb, void *ctx, seen_t *seen, int *unsupported)
{
    struct ExAllControl *eac = AllocDosObject(DOS_EXALLCONTROL, NULL);
    const LONG bufsize = 8192;
    char *buf = malloc(bufsize);
    int r = 0, stop = 0;
    *unsupported = 0;
    if (!eac || !buf) { if (eac) FreeDosObject(DOS_EXALLCONTROL, eac); free(buf); return -ENOMEM; }
    eac->eac_LastKey = 0;
    BOOL more;
    do {
        more = ExAll(l, (struct ExAllData *)buf, bufsize, ED_DATE, eac);
        LONG e = more ? 0 : IoErr();
        if (!more && e && e != ERROR_NO_MORE_ENTRIES) {
            if (e == ERROR_ACTION_NOT_KNOWN || e == ERROR_NOT_IMPLEMENTED || e == ERROR_BAD_NUMBER) *unsupported = 1;
            else r = -err_of(e);
            break;
        }
        if (!eac->eac_Entries) continue;
        for (struct ExAllData *ed = (struct ExAllData *)buf; ed && !stop; ed = ed->ed_Next) {
            if (seen_add(seen, (const char *)ed->ed_Name)) { stop = 1; break; }
            fstat_t st;
            ead_fill(&st, ed);
            if (cb(ctx, (const char *)ed->ed_Name, &st)) stop = 1;
        }
    } while (more && !stop);
    if (more) ExAllEnd(l, (struct ExAllData *)buf, bufsize, ED_DATE, eac);
    FreeDosObject(DOS_EXALLCONTROL, eac);
    free(buf);
    return r;
}

int plat_list(const char *native, dir_cb cb, void *ctx)
{
    if (!*native) return list_root(cb, ctx);
    BPTR l = Lock((CONST_STRPTR)native, SHARED_LOCK);
    if (!l) return -err_of(IoErr());
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
    seen_t seen = { 0 };
    int r = 0, unsupported = 1;
    if (!fib) r = -ENOMEM;
    else if (!Examine(l, fib)) r = -err_of(IoErr());
    else if (fib->fib_DirEntryType <= 0) r = -ENOTDIR;
    else if (getenv("QRXCODE_EXNEXT") == NULL && (r = list_exall(l, cb, ctx, &seen, &unsupported)) == 0 && !unsupported) {
        /* done with ExAll */
    } else if (!r) {
        /* ExNext, one entry per packet */
        while (ExNext(l, fib)) {
            if (seen_add(&seen, (const char *)fib->fib_FileName)) break;
            fstat_t st;
            fib_fill(&st, fib);
            if (cb(ctx, (const char *)fib->fib_FileName, &st)) break;
        }
        LONG e = IoErr();
        if (e && e != ERROR_NO_MORE_ENTRIES) r = -err_of(e);
    }
    seen_free(&seen);
    if (fib) FreeDosObject(DOS_FIB, fib);
    UnLock(l);
    return r;
}

int plat_read_file(const char *native, char **data, size_t *len, uint64_t max)
{
    if (!*native) return -EISDIR;
    BPTR fh = Open((CONST_STRPTR)native, MODE_OLDFILE);
    if (!fh) {
        LONG e = IoErr();
        return e == ERROR_OBJECT_WRONG_TYPE ? -EISDIR : -err_of(e);
    }
    size_t cap = 65536, n = 0;
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
    if (fib && ExamineFH(fh, fib)) {
        if (fib->fib_DirEntryType > 0) { FreeDosObject(DOS_FIB, fib); Close(fh); return -EISDIR; }
        if (fib->fib_Size > 0) cap = (size_t)fib->fib_Size + 1;
    }
    if (fib) FreeDosObject(DOS_FIB, fib);
    char *p = malloc(cap + 1);
    if (!p) { Close(fh); return -ENOMEM; }
    for (;;) {
        if (n == cap) { char *q = realloc(p, cap * 2 + 1); if (!q) { free(p); Close(fh); return -ENOMEM; } p = q; cap *= 2; }
        size_t want = cap - n;
        if (want > 0x7fffffff) want = 0x7fffffff;
        LONG r = Read(fh, p + n, (LONG)want);
        if (r < 0) { LONG e = IoErr(); free(p); Close(fh); return -err_of(e); }
        if (r == 0) break;
        n += (size_t)r;
        if (max && n > max) { free(p); Close(fh); return -EFBIG; }
    }
    Close(fh);
    p[n] = 0;
    *data = p; *len = n;
    return 0;
}

int plat_write_file(const char *native, const char *data, size_t n)
{
    if (!*native) return -EISDIR;
    BPTR fh = Open((CONST_STRPTR)native, MODE_NEWFILE);
    if (!fh) return -err_of(IoErr());
    size_t done = 0;
    while (done < n) {
        size_t chunk = n - done > 1048576 ? 1048576 : n - done;
        LONG w = Write(fh, (APTR)(data + done), (LONG)chunk);
        if (w <= 0) { LONG e = IoErr(); Close(fh); return -err_of(e ? e : ERROR_DISK_FULL); }
        done += (size_t)w;
    }
    if (!Close(fh)) return -err_of(IoErr());
    return 0;
}

int plat_mkdir(const char *native)
{
    if (!*native) return -EEXIST;
    BPTR l = CreateDir((CONST_STRPTR)native);
    if (!l) return -err_of(IoErr());
    UnLock(l);
    return 0;
}

typedef struct { char **v; size_t n, cap; } namelist;
static int name_cb(void *ctx, const char *name, const fstat_t *st)
{
    (void)st;
    namelist *nl = ctx;
    if (nl->n == nl->cap) {
        size_t c = nl->cap ? nl->cap * 2 : 32;
        char **v = realloc(nl->v, sizeof *v * c);
        if (!v) return 1;
        nl->v = v; nl->cap = c;
    }
    nl->v[nl->n++] = strdup(name);
    return 0;
}

int plat_remove(const char *native, int recursive)
{
    if (!*native) return -EACCES;
    if (recursive) {
        fstat_t st;
        int r = plat_stat(native, &st);
        if (r) return r;
        if ((st.type & FT_DIR) && !(st.type & FT_SYMLINK)) {
            namelist nl = { 0 };
            plat_list(native, name_cb, &nl);
            for (size_t i = 0; i < nl.n; i++) {
                char p[1024];
                path_join(p, sizeof p, native, nl.v[i]);
                if (!r) r = plat_remove(p, 1);
                free(nl.v[i]);
            }
            free(nl.v);
            if (r) return r;
        }
    }
    if (!DeleteFile((CONST_STRPTR)native)) {
        LONG e = IoErr();
        if (e == ERROR_DELETE_PROTECTED) {
            /* the editor's "delete" means it: clear the protection and try again */
            SetProtection((CONST_STRPTR)native, 0);
            if (DeleteFile((CONST_STRPTR)native)) return 0;
            e = IoErr();
        }
        return -err_of(e);
    }
    return 0;
}

int plat_rename(const char *from, const char *to, int overwrite)
{
    fstat_t st;
    if (plat_stat(to, &st) == 0) {
        if (!overwrite) {
            /* a rename that only changes case: the same object on AROS */
            if (strcasecmp(from, to)) return -EEXIST;
        } else if (strcasecmp(from, to)) {
            int r = plat_remove(to, 1);
            if (r) return r;
        }
    }
    if (!Rename((CONST_STRPTR)from, (CONST_STRPTR)to)) return -err_of(IoErr());
    return 0;
}

static int copy_file(const char *from, const char *to)
{
    BPTR in = Open((CONST_STRPTR)from, MODE_OLDFILE);
    if (!in) return -err_of(IoErr());
    BPTR out = Open((CONST_STRPTR)to, MODE_NEWFILE);
    if (!out) { LONG e = IoErr(); Close(in); return -err_of(e); }
    char *b = malloc(65536);
    int r = b ? 0 : -ENOMEM;
    LONG n;
    while (!r && (n = Read(in, b, 65536)) > 0) if (Write(out, b, n) != n) r = -err_of(IoErr());
    if (!r && n < 0) r = -err_of(IoErr());
    free(b);
    Close(in);
    Close(out);
    return r;
}

int plat_copy(const char *from, const char *to, int overwrite)
{
    fstat_t s, t;
    int r = plat_stat(from, &s);
    if (r) return r;
    if (plat_stat(to, &t) == 0) {
        if (!overwrite) return -EEXIST;
        if ((r = plat_remove(to, 1))) return r;
    }
    if (!(s.type & FT_DIR)) return copy_file(from, to);
    if ((r = plat_mkdir(to))) return r;
    namelist nl = { 0 };
    plat_list(from, name_cb, &nl);
    for (size_t i = 0; i < nl.n; i++) {
        char a[1024], b[1024];
        path_join(a, sizeof a, from, nl.v[i]);
        path_join(b, sizeof b, to, nl.v[i]);
        if (!r) r = plat_copy(a, b, 0);
        free(nl.v[i]);
    }
    free(nl.v);
    return r;
}

int plat_cpu_count(void)
{
    /* the EC64 cores AROS runs on: kernel.resource's KrnGetCPUCount (vector 40), as NSPR does */
    APTR KernelBase = OpenResource((CONST_STRPTR)"kernel.resource");
    unsigned int n = KernelBase ? AROS_LC0(unsigned int, KrnGetCPUCount, APTR, KernelBase, 40, Kernel) : 1;
    return n ? (int)n : 1;
}

int plat_random(void *buf, size_t n) { return qrx_host_random(buf, n); }

int64_t plat_now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

int plat_launch(const char *cmdline, const char *log)
{
    /* the browser: asynchronously, with its own streams (NIL:, or the log file) and a big stack
     * (Gecko wants 2 MB) */
    BPTR in = Open((CONST_STRPTR)"NIL:", MODE_OLDFILE);
    BPTR out = log ? Open((CONST_STRPTR)log, MODE_NEWFILE) : BNULL;
    if (!out) out = Open((CONST_STRPTR)"NIL:", MODE_NEWFILE);
    LONG r = SystemTags((CONST_STRPTR)cmdline, SYS_Input, (IPTR)in, SYS_Output, (IPTR)out, SYS_Asynch, TRUE,
                        NP_StackSize, 2000000, NP_Name, (IPTR)"QRXCode browser", TAG_DONE);
    if (r == -1) { Close(in); Close(out); return -EIO; }
    return 0;
}

/* ---- terminals: C:Shell on pipes ----------------------------------------------------------
 * AROS has no pseudo terminals. The shell reads its commands from a pipe and writes to another;
 * the extension edits the line locally ("line" mode) and sends whole lines. After each line the
 * server asks the shell for a prompt with the current directory (backticks: the shell's command
 * substitution). A reader thread moves the output into a buffer, so a long poll never blocks
 * inside a pipe read with the lock held. */
#define TBUF 65536
struct term {
    int in_w, out_r;
    pid_t pid;
    pthread_t reader;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    char buf[TBUF];
    size_t head, len;
    int eof, closing;
};

static void *term_reader(void *arg)
{
    term_t *t = arg;
    char b[4096];
    for (;;) {
        ssize_t n = read(t->out_r, b, sizeof b);
        pthread_mutex_lock(&t->mu);
        if (n <= 0) { t->eof = 1; pthread_cond_broadcast(&t->cv); pthread_mutex_unlock(&t->mu); break; }
        for (ssize_t i = 0; i < n; i++) {
            if (t->len == TBUF) { t->head = (t->head + 1) % TBUF; t->len--; }   /* drop the oldest */
            t->buf[(t->head + t->len) % TBUF] = b[i];
            t->len++;
        }
        pthread_cond_broadcast(&t->cv);
        pthread_mutex_unlock(&t->mu);
    }
    return NULL;
}

static const char PROMPT[] = "Echo \"*E[1;32m`CD`*E[0m> \" NOLINE\n";

int __get_default_file(int fd, long *fh);             /* AROS's C library */
int qrx_pipe_name(BPTR fh, char *buf, size_t n);       /* libqrxaroscompat (qrxnet.c) */

/* a DOS handle of our own for one end of a pipe() descriptor, opened again by its PIPE: name */
static BPTR pipe_end(int fd, LONG mode)
{
    long h = 0;
    char name[256];
    if (__get_default_file(fd, &h) || !h) return BNULL;
    memcpy(name, "PIPE:", 5);
    if (qrx_pipe_name((BPTR)h, name + 5, sizeof name - 5)) return BNULL;
    return Open((CONST_STRPTR)name, mode);
}

term_t *term_open(const char *cwd, int cols, int rows, const char **mode)
{
    (void)cols; (void)rows;
    int in[2], out[2];
    if (pipe(in)) return NULL;
    if (pipe(out)) { close(in[0]); close(in[1]); return NULL; }
    /* the user's shell as NewShell starts it (SystemTagList with an empty command), reading its
     * commands from one pipe and writing to the other; AROS 64 has no C:Shell program */
    BPTR cin = pipe_end(in[0], MODE_OLDFILE), cout = pipe_end(out[1], MODE_NEWFILE);
    close(in[0]); close(out[1]);
    LONG rc = -1;
    if (cin && cout)
        rc = SystemTags((CONST_STRPTR)"", SYS_Asynch, TRUE, SYS_Background, FALSE, SYS_Input, (IPTR)cin,
                        SYS_Output, (IPTR)cout, SYS_Error, (IPTR)NULL, SYS_UserShell, TRUE, NP_StackSize, 262144,
                        NP_Name, (IPTR)"QRXCode Shell", TAG_DONE);
    if (rc == -1) {
        if (cin) Close(cin);
        if (cout) Close(cout);
        close(in[1]); close(out[0]);
        errno = ENOENT;
        return NULL;
    }
    term_t *t = calloc(1, sizeof *t);
    if (!t) { close(in[1]); close(out[0]); return NULL; }
    t->in_w = in[1]; t->out_r = out[0]; t->pid = -1;
    pthread_mutex_init(&t->mu, NULL);
    pthread_cond_init(&t->cv, NULL);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 64 * 1024);
    pthread_create(&t->reader, &at, term_reader, t);
    pthread_attr_destroy(&at);
    if (cwd && *cwd) {
        char cd[1100];
        int l = snprintf(cd, sizeof cd, "CD \"%s\"\n", cwd);
        write(t->in_w, cd, (size_t)l);
    }
    write(t->in_w, PROMPT, sizeof PROMPT - 1);
    *mode = "line";
    return t;
}

ssize_t term_read(term_t *t, char *buf, size_t n, int timeout_ms)
{
    pthread_mutex_lock(&t->mu);
    if (!t->len && !t->eof && timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += timeout_ms / 1000;
        ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
        while (!t->len && !t->eof) if (pthread_cond_timedwait(&t->cv, &t->mu, &ts)) break;
    }
    ssize_t k;
    if (!t->len) k = t->eof ? -1 : 0;
    else {
        size_t m = t->len < n ? t->len : n;
        for (size_t i = 0; i < m; i++) buf[i] = t->buf[(t->head + i) % TBUF];
        t->head = (t->head + m) % TBUF; t->len -= m;
        k = (ssize_t)m;
    }
    pthread_mutex_unlock(&t->mu);
    return k;
}

int term_write(term_t *t, const char *buf, size_t n)
{
    /* each complete line is followed by the prompt command */
    while (n) {
        const char *nl = memchr(buf, '\n', n);
        size_t l = nl ? (size_t)(nl - buf) + 1 : n;
        if (write(t->in_w, buf, l) != (ssize_t)l) return -1;
        if (nl && write(t->in_w, PROMPT, sizeof PROMPT - 1) < 0) return -1;
        buf += l; n -= l;
    }
    return 0;
}

int term_resize(term_t *t, int cols, int rows) { (void)t; (void)cols; (void)rows; return 0; }

/* the shell was started by SystemTags: there is no process to send ^C to (yet) */
int term_interrupt(term_t *t) { (void)t; return -1; }

void term_close(term_t *t)
{
    static const char bye[] = "EndShell\n";
    write(t->in_w, bye, sizeof bye - 1);
    close(t->in_w);
    pthread_join(t->reader, NULL);                  /* the pipe ends when the shell has ended */
    close(t->out_r);
    pthread_mutex_destroy(&t->mu);
    pthread_cond_destroy(&t->cv);
    free(t);
}
#endif
