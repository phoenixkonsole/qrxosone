/* libintl for QRX OS One 64.
 *
 * Looks up messages in GNU .mo catalogs: <dir>/<lang>/LC_MESSAGES/<domain>.mo, where <dir> is
 * set with bindtextdomain and <lang> comes from LANGUAGE (a ':' list), LC_ALL, LC_MESSAGES or
 * LANG, tried as "de_DE.UTF-8", "de_DE", "de". Catalogs are read whole into memory once and
 * searched with binary search over the sorted original strings. Plural forms are taken from
 * the catalog's "Plural-Forms:" header and evaluated (C expression with n, ?:, || && == != <
 * > <= >= + - * / % !). Translations are returned as stored (GIMP's catalogs are UTF-8);
 * bind_textdomain_codeset is accepted and ignored.
 * Thread safety: one lock around the domain table; catalogs are never freed. */
#include <libintl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <locale.h>

struct catalog {
  char *data; size_t size; uint32_t n, orig, trans; int swap;
  const char *plural;   /* the plural expression, or NULL: n != 1 */
  unsigned long nplurals;
};
struct domain {
  struct domain *next; char *name; char *dir;
  char *lang;           /* the language the catalog was loaded for */
  struct catalog *cat;  /* NULL: none found */
  int loaded;
};
static struct domain *domains;
static char *current = NULL;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
#ifndef QRX_INTL_DEFAULT_DIR
#define QRX_INTL_DEFAULT_DIR "/APPS/gimp/share/locale"
#endif

static uint32_t rd(const struct catalog *c, uint32_t off)
{
  const unsigned char *p = (const unsigned char *)c->data + off;
  uint32_t v = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
  return c->swap ? __builtin_bswap32(v) : v;
}

static struct catalog *load(const char *path)
{
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  struct catalog *c = calloc(1, sizeof *c);
  fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
  if (len < 28 || !(c->data = malloc((size_t)len + 1)) || fread(c->data, 1, (size_t)len, f) != (size_t)len) {
    fclose(f); free(c->data); free(c); return NULL;
  }
  fclose(f);
  c->size = (size_t)len; c->data[len] = 0;
  uint32_t magic = rd(c, 0);
  if (magic == 0xde120495) c->swap = 1; else if (magic != 0x950412de) { free(c->data); free(c); return NULL; }
  c->n = rd(c, 8); c->orig = rd(c, 12); c->trans = rd(c, 16);
  if ((uint64_t)c->orig + 8ull * c->n > c->size || (uint64_t)c->trans + 8ull * c->n > c->size) { free(c->data); free(c); return NULL; }
  c->nplurals = 2;
  /* the header is the translation of "" */
  if (c->n && rd(c, c->orig) == 0) {
    const char *h = c->data + rd(c, c->trans + 4);
    const char *pf = strstr(h, "Plural-Forms:");
    if (pf) {
      const char *np = strstr(pf, "nplurals="), *pl = strstr(pf, "plural=");
      if (np) c->nplurals = strtoul(np + 9, NULL, 10);
      if (pl) {
        if (pl == np + 1) pl = strstr(pl + 1, "plural=");   /* "nplurals=" contains "plural=" */
        if (pl) c->plural = pl + 7;
      }
    }
  }
  return c;
}

