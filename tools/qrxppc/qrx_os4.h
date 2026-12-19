/*
 * QRXOS4 - run AmigaOS 4 PowerPC programs next to native ones (HLE, like QRXMorphOS).
 *
 * An AmigaOS 4 program is an ELF32 big-endian PowerPC executable linked with retained relocations
 * (ld -q): QRXOS4 loads its PT_LOAD segments as one block anywhere in the guest address space and
 * moves the absolute relocations by the load offset, as AmigaOS' elf.library does.
 *
 * The program sees an ExecBase whose MainInterface (offset 632) is IExec. Every AmigaOS 4 call goes
 * through an interface: a 60-byte struct InterfaceData followed by the method pointers, the
 * interface itself passed as the first argument (r3, SysV). Each method pointer of an interface
 * QRXOS4 hands out points into the reserved address window above guest memory
 * (QRX_OS4_MAGIC(interface, slot)); executing there faults, and the fault names the method.
 *
 * A method is handled by
 *   1. a QRXOS4 function of its own (Obtain, GetInterface, AllocVecTags, newlib's C functions...),
 *   2. else, when the SDK names its classic 68k slot and argument registers, the QRXMorphOS HLE
 *      function of that library vector, with the SysV arguments put into the 68k registers,
 *   3. else it is logged as not implemented and returns 0.
 * The method tables come from the SDK at build time (gen_os4.py), not from AmigaOS binaries.
 */
#ifndef QRX_OS4_H
#define QRX_OS4_H

#include <stdint.h>

#include "qrx_mos.h"

/* Interface methods live at magic library indexes 0x800 and up (QRXMorphOS stays below). */
#define QRX_OS4_MAGIC_FIRST 0x800u
#define QRX_OS4_MAGIC(iface, slot) \
    (QRX_MOS_MAGIC_BASE | ((QRX_OS4_MAGIC_FIRST + (uint32_t)(iface)) << 16) | ((uint32_t)(slot) * 4u))
#define QRX_OS4_MAX_IFACES 0x700u   /* up to 0xF00: below the service window at 0xFFF00000 */

#define QRX_OS4_IFACE_DATA 60u      /* sizeof(struct InterfaceData) */
#define QRX_OS4_EXEC_MAININTERFACE 632u

typedef struct {
    const char *name;
    int16_t lvo;          /* the classic library vector (negative), 0 none */
    uint8_t nargs;
    uint8_t varargs;
    uint8_t regs[12];     /* 0-7 D0-D7, 8-15 A0-A7, 0xFF none */
} qrx_os4_method_t;

typedef struct {
    const char *lib;      /* "exec" */
    const char *iface;    /* "main" */
    const char *openname; /* "exec.library" */
    uint16_t bias;
    uint16_t nmethods;
    const qrx_os4_method_t *m;
} qrx_os4_ifacedef_t;

typedef struct {
    uint16_t offset;      /* byte offset in newlib.library's main interface */
    const char *name;
} qrx_os4_newlibfn_t;

struct qrx_os4;
typedef uint32_t (*qrx_os4_fn)(qrx_mos_t *m, struct qrx_os4 *o);

typedef struct {
    uint32_t guest;       /* the interface in guest memory */
    int def;              /* index in the generated table, -1 for newlib's */
    int mos_lib;          /* QRXMorphOS library index of the interface's library, -1 none */
    uint32_t libbase;
    uint16_t nslots;
    const char *name;     /* "exec.main" */
} qrx_os4_iface_t;

#define QRX_OS4_MAX_FILES 64u

typedef struct qrx_os4 {
    qrx_os4_iface_t ifaces[256];
    uint32_t nifaces;
    uint32_t newlib_base;      /* fake library base of newlib.library */
    uint32_t reent;            /* struct _reent of the (only) task */
    uint32_t files[QRX_OS4_MAX_FILES];   /* guest FILE of each host FILE, 0 free */
    void *hostfp[QRX_OS4_MAX_FILES];
    uint32_t calls, unknown;
    uint32_t atexit_fn[32];
    uint32_t natexit;
    uint32_t image, image_size, delta;
    uint32_t ctors, dtors;     /* the image's .ctors and .dtors sections, 0 none */
    uint32_t dyn_entry;        /* a dynamically linked program's _start */
    uint32_t after_main;       /* the service main returns to (newlib start) */
    uint32_t start_lr, start_dtors;
} qrx_os4_t;

/* Loads an AmigaOS 4 executable into m (initialised with qrx_mos_init) and sets up the
 * interfaces; qrx_mos_run then starts it. Returns QRX_MOS_OK or an error with m->error set. */
qrx_mos_status_t qrx_os4_load(qrx_mos_t *m, qrx_os4_t *o, const uint8_t *data, uint32_t size);
/* 1 if data is an AmigaOS 4 executable (ELF32 BE PPC ET_EXEC with __amigaos4__ or _start). */
int qrx_os4_is_os4(const uint8_t *data, uint32_t size);

