/*
 * QRXOS3 --mount: an AmigaOS 3.x file system handler (a 68k DOS handler such as AmiNFSv3's
 * L:nfs-handler) as a real AROS device in QRX OS One 64.
 *
 * QRXOS3 loads the handler like a program and starts it the way AmigaOS' Mount does: the startup
 * packet (dp_Arg1 the device name, dp_Arg2 dn_Startup, dp_Arg3 the DeviceNode) waits on its
 * pr_MsgPort, and the DeviceNode it gets carries the DOSDriver's Startup string as a BSTR. On the
 * AROS side this process adds a device (DLT_DEVICE) whose dol_Task is a native port of its own.
 * AROS' DOS sends its packets there (64-bit: SIPTR arguments, native FileLocks, FileHandles,
 * FileInfoBlocks); each is copied into a 32-bit StandardPacket in the guest memory and put to the
 * handler's port, one at a time. The handler's ReplyPkt to the bridge's guest port comes back here:
 * the results go into the native packet (and its FileInfoBlock, InfoData, read buffer...) and AROS
 * gets its reply.
 *
 *   - locks: a guest lock (BPTR in the guest) gets a native FileLock with fl_Key = the guest BPTR,
 *     fl_Task = the device's port, fl_Volume = the native volume. ACTION_FREE_LOCK frees both.
 *   - files: the native FileHandle's fh_Arg1 is the guest FileHandle's address; the guest's own
 *     fh_Arg1 goes to the handler. ACTION_END frees the guest one.
 *   - volumes: the handler's AddDosEntry of its DLT_VOLUME adds a native volume (same name,
 *     dol_Task the device's port), RemDosEntry takes it away again.
 *   - names: AROS_FAST_BSTR on m68k64, so the names in the packets are C strings; the guest gets BSTRs.
 *   - unknown actions (ExAll, notification...) are answered ERROR_ACTION_NOT_KNOWN here; AROS' DOS
 *     then does ExAll with ExNext itself.
 *
 * The handler ends after ACTION_DIE (C:NFSDismount, or CTRL-C to this process); the device goes
 * with it. On the host (no AROS) there is nothing to mount: --mount is refused.
 */
#include "qrx_os3.h"

/* the program's name in the messages: QRXMorphOS sets its own (qrx-mos.c) */
const char *qrx_hb_prog = "QRXOS3";

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#ifndef MEMF_CLEAR
#define MEMF_CLEAR (1u << 16)
#endif

#ifdef __AROS__
#include <exec/ports.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/filehandler.h>
#include <proto/exec.h>
#include <proto/dos.h>

#define HB_QUEUE 64
#define HB_TEMP 8

static struct {
    int on;
    struct MsgPort *port;          /* the device's port: AROS' packets come here */
    struct DosList *dev, *vol;
    uint32_t gvol;                 /* the handler's volume DosList (guest) */
    uint32_t gport;                /* the guest port the handler replies to */
    uint32_t gsp;                  /* the guest StandardPacket (68 bytes) */
    uint32_t gdn;                  /* the guest DeviceNode */
    int busy;                      /* a packet is with the handler */
    int startup;                   /* the startup packet is with the handler */
    int dead;                      /* the handler ended (or refused to start) */
    struct DosPacket *cur;         /* the native packet in the guest */
    struct DosPacket *queue[HB_QUEUE];
    int qn;
    uint32_t temp[HB_TEMP];        /* guest memory of the current packet: freed with its reply */
    int ntemp;
    uint32_t gfh;                  /* a new guest FileHandle (FINDINPUT...) */
    char devname[64];
    int log;                       /* QRX_OS3_MOUNTLOG: every packet */
} hb;

/* where the handler takes its packets: the port it put into dn_Task after the startup packet
 * (NG-nfs-handler's own port), else its process' pr_MsgPort (AmiNFSv3) */
static uint32_t hb_target(qrx_mos_t *m)
{
    uint32_t t = hb.gdn ? RD32(hb.gdn + 8) : 0;
    return t && qrx_mos_valid(m, t, 34) ? t : m->process + 92;
}

static uint32_t temp(qrx_mos_t *m, uint32_t size)
{
    uint32_t a = qrx_mos_alloc_aligned(m, size ? size : 4u, MEMF_CLEAR, 4);
    if (a && hb.ntemp < HB_TEMP)
        hb.temp[hb.ntemp++] = a;
    return a;
}

static uint32_t g_bstr_c(qrx_mos_t *m, const char *s, int perm);

/* a name of AROS' packets as a guest BSTR. m68k64 has AROS_FAST_BSTR: the names in the packets are
 * C strings (a FileInfoBlock's still comes back as a BSTR, as from every handler) */
