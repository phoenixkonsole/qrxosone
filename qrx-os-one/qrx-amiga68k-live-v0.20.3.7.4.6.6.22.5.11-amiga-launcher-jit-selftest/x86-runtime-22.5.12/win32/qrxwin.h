/* QRX OS One 22.5.12 - qrx-win32: Win32 user-mode HLE on qrx86core.
 *
 * Runs unmodified 32-bit Windows GUI programs (PE/i386) without any Microsoft
 * or ReactOS DLL: the program's own code is interpreted by qrx86core, every
 * imported API function is a high-level-emulated host function (Wine-like
 * approach).  Windows, dialogs, controls and GDI drawing are implemented here
 * on a 32-bit software framebuffer per top-level window; a backend presents
 * the framebuffers (headless PPM renderer for tests, AROS Intuition/RTG on
 * the Amiga) and delivers input.
 *
 * Only the API surface needed by the target programs is implemented; every
 * unimplemented import is reported by name the moment it is called. */
#ifndef QRXWIN_H
#define QRXWIN_H
#include "../../../../tools/qrxlocale/qrx_syslocale.h"   /* the system's language and region */
extern qrx_syslocale_t qw_sysloc;
#include <stdint.h>
#include <stdio.h>
#include "../core/qrx86core.h"

typedef uint16_t wchar16;

/* ------------------------------------------------------------------ guest layout */
#define QW_THUNK_BASE   0x7F000000u   /* HLE thunks: never mapped */
#define QW_THUNK_MAX    4096u
#define QW_DATA_BASE    0x00010000u   /* HLE data exports (_iob, _wcmdln, ...) */
#define QW_DATA_SIZE    0x00010000u
#define QW_STACK_TOP    0x00300000u
#define QW_STACK_SIZE   0x00100000u
#define QW_HEAP_BASE    0x10000000u
#define QW_HEAP_LIMIT   0x30000000u
#define QW_VID_BASE     0x80000000u   /* big DirectDraw surfaces (qw_alloc_video), as Win9x's shared arena */
#define QW_VID_LIMIT    0xC0000000u
#define QW_FB_BASE      0x30000000u   /* DirectDraw surfaces mapped onto display buffers (RTG direct) */
#define QW_FB_STRIDE    0x01000000u
#define QW_TEB          0x7FFDE000u
#define QW_PEB          0x7FFD0000u

/* ------------------------------------------------------------------ GDI */
typedef struct qsurf {               /* 32-bit 0x00RRGGBB pixels */
    uint32_t *pix;
    int w, h;
} qsurf;

enum { GO_FREE = 0, GO_PEN, GO_BRUSH, GO_FONT, GO_BITMAP, GO_DC, GO_RGN, GO_ICON, GO_CURSOR, GO_MENU_UNUSED, GO_PALETTE };

typedef struct qobj {
    int type, stock;
    uint32_t color;                   /* pen/brush colour (COLORREF) */
    int style, width;                 /* pen style / brush style (0 solid, 1 null) */
    int font;                         /* index in qfont_table */
    qsurf bmp;                        /* bitmap pixels */
    uint32_t *pal; int npal;          /* palette entries, 0x00RRGGBB */
    int mono;                         /* 1-bpp bitmap / brush: 0x000000 -> text colour, 0xFFFFFF -> background colour */
    int x, y, w, h;                   /* rect region / icon size */
    void *dc;                         /* GO_DC: struct qdc */
} qobj;

#define QW_MAXEXCL 128
typedef struct qdc {
    struct qwin *w;                   /* owner HLE instance */
    uint32_t win;                     /* window handle (0 = memory DC) */
    qsurf *s;                         /* target surface */
    int ox, oy;                       /* origin of the DC in surface coords */
    int cx0, cy0, cx1, cy1;           /* clip rectangle in surface coords */
    uint32_t pen, brush, font, bitmap;
    uint32_t textcol, bkcol;
    int bkmode, rop2, ta;             /* bkmode 1 TRANSPARENT 2 OPAQUE */
    int px, py;                       /* current position */
    int vox, voy;                     /* SetViewportOrgEx */
    int wox, woy;                     /* SetWindowOrgEx (MM_TEXT: device = logical - window org + viewport org) */
    int bx0, by0, bx1, by1;           /* clip without IntersectClipRect/SelectClipRgn (surface coords) */
    int nex, ex[QW_MAXEXCL][4];       /* ExcludeClipRect rectangles (surface coords) */
    int brx, bry;                     /* SetBrushOrgEx */
    uint32_t pal;                     /* selected palette (32-bit surfaces: no effect) */
    struct qdc *saved[8];             /* SaveDC stack (copies of this struct) */
    int nsaved;
    qsurf membmp;                     /* default 1x1 bitmap of a memory DC */
} qdc;

