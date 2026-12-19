/* QRXDarwin: Mac OS X PowerPC programs on the host (Linux x86-64 for development, AArch64 on the
 * Raspberry Pi 4), as user-mode emulation without Apple's system files.
 *
 * One host process per Mac OS X process. Its 32-bit PowerPC address space is a 4 GB host reservation
 * (pages appear when touched); the program and its own PowerPC dylibs are mapped and bound like dyld
 * does, and its code runs on QRXPPC (the AArch64 or x86-64 JIT, interpreter as fallback). The system
 * libraries (libSystem, CoreFoundation, Carbon, OpenGL, ...) are not PowerPC code: every imported
 * system symbol is bound to a native implementation here (a 12-byte stub li r0,N / sc / blr calls it)
 * or, for data, to a word in the space of the HLE. See docs/QRXDARWIN.md. */
#ifndef QD_H
#define QD_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "qrx_ppc.h"

/* address space layout (PowerPC addresses) */
#define QD_SPACE        0xFFFFF000u         /* usable size of the reservation */
#define QD_STUBS        0x8F000000u         /* HLE stubs (12 bytes each) */
#define QD_STUBS_END    0x8F400000u
#define QD_DATA         0x8F400000u         /* HLE data symbols, FILE structs, strings */
#define QD_DATA_END     0x8FE00000u
#define QD_MMAP_LO      0x20000000u         /* vm_allocate / mmap / large malloc */
#define QD_MMAP_HI      0x8F000000u
#define QD_STACK_TOP    0xC0000000u         /* main thread stack grows down from here */
#define QD_STACK_SIZE   (8u << 20)
#define QD_RETURN_MAGIC 0x8F3FFFF0u         /* LR for calls from native code into PowerPC */

typedef struct qd qd_t;
typedef void (*qd_fn)(qd_t *q);

/* a native implementation of an imported symbol */
typedef struct {
    const char *name;       /* as in the symbol table, with the leading underscore */
    qd_fn fn;               /* function, or NULL for data */
    uint32_t data_size;     /* data: bytes to reserve (zeroed), filled by init */
    void (*init)(qd_t *q, uint32_t addr);   /* data: optional */
} qd_export_t;

struct qd {
    uint8_t *mem;           /* host address of PowerPC address 0 */
    qrx_ppc_t p;
    void *jit;              /* qrx_a64_t */
    int trace;              /* -t: imports as they are called */
    int depth;              /* nested calls from native into PowerPC */
    uint32_t stub_next, data_next;
    /* CFM programs: function pointers there are transition vectors {code, TOC} in these ranges */
    uint32_t tv_lo[2], tv_hi[2];
    uint32_t errno_addr;    /* the program's errno word */
    int exited, exit_code;
    const char *exe_path;
    unsigned long long calls, runs;
    uint64_t call_f1;       /* qd_call: the callee's f1 (a floating-point result; the caller's registers are restored) */
    uint32_t call_r4;       /* and r4 (the low word of a long long result) */
};

/* memory: PowerPC is big-endian */
static inline uint8_t *qd_ptr(qd_t *q, uint32_t a) { return q->mem + a; }
static inline uint32_t qd_r32(qd_t *q, uint32_t a) { uint32_t v; __builtin_memcpy(&v, q->mem + a, 4); return __builtin_bswap32(v); }
static inline uint16_t qd_r16(qd_t *q, uint32_t a) { uint16_t v; __builtin_memcpy(&v, q->mem + a, 2); return __builtin_bswap16(v); }
static inline void qd_w32(qd_t *q, uint32_t a, uint32_t x) { x = __builtin_bswap32(x); __builtin_memcpy(q->mem + a, &x, 4); }
static inline void qd_w16(qd_t *q, uint32_t a, uint16_t x) { x = __builtin_bswap16(x); __builtin_memcpy(q->mem + a, &x, 2); }
static inline const char *qd_str(qd_t *q, uint32_t a) { return a ? (const char *)(q->mem + a) : NULL; }

/* arguments by word (Darwin PowerPC ABI: words 0-7 in r3-r10, the rest in the caller's parameter
 * area at r1+24+4*i); results in r3 (r4 low word of 64-bit) and f1 */
static inline uint32_t qd_arg(qd_t *q, int i)
{
    return i < 8 ? q->p.cpu.gpr[3 + i] : qd_r32(q, q->p.cpu.gpr[1] + 24 + 4 * i);
}
static inline void qd_ret(qd_t *q, uint32_t v) { q->p.cpu.gpr[3] = v; }
double qd_farg(qd_t *q, int i);             /* i-th floating-point argument (f1..f13) */
static inline double qd_call_fret(qd_t *q) { double d; __builtin_memcpy(&d, &q->call_f1, 8); return d; }   /* f1 of the last qd_call */
void qd_fret(qd_t *q, double d);

