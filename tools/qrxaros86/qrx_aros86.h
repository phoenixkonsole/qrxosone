/*
 * QRXAROS86: AROS programs for i386 and x86_64 on QRX OS One 64 (the 64-bit SMP AROS on the
 * 68100EC64), the way Wine runs Windows programs: the program's own code runs on an x86
 * interpreter (qrx86core / qrx64core of the x86 runtime), in its own little-endian address space
 * below 4 GB; the AROS libraries it opens are high-level emulations (HLE) here, which do their
 * work with the native AROS of QRX OS One 64 (or with the host's C library on Linux).
 *
 * See docs/QRXAROS86.md.
 */
#ifndef QRX_AROS86_H
#define QRX_AROS86_H

#include <stdint.h>
#include <stdio.h>
#include "qrx86core.h"
#include "qrx64core.h"
#include "qrxa64core.h"
#include "qrxarmcore.h"
#include "aros86_layout.h"

#define QA_MAX_LIBS 48
#define QA_MAX_FILES 128
#define QA_PATH 512
#define QA_TRAP_VECTOR 0xA0          /* int 0xA0: a library vector's stub */

/* guest address space (both architectures; below 4 GB because x86_64 AROS programs carry
 * R_X86_64_32 relocations) */
#define QA_LOW         0x00010000u   /* the first page stays unmapped (NULL) */
#define QA_IMAGE       0x00400000u   /* the program's sections */
#define QA_HEAP        0x10000000u   /* AllocMem/AllocVec */
#define QA_HEAP_SIZE   0x40000000u   /* 1 GB */
#define QA_STACK_TOP   0x0F000000u
#define QA_STACK_SIZE  0x00400000u   /* 4 MB */
#define QA_STUBS       0x0E000000u   /* the library vectors' stub code */

typedef struct qa_ctx qa_ctx;
typedef uint64_t (*qa_fn)(qa_ctx *q);

typedef struct {
    int16_t lvo;          /* AmigaOS-style negative offset (-30 = vector 5) */
    const char *name;
    qa_fn fn;
} qa_func;

typedef struct { unsigned short vec; const char *name; } qa_vecname;

/* AArch64: a library stub of the program (its symbol names the function), read by qa_load */
typedef struct { char lib[32]; qa_vecname v; } qa_armstub;

typedef struct {
    const char *name;
    uint16_t version;
    const qa_func *funcs;
    uint32_t nfuncs;
    uint32_t possize;     /* bytes after struct Library the guest may read */
    uint32_t nvec;        /* jump table vectors (0: 400) */
    const qa_vecname *names;   /* the library's functions by vector (gen_conf.py), for messages */
    uint32_t nnames;
} qa_libdef;

typedef struct {
    const qa_libdef *def;
    uint64_t base;        /* guest library base */
    uint32_t nvec;
    uint32_t calls, missing;
    int disk;             /* an AROS library loaded from disk (its def is allocated) */
} qa_lib;

typedef struct {
    int used;
    FILE *f;
    int is_dir;
    char host[QA_PATH];
    char name[QA_PATH];   /* Amiga name, for NameFromLock */
    void *dir;            /* DIR * while ExNext walks it */
} qa_file;

