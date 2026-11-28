/* dlopen & co. for QRX OS One 64.
 *
 * AROS has no shared objects. Modules (babl extensions, GEGL operations, GIMP modules) are
 * linked into the program, which brings a table of their entry points, qrx_static_symbols
 * (generated at link time by tools/gimp/qrx/staticmod/mkstaticmod.py). An entry names the module as
 * "<directory>/<file name without .so>" (for /APPS/gimp/lib/babl-0.1/cairo.so: "babl-0.1/cairo"),
 * a symbol and its address; the module "" is the program itself (dlopen(NULL)). dlopen() of a
 * module the program does not contain fails. GLib's GModule uses the same table
 * (gmodule-aros.c). */
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

struct qrx_static_symbol { const char *module; const char *symbol; void *address; };
/* weak: without a table (no modules) it is 0 */
extern const struct qrx_static_symbol qrx_static_symbols[] __attribute__((weak));

static __thread const char *err;
static __thread char errbuf[300];
static const struct qrx_static_symbol self_marker = { "", 0, 0 };

static void key_of(const char *file, char *key, size_t n)
{
  const char *end = file + strlen(file), *base = strrchr(file, '/'), *dirb;
  size_t dl, bl;
  if (!base) { snprintf(key, n, "/%s", file); goto strip; }
  dirb = base;
  while (dirb > file && dirb[-1] != '/' && dirb[-1] != ':') dirb--;
  dl = (size_t)(base - dirb); bl = (size_t)(end - base - 1);
  snprintf(key, n, "%.*s/%.*s", (int)dl, dirb, (int)bl, base + 1);
strip:;
  char *dot = strrchr(key, '.');
  if (dot && (!strcmp(dot, ".so") || !strcmp(dot, ".la") || !strcmp(dot, ".dll"))) *dot = 0;
}

void *dlopen(const char *file, int mode)
{
  char key[512];
  (void)mode;
  if (!file) {
    if (&qrx_static_symbols[0] != 0)
      for (const struct qrx_static_symbol *s = qrx_static_symbols; s->module; s++)
        if (!s->module[0]) return (void *)s;
    return (void *)&self_marker;
  }
  key_of(file, key, sizeof key);
  if (&qrx_static_symbols[0] != 0)
    for (const struct qrx_static_symbol *s = qrx_static_symbols; s->module; s++)
      if (!strcmp(s->module, key)) return (void *)s;
  snprintf(errbuf, sizeof errbuf, "%s: not linked into this program (module %s)", file, key);
  err = errbuf;
  return 0;
}

void *dlsym(void *handle, const char *name)
{
  const struct qrx_static_symbol *h = handle;
  const char *mod = h ? h->module : "";
  if (&qrx_static_symbols[0] != 0)
    for (const struct qrx_static_symbol *s = qrx_static_symbols; s->module; s++)
      if (s->symbol && !strcmp(s->module, mod) && !strcmp(s->symbol, name)) return s->address;
  snprintf(errbuf, sizeof errbuf, "%s: symbol not found", name);
  err = errbuf;
  return 0;
}

int dlclose(void *handle) { (void)handle; return 0; }
char *dlerror(void) { const char *e = err; err = 0; return (char *)e; }
