/*
 * pawhub-server: the credential store. GitHub Desktop keeps tokens with keytar (the system's
 * keychain); QRX OS One has none, so the UI's keytar shim stores them here, in one file in the
 * user's home (SYS:Home/PawHub/credentials). git over https takes the token for the remote's
 * host from the same store (cred_for_host), the job of Desktop's askpass trampoline.
 *
 * File format: one line per entry, "service<TAB>account<TAB>secret", each field hex encoded, so
 * no character of a token or name can break a line. AROS is a single user system without file
 * permissions worth the name: whoever can read SYS:Home can read the tokens (as with a keychain
 * that is unlocked). The file is written to a temporary name and renamed, never half written.
 */
#include "pawhub.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct cent { char *service, *account, *secret; struct cent *next; } cent;
static cent *c_list;
static char c_file[1024];
static pthread_mutex_t c_mu = PTHREAD_MUTEX_INITIALIZER;

static char *hex_enc(const char *s)
{
    size_t n = strlen(s);
    char *o = malloc(2 * n + 1);
    if (!o) return NULL;
    for (size_t i = 0; i < n; i++) snprintf(o + 2 * i, 3, "%02x", (unsigned char)s[i]);
    o[2 * n] = 0;
    return o;
}

static char *hex_dec(const char *s, size_t n)
{
    char *o = malloc(n / 2 + 1);
    if (!o) return NULL;
    size_t k = 0;
    for (size_t i = 0; i + 1 < n; i += 2) {
        unsigned v;
        if (sscanf(s + i, "%2x", &v) != 1) break;
        o[k++] = (char)v;
    }
    o[k] = 0;
    return o;
}

static void load(void)
{
    char *d; size_t n;
    if (plat_read_file(c_file, &d, &n, 1 << 20)) return;
    for (char *l = d; l && *l; ) {
        char *e = strchr(l, '\n');
        size_t ll = e ? (size_t)(e - l) : strlen(l);
        char *t1 = memchr(l, '\t', ll), *t2 = t1 ? memchr(t1 + 1, '\t', ll - (size_t)(t1 + 1 - l)) : NULL;
        if (t1 && t2) {
            cent *c = calloc(1, sizeof *c);
            if (c) {
                c->service = hex_dec(l, (size_t)(t1 - l));
                c->account = hex_dec(t1 + 1, (size_t)(t2 - t1 - 1));
                c->secret = hex_dec(t2 + 1, ll - (size_t)(t2 + 1 - l));
                c->next = c_list; c_list = c;
            }
        }
        l = e ? e + 1 : NULL;
    }
    free(d);
}

static int save(void)
{
    buf_t b; buf_init(&b);
    for (cent *c = c_list; c; c = c->next) {
        char *s = hex_enc(c->service), *a = hex_enc(c->account), *p = hex_enc(c->secret);
        if (s && a && p) buf_printf(&b, "%s\t%s\t%s\n", s, a, p);
        free(s); free(a); free(p);
    }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.new", c_file);
    int r = plat_write_file(tmp, b.p ? b.p : "", b.n);
    if (!r) r = plat_rename(tmp, c_file, 1);
    buf_free(&b);
    return r;
}

void cred_init(const char *file)
{
    snprintf(c_file, sizeof c_file, "%s", file);
    pthread_mutex_lock(&c_mu);
    load();
    pthread_mutex_unlock(&c_mu);
}

static cent *find(const char *service, const char *account)
{
    for (cent *c = c_list; c; c = c->next)
        if (!strcmp(c->service, service) && !strcmp(c->account, account)) return c;
    return NULL;
}

int cred_get(const char *service, const char *account, buf_t *out)
{
    pthread_mutex_lock(&c_mu);
    cent *c = find(service, account);
    if (c) buf_adds(out, c->secret);
    pthread_mutex_unlock(&c_mu);
    return c != NULL;
}

int cred_set(const char *service, const char *account, const char *password)
{
    pthread_mutex_lock(&c_mu);
    cent *c = find(service, account);
    if (!c) {
        c = calloc(1, sizeof *c);
        if (!c) { pthread_mutex_unlock(&c_mu); return -ENOMEM; }
        c->service = strdup(service); c->account = strdup(account);
        c->next = c_list; c_list = c;
    } else free(c->secret);
    c->secret = strdup(password);
    int r = save();
    pthread_mutex_unlock(&c_mu);
    return r;
}

int cred_delete(const char *service, const char *account)
{
    pthread_mutex_lock(&c_mu);
    int found = 0;
    for (cent **pp = &c_list; *pp; pp = &(*pp)->next) {
        cent *c = *pp;
        if (!strcmp(c->service, service) && !strcmp(c->account, account)) {
            *pp = c->next;
            free(c->service); free(c->account); free(c->secret); free(c);
            found = 1;
            break;
        }
    }
    if (found) save();
    pthread_mutex_unlock(&c_mu);
    return found;
}

/* GitHub Desktop stores account tokens under "GitHub - <API endpoint>" (lib/auth.ts,
 * getKeyForEndpoint) and tokens for other git hosts under "GitHub Desktop Git - <host>"
 * (lib/generic-git-auth.ts). github.com's API endpoint is https://api.github.com; a GitHub
 * Enterprise host's is https://<host>/api/v3. */
int cred_for_host(const char *host, buf_t *user, buf_t *pass)
{
    char k1[512], k2[512], k3[512];
    if (!strcmp(host, "github.com")) snprintf(k1, sizeof k1, "GitHub - https://api.github.com");
    else snprintf(k1, sizeof k1, "GitHub - https://%s/api/v3", host);
    snprintf(k2, sizeof k2, "GitHub Desktop Git - %s", host);
    snprintf(k3, sizeof k3, "GitHub Desktop Git - https://%s", host);
    pthread_mutex_lock(&c_mu);
    cent *hit = NULL;
    for (cent *c = c_list; c && !hit; c = c->next) if (!strcmp(c->service, k1)) hit = c;
    for (cent *c = c_list; c && !hit; c = c->next) if (!strcmp(c->service, k2) || !strcmp(c->service, k3)) hit = c;
    if (hit) { buf_adds(user, hit->account); buf_adds(pass, hit->secret); }
    pthread_mutex_unlock(&c_mu);
    return hit != NULL;
}