/* allocation in the PowerPC space */
uint32_t qd_data_alloc(qd_t *q, uint32_t size, uint32_t align);   /* permanent, for the HLE */
uint32_t qd_malloc(qd_t *q, uint32_t size);
void qd_free(qd_t *q, uint32_t addr);
uint32_t qd_malloc_size(qd_t *q, uint32_t addr);
uint32_t qd_realloc(qd_t *q, uint32_t addr, uint32_t size);
uint32_t qd_vm_alloc(qd_t *q, uint32_t size);                      /* page-aligned, zeroed */
uint32_t qd_vm_alloc_at(qd_t *q, uint32_t addr, uint32_t size, int fixed);
void qd_vm_free(qd_t *q, uint32_t addr, uint32_t size);
uint32_t qd_strdup(qd_t *q, const char *s);

/* call PowerPC code from native code (callbacks): up to 8 word arguments */
uint32_t qd_call(qd_t *q, uint32_t fn, int n, const uint32_t *args);
int qd_eh_frame_for(qd_t *q, uint32_t pc, uint32_t *start, uint32_t *size);
uint8_t *qd_decode_image(const uint8_t *data, size_t len, int *w, int *h);   /* straight RGBA, malloc'ed (qd_toolbox.c) */
uint32_t qd_cg_image_rgba(qd_t *q, const uint8_t *rgba, int w, int h);      /* a CGImage from straight RGBA (qd_cg.c) */
int qd_cg_image_dims(qd_t *q, uint32_t cg, int *w, int *h);                /* pixel size of a CGImage (qd_cg.c) */
/* a function pointer as code address and TOC (r2): CFM transition vectors are followed */
uint32_t qd_code_ptr(qd_t *q, uint32_t fn, uint32_t *toc);
uint32_t qd_system_symbol(qd_t *q, const char *name);
int qd_pef_is_pef(const char *path);
uint32_t qd_pef_load(qd_t *q, const char *path);   /* returns the main transition vector */
void qd_pef_init(qd_t *q);
int qd_open_app_resources(const char *path);
void qd_set_default_dir(const char *exe);         /* the File Manager default directory: the app folder */
int qd_load_bundle(qd_t *q, const char *path);    /* a Mach-O bundle at run time: image index or -1 */
uint32_t qd_bundle_symbol(qd_t *q, int image, const char *mach_o_name);       /* opens and selects a file's resource fork */
const qd_export_t *qd_lookup_gl(const char *mach_o_name, char *found, size_t size);   /* also glFooARB -> glFoo */
uint32_t qd_pef_symbol(qd_t *q, const char *mach_o_name);   /* a transition vector, 0 if unknown */                          /* runs the fragment's init routine */
/* a native function as a PowerPC function pointer (for dyld_func_lookup, callbacks into the HLE) */
uint32_t qd_stub_for(qd_t *q, const char *name, qd_fn fn);
void qd_set_errno(qd_t *q, int host_errno);

/* cooperative threads (qd_main.c): yield at blocking calls; sleep_s > 0 also waits */
void qd_yield(qd_t *q, double sleep_s);
uint32_t qd_thread_create(qd_t *q, uint32_t fn, uint32_t arg);
void qd_thread_set_coop(uint32_t id);
uint32_t qd_thread_self(qd_t *q);
void qd_thread_stack(uint32_t id, uint32_t *top, uint32_t *size);
void qd_tsd_reset(uint32_t id);
int qd_thread_regs(qd_t *q, uint32_t id, qrx_ppc_state_t *out);
int qd_thread_suspend(uint32_t id, int on);
int qd_thread_join(qd_t *q, uint32_t id, uint32_t *result);
void qd_thread_exit(qd_t *q, uint32_t value);
void qd_exit(qd_t *q, int code);

