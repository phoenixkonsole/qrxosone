/*
 * QRXMorphOS - run MorphOS PowerPC applications next to native programs.
 *
 * This is a high-level emulation (HLE) layer in the spirit of Wine: a MorphOS
 * executable (a relocatable ELF32 big-endian PowerPC object, marked with the
 * absolute symbol __abox__) is loaded into a private 32-bit guest address
 * space, relocated, and executed by the QRXPPC interpreter.  MorphOS system
 * libraries are not emulated at the instruction level and no MorphOS binary
 * is needed: library calls are intercepted and implemented by the host.
 *
 * MorphOS ABI as seen by the guest:
 *   - r1 is the PPC stack, r2 points to the task's EmulHandle, r3/r4/r5 hold
 *     the argument string, its length and SysBase at the entry point.
 *   - address 4 holds SysBase (AbsExecBase).
 *   - a 68k-ABI library call stores the 68k registers into the EmulHandle
 *     (D0..D7 at 0..28, A0..A7 at 32..60), stores the library base into A6
 *     and calls EmulHandle->EmulCallDirectOS (offset 100) with r3 = -LVO.
 *   - code pointers handed to the OS (hooks, task entries) point to a 68k
 *     "trap" word: 0xFF00 TRAP_LIB / 0xFF05 TRAP_LIBNR followed by the PPC
 *     function address; the PPC function reads its arguments from the
 *     EmulHandle again.
 *
 * Every EmulHandle service and every library jump-table slot points into a
 * reserved address window above guest memory.  Executing there faults in the
 * interpreter, and the fault address names the service; that is how host
 * calls are dispatched without trampolines in guest memory.
 *
 * Each MorphOS program is its own host process (or, in QRX OS One, its own
 * AROS task), so several MorphOS programs run side by side with native ones
 * and are spread over the SMP cores by the host scheduler.
 *
 * Out of scope by design: MorphOS ROM/system binaries, 68k guest code (Trance),
 * Altivec, and encrypted "\x7fMOS" executable containers (those are opened by
 * MorphOS' own objdata.library; QRX does not circumvent that protection).
 */
#ifndef QRX_MOS_H
#define QRX_MOS_H

#include <stdint.h>
#include <stdio.h>

#include "qrx_ppc.h"

#define QRX_MOS_DEFAULT_MEM (96u * 1024u * 1024u)
#define QRX_MOS_STACK_SIZE (2048u * 1024u)   /* AmigaOS 4 programs ask for up to 1-2 MB ($STACK:) */
#define QRX_MOS_MAX_SECTIONS 64u
#define QRX_MOS_MAX_FILES 64u
#define QRX_MOS_MAX_LOCKS 256u
#define QRX_MOS_MAX_ASSIGNS 32u
#define QRX_MOS_MAX_LIBS 160u
#define QRX_MOS_MAX_EXTRA 64u      /* qrx_mos_extra_libraries: QRXOS3's ReAction classes, minigl */
#define QRX_MOS_PATH 512u

/* Reserved code window: never backed by guest memory. */
#define QRX_MOS_MAGIC_BASE 0xF0000000u
#define QRX_MOS_MAGIC_LIB(lib, lvo) \
    (QRX_MOS_MAGIC_BASE | ((uint32_t)(lib) << 16) | ((uint32_t)(lvo) & 0xFFFFu))
#define QRX_MOS_MAGIC_SVC 0xFFF00000u /* EmulHandle services and returns */

enum {
    QRX_MOS_SVC_EMULFUNC = 0x00,
    QRX_MOS_SVC_CALLOS = 0x04,
    QRX_MOS_SVC_CALL68K = 0x08,
    QRX_MOS_SVC_CALLQUICK68K = 0x0C,
    QRX_MOS_SVC_CALLDIRECTOS = 0x10,
    QRX_MOS_SVC_CALLDIRECT68K = 0x14,
    QRX_MOS_SVC_SPARE0 = 0x18,
    QRX_MOS_SVC_SPARE1 = 0x1C,
    QRX_MOS_SVC_EXIT = 0x80,   /* LR of the main entry */
    QRX_MOS_SVC_RETURN = 0x84, /* LR of a host-to-guest call */
    QRX_MOS_SVC_STACKRET = 0x88 /* LR of a function NewPPCStackSwap called */
};

/* EmulHandle layout (offsets). */
#define QRX_MOS_EH_D(n) ((uint32_t)(n) * 4u)
#define QRX_MOS_EH_A(n) (32u + (uint32_t)(n) * 4u)
#define QRX_MOS_EH_SIZE 256u

typedef enum {
    QRX_MOS_OK = 0,
    QRX_MOS_ERR_IO,
    QRX_MOS_ERR_FORMAT,     /* not an ELF32 BE PPC relocatable */
    QRX_MOS_ERR_ENCRYPTED,  /* "\x7fMOS" container, see header comment */
    QRX_MOS_ERR_RELOC,
    QRX_MOS_ERR_UNDEFINED,
    QRX_MOS_ERR_MEMORY
} qrx_mos_status_t;

typedef struct {
    uint32_t base;   /* guest address of the section, 0 if not loaded */
    uint32_t size;
    uint32_t type;
    uint32_t flags;
    char name[24];
} qrx_mos_section_t;

typedef struct {
    int used;
    FILE *fp;
    int is_std;          /* stdin/stdout/stderr: never fclose */
    uint32_t guest;      /* guest struct FileHandle */
    int interactive;
    int ungot;           /* UnGetC character, -1 if none */
    char *host;          /* the host path of an opened file (malloc), or NULL */
    int delete_on_close; /* DeleteFile while open: deleted with the last Close */
    int foreign;         /* guest is the program's FileHandle (ACTION_FINDINPUT): not freed */
    char *gname;         /* the full guest name (NameFromFH), malloc, or NULL */
    int past_set;        /* the position lies past the end (past); the stream is at the end */
    int64_t past;
} qrx_mos_file_t;