/* ------------------------------------------------------------------ USER */
typedef struct qmenuitem {
    uint32_t id, flags;               /* MF_* */
    wchar16 text[64];
    uint32_t sub;                     /* popup menu handle */
} qmenuitem;

typedef struct qmenu {
    int used;
    int n;
    qmenuitem it[48];
} qmenu;

typedef struct qclass {
    int used;
    wchar16 name[64];
    uint32_t atom, style, wndproc, cbcls, cbwnd, hinst, icon, cursor, brush;
    wchar16 menuname[64];
    uint32_t menuid;
    int builtin;                      /* 1 BUTTON 2 STATIC 3 EDIT 4 DIALOG 5 LISTBOX 6 SCROLLBAR */
    int ansi;                         /* registered with RegisterClass(Ex)A: its procedure takes ANSI text */
    uint32_t extra[32];               /* the class's extra bytes (cbClsExtra, up to 128) */
} qclass;

/* Window text: long enough for a licence in an EDIT control or a dialog's paragraphs (was 256,
 * which cut InstallShield's texts in the middle of a word). */
#define QW_WTEXT 4096
typedef struct qwnd {
    int used;
    uint32_t h;                       /* handle */
    qclass *cls;
    uint32_t parent, owner, style, exstyle, id, menu, wndproc, userdata, hinst;
    uint32_t tid;                     /* the thread that made it: SendMessage from others runs there */
    uint32_t zseq;                    /* top-level windows: higher = shown or activated later (snapshot order) */
    int32_t czord;                    /* child windows: place among the siblings, lower = nearer the top.
                                         A new child goes to the bottom, as in Windows (whose tab order is
                                         the creation order); SetWindowPos/BringWindowToTop move it */
    int x, y, cw, ch;                 /* client rect: x/y relative to parent client (screen for top-level) */
    int nl, nt, nr, nb;               /* non-client margins (frame/caption/menu), top-level only */
    wchar16 text[QW_WTEXT];           /* window text; an EDIT's whole contents */
    uint8_t *extra;                   /* cbWndExtra bytes */
    int nextra;
    int visible, enabled, destroyed;
    int need_size;                  /* overlapped window not shown yet: WM_SIZE/WM_MOVE come with the first ShowWindow */
    int app_activated;                /* got its WM_ACTIVATEAPP */
    int dirty, erase;                 /* needs WM_PAINT / WM_ERASEBKGND */
    int ux0, uy0, ux1, uy1;           /* update region bounds (client coords) */
    /* top-level */
    qsurf surf;
    void *be;                         /* backend window */
    int present;                      /* needs presentation */
    int px0, py0, px1, py1;           /* area to present (surface coords), valid while present */
    /* controls */
    int state;                        /* button: checked/pushed bits */
    int hover;
    uint32_t font;
    uint32_t dlgproc;                 /* dialogs: guest DLGPROC */
    int modal_done, modal_result, is_dialog;
    void *sheet;                      /* property sheet frame: its pages and buttons */
    uint32_t focus_child;
    int caret;
    int escroll;                      /* multiline EDIT: first visible line */
    uint32_t tme;                     /* TrackMouseEvent flags */
    int ansi;                         /* the window procedure (class or SetWindowLongA) takes ANSI text */
    uint32_t icon;
    int fs_w, fs_h, fs_bpp;           /* DirectDraw exclusive mode: show on an own screen (backend permitting) */
    int force_frame;                  /* fullscreen program kept in a normal window */
    int frame_direct;                 /* DirectDraw frames reach the window directly: surf holds no image */
} qwnd;

typedef struct qmsg { uint32_t hwnd, msg, wp, lp, time; int x, y; uint32_t tid; /* PostThreadMessage: only this thread */ } qmsg;

typedef struct qtimer { int used; uint32_t hwnd, id, ms, proc; uint64_t next; } qtimer;