static uint32_t g_bstr(qrx_mos_t *m, SIPTR b)
{
    const char *s = (const char *)b;
    if (!s)
        return 0;
    if (hb.log)
        qrx_mos_log(m, "mount:   name \"%s\"", s);
    return g_bstr_c(m, s, 0);
}

static uint32_t g_bstr_c(qrx_mos_t *m, const char *s, int perm)
{
    size_t n = strnlen(s, 255);
    uint32_t g = perm ? qrx_mos_alloc_aligned(m, (uint32_t)n + 2u, MEMF_CLEAR, 4) : temp(m, (uint32_t)n + 2u);
    if (!g)
        return 0;
    qrx_mos_wr8(m, g, (uint8_t)n);
    qrx_mos_put(m, g + 1, s, (uint32_t)n);
    return g >> 2;
}

/* a native lock as the guest's: its fl_Key (0 for the root, and for another handler's lock) */
static uint32_t g_lock(SIPTR l)
{
    struct FileLock *fl = (struct FileLock *)BADDR((BPTR)l);
    if (!fl || fl->fl_Task != hb.port)
        return 0;
    return (uint32_t)fl->fl_Key;
}

/* a guest lock the handler returned, as a native FileLock */
static SIPTR n_lock(qrx_mos_t *m, uint32_t g)
{
    struct FileLock *fl;
    if (!g)
        return 0;
    fl = AllocVec(sizeof(*fl), MEMF_PUBLIC | MEMF_CLEAR);
    if (!fl)
        return 0;
    fl->fl_Key = g;
    fl->fl_Access = (LONG)RD32((g << 2) + 8u);
    fl->fl_Task = hb.port;
    fl->fl_Volume = MKBADDR(hb.vol);
    return (SIPTR)MKBADDR(fl);
}

/* the guest FileHandle behind a native fh_Arg1, and the guest's own fh_Arg1 (offset 36) */
static uint32_t g_fharg(qrx_mos_t *m, SIPTR a)
{
    uint32_t gfh = (uint32_t)a;
    if (!gfh || !qrx_mos_valid(m, gfh, 44))
        return 0;
    return RD32(gfh + 36);
}

/* FileInfoBlock (68k): fib_DiskKey 0, fib_DirEntryType 4, fib_FileName 8 (108), fib_Protection 116,
 * fib_EntryType 120, fib_Size 124, fib_NumBlocks 128, fib_Date 132 (12), fib_Comment 144 (80),
 * fib_OwnerUID 224, fib_OwnerGID 226: 260 bytes */
static void fib_to_guest(qrx_mos_t *m, struct FileInfoBlock *f, uint32_t g)
{
    size_t n;
    WR32(g, (uint32_t)f->fib_DiskKey);
    WR32(g + 4, (uint32_t)f->fib_DirEntryType);
    /* AROS' Examine made the names C strings: the handler's are BSTRs */
    n = strnlen((const char *)f->fib_FileName, 106);
    qrx_mos_wr8(m, g + 8, (uint8_t)n);
    qrx_mos_put(m, g + 9, f->fib_FileName, (uint32_t)n);
    WR32(g + 116, (uint32_t)f->fib_Protection);
    WR32(g + 120, (uint32_t)f->fib_EntryType);
    WR32(g + 124, (uint32_t)f->fib_Size);
    WR32(g + 128, (uint32_t)f->fib_NumBlocks);
    WR32(g + 132, (uint32_t)f->fib_Date.ds_Days);
    WR32(g + 136, (uint32_t)f->fib_Date.ds_Minute);
    WR32(g + 140, (uint32_t)f->fib_Date.ds_Tick);
    n = strnlen((const char *)f->fib_Comment, 78);
    qrx_mos_wr8(m, g + 144, (uint8_t)n);
    qrx_mos_put(m, g + 145, f->fib_Comment, (uint32_t)n);
}

static void fib_from_guest(qrx_mos_t *m, uint32_t g, struct FileInfoBlock *f)
{
    uint32_t n;
    f->fib_DiskKey = RD32(g);
    f->fib_DirEntryType = (LONG)RD32(g + 4);
    n = qrx_mos_rd8(m, g + 8);
    if (n > 106)
        n = 106;
    f->fib_FileName[0] = (UBYTE)n;      /* a BSTR, as a handler gives it: AROS' DOS makes it C */
    memcpy(f->fib_FileName + 1, m->mem + g + 9, n);
    f->fib_FileName[n + 1] = 0;
    f->fib_Protection = (LONG)RD32(g + 116);
    f->fib_EntryType = (LONG)RD32(g + 120);
    f->fib_Size = RD32(g + 124);
    f->fib_NumBlocks = RD32(g + 128);
    f->fib_Date.ds_Days = (LONG)RD32(g + 132);
    f->fib_Date.ds_Minute = (LONG)RD32(g + 136);
    f->fib_Date.ds_Tick = (LONG)RD32(g + 140);
    n = qrx_mos_rd8(m, g + 144);
    if (n > 78)
        n = 78;
    f->fib_Comment[0] = (UBYTE)n;
    memcpy(f->fib_Comment + 1, m->mem + g + 145, n);
    f->fib_Comment[n + 1] = 0;
    f->fib_OwnerUID = qrx_mos_rd16(m, g + 224);
    f->fib_OwnerGID = qrx_mos_rd16(m, g + 226);
}