typedef struct {
    int used;
    uint32_t guest;      /* guest struct FileLock */
    char path[QRX_MOS_PATH];  /* host path */
    char name[QRX_MOS_PATH];  /* guest-visible name (NameFromLock) */
    void *dir;           /* DIR * during ExNext */
    int dir_done;        /* ExNext reached the end: it stays there until the next Examine */
} qrx_mos_lock_t;

typedef struct {
    char name[32];
    char path[QRX_MOS_PATH];
} qrx_mos_assign_t;

#define QRX_MOS_MAX_TASKS 128u   /* BlueFox with working sqlite: over 32 threads (its audio thread was #33) */

enum {
    QRX_MOS_TASK_FREE = 0,
    QRX_MOS_TASK_READY,
    QRX_MOS_TASK_WAIT,     /* signals in sig_wait */
    QRX_MOS_TASK_SEM,      /* semaphore in wait_obj */
    QRX_MOS_TASK_SLEEP,    /* until wake_ms */
    QRX_MOS_TASK_NESTED    /* waits for sig_wait inside a host-to-guest call (qrx_mos_nested_wait) */
};

/* How a blocking HLE call resumes: re-run the call (its result depends on
 * state that changes, e.g. Wait) or return a fixed value (Delay). */
enum {
    QRX_MOS_BLOCK_NONE = 0,
    QRX_MOS_BLOCK_SIGNALS, /* block_arg = mask, call is re-run */
    QRX_MOS_BLOCK_SEM,     /* block_arg = semaphore, call is re-run */
    QRX_MOS_BLOCK_SLEEP    /* block_until = host ms, returns 0 */
};

typedef struct {
    int state;
    qrx_ppc_state_t cpu;
    uint32_t emul, process;
    uint32_t sig_alloc, sig_recvd, sig_wait;
    uint32_t wait_obj;
    uint64_t wake_ms;
    uint32_t stack;      /* heap block of the PPC stack, 0 for the main task */
    uint32_t forbid;
    uint32_t tdnest;     /* QRXOS3: the task's TDNestCnt + 1 of exec's 68k Forbid/Permit */
    uint32_t io_err, cur_dir;
    uint32_t death_task, death_sigs;   /* signalled when the task ends (NP_NotifyOnDeathSigTask) */
    uint32_t msgport;    /* MorphOS's TASKINFOTYPE_TASKMSGPORT, made on the first ask */
} qrx_mos_task_t;

struct qrx_mos;
typedef uint32_t (*qrx_mos_fn)(struct qrx_mos *m);

typedef struct {
    int16_t lvo;         /* negative library vector offset */
    const char *name;
    qrx_mos_fn fn;
    uint8_t sysv;        /* PPC SysV ABI (r3..r10) instead of 68k registers */
} qrx_mos_func_t;

/* SysV arguments of a direct PPC library call. */
#define QRX_R(n) (m->ppc.cpu.gpr[(n)])

typedef struct {
    const char *name;    /* "dos.library" */
    uint16_t version;
    uint16_t revision;
    uint32_t pos_size;   /* bytes of library-private data after the base */
    const qrx_mos_func_t *funcs;
    uint32_t nfuncs;
} qrx_mos_libdef_t;

typedef struct {
    const qrx_mos_libdef_t *def;
    uint32_t base;       /* guest library base */
    uint32_t calls;
    uint32_t unknown;    /* calls of LVOs without an implementation */
} qrx_mos_lib_t;

#define QRX_MOS_HEAP_BINS 152u