/* the tables of the native libraries (qd_libsystem.c, ...) */
extern const qd_export_t qd_libsystem[];
extern const qd_export_t qd_cxx[];          /* C++ runtime and malloc zones (qd_cxx.c) */
extern const qd_export_t qd_icu[];          /* ICU for WebKit, bridged to the host (qd_icu.c) */
extern const qd_export_t qd_imageio[];      /* ImageIO image sources (qd_imageio.c) */
extern const qd_export_t qd_dyld[];       /* dyld's image and NSSymbol API (qd_main.c) */
extern const qd_export_t qd_carbon_files[];
extern qd_export_t qd_opengl[];
extern const qd_export_t qd_corefoundation[];
extern const qd_export_t qd_toolbox[];
extern const qd_export_t qd_menu[];        /* Menu Manager (qd_menu.c) */
void qd_send_menu_command(qd_t *q, uint32_t cmd, uint32_t menu, int index, uint32_t target);
void qd_menu_event(qd_t *q, uint32_t kind, uint32_t menu, uint32_t context);
void qd_menu_update_status(qd_t *q, uint32_t cmd, uint32_t menu, int index);
int qd_menu_item_enabled(qd_t *q, uint32_t menu, int index);
int qd_menu_match_key(qd_t *q, int ch, uint32_t mods, uint32_t *menu, int *index, uint32_t *cmd);
int qd_text_host_draw(uint32_t *buf, int W, int H, int x, int base, const char *s, double px, uint32_t abgr, int bold);
int qd_host_menu_mouse(qd_t *q, int x, int y, int down, int changed, uint32_t *cmd, uint32_t *menu, int *index);
int qd_menu_bar(qd_t *q, uint32_t *refs, const char **titles, int max);
int qd_menu_item(qd_t *q, uint32_t menu, int index, const char **text, int *enabled, int *key, int *mods, uint32_t *submenu, uint32_t *cmd);
void qd_ae_queue_url(const char *url);   /* delivered as a 'GURL' Apple event once the program installs its handler */
extern const qd_export_t qd_iokit[];
extern const qd_export_t qd_sound[];
void qd_sound_pump(qd_t *q);
int qd_sound_ring_room(void);                 /* CoreAudio output into the mixer (qd_sound.c) */
void qd_sound_ring_write(const int16_t *stereo, int frames);
extern const qd_export_t qd_coreaudio[];
extern const qd_export_t qd_coretext[];    /* CTFont, CTLine, CTFrame (qd_coretext.c) */   /* CoreAudio output units and the HAL (qd_coreaudio.c) */
void qd_classic_pump(qd_t *q);
void qd_thread_set_stopped(qd_t *q, uint32_t id, int stopped);
void qd_thread_set_switcher(uint32_t id, uint32_t proc, uint32_t param, int in);
int qd_thread_is_stopped(uint32_t id);
void qd_thread_kill(qd_t *q, uint32_t id);
extern const qd_export_t qd_classic[];
extern const qd_export_t qd_cg[];          /* Quartz 2D (qd_cg.c) */
extern const qd_export_t qd_text[];
extern const qd_export_t qd_net[];         /* sockets, name lookups, CFSocket (qd_net.c) */
uint32_t qd_cf_current_runloop(qd_t *q);  /* this thread's CFRunLoop */
void qd_net_pump(qd_t *q);                 /* CFSocket and run loop source callbacks */
int qd_net_is_socket(int fd);
int qd_net_nonblock(int fd);
void qd_net_set_nonblock(int fd, int nb);
void qd_net_closed(int fd);
void qd_net_read(qd_t *q);
void qd_net_write(qd_t *q);        /* fonts, ATSUI (qd_text.c) */
uint32_t qd_cg_context_for_port(qd_t *q, uint32_t port);
void qd_host_mark_2d(void);           /* window contents changed: compose the screen again */
int qd_cg_text_state(qd_t *q, uint32_t ctxh, uint32_t *font, double *size, double tm[6], double *tx, double *ty, double *spacing);
void qd_cg_set_text_position(qd_t *q, uint32_t ctxh, double tx, double ty);
void qd_cg_set_font(qd_t *q, uint32_t ctxh, uint32_t font, double size);
int qd_cg_is_context(qd_t *q, uint32_t h);
void qd_cg_release(qd_t *q, uint32_t h);
int qd_cg_draw_coverage(qd_t *q, uint32_t ctx, const uint8_t *mask, int mw, int mh, int ox, int oy, const float rgba[4]);
int qd_cg_user_to_device(qd_t *q, uint32_t ctx, double x, double y, double *dx, double *dy, double m[4]);
void qd_cg_gsave(qd_t *q, uint32_t h);
void qd_cg_grestore(qd_t *q, uint32_t h);
void qd_cg_concat(qd_t *q, uint32_t h, double a, double b, double c, double d, double tx, double ty);
void qd_cg_clip_rect(qd_t *q, uint32_t h, double x, double y, double w, double hh);
void qd_cg_set_fill(qd_t *q, uint32_t h, double r, double g, double b, double a);
void qd_cg_set_stroke(qd_t *q, uint32_t h, double r, double g, double b, double a);
void qd_cg_fill_rect(qd_t *q, uint32_t h, double x, double y, double w, double hh);
void qd_cg_stroke_rect(qd_t *q, uint32_t h, double x, double y, double w, double hh, double lw);
void qd_cg_get_ctm(qd_t *q, uint32_t h, double m[6]);
void qd_cg_set_ctm(qd_t *q, uint32_t h, const double m[6]);
void qd_cg_draw_image(qd_t *q, uint32_t ctx, uint32_t img, double x, double y, double w, double h);
double qd_text_draw(qd_t *q, uint32_t ctxh, double x, double y, const char *s, const char *family, double size, int bold,
                    const float rgba[4], double *asc, double *desc);