/* InfoData (68k): 9 LONGs; id_VolumeNode (28) the guest volume */
static void info_from_guest(qrx_mos_t *m, uint32_t g, struct InfoData *d)
{
    d->id_NumSoftErrors = (LONG)RD32(g);
    d->id_UnitNumber = (LONG)RD32(g + 4);
    d->id_DiskState = (LONG)RD32(g + 8);
    d->id_NumBlocks = RD32(g + 12);
    d->id_NumBlocksUsed = RD32(g + 16);
    d->id_BytesPerBlock = (LONG)RD32(g + 20);
    d->id_DiskType = (LONG)RD32(g + 24);
    d->id_VolumeNode = RD32(g + 28) ? MKBADDR(hb.vol) : 0;
    d->id_InUse = RD32(g + 32);
}

static void native_reply(struct DosPacket *dp, SIPTR r1, SIPTR r2)
{
    dp->dp_Res1 = r1;
    dp->dp_Res2 = r2;
    {
        struct MsgPort *rp = dp->dp_Port;
        dp->dp_Port = hb.port;
        PutMsg(rp, dp->dp_Link);
    }
}

/* the native packet into the guest packet; 0: not for the handler (answered here) */
static int to_guest(qrx_mos_t *m, struct DosPacket *dp, uint32_t gdp)
{
    uint32_t a[7] = { 0, 0, 0, 0, 0, 0, 0 }, i, g;
    hb.gfh = 0;
    switch (dp->dp_Type) {
    case ACTION_LOCATE_OBJECT:
    case ACTION_DELETE_OBJECT:
    case ACTION_CREATE_DIR:
        a[0] = g_lock(dp->dp_Arg1);
        a[1] = g_bstr(m, dp->dp_Arg2);
        a[2] = (uint32_t)dp->dp_Arg3;
        break;
    case ACTION_FREE_LOCK:
    case ACTION_COPY_DIR:
    case ACTION_PARENT:
        a[0] = g_lock(dp->dp_Arg1);
        break;
    case ACTION_SAME_LOCK:
        a[0] = g_lock(dp->dp_Arg1);
        a[1] = g_lock(dp->dp_Arg2);
        break;
    case ACTION_RENAME_OBJECT:
        a[0] = g_lock(dp->dp_Arg1);
        a[1] = g_bstr(m, dp->dp_Arg2);
        a[2] = g_lock(dp->dp_Arg3);
        a[3] = g_bstr(m, dp->dp_Arg4);
        break;
    case ACTION_SET_PROTECT:
        a[1] = g_lock(dp->dp_Arg2);
        a[2] = g_bstr(m, dp->dp_Arg3);
        a[3] = (uint32_t)dp->dp_Arg4;
        break;
    case ACTION_SET_DATE: {
        const struct DateStamp *ds = (const struct DateStamp *)dp->dp_Arg4;
        a[1] = g_lock(dp->dp_Arg2);
        a[2] = g_bstr(m, dp->dp_Arg3);
        g = temp(m, 12);
        if (g && ds) {
            WR32(g, (uint32_t)ds->ds_Days);
            WR32(g + 4, (uint32_t)ds->ds_Minute);
            WR32(g + 8, (uint32_t)ds->ds_Tick);
        }
        a[3] = g;
        break;
    }
    case ACTION_EXAMINE_OBJECT:
    case ACTION_EXAMINE_NEXT:
    case ACTION_EXAMINE_FH:
        a[0] = dp->dp_Type == ACTION_EXAMINE_FH ? g_fharg(m, dp->dp_Arg1) : g_lock(dp->dp_Arg1);
        g = temp(m, 260);
        if (!g)
            return 0;
        if (dp->dp_Type == ACTION_EXAMINE_NEXT)
            fib_to_guest(m, (struct FileInfoBlock *)BADDR((BPTR)dp->dp_Arg2), g);
        a[1] = g >> 2;
        break;
    case ACTION_INFO:
        a[0] = g_lock(dp->dp_Arg1);
        g = temp(m, 36);
        a[1] = g >> 2;
        break;
    case ACTION_DISK_INFO:
        g = temp(m, 36);
        a[0] = g >> 2;
        break;
    case ACTION_FINDINPUT:
    case ACTION_FINDOUTPUT:
    case ACTION_FINDUPDATE:
    case ACTION_FH_FROM_LOCK:
        hb.gfh = qrx_mos_alloc_aligned(m, 44, MEMF_CLEAR, 4);
        if (!hb.gfh)
            return 0;
        a[0] = hb.gfh >> 2;
        a[1] = g_lock(dp->dp_Arg2);
        if (dp->dp_Type != ACTION_FH_FROM_LOCK)
            a[2] = g_bstr(m, dp->dp_Arg3);
        break;
    case ACTION_READ:
    case ACTION_WRITE: {
        uint32_t len = (uint32_t)dp->dp_Arg3;
        a[0] = g_fharg(m, dp->dp_Arg1);
        g = qrx_mos_alloc_aligned(m, len ? len : 4u, 0, 4);
        if (!g)
            return 0;
        if (hb.ntemp < HB_TEMP)
            hb.temp[hb.ntemp++] = g;
        if (dp->dp_Type == ACTION_WRITE && len)
            qrx_mos_put(m, g, (const void *)dp->dp_Arg2, len);
        a[1] = g;
        a[2] = len;
        break;
    }
    case ACTION_END:
    case ACTION_COPY_DIR_FH:
    case ACTION_PARENT_FH:
        a[0] = g_fharg(m, dp->dp_Arg1);
        break;
    case ACTION_SEEK:
    case ACTION_SET_FILE_SIZE:
        a[0] = g_fharg(m, dp->dp_Arg1);
        a[1] = (uint32_t)dp->dp_Arg2;
        a[2] = (uint32_t)dp->dp_Arg3;
        break;
    case ACTION_IS_FILESYSTEM:
    case ACTION_FLUSH:
    case ACTION_DIE:
    case ACTION_CURRENT_VOLUME:
        break;
    default:
        return 0;
    }
    WR32(gdp + 8, (uint32_t)dp->dp_Type);
    WR32(gdp + 12, 0);
    WR32(gdp + 16, 0);
    for (i = 0; i < 7; i++)
        WR32(gdp + 20 + 4 * i, a[i]);
    return 1;
}