typedef struct qrx_mos {
    qrx_ppc_t ppc;
    uint8_t *mem;
    uint32_t mem_size;

    /* Guest layout. */
    uint32_t sysbase;
    /* ciaa/ciab.resource (qrx_mos_os3libs.c): the interrupt of each ICR bit (TA, TB, ALRM, SP, FLG)
     * and the enabled ones; QRXOS3 runs the timer ones at the rate the CIA's timer latch gives */
    uint32_t cia_vec[2][5];
    uint8_t cia_able[2];
    /* the keyboard as the program's windows saw it (RAWKEY): keys down, the last code, qualifiers */
    uint8_t keys[128];
    uint16_t last_key, key_qual;
    /* input.device's handlers (IND_ADDHANDLER: struct Interrupt), highest priority first; QRXOS3
     * calls them with the keys and the mouse of a program that reads the chips */
    uint32_t in_handler[8];
    uint32_t n_in_handlers;
    uint32_t emul;       /* EmulHandle of the (only) task */
    uint32_t process;
    uint32_t cli;
    uint32_t stack_lo, stack_hi;
    uint32_t stack68k;
    uint32_t heap_lo, heap_hi;
    uint32_t free_head;  /* (unused: the bins below) */
    uint32_t heap_used, heap_peak;
    uint32_t brk;        /* bump pointer for permanent HLE objects */

    /* Image. */
    qrx_mos_section_t sec[QRX_MOS_MAX_SECTIONS];
    uint32_t nsec;
    uint32_t entry;
    uint32_t sda_base;
    int has_abox;
    uint32_t relocs;

    /* Libraries. */
    qrx_mos_lib_t libs[QRX_MOS_MAX_LIBS];
    uint32_t nlibs;

    /* DOS. */
    qrx_mos_file_t files[QRX_MOS_MAX_FILES];
    qrx_mos_lock_t locks[QRX_MOS_MAX_LOCKS];
    qrx_mos_assign_t assigns[QRX_MOS_MAX_ASSIGNS];
    uint32_t nassigns;
    uint32_t in_fh, out_fh, err_fh;   /* BPTRs */
    uint32_t cur_dir;                 /* BPTR lock, 0 = launch directory */
    uint32_t io_err;
    char progdir[QRX_MOS_PATH];
    char progname[128];
    char root[QRX_MOS_PATH];          /* host directory for unknown volumes */
    uint32_t argstr;
    uint32_t arglen;
    uint32_t in_args;                 /* QRXOS3: the bytes of the argument line Input()'s buffer still holds */
    uint32_t prog_dir_lock;

    /* Signals of the running task (copied to/from tasks[cur] on a switch). */
    uint32_t sig_alloc;
    uint32_t sig_recvd;

    /* Tasks: each has its own PPC context, EmulHandle, Process and stack in
     * the shared guest space.  Switches happen only at the top level (never
     * inside a host-to-guest callback): at blocking calls and time slices. */
    qrx_mos_task_t tasks[QRX_MOS_MAX_TASKS];
    int cur;
    uint32_t ntasks;     /* live tasks */
    int block;           /* set by an HLE call that must wait (QRX_MOS_BLOCK_*) */
    int jumped;          /* the HLE call set pc, r1, lr itself (NewPPCStackSwap) */
    uint32_t block_arg;
    uint64_t block_until;
    uint32_t forbid;
    uint32_t tdnest_at;  /* QRXOS3: ExecBase's TDNestCnt, kept by 68k Forbid/Permit (0: unused) */
    uint32_t switches;
    uint32_t slice_used; /* instructions of the running slice */
    uint32_t slice_calls;            /* library calls of the running slice */
    uint64_t slice_ms;               /* when the running slice began (host ms) */
    void *gui;           /* qrx_mos_gui.c state */
    void *native;        /* qrx_mos_native.c: libraries loaded from files */
    void *mui;           /* qrx_mos_mui.c state */

    /* Run state. */
    int trace;           /* log every library call to stderr */
    int trace_task, trace_left;   /* QRX_AHI_DEBUG: the calls of one task after it opened ahi.device */
    int cx_popup;        /* QRXOS3 --cx-popup: a commodity broker gets CXCMD_APPEAR when it is activated */
    int wb_start;        /* start as from the Workbench: pr_CLI 0, a WBStartup message on pr_MsgPort */
    int exited;
    uint32_t exit_code;
    uint32_t depth;      /* nested host-to-guest calls */
    int nest_wait;       /* 1 + the task in qrx_mos_nested_wait (the innermost), 0 for none */
    int (*nest_fn)(struct qrx_mos *m, void *arg);   /* ... or what it waits for (qrx_mos_nested_until) */
    void *nest_arg;
    uint64_t nest_until; /* ... and until when (host ms, 0: no time limit) */
    uint64_t insns;
    uint32_t lib_calls;
    char error[256];

    /* Extension (e.g. the AmigaOS 4 layer): magic addresses with a library
     * index >= QRX_MOS_EXT_LIB_FIRST (0xF8000000..0xFFEFFFFF) go to
     * ext_magic, which returns r3; it may set m->block like any HLE call. */
    uint32_t (*ext_magic)(struct qrx_mos *m, uint32_t pc);
    void *ext;
    /* QRXOS4: the main program may end while processes it started run on */
    int keep_tasks;
    int main_ended;
    uint32_t heartbeat_ms;   /* --heartbeat: progress and task dump this often (0: off) */
    int (*idle_pump)(struct qrx_mos *m);   /* a front end's input (QRXOS4 headless): >0 posted something */
    /* QRXOS3's DOS handler bridge (qrx_os3_handler.c): a guest DosList the program adds or removes
     * (AddDosEntry/RemDosEntry), and a message put to a port (PutMsg/ReplyPkt): 1 when it took it */
    void (*hb_dosentry)(struct qrx_mos *m, uint32_t dl, int add);
    int (*hb_put)(struct qrx_mos *m, uint32_t port, uint32_t msg);
    uint32_t hb_devnode;   /* --mount: the handler's guest DeviceNode (in the DosList it walks) */
    void *jit;               /* qrx_ppc_jit64 on m68k64 (QRX OS One 64), else NULL */
    int no_jit;              /* --nojit */
    uint32_t fast_nl_pc;     /* QRXOS4: newlib.library's call window for the door's host (qrx_mos_fast.h) */
    uint16_t fast_nl_slot[16];
    uint32_t fast_ex_pc;     /* QRXOS4: exec's call window, the calls the host does (qrx_mos_fast.h) */
    uint16_t fast_ex_slot[10];       /* (QRX_MOS_FAST_EX) */
    uint32_t fast_ut_pc;             /* QRXOS4: utility's call window: MoveMem, SetMem */
    uint16_t fast_ut_slot[2];        /* (QRX_MOS_FAST_UT) */
    uint32_t fast_gl_pc, fast_gl_n;   /* QRXOS4: mesa.library's call window, the GL calls the host does */
    uint64_t fast_gl_tab, fast_gl_cur, fast_gl_lim;
    int mostrace;            /* --mostrace: print BlueFox's MOSTRACE ring with the heartbeat */
    char tracelib[256];      /* --tracelib: trace only these libraries' calls */
    uint32_t bins[QRX_MOS_HEAP_BINS];   /* the heap's free blocks by size class */
    uint32_t mostrace_at, mostrace_done;
    uint32_t mostrace_off, mostrace_cand[32], mostrace_ncand, mostrace_cand_end; /* its append offset, once found */
    uint64_t next_beat;
    uint64_t deadline_ms;    /* QRXMorphOS --seconds: stop at this qrx_mos_now_ms() (0: none) */

    /* QRXOS3 (qrx_os3.c): the program is classic AmigaOS 68k code. cpu68_run runs the current
     * task's 68k code for up to budget instructions. Its registers live in ppc.cpu (D0-D7 in
     * gpr[16..23], A0-A7 in gpr[24..31], the CCR in cr, gpr[0] marks a library call in progress),
     * so tasks switch as before. A library vector or service reached comes back as QRX_PPC_FAULT
     * with fault_addr == pc in the magic window, the 68k registers copied into the EmulHandle and
     * the return address in lr; the call's result goes to gpr[3] as for PowerPC code. */
    qrx_ppc_status_t (*cpu68_run)(struct qrx_mos *m, uint32_t budget);
    uint32_t call68_a3;   /* A3 when the last host-to-68k call returned (RawDoFmt's PutChProc) */
    uint32_t exit68;   /* a 68k program's return address: JMP to the exit service, readable memory */
    void *cpu68;
    /* first look at every library call (QRXOS3: StackSwap and the other calls whose 68k meaning
     * differs from MorphOS'): returns 1 when it handled the call, its result in *r */
    int (*lib_override)(struct qrx_mos *m, uint32_t libi, int32_t lvo, uint32_t *r);
    /* QRXOS3: the program's time (--seconds) is up; a call that waits for the user (a requester)
     * gives up then. NULL: never */
    int (*time_over)(struct qrx_mos *m);
    /* QRXOS3: 68k code that reached the extension window (library index >= QRX_MOS_EXT_LIB_FIRST, a
     * BOOPSI class' h_Entry of qrx_os3_bridge.c), registers in the EmulHandle; returns D0 */
    uint32_t (*ext68)(struct qrx_mos *m, uint32_t pc);
    /* QRXOS3: audio.device requests on the chips (qrx_os3_audio_io), 0 elsewhere */
    int (*audio_io)(struct qrx_mos *m, uint32_t io, int abort);
    /* input.device PeekQualifier(): buttons a host MUI class saw go down (Piano.mcc), on top of
     * the host's own qualifier */
    uint16_t mouse_qual;
} qrx_mos_t;