/* a small evaluator for Plural-Forms expressions */
struct ev { const char *p; unsigned long n; };
static void ws(struct ev *e) { while (*e->p == ' ' || *e->p == '\t' || *e->p == '\n') e->p++; }
static unsigned long cond(struct ev *e);
static unsigned long prim(struct ev *e)
{
  ws(e);
  if (*e->p == '(') { e->p++; unsigned long v = cond(e); ws(e); if (*e->p == ')') e->p++; return v; }
  if (*e->p == '!') { e->p++; return !prim(e); }
  if (*e->p == 'n') { e->p++; return e->n; }
  if (*e->p >= '0' && *e->p <= '9') { char *end; unsigned long v = strtoul(e->p, &end, 10); e->p = end; return v; }
  return 0;
}
static unsigned long mul(struct ev *e)
{
  unsigned long v = prim(e);
  for (;;) {
    ws(e); char o = *e->p;
    if (o != '*' && o != '/' && o != '%') return v;
    e->p++; unsigned long r = prim(e);
    v = o == '*' ? v * r : r ? (o == '/' ? v / r : v % r) : 0;
  }
}
static unsigned long add(struct ev *e)
{
  unsigned long v = mul(e);
  for (;;) { ws(e); char o = *e->p; if (o != '+' && o != '-') return v; e->p++; unsigned long r = mul(e); v = o == '+' ? v + r : v - r; }
}
static unsigned long rel(struct ev *e)
{
  unsigned long v = add(e);
  for (;;) {
    ws(e);
    if (e->p[0] == '<' && e->p[1] == '=') { e->p += 2; v = v <= add(e); }
    else if (e->p[0] == '>' && e->p[1] == '=') { e->p += 2; v = v >= add(e); }
    else if (e->p[0] == '<') { e->p++; v = v < add(e); }
    else if (e->p[0] == '>') { e->p++; v = v > add(e); }
    else return v;
  }
}
static unsigned long eq(struct ev *e)
{
  unsigned long v = rel(e);
  for (;;) {
    ws(e);
    if (e->p[0] == '=' && e->p[1] == '=') { e->p += 2; v = v == rel(e); }
    else if (e->p[0] == '!' && e->p[1] == '=') { e->p += 2; v = v != rel(e); }
    else return v;
  }
}
static unsigned long and_(struct ev *e)
{
  unsigned long v = eq(e);
  for (;;) { ws(e); if (e->p[0] != '&' || e->p[1] != '&') return v; e->p += 2; unsigned long r = eq(e); v = v && r; }
}
static unsigned long or_(struct ev *e)
{
  unsigned long v = and_(e);
  for (;;) { ws(e); if (e->p[0] != '|' || e->p[1] != '|') return v; e->p += 2; unsigned long r = and_(e); v = v || r; }
}
static unsigned long cond(struct ev *e)
{
  unsigned long c = or_(e);
  ws(e);
  if (*e->p != '?') return c;
  e->p++;
  unsigned long a = cond(e);
  ws(e); if (*e->p == ':') e->p++;
  unsigned long b = cond(e);
  return c ? a : b;
}
static unsigned long plural_index(const struct catalog *c, unsigned long n)
{
  if (!c->plural) return n != 1;
  struct ev e = { c->plural, n };
  unsigned long i = cond(&e);
  return i < c->nplurals ? i : 0;
}

static const char *env_lang(void)
{
  const char *v;
  if ((v = getenv("LANGUAGE")) && *v) return v;
  if ((v = getenv("LC_ALL")) && *v) return v;
  if ((v = getenv("LC_MESSAGES")) && *v) return v;
  if ((v = getenv("LANG")) && *v) return v;
  return "C";
}

static struct catalog *try_lang(const char *dir, const char *lang, size_t len, const char *dom)
{
  char l[64], path[1024];
  if (!len || len >= sizeof l) return NULL;
  memcpy(l, lang, len); l[len] = 0;
  if (!strcmp(l, "C") || !strcmp(l, "POSIX")) return NULL;
  for (int step = 0; step < 3; step++) {
    if (step == 1) { char *dot = strchr(l, '.'); if (!dot) continue; *dot = 0; }
    if (step == 2) { char *us = strchr(l, '_'); if (!us) continue; *us = 0; }
    snprintf(path, sizeof path, "%s/%s/LC_MESSAGES/%s.mo", dir, l, dom);
    struct catalog *c = load(path);
    if (c) return c;
  }
  return NULL;
}