/* the guest's results into the native packet */
static void from_guest(qrx_mos_t *m, struct DosPacket *dp, uint32_t gdp)
{
    SIPTR r1 = (SIPTR)(int32_t)RD32(gdp + 12), r2 = (SIPTR)(int32_t)RD32(gdp + 16);
    uint32_t a1 = RD32(gdp + 20), a2 = RD32(gdp + 24);
    switch (dp->dp_Type) {
    case ACTION_LOCATE_OBJECT:
    case ACTION_COPY_DIR:
    case ACTION_PARENT:
    case ACTION_CREATE_DIR:
    case ACTION_COPY_DIR_FH:
    case ACTION_PARENT_FH:
        r1 = n_lock(m, (uint32_t)r1);
        if (RD32(gdp + 12) && !r1)
            r2 = ERROR_NO_FREE_STORE;
        break;
    case ACTION_FREE_LOCK:
        if (r1) {
            struct FileLock *fl = (struct FileLock *)BADDR((BPTR)dp->dp_Arg1);
            if (fl && fl->fl_Task == hb.port)
                FreeVec(fl);
        }
        break;
    case ACTION_EXAMINE_OBJECT:
    case ACTION_EXAMINE_NEXT:
    case ACTION_EXAMINE_FH:
        if (r1)
            fib_from_guest(m, a2 << 2, (struct FileInfoBlock *)BADDR((BPTR)dp->dp_Arg2));
        break;
    case ACTION_INFO:
        if (r1)
            info_from_guest(m, a2 << 2, (struct InfoData *)BADDR((BPTR)dp->dp_Arg2));
        break;
    case ACTION_DISK_INFO:
        if (r1)
            info_from_guest(m, a1 << 2, (struct InfoData *)BADDR((BPTR)dp->dp_Arg1));
        break;
    case ACTION_FINDINPUT:
    case ACTION_FINDOUTPUT:
    case ACTION_FINDUPDATE:
    case ACTION_FH_FROM_LOCK:
        if (r1) {
            struct FileHandle *fh = (struct FileHandle *)BADDR((BPTR)dp->dp_Arg1);
            fh->fh_Arg1 = (SIPTR)hb.gfh;
            if (dp->dp_Type == ACTION_FH_FROM_LOCK) {
                /* the lock is the file's now */
                struct FileLock *fl = (struct FileLock *)BADDR((BPTR)dp->dp_Arg2);
                if (fl && fl->fl_Task == hb.port)
                    FreeVec(fl);
            }
        } else {
            qrx_mos_dealloc(m, hb.gfh);
        }
        hb.gfh = 0;
        break;
    case ACTION_READ:
        if ((int32_t)RD32(gdp + 12) > 0)
            memcpy((void *)dp->dp_Arg2, m->mem + a2, (size_t)(int32_t)RD32(gdp + 12));
        break;
    case ACTION_END:
        if (r1 && dp->dp_Arg1)
            qrx_mos_dealloc(m, (uint32_t)dp->dp_Arg1);
        break;
    case ACTION_CURRENT_VOLUME:
        r1 = (SIPTR)MKBADDR(hb.vol);
        break;
    case ACTION_DIE:
        if (r1)
            hb.dead = 1;
        break;
    default:
        break;
    }
    native_reply(dp, r1, r2);
}