/* QRXOS3's 68k registers inside qrx_ppc_state_t (see cpu68_run) */
#define QRX_M68_D(n) (16u + (unsigned)(n))
#define QRX_M68_A(n) (24u + (unsigned)(n))
#define QRX_M68_PENDING 0u

#define QRX_MOS_EXT_LIB_FIRST 0x800u
/* pseudo library index of the BOOPSI dispatcher of MUI proxy objects */
#define QRX_MOS_BOOPSI_LIB 0x7F0u

/* Lifetime. */
qrx_mos_status_t qrx_mos_init(qrx_mos_t *m, uint32_t mem_size);
void qrx_mos_free(qrx_mos_t *m);
/* qrx_mos_rexxbridge.c: ARexx between QRXOS3/QRXMorphOS processes (AROS) */
void qrx_mos_bridge_export(qrx_mos_t *m, uint32_t port);
void qrx_mos_bridge_unexport(qrx_mos_t *m, uint32_t port);
uint32_t qrx_mos_bridge_find(qrx_mos_t *m, const char *name);
int qrx_mos_bridge_put(qrx_mos_t *m, uint32_t port, uint32_t msg);
uint64_t qrx_mos_bridge_pump(qrx_mos_t *m);
void qrx_mos_bridge_close(qrx_mos_t *m);
void qrx_mos_socket_cleanup(qrx_mos_t *m);   /* the program's sockets at its end */
/* exec's PutMsg, GetMsg and ReplyMsg on guest ports, for the bridge */
void qrx_mos_put_msg(qrx_mos_t *m, uint32_t port, uint32_t msg);
uint32_t qrx_mos_get_msg(qrx_mos_t *m, uint32_t port);
void qrx_mos_reply_msg(qrx_mos_t *m, uint32_t msg);

/* Load an executable from a buffer; name is used for PROGDIR:/GetProgramName. */
qrx_mos_status_t qrx_mos_load(qrx_mos_t *m, const uint8_t *data, uint32_t size);
/* Returns non-zero if data looks like an encrypted MorphOS container. */
int qrx_mos_is_encrypted(const uint8_t *data, uint32_t size);
const char *qrx_mos_status_string(qrx_mos_status_t s);

/* Host directory mapped to an Amiga volume or assign ("SYS", "T", ...). */
int qrx_mos_assign(qrx_mos_t *m, const char *name, const char *host_path);

/* Run the loaded program to completion; returns its exit code (or -1 when
 * the guest stopped on a fault, in which case m->error says why). */
int qrx_mos_run(qrx_mos_t *m, const char *args);

/* ---- used by the library modules ------------------------------------ */
uint32_t qrx_mos_rd32(qrx_mos_t *m, uint32_t a);
/* environment switches read once: getenv is a dos.library GetVar on AROS, far too slow for
 * the paths that ask (every recv, every Wait) */
int qrx_mos_env_on(const char *name);
uint16_t qrx_mos_rd16(qrx_mos_t *m, uint32_t a);
uint8_t qrx_mos_rd8(qrx_mos_t *m, uint32_t a);
void qrx_mos_wr32(qrx_mos_t *m, uint32_t a, uint32_t v);
void qrx_mos_wr16(qrx_mos_t *m, uint32_t a, uint16_t v);
void qrx_mos_wr8(qrx_mos_t *m, uint32_t a, uint8_t v);
int qrx_mos_valid(qrx_mos_t *m, uint32_t a, uint32_t len);
/* input.device (qrx_mos_gui.c) and clipboard.device (qrx_mos_iffparse.c): a request handled, 1 */
int qrx_mos_inputdev_io(qrx_mos_t *m, uint32_t io);
int qrx_mos_clipdev_io(qrx_mos_t *m, uint32_t io);
/* Copies a NUL-terminated guest string (truncated to size-1). */
int qrx_mos_str(qrx_mos_t *m, uint32_t a, char *out, uint32_t size);
uint32_t qrx_mos_strlen(qrx_mos_t *m, uint32_t a);
void qrx_mos_put(qrx_mos_t *m, uint32_t a, const void *src, uint32_t len);
void qrx_mos_get(qrx_mos_t *m, uint32_t a, void *dst, uint32_t len);