/* ------------------------------------------------------------------ backend */
typedef struct qevent {
    int type;                         /* QE_* */
    uint32_t win;                     /* target top-level handle (0 = active) */
    int x, y, button, vk, ch, id;
    char arg[256];
} qevent;
enum { QE_NONE = 0, QE_MOUSEDOWN, QE_MOUSEUP, QE_MOUSEMOVE, QE_KEYDOWN, QE_KEYUP, QE_CHAR, QE_MENU, QE_CLOSE,
       QE_CLICKID, QE_SNAP, QE_TEXT, QE_EXPECT, QE_QUIT, QE_WAIT, QE_ACTIVATE, QE_MENUBAR, QE_SETTEXT, QE_PEEK };

typedef struct qbackend {
    const char *name;
    int  (*init)(struct qwin *w);
    void (*create)(struct qwin *w, qwnd *top);
    void (*destroy)(struct qwin *w, qwnd *top);
    void (*present)(struct qwin *w, qwnd *top);
    void (*title)(struct qwin *w, qwnd *top);
    void (*menu)(struct qwin *w, qwnd *top);
    /* wait for input: returns 1 with *ev filled, 0 when timeout ms elapsed, -1 = shut down */
    int  (*wait)(struct qwin *w, uint32_t timeout_ms, qevent *ev);
    uint64_t (*now)(struct qwin *w);  /* milliseconds */
    void (*shutdown)(struct qwin *w);
    /* optional: show an 8-bit palettised frame (DirectDraw) directly, without the
     * 32-bit surface; pal = 256 x 0x00RRGGBB.  NULL: the caller converts. */
    void (*present8)(struct qwin *w, qwnd *top, const uint8_t *pix, int pitch, const uint32_t *pal, int width, int height);
    /* optional: re-open TOP's backend window (fs_w/fs_h set = own full-screen display) */
    void (*reopen)(struct qwin *w, qwnd *top);
    /* optional, RTG direct (DirectDraw exclusive 8-bit on TOP's own screen): the display
     * buffers themselves.  fb_open returns how many of nbuf (1 or 2) buffers it provides,
     * all with the same *pitch (0 = not available); they stay valid until fb_close or
     * until the window is destroyed (the backend then calls w->fb_lost first).
     * fb_show displays buffer i (page flip with 2 buffers), loads pal (256 x 0x00RRGGBB)
     * when it changed and returns buffer i's address, which may have moved. */
    int  (*fb_open)(struct qwin *w, qwnd *top, int nbuf, uint8_t **buf, int *pitch);
    uint8_t *(*fb_show)(struct qwin *w, qwnd *top, int i, const uint32_t *pal);
    void (*fb_close)(struct qwin *w, qwnd *top);
    /* own 16/32-bit screen: copy one frame of little-endian guest pixels to it; 0 if not possible */
    int (*present_deep)(struct qwin *w, struct qwnd *t, uint32_t guest, int pitch, int sw, int sh, int bpp);
    /* A whole frame converted by the host. Returns 0 when it cannot, then the slower paths run. */
    int (*present_frame)(struct qwin *w, struct qwnd *t, uint32_t guest, int pitch, int sw, int sh, int bpp, const uint32_t *pal);
} qbackend;

/* ------------------------------------------------------------------ instance */
#define QW_MAXWND 512
#define QW_MAXOBJ 2048
#define QW_MAXCLS 256                 /* Delphi programs register a class per control type */
#define QW_MAXMENU 64
#define QW_MAXQ 512
#define QW_MAXTIMER 32

typedef struct qhle {
    const char *dll, *name;
    int nargs;                        /* stdcall argument count, -1 = cdecl */
    uint32_t (*fn)(struct qwin *w, uint32_t *a);
} qhle;

/* a loaded PE image: the program (mod[0]) or a program-supplied DLL */
#define QW_MAXMOD 64
#define QW_DLL_BASE  0x40000000u      /* relocated DLLs go here */
#define QW_DLL_LIMIT 0x7C000000u
typedef struct qmod {
    char name[64];                    /* lower-case file name, e.g. "cards.dll" */
    char win[300];                    /* its Windows path (GetModuleFileName) */
    uint32_t base, size, entry, res_rva, exp_rva, exp_size;
    int is_dll, inited;
    int no_thread_calls;              /* DisableThreadLibraryCalls */
    /* A DLL from LoadLibrary can really go away; another module's import keeps it. */
    int refs, pinned, unloaded;
    uint8_t *snap;                    /* its writable sections as they were before DllMain */
    uint32_t snap_va[16], snap_size[16];
    int snap_n;
} qmod;