void qd_port_dirty(qd_t *q, uint32_t port);
uint32_t qd_get_resource(qd_t *q, uint32_t type, int16_t id);
uint32_t qd_new_window(qd_t *q, int t, int l, int b, int r);
uint32_t qd_window_port(qd_t *q, uint32_t w);
uint32_t qd_main_gdevice(qd_t *q);
int qd_stream_open(const char *path);
void qd_stream_play(int id, int on);
void qd_stream_rewind(int id);
void qd_stream_volume(int id, int vol);
void qd_stream_close(int id);

/* windows and raw input for AppKit (qd_toolbox.c) */
typedef struct { int kind, x, y, clicks, code, ch; uint32_t mods, window; } qd_tb_event_t;
uint32_t qd_tb_window_new(qd_t *q, int t, int l, int b, int r, int wclass);
int qd_tb_title_height(qd_t *q, uint32_t w);
void qd_tb_window_show(qd_t *q, uint32_t w, int on);
void qd_tb_window_set_bounds(qd_t *q, uint32_t w, int t, int l, int b, int r);
void qd_tb_window_dispose(qd_t *q, uint32_t w);
void qd_tb_window_select(qd_t *q, uint32_t w);
uint32_t qd_tb_front_window(void);
int qd_tb_poll(qd_t *q, qd_tb_event_t *ev);
void qd_window_bounds(qd_t *q, uint32_t w, int *t, int *l, int *b, int *r);
/* menus built natively (qd_menu.c): AppKit's NSMenus become these */
uint32_t qd_menu_new(qd_t *q, const char *title);
void qd_menu_clear(qd_t *q, uint32_t menu);
void qd_menu_set_title_c(qd_t *q, uint32_t menu, const char *title);
void qd_menu_add(qd_t *q, uint32_t menu, const char *text, int key, int mods, uint32_t cmd, uint32_t submenu, int enabled, int mark);
void qd_menu_set_enabled(qd_t *q, uint32_t menu, int index, int enabled);
void qd_menu_set_bar(qd_t *q, const uint32_t *menus, int n);
extern void (*qd_appkit_menu_hook)(qd_t *q, uint32_t cmd, uint32_t menu, int index);
extern void (*qd_appkit_menu_open_hook)(qd_t *q, uint32_t menu);

/* CoreFoundation objects for the other libraries (qd_cf.c) */
uint32_t qd_cf_string(qd_t *q, const char *s);
const char *qd_cf_cstr(qd_t *q, uint32_t s);
uint32_t qd_cf_number(qd_t *q, double v);
double qd_cf_number_value(qd_t *q, uint32_t o);
uint32_t qd_cf_bool(qd_t *q, int v);
uint32_t qd_cf_array(qd_t *q);
void qd_cf_array_append(qd_t *q, uint32_t a, uint32_t v);
uint32_t qd_cf_dict(qd_t *q);
uint32_t qd_cf_data(qd_t *q, const void *bytes, uint32_t n);
void qd_cf_dict_set(qd_t *q, uint32_t d, uint32_t key, uint32_t v);
uint32_t qd_cf_dict_get(qd_t *q, uint32_t d, const char *key);
const char *qd_cf_url_path(qd_t *q, uint32_t url);
const char *qd_bundle_root(qd_t *q);

/* files (qd_carbon.c): FSRef/FSSpec <-> host paths, handles */
int qd_fsref_from_path(qd_t *q, uint32_t ref, const char *path);
const char *qd_fsref_path(qd_t *q, uint32_t ref);
const char *qd_fsspec_path(qd_t *q, uint32_t spec, char *buf, size_t size);
uint32_t qd_new_handle(qd_t *q, uint32_t size);
void qd_make_fsspec(qd_t *q, uint32_t spec, const char *path);

/* host window and input (qd_gl.c) */
void qd_host_pump(qd_t *q);
void qd_host_keymap(uint8_t out[16]);
void qd_host_mouse(int *x, int *y, int *down);
void qd_host_warp(int x, int y);
int qd_host_quit_requested(void);
int qd_host_next_key(int *down, int *code, int *ch);
uint32_t qd_host_key_mods(void);
void qd_host_screen(int *w, int *h);
void qd_host_set_screen(int w, int h);
int qd_port_size(qd_t *q, uint32_t port, int *w, int *h);
const qd_export_t *qd_lookup(const char *name);

/* host paths for Mac paths (identity for now; QRX OS One maps its volumes here) */
const char *qd_host_path(qd_t *q, const char *mac_path, char *buf, size_t size);
void qd_fold_case(char *path);      /* fix the case of path components in place (HFS+ ignores case) */

#endif