uint32_t qrx_mos_reg(qrx_mos_t *m, unsigned off);  /* EmulHandle register */
void qrx_mos_setreg(qrx_mos_t *m, unsigned off, uint32_t v);
#define QRX_D(n) qrx_mos_reg(m, QRX_MOS_EH_D(n))
#define QRX_A(n) qrx_mos_reg(m, QRX_MOS_EH_A(n))

/* Guest heap (AllocMem semantics: MEMF_CLEAR = 1 << 16). */
uint32_t qrx_mos_alloc(qrx_mos_t *m, uint32_t size, uint32_t flags);
int qrx_mos_tracefn(const char *name);   /* QRX_MOS_TRACEFN lists it */
/* free heap memory in total, and its largest block */
uint32_t qrx_mos_heap_avail(qrx_mos_t *m, uint32_t *largest);
/* PPC code changed (CacheClearU, a library loaded): forget its translation */
void qrx_mos_jit_flush(qrx_mos_t *m);
/* the PPC code in [addr, addr + len) changed (CacheClearE) */
void qrx_mos_jit_invalidate(qrx_mos_t *m, uint32_t addr, uint32_t len);
/* --stats: what the JIT did */
void qrx_mos_jit_report(qrx_mos_t *m);
/* --jitbench: translations per second of a fixed PPC block */
void qrx_mos_jit_bench(qrx_mos_t *m);
/* every task: state, signals, pc/lr and the stack's return addresses (stderr) */
void qrx_mos_dump_tasks(qrx_mos_t *m);
uint32_t qrx_mos_alloc_abs(qrx_mos_t *m, uint32_t addr, uint32_t size);
void qrx_mos_dealloc(qrx_mos_t *m, uint32_t addr);
uint32_t qrx_mos_alloc_aligned(qrx_mos_t *m, uint32_t size, uint32_t flags, uint32_t align);
uint32_t qrx_mos_alloc_size(qrx_mos_t *m, uint32_t addr);
/* Permanent, never freed (library bases, HLE structures). */
uint32_t qrx_mos_perm(qrx_mos_t *m, uint32_t size, uint32_t align);
/* Guest copy of a host string, permanent. */
uint32_t qrx_mos_perm_str(qrx_mos_t *m, const char *s);

/* Call guest code from the host.  qrx_mos_call_ppc uses the SysV ABI
 * (r3..r10); qrx_mos_call_68k calls a 68k-ABI code pointer with the given
 * register file (D0..D7, A0..A6 in regs[0..14]); only PPC trap stubs are
 * supported.  Both return r3/D0. */
uint32_t qrx_mos_call_ppc(qrx_mos_t *m, uint32_t func, const uint32_t *args,
                          unsigned nargs);
uint32_t qrx_mos_call_68k(qrx_mos_t *m, uint32_t code, const uint32_t regs[15]);
/* Call a struct Hook: h_Entry with A0 = hook, A2 = object, A1 = message. */
uint32_t qrx_mos_call_hook(qrx_mos_t *m, uint32_t hook, uint32_t obj,
                           uint32_t msg);

void qrx_mos_log(qrx_mos_t *m, const char *fmt, ...);
/* Stop the program with a message (m->error). */
void qrx_mos_stop(qrx_mos_t *m, const char *fmt, ...);
/* Call library libi's LVO with the 68k registers in the EmulHandle. */
uint32_t qrx_mos_lib_call(qrx_mos_t *m, uint32_t libi, int32_t lvo);
const qrx_mos_func_t *qrx_mos_direct_func(const char *lib, int32_t lvo);
uint32_t qrx_mos_t_getuptime(qrx_mos_t *m);
const char *qrx_mos_lvo_name(const char *lib, int32_t lvo);

/* Tasks (qrx_mos.c). */
/* Start a task: code is a PPC function or an EmulLibEntry trap; task is an
 * existing struct Task/Process to use (0 = allocate a Process).  Returns
 * the task structure, 0 on failure. */
uint32_t qrx_mos_spawn(qrx_mos_t *m, uint32_t code, uint32_t task,
                       const char *name, uint32_t stack_size, uint32_t sp);
int qrx_mos_task_index(qrx_mos_t *m, uint32_t task);
void qrx_mos_signal(qrx_mos_t *m, uint32_t task, uint32_t sigs);
/* Can the current call block (top level and another task exists)? */
int qrx_mos_can_block(qrx_mos_t *m);
int qrx_mos_nested_wait(qrx_mos_t *m, uint32_t mask);
int qrx_mos_nested_until(qrx_mos_t *m, int (*done)(qrx_mos_t *m, void *arg), void *arg, uint64_t until_ms);
/* End the current task (not the main one) once the HLE call returns. */
void qrx_mos_end_task(qrx_mos_t *m, int index);
uint64_t qrx_mos_now_ms(void);
uint64_t qrx_mos_timers(qrx_mos_t *m);   /* replies due timer requests; next due time or 0 */
void qrx_mos_sem_released(qrx_mos_t *m, uint32_t sem);
int qrx_mos_lib_is_stub(qrx_mos_t *m, const char *name);
uint32_t qrx_mos_find_lib(qrx_mos_t *m, const char *name, uint32_t version);

/* RawDoFmt engine: 68k data stream (16-bit %d unless 'l').  Writes through
 * putc(ctx, ch); returns the data pointer after the last argument. */
uint32_t qrx_mos_rawfmt(qrx_mos_t *m, uint32_t fmt, uint32_t data,
                        void (*putc)(void *ctx, char c), void *ctx);