/* Opens a library and its interface as the program would (OpenLibrary + GetInterface). */
uint32_t qrx_os4_open(qrx_mos_t *m, qrx_os4_t *o, const char *lib, const char *iface, uint32_t *base);

/* SysV argument n of the current call (0 = r3, the interface), and the variable tag arguments
 * of an interface method, copied into guest memory (free with qrx_mos_dealloc); n is unused,
 * the variable arguments are always in the caller's parameter area. */
uint32_t qrx_os4_arg(qrx_mos_t *m, unsigned n);
uint32_t qrx_os4_tags(qrx_mos_t *m, unsigned n);
/* The variable arguments of an interface method (linearvarargs): their array in guest memory. */
uint32_t qrx_os4_varargs(qrx_mos_t *m);
uint32_t qrx_os4_tag_value(qrx_mos_t *m, uint32_t list, uint32_t tag, uint32_t def);

/* A QRXMorphOS library vector by library name: d holds D0-D7, a A0-A5, 0xFFFFFFFF leaves one. */
uint32_t qrx_os4_mos_call(qrx_mos_t *m, const char *lib, int32_t lvo, const uint32_t d[8], const uint32_t a[6]);
int qrx_os4_in_image(uint32_t a);
uint32_t qrx_os4_bsd_call(qrx_mos_t *m, const char *name, const uint32_t *args, int *found);

/* dos.library methods AmigaOS 4 added (qrx_os4_dos.c): 1 if handled, result in *r. */
int qrx_os4_dos_method(qrx_mos_t *m, struct qrx_os4 *o, const char *name, uint32_t *r);

/* Picasso96API, datatypes pictures and their bitmaps in graphics/intuition (qrx_os4_gfx.c):
 * 1 if handled, result in *r. */
int qrx_os4_gfx_method(qrx_mos_t *m, struct qrx_os4 *o, const char *lib, const char *name, uint32_t *r);
/* a BitMap at `bm` is not (any longer) a soft bitmap: graphics freed one there and gave the address out again */
void qrx_os4_gfx_forget(uint32_t bm);

/* BOOPSI (qrx_os4_boopsi.c): the system classes' h_Entry are entry0 + 4 * n. */
void qrx_os4_boopsi_init(qrx_mos_t *m, struct qrx_os4 *o, uint32_t entry0);
uint32_t qrx_os4_boopsi_entry(qrx_mos_t *m, struct qrx_os4 *o, uint32_t slot);
int qrx_os4_boopsi_method(qrx_mos_t *m, struct qrx_os4 *o, const char *name, uint32_t *r);
/* The whole file through QRXMorphOS' dos.library (malloc'ed), and a PowerPC "li r3,0; blr". */
uint8_t *qrx_os4_read_all(qrx_mos_t *m, const char *path, uint32_t *len);
int32_t qrx_os4_system(qrx_mos_t *m, const char *cmd, int async, uint32_t outfh);   /* qrx_os4_system.c */
extern const char *qrx_os4_log_path;   /* --log of QRXOS4 (qrx-os4.c), for the programs it starts */
uint32_t qrx_os4_ret0_stub(qrx_mos_t *m);
/* Dynamically linked programs (qrx_os4_dyn.c): 1 if data has a PT_INTERP; load links the program
 * and its shared objects and runs their init functions; *entry and *sda for the program. */
int qrx_os4_dyn_is_dynamic(const uint8_t *data, uint32_t size);
qrx_mos_status_t qrx_os4_dyn_load(qrx_mos_t *m, struct qrx_os4 *o, const uint8_t *data, uint32_t size,
                                  uint32_t *entry, uint32_t *sda);
