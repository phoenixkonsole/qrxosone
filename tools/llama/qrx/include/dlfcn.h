/* dlopen and friends: libqrxaroscompat has them (programs are static on AROS, dlopen of a file fails).
 * ggml only needs the declarations (ggml-backend-dl.h). */
#ifndef QRX_LLAMA_DLFCN_H
#define QRX_LLAMA_DLFCN_H
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0x100
#ifdef __cplusplus
extern "C" {
#endif
void *dlopen(const char *file, int mode);
void *dlsym(void *handle, const char *name);
int dlclose(void *handle);
char *dlerror(void);
#ifdef __cplusplus
}
#endif
#endif