struct qa_ctx {
    int is64;             /* 64-bit pointers: x86_64 or AArch64 (else i386) */
    int arm;              /* AArch64 (Raspberry Pi AROS): the a64 core, the AAPCS64 */
    int arm32;            /* 32-bit ARM (arm-aros, ARMv6 + VFP, hard float): the arm core, the AAPCS;
                           * structures as on i386 (AROS_DOUBLEALIGN 4), arosc.library (ABI v0) */
    qa_armstub *armstub;  /* AArch64: the C library vectors of the program's own stubs */
    uint32_t narmstub;
    uint32_t ctype_off;
    uint64_t image_end;   /* the end of the loaded images: a disk library goes after it */
    uint64_t call_base;   /* qa_call_guest: the library base for %r12 (x86_64), once */   /* where the program's __ctype_init reads __ctype_b in StdCBase (0: not seen) */
    qa_libdef armdef[8];  /* ... and the libraries built from them */
    qa_func *armfuncs[8];
    x86cpu c32;
    x64cpu c64;
    a64cpu ca;
    armcpu cr;
    const aros86_layout *L;
    unsigned psize;       /* pointer size: 4 or 8 */
    /* heap (first fit, a free list kept on the host) */
    uint64_t heap_lo, heap_hi, heap_top;
    struct qa_blk { uint64_t addr, size; int used; } *blk;
    uint32_t nblk, capblk;
    /* libraries */
    qa_lib libs[QA_MAX_LIBS];
    uint32_t nlibs;
    uint64_t stub_next;
    uint64_t sysbase, process, cli;
    uint64_t sample;      /* --sample N (x86): the place every N instructions */
    int seg_mode, nseg;   /* load_at for LoadSeg: a hunk header before each section; the sections' addresses */
    uint64_t seg_at[32], seg_size[32];
    uint32_t cli_alias;   /* i386 programs of an older SDK read pr_CLI here (0: none) */
    uint64_t argstr;
    /* dos */
    qa_file files[QA_MAX_FILES];
    int in_fh, out_fh, err_fh;
    int32_t ioerr;
    char progdir[QA_PATH], progname[128], curdir[QA_PATH];
    char assign_name[16][32], assign_dir[16][QA_PATH];
    int nassign;
    uint32_t sig_alloc, sig_recvd;
    /* run state */
    int trace, exited, wb;
    const char *shot;         /* --shot FILE: the windows' pictures (QRX_AROS86_SHOT) */
    int64_t exit_code;
    uint64_t lib_calls;
    char error[512];
    /* C runtime (qrx_aros86_crt.c) */
    void *crt;
    /* GUI libraries (qrx_aros86_gui.c) */
    void *gui;
    /* tasks (qrx_aros86_task.c) */
    void *sched;
    /* the call being handled */
    uint32_t cur_lib;
    int16_t cur_lvo;
    uint64_t last_ret;        /* the return address of the last library call (crash reports) */
    char last_call[64];
};

/* guest memory */
uint8_t  qa_rd8(qa_ctx *q, uint64_t a);
uint16_t qa_rd16(qa_ctx *q, uint64_t a);
uint32_t qa_rd32(qa_ctx *q, uint64_t a);
uint64_t qa_rd64(qa_ctx *q, uint64_t a);
uint64_t qa_rdptr(qa_ctx *q, uint64_t a);          /* 4 or 8 bytes by architecture */
void     qa_wr8(qa_ctx *q, uint64_t a, uint8_t v);
void     qa_wr16(qa_ctx *q, uint64_t a, uint16_t v);
void     qa_wr32(qa_ctx *q, uint64_t a, uint32_t v);
void     qa_wr64(qa_ctx *q, uint64_t a, uint64_t v);
void     qa_wrptr(qa_ctx *q, uint64_t a, uint64_t v);
int      qa_read(qa_ctx *q, uint64_t a, void *dst, uint64_t n);
int      qa_write(qa_ctx *q, uint64_t a, const void *src, uint64_t n);
size_t   qa_str(qa_ctx *q, uint64_t a, char *dst, size_t n);
uint64_t qa_strdup(qa_ctx *q, const char *s);