static void free_temp(qrx_mos_t *m)
{
    int i;
    for (i = 0; i < hb.ntemp; i++)
        qrx_mos_dealloc(m, hb.temp[i]);
    hb.ntemp = 0;
}

/* the next packet of the queue to the handler */
static void dispatch(qrx_mos_t *m)
{
    while (!hb.busy && hb.qn > 0) {
        struct DosPacket *dp = hb.queue[0];
        uint32_t msg = hb.gsp, gdp = hb.gsp + 20;
        memmove(hb.queue, hb.queue + 1, (size_t)(--hb.qn) * sizeof(hb.queue[0]));
        if (hb.dead) {
            native_reply(dp, DOSFALSE, ERROR_DEVICE_NOT_MOUNTED);
            continue;
        }
        if (!to_guest(m, dp, gdp)) {
            free_temp(m);
            if (hb.gfh)
                qrx_mos_dealloc(m, hb.gfh);
            hb.gfh = 0;
            native_reply(dp, DOSFALSE, ERROR_ACTION_NOT_KNOWN);
            continue;
        }
        if (hb.log)
            qrx_mos_log(m, "mount: packet %d (%08x %08x %08x %08x) to the handler", (int)dp->dp_Type,
                        RD32(gdp + 20), RD32(gdp + 24), RD32(gdp + 28), RD32(gdp + 32));
        WR32(gdp, msg);                          /* dp_Link */
        WR32(gdp + 4, hb.gport);                 /* dp_Port */
        WR32(msg + 10, gdp);                     /* ln_Name: the packet */
        WR32(msg + 14, hb.gport);                /* mn_ReplyPort */
        hb.cur = dp;
        hb.busy = 1;
        qrx_mos_put_msg(m, hb_target(m), msg);
    }
}

/* PutMsg / ReplyPkt of the guest: the handler's reply to the bridge */
static int hb_put(qrx_mos_t *m, uint32_t port, uint32_t msg)
{
    uint32_t gdp;
    (void)msg;
    if (!hb.on || port != hb.gport)
        return 0;
    gdp = hb.gsp + 20;
    if (hb.startup) {
        hb.startup = 0;
        if (!RD32(gdp + 12)) {
            fprintf(stderr, "%s: the handler refused to start (error %u)\n", qrx_hb_prog, RD32(gdp + 16));
            hb.dead = 1;
        } else {
            printf("%s: %s: mounted\n", qrx_hb_prog, hb.devname);
            fflush(stdout);
        }
        dispatch(m);
        return 1;
    }
    if (hb.busy) {
        if (hb.log)
            qrx_mos_log(m, "mount: packet %d -> %d, %d", (int)RD32(gdp + 8), (int)RD32(gdp + 12),
                        (int)RD32(gdp + 16));
        if (hb.cur)
            from_guest(m, hb.cur, gdp);
        else if (RD32(gdp + 12))
            hb.dead = 1;                    /* our own ACTION_DIE (CTRL-C) */
        free_temp(m);
        hb.cur = NULL;
        hb.busy = 0;
    }
    dispatch(m);
    return 1;
}

static void hb_dosentry(qrx_mos_t *m, uint32_t dl, int add)
{
    char name[256];
    uint32_t bs = RD32(dl + 40) << 2, n;
    if (RD32(dl + 4) != DLT_VOLUME)
        return;
    if (add && !hb.vol) {
        n = bs ? qrx_mos_rd8(m, bs) : 0;
        memcpy(name, m->mem + bs + 1, n);
        name[n] = 0;
        hb.vol = MakeDosEntry((CONST_STRPTR)name, DLT_VOLUME);
        if (!hb.vol)
            return;
        hb.vol->dol_Task = hb.port;
        hb.vol->dol_misc.dol_volume.dol_DiskType = ID_DOS_DISK;
        hb.vol->dol_misc.dol_volume.dol_VolumeDate.ds_Days = (LONG)RD32(dl + 16);
        hb.vol->dol_misc.dol_volume.dol_VolumeDate.ds_Minute = (LONG)RD32(dl + 20);
        hb.vol->dol_misc.dol_volume.dol_VolumeDate.ds_Tick = (LONG)RD32(dl + 24);
        LockDosList(LDF_VOLUMES | LDF_WRITE);
        if (!AddDosEntry(hb.vol)) {
            FreeDosEntry(hb.vol);
            hb.vol = NULL;
        }
        UnLockDosList(LDF_VOLUMES | LDF_WRITE);
        if (hb.vol)
            hb.gvol = dl;
    } else if (!add && hb.vol && dl == hb.gvol) {
        LockDosList(LDF_VOLUMES | LDF_WRITE);
        RemDosEntry(hb.vol);
        UnLockDosList(LDF_VOLUMES | LDF_WRITE);
        FreeDosEntry(hb.vol);
        hb.vol = NULL;
        hb.gvol = 0;
    }
}