void qrx_os4_dyn_init(qrx_mos_t *m, struct qrx_os4 *o);
uint32_t qrx_os4_seg_entry(qrx_mos_t *m, uint32_t bptr, uint32_t *sda);
uint32_t qrx_os4_mui_method(qrx_mos_t *m, struct qrx_os4 *o, uint32_t slot);
uint32_t qrx_os4_mui_bridge(qrx_mos_t *m, struct qrx_os4 *o, uint32_t slot);   /* QRX OS One: on Zune */
/* qrx_os4_mesa.c: mesa.library on QRX OS One's GL door (QRX_OS4_MESA builds in QRX OS One 64) */
int qrx_os4_mesa_available(void);
uint32_t qrx_os4_mesa_method(qrx_mos_t *m, uint32_t iface, uint32_t slot);
unsigned qrx_os4_mesa_nslots(void);
/* the door's host writes the simple GL calls of that interface's window into the GL stream */
void qrx_os4_mesa_fast_setup(qrx_mos_t *m, uint32_t window);
uint32_t qrx_os4_call_hook(qrx_mos_t *m, uint32_t hook, uint32_t obj, uint32_t msg);
/* ReAction (qrx_os4_reaction.c) on the BOOPSI of qrx_os4_boopsi.c */
uint32_t qrx_os4_boopsi_rclass(qrx_mos_t *m, const char *id, int super, int rkind);
int qrx_os4_boopsi_rkind(uint32_t cl);
int qrx_os4_boopsi_known_class(uint32_t cl);   /* a class of qrx_os4_boopsi.c (QRXOS3's bridge) */
int qrx_os4_boopsi_public(qrx_mos_t *m, uint32_t id);   /* a public class of that name */
uint32_t qrx_os4_boopsi_super(qrx_mos_t *m, qrx_os4_t *o, uint32_t cl, uint32_t obj, uint32_t msg);
uint32_t qrx_os4_boopsi_do(qrx_mos_t *m, qrx_os4_t *o, uint32_t obj, uint32_t msg);
int qrx_os4_boopsi_is_obj(uint32_t obj);
uint32_t qrx_os4_boopsi_picdt_class(void);
uint32_t qrx_os4_boopsi_new(qrx_mos_t *m, struct qrx_os4 *o, uint32_t cl, uint32_t tags);
void qrx_os4_boopsi_dispose(qrx_mos_t *m, struct qrx_os4 *o, uint32_t obj);
extern uint32_t (*qrx_os4_picdt_hook)(qrx_mos_t *m, struct qrx_os4 *o, uint32_t cl, uint32_t obj, uint32_t msg);
/* QRXOS3: NewDTObjectA through a 68k picture datatype (qrx_os3_dt68.c) when the built-in decoders cannot */
extern uint32_t (*qrx_os4_dt68_hook)(qrx_mos_t *m, struct qrx_os4 *o, uint32_t name, uint32_t tags);
extern uint32_t (*qrx_os4_dt68_obtain_hook)(qrx_mos_t *m, struct qrx_os4 *o, uint32_t type, uint32_t handle, uint32_t attrs);
uint32_t qrx_os4_dt_from_argb(qrx_mos_t *m, const uint8_t *argb, uint32_t w, uint32_t h, int alpha);
int qrx_os4_boopsi_base(qrx_mos_t *m, uint32_t obj);   /* 1 gadgetclass, 2 imageclass, 3 ReAction's */
/* the GadgetInfo of a ReAction window (its struct Window), for the program's own gadget classes */
uint32_t qrx_os4_reaction_gi(qrx_mos_t *m, struct qrx_os4 *o, uint32_t win);
uint32_t qrx_os4_reaction_dispatch(qrx_mos_t *m, qrx_os4_t *o, int kind, uint32_t cl, uint32_t obj, uint32_t msg);
void qrx_os4_reaction_init(qrx_mos_t *m);
uint32_t qrx_os4_pthreads_method(qrx_mos_t *m, qrx_os4_t *o, int sched, uint32_t slot, uint32_t tramp);
uint32_t qrx_os4_pthreads_slots(void);
int qrx_os4_reaction_known(const char *name);
int qrx_os4_reaction_method(qrx_mos_t *m, qrx_os4_t *o, const char *lib, const char *name, uint32_t *r);
int qrx_os4_font_method(qrx_mos_t *m, const char *name, uint32_t *r);
int qrx_os4_font_text(qrx_mos_t *m, uint32_t gtf, const uint8_t *s, unsigned n, unsigned style,
                      uint8_t **mask, unsigned *w, unsigned *h, unsigned *base);   /* qrx_os4_font.c: outline fonts */
unsigned qrx_os4_font_length(qrx_mos_t *m, uint32_t gtf, const uint8_t *s, unsigned n, unsigned style);
void qrx_os4_argb_to_rp(qrx_mos_t *m, uint32_t argb, uint32_t mod, uint32_t rp, int32_t dx, int32_t dy,
                        uint32_t w, uint32_t h);
int qrx_os4_intuition_call(qrx_mos_t *m, qrx_os4_t *o, const char *name, int32_t lvo, const uint32_t args[6],
                           uint32_t *r);

/* newlib.library (qrx_os4_newlib.c): the C function at this byte offset, 0 when unknown. */
uint32_t qrx_os4_newlib_call(qrx_mos_t *m, qrx_os4_t *o, uint32_t offset, const char *name,
                             int *handled);
void qrx_os4_newlib_init(qrx_mos_t *m, qrx_os4_t *o);
uint32_t qrx_os4_newlib_after_main(qrx_mos_t *m, qrx_os4_t *o);
/* A PowerPC stub "lr = lr; ctr = target; bctr" (the arguments in r3-r10 stay). */
uint32_t qrx_os4_jump_stub(qrx_mos_t *m, uint32_t lr, uint32_t target);
/* Starts the program as newlib.library does: argc/argv from the argument line, DOSBase and
 * IDOS stored where asked (0 none), constructors, main(argc, argv), atexit functions and
 * destructors. ctors and dtors are { 0 or -1, functions..., 0 } lists, 0 none. */
uint32_t qrx_os4_newlib_start(qrx_mos_t *m, qrx_os4_t *o, uint32_t line, uint32_t len, uint32_t dosdst,
                              uint32_t idosdst, uint32_t mainfn, uint32_t ctors, uint32_t dtors);

#endif