/* heap */
uint64_t qa_alloc(qa_ctx *q, uint64_t size, int clear);
void     qa_crt_ctype(qa_ctx *q, uint64_t field);
uint64_t qa_make_lib(qa_ctx *q, const qa_libdef *def);   /* a library of trap vectors: its base */
/* muimaster.library on the guest system's Zune (qrx_aros86_mui.c; QRX OS One 64 only) */
extern const qa_func qa_mui_impl[];
extern const size_t qa_mui_nimpl;
int      qa_mui_available(void);
uint32_t qa_mui_hostmask(qa_ctx *q);
void     qa_mui_got(qa_ctx *q, uint32_t got);
void     qa_mui_cleanup(qa_ctx *q);   /* fill StdCBase's __ctype_b, _toupper, _tolower */
void     qa_free(qa_ctx *q, uint64_t addr);
uint64_t qa_alloc_size(qa_ctx *q, uint64_t addr);

/* the current library call: argument i (0 = first), the result goes back as the return value */
uint64_t qa_arg(qa_ctx *q, int i);
/* call guest code: fn(args...) with the C ABI of the architecture; returns eax/rax */
uint64_t qa_call_guest(qa_ctx *q, uint64_t fn, int nargs, const uint64_t *args, int *ok);
uint64_t qa_loadseg_mem(qa_ctx *q, const uint8_t *e, size_t size);   /* an ELF as a segment list (BPTR), 0 if not */

/* lists in guest memory */
void     qa_newlist(qa_ctx *q, uint64_t list);
void     qa_addtail(qa_ctx *q, uint64_t list, uint64_t node);
uint64_t qa_remhead(qa_ctx *q, uint64_t list);
void     qa_remove(qa_ctx *q, uint64_t node);

/* libraries */
uint64_t qa_open_library(qa_ctx *q, const char *name, uint32_t version);
void     qa_log(qa_ctx *q, const char *fmt, ...);

/* RawDoFmt on a memory data stream (UWORD %d, ULONG %ld, IPTR pointers), into a host buffer */
size_t   qa_rawdofmt(qa_ctx *q, const char *fmt, uint64_t data, char *out, size_t outsz, uint64_t *data_end);

/* dos */
int      qa_host_path(qa_ctx *q, const char *amiga, char *out, size_t n);
void     qa_dos_init(qa_ctx *q);
uint64_t qa_dos_lock_path(qa_ctx *q, const char *name);

/* setup and run */
/* arch: QA_I386, QA_X86_64, QA_AARCH64 */
#define QA_I386 0
#define QA_X86_64 1
#define QA_AARCH64 2
#define QA_AARCH64_SHORTTASK 3   /* AArch64 built against a struct Task of x86_64's size (176) */
#define QA_ARM 4                 /* 32-bit ARM (EM_ARM) */
int      qa_arm_short_task(const uint8_t *elf, size_t size);
uint32_t qa_i386_cli_offset(const uint8_t *elf, size_t size);
uint32_t qa_arm32_cli_offset(const uint8_t *elf, size_t size);
int      qa_init(qa_ctx *q, int arch);
int      qa_load(qa_ctx *q, const uint8_t *elf, size_t size, uint64_t *entry);
int      qa_run(qa_ctx *q, uint64_t entry, const char *args);
void     qa_free_all(qa_ctx *q);
/* tasks (qrx_aros86_task.c) */
uint64_t qa_task_run(qa_ctx *q, uint64_t entry, int nargs, const uint64_t *args, int *ok);
void     qa_task_init(qa_ctx *q);
void     qa_task_free(qa_ctx *q);
int      qa_task_many(qa_ctx *q);
int      qa_task_wait(qa_ctx *q, uint32_t mask);
int      qa_task_waitport(qa_ctx *q, uint64_t port);
int      qa_task_delay(qa_ctx *q, uint32_t ticks);
uint64_t qa_task_find(qa_ctx *q, const char *name);
uint64_t qa_task_obtain(qa_ctx *q, uint64_t sem, int attempt);
void     qa_task_release(qa_ctx *q, uint64_t sem);
void     qa_signal_task(qa_ctx *q, uint64_t task, uint32_t mask);
void     qa_signal_port(qa_ctx *q, uint64_t port);
uint64_t qa_d_createnewproc(qa_ctx *q);