/* AROS' packets that arrived (from the idle loop); 1 when one went to the handler */
int qrx_os3_handler_poll(qrx_mos_t *m)
{
    struct Message *msg;
    int got = 0;
    if (!hb.on)
        return 0;
    while ((msg = GetMsg(hb.port)) != NULL) {
        struct DosPacket *dp = (struct DosPacket *)msg->mn_Node.ln_Name;
        if (hb.qn < HB_QUEUE)
            hb.queue[hb.qn++] = dp;
        else
            native_reply(dp, DOSFALSE, ERROR_NO_FREE_STORE);
        got = 1;
    }
    if (!hb.dead && (SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) && !hb.busy && !hb.startup) {
        /* CTRL-C: as C:NFSDismount, ACTION_DIE (refused while locks or files are open) */
        uint32_t gdp = hb.gsp + 20, k;
        WR32(gdp + 8, ACTION_DIE);
        for (k = 12; k < 48; k += 4)
            WR32(gdp + k, 0);
        WR32(gdp, hb.gsp);
        WR32(gdp + 4, hb.gport);
        WR32(hb.gsp + 10, gdp);
        WR32(hb.gsp + 14, hb.gport);
        hb.cur = NULL;
        hb.busy = 1;
        qrx_mos_put_msg(m, hb_target(m), hb.gsp);
        got = 1;
    }
    if (got)
        dispatch(m);
    return got;
}

int qrx_os3_handler_setup(qrx_mos_t *m, const char *dev, const char *startup)
{
    uint32_t dn, msg, gdp;
    size_t n;
    snprintf(hb.devname, sizeof(hb.devname), "%s", dev);
    n = strlen(hb.devname);
    if (n && hb.devname[n - 1] == ':')
        hb.devname[--n] = 0;
    if (!n)
        return 0;
    hb.port = CreateMsgPort();
    if (!hb.port)
        return 0;
    hb.dev = MakeDosEntry((CONST_STRPTR)hb.devname, DLT_DEVICE);
    if (!hb.dev) {
        DeleteMsgPort(hb.port);
        return 0;
    }
    hb.dev->dol_Task = hb.port;
    LockDosList(LDF_DEVICES | LDF_WRITE);
    if (!AddDosEntry(hb.dev)) {
        UnLockDosList(LDF_DEVICES | LDF_WRITE);
        fprintf(stderr, "%s: %s: is mounted already\n", qrx_hb_prog, hb.devname);
        FreeDosEntry(hb.dev);
        DeleteMsgPort(hb.port);
        return 0;
    }
    UnLockDosList(LDF_DEVICES | LDF_WRITE);

    /* the guest side: a reply port nobody waits on, the DeviceNode, the startup packet */
    hb.gport = qrx_mos_alloc(m, 34, MEMF_CLEAR);
    hb.gsp = qrx_mos_alloc_aligned(m, 68, MEMF_CLEAR, 4);
    dn = qrx_mos_alloc_aligned(m, 44, MEMF_CLEAR, 4);
    if (!hb.gport || !hb.gsp || !dn)
        return 0;
    qrx_mos_wr8(m, hb.gport + 8, 4);             /* NT_MSGPORT */
    qrx_mos_wr8(m, hb.gport + 14, 2);            /* PA_IGNORE */
    WR32(hb.gport + 20, hb.gport + 24);
    WR32(hb.gport + 28, hb.gport + 20);
    WR32(dn + 20, 16384);                        /* dn_StackSize */
    WR32(dn + 24, 5);                            /* dn_Priority */
    WR32(dn + 28, startup && startup[0] ? g_bstr_c(m, startup, 1) : 0);   /* dn_Startup */
    WR32(dn + 36, (uint32_t)-1);                 /* dn_GlobalVec */
    WR32(dn + 40, g_bstr_c(m, hb.devname, 1));   /* dn_Name */
    msg = hb.gsp;
    gdp = hb.gsp + 20;
    qrx_mos_wr8(m, msg + 8, 5);                  /* NT_MESSAGE */
    qrx_mos_wr16(m, msg + 18, 68);
    WR32(msg + 10, gdp);
    WR32(msg + 14, hb.gport);
    WR32(gdp, msg);
    WR32(gdp + 4, hb.gport);
    WR32(gdp + 8, 0);                            /* ACTION_STARTUP */
    WR32(gdp + 20, RD32(dn + 40));               /* the device's name */
    WR32(gdp + 24, RD32(dn + 28));               /* dn_Startup */
    WR32(gdp + 28, dn >> 2);                     /* the DeviceNode */
    hb.gdn = dn;
    m->hb_devnode = dn;
    hb.startup = 1;
    hb.log = getenv("QRX_OS3_MOUNTLOG") != NULL;
    hb.on = 1;
    m->hb_put = hb_put;
    m->hb_dosentry = hb_dosentry;
    qrx_mos_put_msg(m, m->process + 92, msg);
    return 1;
}