static struct domain *get_domain(const char *name, int create)
{
  for (struct domain *d = domains; d; d = d->next) if (!strcmp(d->name, name)) return d;
  if (!create) return NULL;
  struct domain *d = calloc(1, sizeof *d);
  d->name = strdup(name); d->dir = strdup(QRX_INTL_DEFAULT_DIR);
  d->next = domains; domains = d;
  return d;
}

static struct catalog *catalog_of(const char *name)
{
  const char *lang = env_lang();
  struct domain *d = get_domain(name, 1);
  if (d->loaded && d->lang && !strcmp(d->lang, lang)) return d->cat;
  d->loaded = 1; free(d->lang); d->lang = strdup(lang); d->cat = NULL;
  for (const char *p = lang; *p; ) {
    const char *e = strchr(p, ':'); size_t len = e ? (size_t)(e - p) : strlen(p);
    if ((d->cat = try_lang(d->dir, p, len, name))) break;
    if (!e) break;
    p = e + 1;
  }
  return d->cat;
}

static const char *find(struct catalog *c, const char *id, uint32_t *tlen)
{
  uint32_t lo = 0, hi = c->n;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    uint32_t off = rd(c, c->orig + 8 * mid + 4);
    if (off >= c->size) return NULL;
    int r = strcmp(id, c->data + off);
    if (!r) {
      uint32_t toff = rd(c, c->trans + 8 * mid + 4);
      *tlen = rd(c, c->trans + 8 * mid);
      return toff < c->size ? c->data + toff : NULL;
    }
    if (r < 0) hi = mid; else lo = mid + 1;
  }
  return NULL;
}

char *dcngettext(const char *dom, const char *id1, const char *id2, unsigned long n, int category)
{
  (void)category;
  if (!id1) return NULL;
  const char *r = NULL;
  pthread_mutex_lock(&lock);
  if (!dom) dom = current ? current : "messages";
  struct catalog *c = catalog_of(dom);
  if (c) {
    uint32_t tlen;
    const char *t = find(c, id1, &tlen);
    if (t) {
      if (id2) {   /* the plural forms follow each other, separated by NUL */
        unsigned long i = plural_index(c, n);
        const char *end = t + tlen;
        while (i-- && t < end) t += strlen(t) + 1;
        if (t < end && *t) r = t;
      } else if (*t) r = t;
    }
  }
  pthread_mutex_unlock(&lock);
  if (r) return (char *)r;
  return (char *)(id2 && n != 1 ? id2 : id1);
}
char *dcgettext(const char *d, const char *id, int cat) { return dcngettext(d, id, NULL, 1, cat); }
char *dgettext(const char *d, const char *id) { return dcngettext(d, id, NULL, 1, LC_MESSAGES); }
char *gettext(const char *id) { return dcngettext(NULL, id, NULL, 1, LC_MESSAGES); }
char *ngettext(const char *a, const char *b, unsigned long n) { return dcngettext(NULL, a, b, n, LC_MESSAGES); }
char *dngettext(const char *d, const char *a, const char *b, unsigned long n) { return dcngettext(d, a, b, n, LC_MESSAGES); }

char *textdomain(const char *d)
{
  pthread_mutex_lock(&lock);
  if (d) { free(current); current = *d ? strdup(d) : strdup("messages"); }
  char *r = current ? current : (char *)"messages";
  pthread_mutex_unlock(&lock);
  return r;
}

char *bindtextdomain(const char *name, const char *dir)
{
  if (!name || !*name) return NULL;
  pthread_mutex_lock(&lock);
  struct domain *d = get_domain(name, 1);
  if (dir) { free(d->dir); d->dir = strdup(dir); d->loaded = 0; }
  char *r = d->dir;
  pthread_mutex_unlock(&lock);
  return r;
}

char *bind_textdomain_codeset(const char *name, const char *codeset)
{
  (void)name;
  return (char *)(codeset ? codeset : "UTF-8");
}