typedef struct qwin {
    x86cpu cpu;
    const qbackend *be;
    void *beh;                        /* backend private */
    FILE *log;
    int trace, verbose;
    int windowed;                     /* fullscreen programs stay in a window, --fullscreen turns it off */
    int no_vsync;                     /* benchmarks: Flip does not wait for the display rate */
    uint16_t lang;
    /* image */
    uint32_t image_base, image_size, entry, res_rva, res_size;
    char exe_path[1024];
    char exe_host[1024];              /* absolute host path of the running image (for a self-reading installer) */
    char exe_win[600];                /* Windows path of a program started by another one */
    char log_path[512];
    qmod mod[QW_MAXMOD];
    int nmod;
    int init_order[QW_MAXMOD], ninit;   /* DLLs in dependency order (DllMain) */
    uint32_t dll_next;
    int started;                      /* entry point running: LoadLibrary calls DllMain at once */
    wchar16 cmdline[512];
    /* thunks */
    const qhle *thunk[QW_THUNK_MAX];
    char thunk_name[QW_THUNK_MAX][48];
    uint32_t nthunk;
    uint32_t data_next;
    /* heap */
    uint32_t heap_top, heap_mapped;
    uint32_t heap_limit;              /* 0: QW_HEAP_LIMIT (qrx-win64 uses 2-4 GB) */
    struct qblk *blocks;              /* allocation map */
    struct qblk *freel;
    /* kernel */
    uint32_t last_error, net_error;   /* of the running thread: threads.c swaps them on a switch */
    uint32_t exit_code;
    int exiting;
    uint32_t unhandled_filter;
    uint32_t onexit[64];
    int nonexit;
    uint32_t rand_seed;
    /* registry (in memory) */
    struct qreg *reg;
    /* USER */
    qwnd wnd[QW_MAXWND];
    qclass cls[QW_MAXCLS];
    qmenu menu[QW_MAXMENU];
    qobj obj[QW_MAXOBJ];
    qmsg q[QW_MAXQ];
    int qh, qt;
    qtimer timer[QW_MAXTIMER];
    uint32_t focus, capture, active, main_wnd;
    int quit_posted, quit_code;
    uint32_t quit_tid;                /* PostQuitMessage: that thread's loop ends (0: every loop) */
    int mouse_x, mouse_y;             /* last mouse position, screen coords */
    uint8_t keystate[256];
    uint32_t clip_fmt, clip_data;     /* clipboard */
    uint32_t host_wndproc[8];         /* thunk addresses of builtin window procs */
    uint32_t defwndproc_thunk, defdlgproc_thunk;
    int modal_depth;
    /* script/test bookkeeping */
    int expect_fail, expect_ok;
    char outdir[512];
    int menu_bar_h, caption_h, frame_w;
    int draw_nc;                      /* headless: draw a caption/menu bar into snapshots */
    uint32_t menu_popup, menu_owner;  /* open popup menu window and its owner */
    int menu_open_index;              /* menu bar item whose popup is open (-1 none) */
    char grab_path[256];              /* -G: capture the display after grab_at DirectDraw frames */
    uint64_t api_calls;              /* actual HLE transitions, distinct from imports */
#ifdef QRX_EXEC_PROFILE
    uint32_t prof_api_hits[QW_THUNK_MAX];
    uint64_t prof_api_ms[QW_THUNK_MAX]; /* inclusive diagnostic timing */
#endif
    int grab_at, frames;
    unsigned bench_frame_start,bench_frame_end;
    char bench_marker_dir[256]; /* Optional host-monotonic benchmark markers. */
    void (*fb_lost)(struct qwin *w, qwnd *top);   /* set by DirectDraw while it uses fb_open buffers */
    /* qrx-win64: guest callbacks (window procedures, thread starts) run on the x86-64 CPU */
    uint32_t (*call_hook)(struct qwin *w, uint32_t fn, int n, const uint32_t *args);
} qwin;