/* Library tables (qrx_mos_exec.c, qrx_mos_dos.c, qrx_mos_libs.c). */
extern const qrx_mos_libdef_t qrx_mos_exec_lib;
extern const qrx_mos_libdef_t qrx_mos_dos_lib;
extern const qrx_mos_libdef_t qrx_mos_utility_lib;
extern const qrx_mos_libdef_t qrx_mos_intuition_lib;
extern const qrx_mos_libdef_t qrx_mos_graphics_lib;
extern const qrx_mos_libdef_t qrx_mos_locale_lib;
extern const qrx_mos_libdef_t qrx_mos_timer_dev;
extern const qrx_mos_libdef_t qrx_mos_input_hle;
extern const qrx_mos_libdef_t qrx_mos_ahi_dev;
extern const qrx_mos_libdef_t qrx_mos_cybergraphics_lib;
extern const qrx_mos_libdef_t qrx_mos_gadtools_lib;
extern const qrx_mos_libdef_t qrx_mos_diskfont_lib;
/* not implemented yet: they open and report each call (qrx_mos_stubs.c) */
extern const qrx_mos_libdef_t qrx_mos_icon_lib;
extern const qrx_mos_libdef_t qrx_mos_iffparse_lib;
extern const qrx_mos_libdef_t qrx_mos_workbench_lib;
extern const qrx_mos_libdef_t qrx_mos_asl_lib;
extern const qrx_mos_libdef_t qrx_mos_keymap_lib;
extern const qrx_mos_libdef_t qrx_mos_clipboard_lib;
extern const qrx_mos_libdef_t qrx_mos_usergroup_lib;
extern const qrx_mos_libdef_t qrx_mos_tinygl_lib;
extern const qrx_mos_libdef_t qrx_mos_powersdl_lib;
extern const qrx_mos_libdef_t qrx_mos_powersdl_mixer_lib;
extern const qrx_mos_libdef_t qrx_mos_powersdl_image_lib;
extern const qrx_mos_libdef_t qrx_mos_powersdl_ttf_lib;
extern const qrx_mos_libdef_t qrx_mos_powersdl_net_lib;
extern const qrx_mos_libdef_t qrx_mos_sdl2_lib;
extern const qrx_mos_libdef_t qrx_mos_sdl2_image_lib;
extern const qrx_mos_libdef_t qrx_mos_sdl2_mixer_lib;
extern const qrx_mos_libdef_t qrx_mos_sdl2_ttf_lib;
extern const qrx_mos_libdef_t qrx_mos_ixemul_lib;   /* qrx_mos_ixemul.c */
void qrx_mos_ixemul_init(qrx_mos_t *m, uint32_t base, uint32_t index);
extern const qrx_mos_libdef_t qrx_mos_xadmaster_lib;   /* qrx_mos_xad.c */
extern const qrx_mos_libdef_t qrx_mos_xpkmaster_lib;   /* qrx_mos_xad.c */
void qrx_mos_xad_init(qrx_mos_t *m);
extern const qrx_mos_libdef_t qrx_mos_z_lib;
extern const qrx_mos_libdef_t qrx_mos_screennotify_lib;
extern const qrx_mos_libdef_t qrx_mos_random_lib;
extern const qrx_mos_libdef_t qrx_mos_openurl_lib;
extern const qrx_mos_libdef_t qrx_mos_charsets_lib;
extern const qrx_mos_libdef_t qrx_mos_objdata_lib;
extern const qrx_mos_libdef_t qrx_mos_openssl4_lib;
extern const qrx_mos_libdef_t qrx_mos_openssl3_lib;
extern const qrx_mos_libdef_t qrx_mos_multimedia_lib;
/* qrx_mos_reggae.c: Reggae's classes (memory.stream, file.stream, rawaudio.filter, audio.output),
 * their objects (NewObjectA, DoMethod, GetAttr, SetAttrsA, DisposeObject) and audio.output's sound */