void qrx_os3_handler_end(qrx_mos_t *m)
{
    struct Message *msg;
    int i;
    if (!hb.on)
        return;
    hb.dead = 1;
    if (hb.cur) {
        native_reply(hb.cur, DOSFALSE, ERROR_DEVICE_NOT_MOUNTED);
        hb.cur = NULL;
    }
    for (i = 0; i < hb.qn; i++)
        native_reply(hb.queue[i], DOSFALSE, ERROR_DEVICE_NOT_MOUNTED);
    hb.qn = 0;
    if (hb.vol && hb.gvol)
        hb_dosentry(m, hb.gvol, 0);
    LockDosList(LDF_DEVICES | LDF_WRITE);
    RemDosEntry(hb.dev);
    UnLockDosList(LDF_DEVICES | LDF_WRITE);
    FreeDosEntry(hb.dev);
    hb.dev = NULL;
    while ((msg = GetMsg(hb.port)) != NULL)
        native_reply((struct DosPacket *)msg->mn_Node.ln_Name, DOSFALSE, ERROR_DEVICE_NOT_MOUNTED);
    DeleteMsgPort(hb.port);
    hb.port = NULL;
    hb.on = 0;
    m->hb_put = NULL;
    m->hb_dosentry = NULL;
    m->hb_devnode = 0;
    hb.gdn = 0;
    printf("%s: %s: dismounted\n", qrx_hb_prog, hb.devname);
}


/* ---------------------------------------- DOS devices of AROS for 68k programs (NFSDismount) */

/* FindDosEntry(D1 list, D2 name, D3 flags) and DoPkt(D1 port, D2 action, D3-D7 args): a device or
 * volume of AROS (another QRXOS3's --mount, an AROS file system) as a guest DosList whose dol_Task
 * is a stand-in port; DoPkt to it sends the packet to the native port. Only packets with plain
 * numbers for arguments can cross (ACTION_DIE, FLUSH, IS_FILESYSTEM, INHIBIT, MORE_CACHE). */
#define HB_PROXIES 32
static struct { uint32_t guest; struct MsgPort *port; } proxy[HB_PROXIES];

static uint32_t proxy_of(qrx_mos_t *m, struct MsgPort *p)
{
    int i;
    for (i = 0; i < HB_PROXIES; i++)
        if (proxy[i].guest && proxy[i].port == p)
            return proxy[i].guest;
    for (i = 0; i < HB_PROXIES; i++)
        if (!proxy[i].guest) {
            uint32_t g = qrx_mos_alloc(m, 34, MEMF_CLEAR);
            if (!g)
                return 0;
            qrx_mos_wr8(m, g + 8, 4);
            qrx_mos_wr8(m, g + 14, 2);           /* PA_IGNORE */
            WR32(g + 20, g + 24);
            WR32(g + 28, g + 20);
            proxy[i].guest = g;
            proxy[i].port = p;
            return g;
        }
    return 0;
}

/* the guest port of an AROS handler (the DOS list's dol_Task: DoPkt on it reaches the handler) */
uint32_t qrx_os3_handler_proxy(qrx_mos_t *m, void *port)
{
    return port ? proxy_of(m, (struct MsgPort *)port) : 0;
}