/* hle.c */
int  qw_load(qwin *w, const char *path, int argc, char **argv);   /* 0 failed, 1 loaded, 2 a DOS self-extractor unpacked itself (nothing to run) */
int  qw_run(qwin *w);
uint32_t qw_thunk(qwin *w, const char *dll, const char *name);
/* Functions the host implements through the ARMithlon door (3D APIs). */
void qw_api_report(struct qwin *w);
void qw_dd_toggle_window(struct qwin *w);
int qw_needs_256_colours(struct qwin *w);
uint32_t qw_gdi_AnimatePalette(struct qwin *w, uint32_t *a);
uint32_t qw_gdi_GetPaletteEntries(struct qwin *w, uint32_t *a);
uint32_t qw_gdi_SetPaletteEntries(struct qwin *w, uint32_t *a);
uint32_t qw_gdi_GetSystemPaletteEntries(struct qwin *w, uint32_t *a);
uint32_t qw_gdi_CreatePalette(struct qwin *w, uint32_t *a);
uint32_t qw_gdi_RealizePalette(struct qwin *w, uint32_t *a);
const uint32_t *qw_sys_palette(void);
int qw_host_bind(qwin *w, uint32_t idx);
int qw_host_has(qwin *w, const char *name);
int qw_host_gpu(qwin *w);
uint32_t qw_alloc(qwin *w, uint32_t n);
uint32_t qw_alloc_video(qwin *w, uint32_t n);
void qw_free(qwin *w, uint32_t a);
uint32_t qw_size(qwin *w, uint32_t a);
int qw_sync_poll(qwin *w, uint32_t h, uint32_t tid, int consume);
int qw_user_pump(qwin *w, uint32_t ms);
extern int (*qw_hwnd_mine)(uint32_t hwnd);                          /* qrx-win64: the window is the calling thread's */
extern uint64_t (*qw_clock_ms_hook)(void);                          /* qrx-win64: the program's clock for the HLE's timers */                            /* qrx-win64: the backend clock on by ms, script events */   /* qrx-win64: 1 signalled, 0 not, -1 not a sync object */
extern uint32_t qw_sync_cur_tid;
uint32_t qw_data(qwin *w, uint32_t n);
void qw_log(qwin *w, const char *fmt, ...);
int  qw_rd_wstr(qwin *w, uint32_t a, wchar16 *out, int max);
int  qw_rd_str(qwin *w, uint32_t a, char *out, int max);
int  qw_wr_wstr(qwin *w, uint32_t a, const wchar16 *s, int max);   /* returns chars written (no NUL) */
int  wlen16(const wchar16 *s);
void wcpy16(wchar16 *d, const wchar16 *s, int max);
void a2w(wchar16 *d, const char *s, int max);
uint8_t qw_to1252(uint16_t ch);
void w2a(char *d, const wchar16 *s, int max);
int  wicmp16(const wchar16 *a, const wchar16 *b);
uint32_t qw_call(qwin *w, uint32_t fn, int n, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);
const qhle *qw_find_hle(const char *dll, const char *name);
const char *qw_hle_module_name(qwin *w, uint32_t h);

/* pe.c */
int  pe_load(qwin *w, const uint8_t *b, size_t n);
/* program-supplied DLLs (searched next to the program, case-insensitive) */
qmod *pe_find_module(qwin *w, uint32_t hmod);            /* by handle (= base) */
qmod *pe_module_by_name(qwin *w, const char *name);
qmod *pe_load_dll(qwin *w, const char *name);            /* load or return loaded; NULL if absent */
int qw_find_dll_file(qwin *w, const char *name, char *out, size_t max);   /* SearchPath: loader search order */
uint32_t pe_export(qwin *w, qmod *m, const char *name, uint32_t ordinal);   /* 0 if missing */
void pe_free_dll(qwin *w, qmod *m);                      /* FreeLibrary: DllMain(PROCESS_DETACH) at the last reference */
void pe_init_dlls(qwin *w);                              /* DllMain(PROCESS_ATTACH) of pending DLLs */
void pe_thread_dlls(qwin *w, uint32_t reason);           /* DllMain(DLL_THREAD_ATTACH 2 / DETACH 3) on the thread */
int  qw_is_hle_dll(const char *dll);
/* find resource; type/name: id if < 0x10000 else guest pointer to string */
int  res_find(qwin *w, uint32_t type, uint32_t name, uint32_t *data, uint32_t *size);
int  res_find_in(qwin *w, uint32_t hmod, uint32_t type, uint32_t name, uint32_t *data, uint32_t *size);
int  res_find_id(qwin *w, int type, int id, uint32_t *data, uint32_t *size);