extern const qrx_mos_libdef_t qrx_mos_reggae_audio_output_lib;
extern const qrx_mos_libdef_t qrx_mos_reggae_memory_stream_lib;
extern const qrx_mos_libdef_t qrx_mos_reggae_file_stream_lib;
extern const qrx_mos_libdef_t qrx_mos_reggae_rawaudio_lib;
extern const qrx_mos_libdef_t qrx_mos_reggae_rawvideo_lib;
extern const qrx_mos_libdef_t qrx_mos_reggae_file_output_lib;
int qrx_mos_reggae_new(qrx_mos_t *m, const char *cls, uint32_t tags, uint32_t *out);
int qrx_mos_reggae_owns(uint32_t obj);
int qrx_mos_reggae_dispatch(qrx_mos_t *m, uint32_t obj, uint32_t msg, uint32_t *ret);
uint32_t qrx_mos_reggae_getattr(qrx_mos_t *m, uint32_t attr, uint32_t obj, uint32_t store);
uint32_t qrx_mos_reggae_setattrs(qrx_mos_t *m, uint32_t obj, uint32_t tags);
void qrx_mos_reggae_dispose(qrx_mos_t *m, uint32_t obj);
uint32_t qrx_mos_reggae_makeclass(qrx_mos_t *m);
int qrx_mos_reggae_is_class(uint32_t cls);
uint32_t qrx_mos_reggae_newcustom(qrx_mos_t *m, uint32_t cls, uint32_t tags);
uint64_t qrx_mos_reggae_pump(qrx_mos_t *m);
void qrx_mos_reggae_cleanup(qrx_mos_t *m);
extern const qrx_mos_libdef_t qrx_mos_jfif_lib;
extern const qrx_mos_libdef_t qrx_mos_lzma_lib;
extern const qrx_mos_libdef_t qrx_mos_bz2_lib;
extern const qrx_mos_libdef_t qrx_mos_zstd_lib;
extern const qrx_mos_libdef_t qrx_mos_png_lib;
extern const qrx_mos_libdef_t qrx_mos_vorbisfile_lib;
extern const qrx_mos_libdef_t qrx_mos_fluidsynth_lib;
extern const qrx_mos_libdef_t qrx_mos_ttengine_lib;
extern const qrx_mos_libdef_t qrx_mos_layers_lib;
extern const qrx_mos_libdef_t qrx_mos_amigaguide_lib;
extern const qrx_mos_libdef_t qrx_mos_mathieeedoubbas_lib;   /* qrx_mos_math.c */
extern const qrx_mos_libdef_t qrx_mos_mathieeedoubtrans_lib;
extern const qrx_mos_libdef_t qrx_mos_mathieeesingbas_lib;
extern const qrx_mos_libdef_t qrx_mos_mathieeesingtrans_lib;
extern const qrx_mos_libdef_t qrx_mos_mathffp_lib;            /* Motorola FFP (qrx_mos_math.c) */
extern const qrx_mos_libdef_t qrx_mos_mathtrans_lib;
extern const qrx_mos_libdef_t qrx_mos_reqtools_lib;         /* qrx_mos_os3libs.c */
void qrx_mos_input_devices(qrx_mos_t *m);
void qrx_mos_reqtools_init(qrx_mos_t *m);
extern const qrx_mos_libdef_t qrx_mos_rexxsyslib_lib;    /* qrx_mos_os3libs.c */
extern const qrx_mos_libdef_t qrx_mos_ciaa_res, qrx_mos_ciab_res;   /* qrx_mos_os3libs.c */
extern const qrx_mos_libdef_t qrx_mos_maggie_lib;   /* qrx_os3_maggie.c: the Vampire's 3D library */
void qrx_os3_maggie_reset(void);
/* qrx_mos_ahi.c: raw 48 kHz stereo frames ((left << 16) | right) into the board's audio ring */
int qrx_mos_ahi_raw_queued(void);
uint32_t qrx_mos_ahi_raw_push(const uint32_t *f, uint32_t n);
/* qrx_os3_audio.c: Paula and Arne, mixed into the ring as time goes by */
void qrx_os3_audio_tick(qrx_mos_t *m);
void qrx_os3_audio_regs(qrx_mos_t *m);   /* DMACON written: channels start or stop */
unsigned qrx_os3_intena(void);
void qrx_os3_intreq(qrx_mos_t *m, unsigned bits);
unsigned qrx_os3_audio_irq(void);         /* AUD0-3 interrupts due (bits 0-3), taken */
int qrx_os3_audio_io(qrx_mos_t *m, uint32_t io, int abort);   /* audio.device CMD_WRITE on Paula */
extern const qrx_mos_libdef_t qrx_mos_commodities_lib;
extern const qrx_mos_libdef_t qrx_mos_expansion_lib;
extern const qrx_mos_libdef_t qrx_mos_lowlevel_lib;
extern const qrx_mos_libdef_t qrx_mos_nonvolatile_lib;
extern const qrx_mos_libdef_t qrx_mos_version_lib;
extern const qrx_mos_libdef_t qrx_mos_console_dev;
extern const qrx_mos_libdef_t qrx_mos_bsdsocket_lib;


/* Windows (qrx_mos_gui.c): real AROS windows in QRX OS One, none elsewhere. */
int qrx_mos_gui_active(qrx_mos_t *m);      /* windows are open */
int qrx_mos_gui_pump(qrx_mos_t *m);        /* AROS IDCMP -> guest ports */
void qrx_mos_gui_saga(qrx_mos_t *m, uint32_t fb, unsigned gfxmode, int32_t modulo);
void qrx_mos_gui_argb(qrx_mos_t *m, const uint8_t *buf, uint32_t w, uint32_t h);
uint32_t qrx_mos_gui_bitmap_argb(qrx_mos_t *m, uint32_t argb, uint32_t w, uint32_t h);
int qrx_mos_gui_post(qrx_mos_t *m, uint32_t gwin, uint32_t cls, uint16_t code, const uint32_t *tags, unsigned n);   /* QRXOS3: a datatype picture as a graphics bitmap */
void qrx_mos_gui_bitmap_free(qrx_mos_t *m, uint32_t gbm);   /* QRXOS3: the copper display */
/* QRXOS3: the next key (RAWKEY code, -1: none; take 0 only looks) and the mouse buttons (bit 0 left,
 * bit 1 right) for a program that reads the chips */
int qrx_mos_gui_chip_key(qrx_mos_t *m, unsigned *buttons, int take);
void qrx_mos_gui_chip_mouse(int *dx, int *dy);   /* and the mouse's movement since the last look */
int qrx_os3_ocs_frame(qrx_mos_t *m, const uint8_t **buf, uint32_t *w, uint32_t *h);
void qrx_mos_gui_planar(qrx_mos_t *m);   /* QRXOS3: planar screens the program writes itself */   /* QRXOS3: SAGA's chunky display */
int qrx_mos_gui_wait(qrx_mos_t *m);
void qrx_mos_gui_peek_foreign(qrx_mos_t *m);   /* (debugging) messages at Zune's window ports */        /* block for window events or CTRL-C */
int qrx_mos_gui_reply(qrx_mos_t *m, uint32_t msg); /* ReplyMsg of a copied IntuiMessage */
void qrx_mos_gui_cleanup(qrx_mos_t *m);
/* guest mirrors of host objects the MUI layer hands to custom classes
 * (only in QRX OS One, where there is a display) */
uint32_t qrx_mos_gui_font(qrx_mos_t *m, void *textfont);
uint32_t qrx_mos_gui_screen(qrx_mos_t *m, void *screen);
uint32_t qrx_mos_gui_rastport(qrx_mos_t *m, void *rastport);
uint32_t qrx_mos_gui_window(qrx_mos_t *m, void *window);
/* a window's IDCMP messages to another guest port (ReAction's WINDOW_SharedPort) */
void qrx_mos_gui_window_port(qrx_mos_t *m, uint32_t guest_window, uint32_t port);
uint32_t qrx_mos_gui_drawinfo(qrx_mos_t *m, void *drawinfo);
void qrx_mos_gui_forget(qrx_mos_t *m, void *host);
/* the host object behind a guest mirror (0 window, 1 screen, 2 font), or NULL */
void *qrx_mos_gui_host_of(qrx_mos_t *m, uint32_t guest, int kind);
void *qrx_mos_gui_host_rp(qrx_mos_t *m, uint32_t grp);   /* struct RastPort * */