extern const qa_libdef qa_exec_lib, qa_dos_lib, qa_utility_lib, qa_locale_lib, qa_autoinit_lib;
/* qrx_aros86_crt.c: the C runtime libraries, built from the vector tables at first use */
const qa_libdef *qa_crt_libdef(qa_ctx *q, const char *name);
/* the program's C runtime state when its crt.library opened */
void qa_crt_exit(qa_ctx *q);
/* qrx_aros86_gui.c: the GUI libraries (phase 3) */
const qa_libdef *qa_gui_libdef(qa_ctx *q, const char *name, uint32_t version);
/* exec Wait/WaitPort with nothing there: wait for GUI input; 1 if signals came */
int qa_gui_wait(qa_ctx *q);
/* a program that polls (Delay, GetMsg): GUI input without blocking; the run limit on Linux */
void qa_gui_poll(qa_ctx *q);
/* native RastPorts, fonts, pens and windows as the program sees them (a custom MUI class draws) */
uint64_t qa_gui_native_rp(qa_ctx *q, void *rp);
void qa_gui_native_rp_gone(void *rp);
uint64_t qa_gui_native_font(qa_ctx *q, void *tf);
uint64_t qa_gui_native_pen(qa_ctx *q, uint32_t pen);
uint64_t qa_gui_native_win(qa_ctx *q, void *w);
uint64_t qa_gui_screen(qa_ctx *q);
uint64_t qa_gui_dri(qa_ctx *q);
/* a memory pool of the program, as its CreatePool() makes one (qrx_aros86_exec.c) */
uint64_t qa_exec_newpool(qa_ctx *q, uint32_t flags);
/* qrx_aros86_dev.c: exec's device functions, timer.device */
uint64_t qa_d_opendevice(qa_ctx *q); uint64_t qa_d_closedevice(qa_ctx *q); uint64_t qa_d_doio(qa_ctx *q);
uint64_t qa_d_sendio(qa_ctx *q); uint64_t qa_d_checkio(qa_ctx *q); uint64_t qa_d_waitio(qa_ctx *q);
uint64_t qa_d_abortio(qa_ctx *q); uint64_t qa_d_createiorequest(qa_ctx *q); uint64_t qa_d_deleteiorequest(qa_ctx *q);
extern const qa_libdef qa_timer_dev;
extern const qa_libdef qa_input_dev;
extern const qa_libdef qa_amigaguide_lib;
/* qrx_aros86_net.c: bsdsocket.library (phase 4) */
extern const qa_libdef qa_bsdsocket_lib;
extern const qa_libdef qa_iffparse_lib;          /* qrx_aros86_iff.c */
extern const qa_libdef qa_z1_lib;                /* qrx_aros86_z.c */
extern const qa_libdef qa_rexxsyslib_lib;        /* qrx_aros86_rexx.c: rexxsyslib, ARexx ports */
void     qa_rexx_addport(qa_ctx *q, uint64_t port);
void     qa_rexx_remport(qa_ctx *q, uint64_t port);
uint32_t qa_rexx_sigmask(void);
uint64_t qa_rexx_replyport(void);
int      qa_rexx_msgs(qa_ctx *q);
void     qa_rexx_replied(qa_ctx *q, uint64_t msg);
void     qa_rexx_cleanup(qa_ctx *q);
void qa_cx_cleanup(qa_ctx *q);                   /* qrx_aros86_gui.c: commodity objects and the native port */
FILE    *qa_dos_file(qa_ctx *q, uint64_t bptr); /* the host file of a DOS file handle, or NULL */
void qa_net_cleanup(qa_ctx *q);
uint64_t qa_now_us(void);                 /* microseconds since 1978 */
int qa_dev_due(qa_ctx *q);                /* completes due timer requests; 1 if any */
int64_t qa_dev_pending(qa_ctx *q);        /* microseconds to the next one, -1 if none */

#endif