/* user.c */
extern const qhle qw_user32[];
void user_init(qwin *w);
qwnd *W(qwin *w, uint32_t h);
uint32_t win_send(qwin *w, uint32_t h, uint32_t msg, uint32_t wp, uint32_t lp);
void win_post(qwin *w, uint32_t h, uint32_t msg, uint32_t wp, uint32_t lp);
extern int qw_reg_ansi;                /* ansi.c: RegisterClass(Ex)A in progress */
void win_invalidate(qwin *w, qwnd *x, int erase);
void win_abs_origin(qwin *w, qwnd *x, int *ax, int *ay);
qwnd *win_top(qwin *w, qwnd *x);
int  user_pump(qwin *w, int block, qmsg *out, uint32_t filt);
void user_render_all(qwin *w);
int  user_snapshot(qwin *w, const char *path);
qmenu *M(qwin *w, uint32_t h);
int  user_menubar_height(qwin *w, qwnd *top);
void user_render_menubar(qwin *w, qwnd *top, qsurf *s);   /* s: cw x menubar height */
uint32_t menu_load(qwin *w, uint32_t data);

/* gdi.c */
extern const qhle qw_gdi32[];
void gdi_init(qwin *w);
qobj *O(qwin *w, uint32_t h, int type);
uint32_t gdi_new(qwin *w, int type);
uint32_t dc_for_window(qwin *w, qwnd *x, int client);
void dc_release(qwin *w, uint32_t hdc);
qdc *DCP(qwin *w, uint32_t hdc);
void gdi_fill(qdc *d, int x0, int y0, int x1, int y1, uint32_t rgb);   /* logical coords */
void gdi_frame3d(qdc *d, int x0, int y0, int x1, int y1, int sunken, int thick);
int  gdi_text(qdc *d, int x, int y, const wchar16 *s, int n, uint32_t col);
int  gdi_text_width(int font, const wchar16 *s, int n);
int  gdi_font_height(int font);
int  gdi_drawtext(qdc *d, const wchar16 *s, int n, int *rc, uint32_t fmt);
uint32_t sys_color(int idx);
uint32_t qw_bitmap_from_dib(qwin *w, uint32_t dib, uint32_t size);
void surf_resize(qsurf *s, int w, int h);
uint32_t rgb_of(uint32_t colorref);

/* kernel.c (kernel32, msvcrt, advapi32, misc) */
extern const qhle qw_kernel32[];
int qw_format(qwin *w, uint32_t dst, int max, int dwide, uint32_t fmt, int fwide, uint32_t ap);
uint32_t qw_data_import(qwin *w, const char *dll, const char *name);
uint32_t user_message_box(qwin *w, uint32_t owner, const wchar16 *text, const wchar16 *title, uint32_t type);
/* The host GPU's pixels drawn so far (set when the host 3D APIs run in-process), or NULL. */
extern uint64_t (*qw_gpu_pixels)(void);
extern uint64_t (*qw_gpu_frames)(void);       /* the host GPU's presented frames, or NULL */
uint64_t qw_real_us(void);
uint64_t qw_wall_ft(qwin *w);
void qw_file_hold(const char *host);
int qw_file_in_use(const char *host);
void qw_ft_to_st(qwin *w, uint64_t ft, uint32_t p);
int qw_st_to_ft(qwin *w, uint32_t p, uint64_t *ft);                    /* a monotonic real-time clock in microseconds */
extern const qhle qw_misc[];
extern const qhle qw_ansi[];   /* ansi.c */
extern const qhle qw_files[];  /* files.c */
extern const qhle qw_crypt[];  /* crypt.c: CryptoAPI hashes and RSA signature checks */
extern const qhle qw_modern[]; /* modern.c */
extern const qhle qw_storage_hle[]; /* storage.c */
extern const qhle qw_wbridge[];     /* wbridge.c */
const char *qw_file_host(uint32_t h);
int qw_in_file_view(uint32_t addr);         /* inside a MapViewOfFile view of a file */
int qw_file_rename(uint32_t h, const char *host, int replace);
int qw_file_delete_on_close(uint32_t h, int on);
void qw_fs_map(qwin *w, const char *win, char *host, size_t max);
int qw_lnk_read(const char *host, char *target, char *args, char *workdir, size_t sz);
extern const qhle qw_dx[];     /* dx.c: DirectDraw/DirectSound/DirectInput */
extern const qhle qw_extra[];  /* extra.c */
extern const qhle qw_compat[]; /* compat.c */
extern const qhle qw_net[];    /* net.c */
extern const qhle qw_dplay[];  /* dplay.c */
/* Host socket calls through the door. q is 16 words: q[4..] arguments, q[12] result, q[13] error, q[14] ip, q[15] port. */
enum { NET_SOCKET = 1, NET_BIND, NET_LISTEN, NET_ACCEPT, NET_CONNECT, NET_SEND, NET_RECV, NET_SENDTO, NET_RECVFROM,
       NET_POLL, NET_CLOSE, NET_SHUTDOWN, NET_SETOPT, NET_GETOPT, NET_SOCKNAME, NET_PEERNAME, NET_RESOLVE, NET_HOSTNAME };