/* MUI and BOOPSI (qrx_mos_mui.c). */
extern const qrx_mos_libdef_t qrx_mos_muimaster_lib;
extern const qrx_mos_libdef_t qrx_mos_zunemcc_lib;
uint32_t qrx_mos_mui_mcc_open(qrx_mos_t *m, const char *path, uint32_t version);
uint32_t qrx_mos_mui_process_entry(qrx_mos_t *m);   /* a Process.mui task's start */

/* Native MorphOS PPC libraries from files (qrx_mos_native.c). */
uint32_t qrx_mos_native_open(qrx_mos_t *m, const char *name, uint32_t version);
void qrx_mos_native_close(qrx_mos_t *m, uint32_t base);
int qrx_mos_native_is(qrx_mos_t *m, uint32_t base);
int qrx_mos_native_call(qrx_mos_t *m, uint32_t base, int32_t lvo, uint32_t *result);
void qrx_mos_native_free(qrx_mos_t *m);
int qrx_mos_host_path(qrx_mos_t *m, const char *amiga, char *out, size_t size);
uint32_t qrx_mos_boopsi_dispatch(qrx_mos_t *m, uint32_t cls, uint32_t obj, uint32_t msg);
/* qrx_mos_datatypes.c: picture objects of NewDTObjectA */
int qrx_mos_dtpic_owns(uint32_t obj);
int qrx_mos_dtpic_dispatch(qrx_mos_t *m, uint32_t obj, uint32_t msg, uint32_t *r);
uint32_t qrx_mos_dtpic_getattr(qrx_mos_t *m, uint32_t id, uint32_t obj, uint32_t store);
void qrx_mos_dtpic_dispose(qrx_mos_t *m, uint32_t obj);
uint32_t qrx_mos_boopsi_newobject(qrx_mos_t *m);
uint32_t qrx_mos_boopsi_dispose(qrx_mos_t *m);
uint32_t qrx_mos_boopsi_setattrs(qrx_mos_t *m);
uint32_t qrx_mos_boopsi_getattr(qrx_mos_t *m);
uint32_t qrx_mos_mui_sigmask(qrx_mos_t *m);  /* host signals the MUI programs wait for */
int64_t qrx_mos_mui_timer_ms(qrx_mos_t *m);   /* next MUI timer input handler: ms, -1 none */
void qrx_mos_mui_timer_wake(qrx_mos_t *m);
void qrx_mos_mui_got(qrx_mos_t *m, uint32_t got);
int qrx_mos_mui_poll(qrx_mos_t *m);         /* Zune's signals without blocking: >0 when some came */
int qrx_mos_mui_active(qrx_mos_t *m);
void qrx_mos_mui_cleanup(qrx_mos_t *m);
extern const qrx_mos_libdef_t *const qrx_mos_libraries[];
extern const uint32_t qrx_mos_nlibraries;
/* more libraries a front end adds after the list (QRXOS3's class libraries), set before qrx_mos_init */
extern const qrx_mos_libdef_t *qrx_mos_extra_libraries[QRX_MOS_MAX_EXTRA];
extern uint32_t qrx_mos_nextra;

/* DOS setup hooks (qrx_mos_dos.c). */
void qrx_mos_dos_init(qrx_mos_t *m);
/* a shared lock on an Amiga path (PROGDIR:...), 0 if it is not there */
uint32_t qrx_mos_dos_lock_path(qrx_mos_t *m, const char *name);
const char *qrx_mos_dos_lock_host(qrx_mos_t *m, uint32_t bptr);
extern const qrx_mos_libdef_t qrx_mos_datatypes_lib;
int qrx_mos_dos_packet(qrx_mos_t *m, uint32_t port, uint32_t msg);
uint32_t qrx_mos_dos_open_host(qrx_mos_t *m, const char *host, uint32_t pos);
/* the host path of an Amiga path, as dos.library resolves it (1 if it could) */
int qrx_mos_dos_host_path(qrx_mos_t *m, const char *amiga, char *out, size_t size);
/* qrx_mos_gui.c: a public screen name as QRX OS One 64 has it ("Workbench" -> the default, NULL) */
const char *qrx_mos_pubscreen_name(const char *name);
void qrx_mos_dos_cleanup(qrx_mos_t *m);
/* Program path on the host: sets PROGDIR:, the task and command name. */
void qrx_mos_set_program(qrx_mos_t *m, const char *host_path);

void qrx_mos_sync_tb(void);
void qrx_mos_copy(void *dst, const void *src, size_t n);
void qrx_mos_dump_timers(qrx_mos_t *m);
void qrx_mos_reply_io(qrx_mos_t *m, uint32_t io);
/* ahi.device (qrx_mos_ahi.c) */
uint64_t qrx_mos_ahi_pump(qrx_mos_t *m);
int qrx_mos_ahi_begin(qrx_mos_t *m, uint32_t io);
int qrx_mos_ahi_pending(qrx_mos_t *m, uint32_t io);
int qrx_mos_ahi_abort(qrx_mos_t *m, uint32_t io);
void qrx_mos_ahi_close(qrx_mos_t *m, uint32_t io);
int qrx_mos_ahi_board(void);
extern unsigned long qrx_mos_ahi_frames;

struct Region;
struct Region *qrx_mos_take_region(qrx_mos_t *m, uint32_t gr);

/* asl.library's requesters, also muimaster's MUI_AllocAslRequest/AslRequest/FreeAslRequest */
uint32_t qrx_mos_asl_alloc_req(qrx_mos_t *m);
uint32_t qrx_mos_asl_request(qrx_mos_t *m);
uint32_t qrx_mos_asl_free_req(qrx_mos_t *m);

#endif