int qrx_os3_handler_call(qrx_mos_t *m, int32_t lvo, uint32_t *r)
{
    if (lvo == -684) {                           /* FindDosEntry */
        char name[256];
        struct DosList *d;
        ULONG flags = QRX_D(3) & (LDF_DEVICES | LDF_VOLUMES | LDF_ASSIGNS);
        uint32_t g = 0;
        qrx_mos_str(m, QRX_D(2), name, sizeof(name));
        if (!flags)
            flags = LDF_DEVICES;
        d = LockDosList(flags | LDF_READ);
        d = FindDosEntry(d, (CONST_STRPTR)name, flags);
        if (d && d->dol_Type != DLT_DIRECTORY && d->dol_Type != DLT_LATE && d->dol_Type != DLT_NONBINDING) {
            g = qrx_mos_alloc_aligned(m, 44, MEMF_CLEAR, 4);
            if (g) {
                WR32(g + 4, (uint32_t)d->dol_Type);
                WR32(g + 8, d->dol_Task ? proxy_of(m, d->dol_Task) : 0);
                WR32(g + 40, g_bstr_c(m, name, 1));
            }
        }
        UnLockDosList(flags | LDF_READ);
        *r = g;
        return 1;
    }
    if (lvo == -690) {                           /* NextDosEntry: the guest sees only what it finds */
        *r = 0;
        return 1;
    }
    if (lvo == -240) {                           /* DoPkt */
        uint32_t port = QRX_D(1), action = QRX_D(2), err = 0;
        int i;
        SIPTR res;
        for (i = 0; i < HB_PROXIES; i++)
            if (proxy[i].guest && proxy[i].guest == port)
                break;
        if (i == HB_PROXIES)
            return 0;
        switch (action) {
        case ACTION_DIE: case ACTION_FLUSH: case ACTION_IS_FILESYSTEM: case ACTION_INHIBIT:
        case ACTION_MORE_CACHE:
            res = DoPkt(proxy[i].port, (LONG)action, (SIPTR)(int32_t)QRX_D(3), (SIPTR)(int32_t)QRX_D(4),
                        (SIPTR)(int32_t)QRX_D(5), (SIPTR)(int32_t)QRX_D(6), (SIPTR)(int32_t)QRX_D(7));
            err = (uint32_t)IoErr();
            break;
        default:
            res = 0;
            err = ERROR_ACTION_NOT_KNOWN;
            break;
        }
        m->io_err = err;
        WR32(m->process + 148, err);             /* pr_Result2 */
        *r = (uint32_t)res;
        return 1;
    }
    return 0;
}

#else

int qrx_os3_handler_poll(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

int qrx_os3_handler_setup(qrx_mos_t *m, const char *dev, const char *startup)
{
    (void)m; (void)dev; (void)startup;
    fprintf(stderr, "%s: --mount needs AROS (QRX OS One 64)\n", qrx_hb_prog);
    return 0;
}

void qrx_os3_handler_end(qrx_mos_t *m)
{
    (void)m;
}

int qrx_os3_handler_call(qrx_mos_t *m, int32_t lvo, uint32_t *r)
{
    (void)m; (void)lvo; (void)r;
    return 0;
}

uint32_t qrx_os3_handler_proxy(qrx_mos_t *m, void *port)
{
    (void)m; (void)port;
    return 0;
}

#endif

/* a DOSDriver (DEVS:DOSDrivers/NFS0, a MountList entry without the stanza): Handler and Startup */
int qrx_os3_handler_driver(const char *file, char *handler, size_t hn, char *startup, size_t sn)
{
    FILE *f = fopen(file, "r");
    char buf[16384], *p, *q;
    size_t len;
    int in_c = 0, in_q = 0;
    if (!f)
        return 0;
    len = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[len] = 0;
    /* the comments out (not inside quotes) */
    for (p = q = buf; *p; p++) {
        if (in_c) {
            if (p[0] == '*' && p[1] == '/') {
                in_c = 0;
                p++;
            }
            continue;
        }
        if (*p == '"')
            in_q = !in_q;
        if (!in_q && p[0] == '/' && p[1] == '*') {
            in_c = 1;
            p++;
            continue;
        }
        *q++ = *p;
    }
    *q = 0;
    handler[0] = startup[0] = 0;
    for (p = strtok(buf, "\n"); p; p = strtok(NULL, "\n")) {
        char *k = p, *v, *e;
        while (*k == ' ' || *k == '\t')
            k++;
        v = strchr(k, '=');
        if (!v)
            continue;
        e = v;
        while (e > k && (e[-1] == ' ' || e[-1] == '\t'))
            e--;
        *e = 0;
        v++;
        while (*v == ' ' || *v == '\t')
            v++;
        e = v + strlen(v);
        while (e > v && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t' || e[-1] == '#'))
            e--;
        *e = 0;
        if (!strcasecmp(k, "Handler") || !strcasecmp(k, "FileSystem"))
            snprintf(handler, hn, "%s", v);
        else if (!strcasecmp(k, "Startup"))
            snprintf(startup, sn, "%s", v);   /* (quotes and all, as Mount gives it) */
    }
    return handler[0] != 0;
}