int qw_net_call(struct qwin *w, uint32_t *q, uint32_t op);
/* threads.c */
void qw_thread_yield(qwin *w);
void qw_thread_tick(qwin *w);
void qw_thread_block(qwin *w, uint32_t max_rest_ms);
void qw_pipe_poll(qwin *w);              /* files.c: named-pipe listens in flight */
void qw_thread_sleep(qwin *w, uint32_t ms);
int  qw_be_wait(qwin *w, uint32_t timeout, qevent *ev);
void qw_thread_spawn_service(qwin *w, void (*fn)(qwin *));
uint32_t qw_thread_current_handle(qwin *w);
uint32_t qw_thread_current_id(void);
uint32_t qw_thread_id_of(int idx);
uint32_t qw_thread_current_teb(void);
int  qw_thread_handle_index(uint32_t h);
int  qw_thread_finished(int idx);
int  qw_thread_guest_alive(uint32_t id);       /* a program thread with this id, not ended */
int  qw_sent_dispatch(qwin *w);               /* user.c: run messages other threads sent to this one */
/* compat.c: child processes */
int  qw_proc_signalled(qwin *w, uint32_t h);     /* -1 not a process handle, else 1 when it has ended */
int  qw_proc_close(uint32_t h);
int  qw_proc_resume(qwin *w, uint32_t h);
/* files.c: the drive a child inherits */
void qw_fs_map(qwin *w, const char *win, char *host, size_t max);
void qw_fs_rel(qwin *w, const char *win, char *rel, size_t max);
void qw_fs_state(qwin *w, char *root, size_t rmax, char *cwd, size_t cmax);
void qw_fs_inherit(const char *root, const char *cwd);
void qw_fs_cwd_win(qwin *w, char *out, int max);
uint32_t qw_api_CreateThread(qwin *w, uint32_t *a);
uint32_t qw_api_ExitThread(qwin *w, uint32_t *a);
uint32_t qw_api_ResumeThread(qwin *w, uint32_t *a);
uint32_t qw_api_SuspendThread(qwin *w, uint32_t *a);
uint32_t qw_api_GetThreadContext(qwin *w, uint32_t *a);
uint32_t qw_api_OpenThread(qwin *w, uint32_t *a);
uint32_t qw_api_SetThreadContext(qwin *w, uint32_t *a);
uint32_t qw_api_TerminateThread(qwin *w, uint32_t *a);
uint32_t qw_api_GetExitCodeThread(qwin *w, uint32_t *a);
void qw_env_set(const char *name, const char *value);
int qw_dinput_ready(qwin *w, uint32_t handles, uint32_t n);   /* dx.c */
void user_input_event(qwin *w, qevent *ev);       /* feed one backend event into the window system */
void qw_dib_register(qwin *w, uint32_t hbm, uint32_t mem, uint32_t bmi, int bw, int bh, int bpp, uint32_t stride);
uint32_t qw_dib_colortable(qwin *w, uint32_t hdc, uint32_t start, uint32_t n, uint32_t rgbq);
uint32_t qw_dib_getcolortable(qwin *w, uint32_t hdc, uint32_t start, uint32_t n, uint32_t rgbq);
int qw_user_has_window(qwin *w, const char *title);   /* test scripts: waitfor */
int qw_reg_get_str(const char *key, const char *name, char *out, size_t max);   /* test scripts: waitfor */
uint32_t qw_dx_cocreate(qwin *w, uint32_t *a);   /* CoCreateInstance of DirectDraw, DirectSound */
const qhle *qw_find_dx(const char *name);   /* COM method thunks "IDirectDraw::CreateSurface" */
const char *qw_locale_str(qwin *w, uint32_t type);   /* kernel.c: GetLocaleInfo values */
FILE *qw_stream_host(qwin *w, uint32_t gfile);    /* host FILE of a guest fopen() stream, NULL otherwise */
int  qw_file_close(qwin *w, uint32_t h);          /* CloseHandle for file/find handles */

/* backends */
extern const qbackend qw_headless;
#ifdef __AROS__
extern const qbackend qw_aros;
#endif
int headless_set_script(qwin *w, const char *path);

/* window messages used internally */
#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_MOVE 0x0003
#define WM_SIZE 0x0005
#define WM_ACTIVATE 0x0006
#define WM_SETFOCUS 0x0007
#define WM_KILLFOCUS 0x0008
#define WM_ENABLE 0x000A
#define WM_SETTEXT 0x000C
#define WM_GETTEXT 0x000D
#define WM_GETTEXTLENGTH 0x000E
#define WM_PAINT 0x000F
#define WM_CLOSE 0x0010
#define WM_QUIT 0x0012
#define WM_ERASEBKGND 0x0014
#define WM_SHOWWINDOW 0x0018
#define WM_SETCURSOR 0x0020
#define WM_MOUSEACTIVATE 0x0021
#define WM_GETMINMAXINFO 0x0024
#define WM_DRAWITEM 0x002B
#define WM_SETFONT 0x0030
#define WM_GETFONT 0x0031
#define WM_WINDOWPOSCHANGING 0x0046
#define WM_WINDOWPOSCHANGED 0x0047
#define WM_NOTIFY 0x004E
#define WM_SETICON 0x0080
#define WM_NCCREATE 0x0081
#define WM_NCDESTROY 0x0082
#define WM_NCCALCSIZE 0x0083
#define WM_NCHITTEST 0x0084
#define WM_NCPAINT 0x0085
#define WM_NCACTIVATE 0x0086
#define WM_GETDLGCODE 0x0087
#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define WM_CHAR 0x0102
#define WM_SYSKEYDOWN 0x0104
#define WM_SYSKEYUP 0x0105
#define WM_SYSCHAR 0x0106
#define WM_INITDIALOG 0x0110
#define WM_COMMAND 0x0111
#define WM_SYSCOMMAND 0x0112
#define WM_TIMER 0x0113
#define WM_INITMENU 0x0116
#define WM_INITMENUPOPUP 0x0117
#define WM_MENUSELECT 0x011F
#define WM_ENTERIDLE 0x0121
#define WM_CTLCOLORMSGBOX 0x0132
#define WM_CTLCOLOREDIT 0x0133
#define WM_CTLCOLORLISTBOX 0x0134
#define WM_CTLCOLORBTN 0x0135
#define WM_CTLCOLORDLG 0x0136
#define WM_CTLCOLORSCROLLBAR 0x0137
#define WM_CTLCOLORSTATIC 0x0138
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_LBUTTONDBLCLK 0x0203
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_MBUTTONDOWN 0x0207
#define WM_MBUTTONUP 0x0208
#define WM_PARENTNOTIFY 0x0210
#define WM_ENTERMENULOOP 0x0211
#define WM_EXITMENULOOP 0x0212
#define WM_CAPTURECHANGED 0x0215
#define WM_MOUSEHOVER 0x02A1
#define WM_MOUSELEAVE 0x02A3
#define WM_USER 0x0400

#define BM_GETCHECK 0x00F0
#define BM_SETCHECK 0x00F1
#define BM_GETSTATE 0x00F2
#define BM_SETSTATE 0x00F3
#define BM_SETSTYLE 0x00F4
#define BM_CLICK 0x00F5

#define WS_POPUP 0x80000000u
#define WS_CHILD 0x40000000u
#define WS_VISIBLE 0x10000000u
#define WS_DISABLED 0x08000000u
#define WS_CAPTION 0x00C00000u
#define WS_BORDER 0x00800000u
#define WS_DLGFRAME 0x00400000u
#define WS_SYSMENU 0x00080000u
#define WS_THICKFRAME 0x00040000u
#define WS_GROUP 0x00020000u
#define WS_TABSTOP 0x00010000u
#define WS_EX_CLIENTEDGE 0x00000200u
#define WS_EX_STATICEDGE 0x00020000u
#define WS_EX_DLGMODALFRAME 0x00000001u

/* user.c: take waiting input before a direct query of the keys */
void qw_input_poll(qwin *w);
/* dx.c: a key change for DirectInput's buffered keyboard data */
void qw_dinput_key(qwin *w, int vk, int down);
/* sound_ec64.c: DirectSound and waveOut voices mixed for the 68100EC64 board */
void qw_ec64_mix(qwin *w);
int qw_ec64_sound(qwin *w, uint32_t *q);
int qw_ec64_sound_ok(void);
int qw_ec64_playing(void);
#endif
