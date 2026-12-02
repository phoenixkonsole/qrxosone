/*
 * QRXMount - mount Amiga disk images in QRX OS One 64: ADF floppies (DD 880 KB, HD 1.76 MB) and
 * HDF hard disk images, with a Rigid Disk Block (every partition) or a single partition.
 *
 *   QRXMount FILE/A,NAME/K,READONLY/S,EJECT/S,LIST/S,FS/K,FORMAT/K
 *
 * The image is a unit of fdsk.device (aros-5b5fd4c-qrx-fdsk-qrximage.patch: the unit opens the file
 * that the global variable QRXImage/Unit<n> names); QRXMount picks a free unit, sets the variable,
 * reads the image's geometry and file system and mounts each partition with C:Mount from a
 * mountlist in T:. OFS/FFS (DOS\0 to DOS\7) take afs-handler, SFS (SFS\0, SFS\2) sfs-handler,
 * PFS (PFS\1 to PFS\3, PDS\3) pfs3-handler.
 * EJECT takes the image's volumes away again (Inhibit, then TD_EJECT: fdsk closes the file).
 * FS SFS/FFS/OFS/PFS3: the file system for a blank image (an empty file: `truncate`, or a new ADF);
 * FORMAT <volume name> formats it after mounting (only an image without a file system).
 * It prints the device names, one per line ("DF8:", "DH1:", "Workbench:").
 */
#include <exec/exec.h>
#include <exec/io.h>
#include <devices/trackdisk.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/rdargs.h>
#include <dos/var.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>

/* output through C's formatting (RawDoFmt's %d would take 64-bit IPTRs here) */
static void pf(const char *fmt, ...)
{
    char b[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    PutStr((STRPTR)b);
}

static void fpf(BPTR f, const char *fmt, ...)
{
    char b[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    FPuts(f, (STRPTR)b);
}

#define MAX_UNITS 32
#define MAX_PARTS 16

typedef struct {
    char name[32];
    ULONG blocksize, surfaces, bpt, secperblock, reserved, prealloc, interleave;
    ULONG lowcyl, highcyl, buffers, bufmemtype, maxtransfer, mask, bootpri, dostype;
} part_t;

static ULONG be32(const UBYTE *p)
{
    return (ULONG)p[0] << 24 | (ULONG)p[1] << 16 | (ULONG)p[2] << 8 | p[3];
}

/* the file's size in 64 bits (fib_Size is a LONG): the position after a seek to the end, through
 * ACTION_SEEK packets (Seek() returns a LONG; packet arguments are 64 bits wide here) */
static UQUAD size64(BPTR file)
{
    struct FileHandle *fh = (struct FileHandle *)BADDR(file);
    SIPTR end;
    if (DoPkt(fh->fh_Type, ACTION_SEEK, fh->fh_Arg1, 0, OFFSET_END, 0, 0) == -1)
        return 0;
    end = DoPkt(fh->fh_Type, ACTION_SEEK, fh->fh_Arg1, 0, OFFSET_CURRENT, 0, 0);
    DoPkt(fh->fh_Type, ACTION_SEEK, fh->fh_Arg1, 0, OFFSET_BEGINNING, 0, 0);
    return end > 0 ? (UQUAD)end : 0;
}

static int read_at(BPTR fh, ULONG block, ULONG bsize, UBYTE *buf)
{
    if (Seek(fh, (LONG)(block * bsize), OFFSET_BEGINNING) < 0)
        return 0;
    return Read(fh, buf, (LONG)bsize) == (LONG)bsize;
}

static const char *handler_of(ULONG dostype)
{
    if ((dostype & 0xFFFFFF00UL) == 0x444F5300UL && (dostype & 0xFF) <= 7)
        return "afs-handler";
    if (dostype == 0x53465300UL || dostype == 0x53465302UL)
        return "sfs-handler";
    if (dostype == 0x50465301UL || dostype == 0x50465302UL || dostype == 0x50465303UL ||
        dostype == 0x50445303UL)                            /* PFS\1-3, PDS\3 */
        return "pfs3-handler";
    return NULL;
}

static void dostype_str(ULONG t, char *out)
{
    int i;
    for (i = 0; i < 3; i++) {
        UBYTE c = (UBYTE)(t >> (24 - 8 * i));
        out[i] = c >= 32 && c < 127 ? (char)c : '?';
    }
    sprintf(out + 3, "\\%u", (unsigned)(t & 0xFF));
}

/* the device name is free: no DOS entry of that name yet */
static int name_free(const char *name)
{
    struct DosList *dl = LockDosList(LDF_DEVICES | LDF_VOLUMES | LDF_ASSIGNS | LDF_READ);
    int free_ = FindDosEntry(dl, (STRPTR)name, LDF_DEVICES | LDF_VOLUMES | LDF_ASSIGNS) == NULL;
    UnLockDosList(LDF_DEVICES | LDF_VOLUMES | LDF_ASSIGNS | LDF_READ);
    return free_;
}

static void unique_name(const char *want, char *out, size_t size)
{
    int n;
    snprintf(out, size, "%s", want);
    for (n = 1; !name_free(out) && n < 100; n++)
        snprintf(out, size, "%s%d", want, n);
}

/* A handler reads its disk on its own after Mount or an uninhibit: wait until the volume is there
 * (at most 5 s), so the next command finds it; an unreadable or foreign disk ends the wait at once */
static void wait_volume(const char *dev)
{
    int t;
    for (t = 0; t < 50; t++) {
        BPTR l = Lock((STRPTR)dev, ACCESS_READ);
        LONG e;
        if (l) {
            UnLock(l);
            return;
        }
        e = IoErr();
        if (e == ERROR_NOT_A_DOS_DISK || e == ERROR_NO_DISK || e == ERROR_DEVICE_NOT_MOUNTED)
            return;
        Delay(5);
    }
}

static int mount_part(const part_t *p, ULONG unit, int readonly)
{
    char ml[64], cmd[256], ds[16];
    const char *h = handler_of(p->dostype);
    BPTR f;
    if (!h) {
        dostype_str(p->dostype, ds);
        pf("%s: file system %s is not supported (OFS/FFS, SFS and PFS are)\n", p->name, ds);
        return 0;
    }
    snprintf(ml, sizeof(ml), "T:QRXMount.%s", p->name);
    f = Open((STRPTR)ml, MODE_NEWFILE);
    if (!f)
        return 0;
    fpf(f, "%s:\n", p->name);
    fpf(f, "  FileSystem = %s\n  Device = fdsk.device\n  Unit = %u\n", h, unit);
    fpf(f, "  BlockSize = %u\n  Surfaces = %u\n  BlocksPerTrack = %u\n  SectorsPerBlock = %u\n",
            p->blocksize, p->surfaces, p->bpt, p->secperblock ? p->secperblock : 1);
    fpf(f, "  LowCyl = %u\n  HighCyl = %u\n  Reserved = %u\n  PreAlloc = %u\n  Interleave = %u\n",
            p->lowcyl, p->highcyl, p->reserved, p->prealloc, p->interleave);
    fpf(f, "  Buffers = %u\n  BufMemType = %u\n  MaxTransfer = 0x%x\n  Mask = 0x%x\n",
            p->buffers ? p->buffers : 30, p->bufmemtype ? p->bufmemtype : 1,
            p->maxtransfer ? p->maxtransfer : 0x1FE00, p->mask ? p->mask : 0xFFFFFFFE);
    fpf(f, "  BootPri = %d\n  DosType = 0x%x\n  StackSize = 16384\n  Priority = 10\n  GlobVec = -1\n",
            (LONG)p->bootpri, p->dostype);
    fpf(f, "  Activate = 1\n#\n");
    Close(f);
    snprintf(cmd, sizeof(cmd), "C:Mount %s: FROM %s", p->name, ml);
    if (SystemTagList((STRPTR)cmd, NULL) != 0) {
        pf("%s: Mount failed\n", p->name);
        return 0;
    }
    (void)readonly;
    {
        char dev[40];
        snprintf(dev, sizeof(dev), "%s:", p->name);
        wait_volume(dev);
    }
    pf("%s:\n", p->name);
    return 1;
}

/* a DOS device on fdsk.device's unit (mounted now, or ejected: the device stays, "no disk") */
static int unit_has_device(int unit)
{
    struct DosList *dl = LockDosList(LDF_DEVICES | LDF_READ);
    int found = 0;
    while (!found && (dl = NextDosEntry(dl, LDF_DEVICES)) != NULL) {
        struct FileSysStartupMsg *fssm = (struct FileSysStartupMsg *)BADDR(dl->dol_misc.dol_handler.dol_Startup);
        found = (IPTR)fssm > 1024 && fssm->fssm_Unit == (ULONG)unit &&
                !strcmp((char *)AROS_BSTR_ADDR(fssm->fssm_Device), "fdsk.device");
    }
    UnLockDosList(LDF_DEVICES | LDF_READ);
    return found;
}

/* A unit is in use while a DOS device is on it or its variable QRXImage/Unit<n> is set: the image,
 * or "-" after EJECT (fdsk.device keeps a unit, with its file name, until the next boot, so an
 * ejected unit is not given to another image). The Startup-Sequence deletes the variables of the
 * last boot. */
static int find_unit(const char *path, int any_free)
{
    char var[32], val[512];
    int u;
    for (u = 0; u < MAX_UNITS; u++) {
        int has = unit_has_device(u);
        snprintf(var, sizeof(var), "QRXImage/Unit%d", u);
        if (any_free) {
            if (!has && GetVar((STRPTR)var, (STRPTR)val, sizeof(val), GVF_GLOBAL_ONLY) <= 0)
                return u;
        } else if (has && path && GetVar((STRPTR)var, (STRPTR)val, sizeof(val), GVF_GLOBAL_ONLY) > 0 &&
                   !strcmp(val, path))
            return u;
    }
    return -1;
}

/* EJECT: inhibit the volumes on the unit's partitions, then TD_EJECT (fdsk closes the file) */
static int eject(const char *path, int unit)
{
    char var[32];
    struct MsgPort *port = CreateMsgPort();
    struct IOExtTD *io = port ? (struct IOExtTD *)CreateIORequest(port, sizeof(*io)) : NULL;
    struct DosList *dl;
    char devs[MAX_PARTS][32];
    struct MsgPort *ports[MAX_PARTS];
    int nd = 0, i;
    dl = LockDosList(LDF_DEVICES | LDF_READ);
    while ((dl = NextDosEntry(dl, LDF_DEVICES)) != NULL && nd < MAX_PARTS) {
        struct FileSysStartupMsg *fssm = (struct FileSysStartupMsg *)BADDR(dl->dol_misc.dol_handler.dol_Startup);
        if ((IPTR)fssm > 1024 && fssm->fssm_Unit == (ULONG)unit &&
            !strcmp((char *)AROS_BSTR_ADDR(fssm->fssm_Device), "fdsk.device")) {
            snprintf(devs[nd], sizeof(devs[nd]), "%s:", (char *)AROS_BSTR_ADDR(dl->dol_Name));
            ports[nd] = dl->dol_Task;
            nd++;
        }
    }
    UnLockDosList(LDF_DEVICES | LDF_READ);
    /* the handlers write what they hold back first (SFS keeps a transaction open; without the flush
     * it asks for the disk again once it is gone) */
    for (i = 0; i < nd; i++)
        if (ports[i])
            DoPkt(ports[i], ACTION_FLUSH, 0, 0, 0, 0, 0);
    for (i = 0; i < nd; i++)
        Inhibit((STRPTR)devs[i], DOSTRUE);
    if (io && OpenDevice((STRPTR)"fdsk.device", (ULONG)unit, (struct IORequest *)io, 0) == 0) {
        io->iotd_Req.io_Command = TD_EJECT;
        io->iotd_Req.io_Length = 1;
        DoIO((struct IORequest *)io);
        CloseDevice((struct IORequest *)io);
    }
    /* the handlers see the disk change: the volume goes, the device stays ("no disk") */
    for (i = 0; i < nd; i++)
        Inhibit((STRPTR)devs[i], DOSFALSE);
    if (io)
        DeleteIORequest((struct IORequest *)io);
    if (port)
        DeleteMsgPort(port);
    snprintf(var, sizeof(var), "QRXImage/Unit%d", unit);
    SetVar((STRPTR)var, (STRPTR)"-", -1, GVF_GLOBAL_ONLY);
    pf("%s ejected (%d volume(s))\n", path, (LONG)nd);
    return 1;
}

int main(void)
{
    IPTR args[7] = { 0 };
    int blank = 0;
    ULONG raw0 = 0;
    struct RDArgs *rda = ReadArgs((STRPTR)"FILE/A,NAME/K,READONLY/S,EJECT/S,LIST/S,FS/K,FORMAT/K", (SIPTR *)args, NULL);
    char path[512], var[32], dname[32];
    UBYTE *buf = NULL;
    BPTR lock, fh = 0;
    struct FileInfoBlock *fib = NULL;
    UQUAD size = 0;
    ULONG i, b;
    part_t parts[MAX_PARTS];
    int nparts = 0, unit, ok = 0, rc = RETURN_FAIL;
    if (!rda) {
        PrintFault(IoErr(), (STRPTR)"QRXMount");
        return RETURN_FAIL;
    }
    /* the image's full name: the unit opens it from its own process */
    lock = Lock((STRPTR)args[0], ACCESS_READ);
    if (!lock || !NameFromLock(lock, (STRPTR)path, sizeof(path))) {
        pf("QRXMount: %s: not found\n", (char *)args[0]);
        goto out;
    }
    fib = (struct FileInfoBlock *)AllocDosObject(DOS_FIB, NULL);
    if (fib && Examine(lock, fib))
        size = (ULONG)fib->fib_Size;      /* a LONG: images above 2 GB are measured below */
    UnLock(lock);
    lock = 0;
    if (args[3]) {
        unit = find_unit(path, 0);
        if (unit < 0) {
            pf("QRXMount: %s is not mounted\n", path);
            goto out;
        }
        rc = eject(path, unit) ? RETURN_OK : RETURN_FAIL;
        goto out;
    }
    buf = (UBYTE *)AllocVec(512 * 16, MEMF_ANY);
    fh = Open((STRPTR)path, MODE_OLDFILE);
    if (fh) {
        UQUAD s64 = size64(fh);
        if (s64 > size)
            size = s64;
    }
    if (size < 512) {
        pf("QRXMount: %s: not a disk image\n", path);
        goto out;
    }
    if (!buf || !fh || !read_at(fh, 0, 512, buf)) {
        pf("QRXMount: %s: cannot read\n", path);
        goto out;
    }
    memset(parts, 0, sizeof(parts));
    raw0 = be32(buf);        /* the file system on block 0 ("RDSK" for an RDB, 0 for an empty file) */
    if (size == 901120 || size == 1802240) {
        /* ADF: 80 cylinders, 2 heads, 11 (DD) or 22 (HD) sectors */
        part_t *p = &parts[nparts++];
        ULONG t = be32(buf);
        unique_name(args[1] ? (char *)args[1] : "DF8", dname, sizeof(dname));
        snprintf(p->name, sizeof(p->name), "%s", dname);
        p->blocksize = 512;
        p->surfaces = 2;
        p->bpt = size == 901120 ? 11 : 22;
        p->lowcyl = 0;
        p->highcyl = 79;
        p->reserved = 2;
        p->dostype = (t & 0xFFFFFF00UL) == 0x444F5300UL ? t : 0x444F5300UL;
    } else {
        /* HDF: a Rigid Disk Block in the first 16 blocks, or one partition from block 0 */
        for (b = 0; b < 16 && read_at(fh, b, 512, buf); b++) {
            if (be32(buf) != 0x5244534BUL)                                  /* "RDSK" */
                continue;
            {
                ULONG bb = be32(buf + 16), part = be32(buf + 28), guard = 0;
                UBYTE *pb = (UBYTE *)AllocVec(bb ? bb : 512, MEMF_ANY);
                if (!bb || bb > 8192)
                    bb = 512;
                while (pb && part != 0xFFFFFFFFUL && guard++ < MAX_PARTS && nparts < MAX_PARTS &&
                       read_at(fh, part, bb, pb) && be32(pb) == 0x50415254UL) {   /* "PART" */
                    part_t *p = &parts[nparts++];
                    const UBYTE *env = pb + 128;
                    char want[32];
                    int len = pb[36] < 31 ? pb[36] : 31;
                    memcpy(want, pb + 37, (size_t)len);
                    want[len] = 0;
                    unique_name(want[0] ? want : "DH0", dname, sizeof(dname));
                    snprintf(p->name, sizeof(p->name), "%s", dname);
                    p->blocksize = be32(env + 4) * 4;
                    p->surfaces = be32(env + 12);
                    p->secperblock = be32(env + 16);
                    p->bpt = be32(env + 20);
                    p->reserved = be32(env + 24);
                    p->prealloc = be32(env + 28);
                    p->interleave = be32(env + 32);
                    p->lowcyl = be32(env + 36);
                    p->highcyl = be32(env + 40);
                    p->buffers = be32(env + 44);
                    p->bufmemtype = be32(env + 48);
                    p->maxtransfer = be32(env + 52);
                    p->mask = be32(env + 56);
                    p->bootpri = be32(env + 60);
                    p->dostype = be32(env + 64);
                    part = be32(pb + 16);
                }
                if (pb)
                    FreeVec(pb);
            }
            break;
        }
        if (!nparts) {
            part_t *p = &parts[nparts++];
            ULONG blocks = size / 512 > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : (ULONG)(size / 512);
            read_at(fh, 0, 512, buf);
            unique_name(args[1] ? (char *)args[1] : "DH8", dname, sizeof(dname));
            snprintf(p->name, sizeof(p->name), "%s", dname);
            p->blocksize = 512;
            p->surfaces = 1;
            p->bpt = blocks % 32 == 0 ? 32 : blocks % 16 == 0 ? 16 : 1;
            p->lowcyl = 0;
            p->highcyl = blocks / p->bpt - 1;
            p->reserved = 2;
            p->dostype = be32(buf);
        }
    }
    /* a blank image (no file system on block 0, no RDB partitions): FS names the one to use */
    if (nparts == 1 && !handler_of(raw0) && raw0 != 0x5244534BUL && args[5]) {
        const char *fs = (const char *)args[5];
        ULONG t = !strcasecmp(fs, "SFS") ? 0x53465300UL : !strcasecmp(fs, "OFS") ? 0x444F5300UL :
                  !strcasecmp(fs, "FFS") ? 0x444F5301UL :
                  !strcasecmp(fs, "PFS3") || !strcasecmp(fs, "PFS") ? 0x50465303UL : 0;
        if (!t) {
            pf("QRXMount: FS %s: OFS, FFS, SFS or PFS3\n", fs);
            goto out;
        }
        parts[0].dostype = t;
        blank = 1;
    }
    if (args[6] && !blank) {
        pf("QRXMount: FORMAT is for a blank image with FS (this one has a file system or no FS)\n");
        goto out;
    }
    Close(fh);
    fh = 0;
    if (args[4]) {
        for (i = 0; i < (ULONG)nparts; i++) {
            char ds[16];
            dostype_str(parts[i].dostype, ds);
            pf("%s: %s, cylinders %u-%u, %u heads, %u sectors\n", parts[i].name, ds,
                   parts[i].lowcyl, parts[i].highcyl, parts[i].surfaces, parts[i].bpt);
        }
        rc = RETURN_OK;
        goto out;
    }
    unit = find_unit(path, 0);
    if (unit >= 0) {
        pf("QRXMount: %s is mounted already (unit %d)\n", path, (LONG)unit);
        rc = RETURN_WARN;
        goto out;
    }
    unit = find_unit(NULL, 1);
    if (unit < 0) {
        pf("QRXMount: all %d units are in use\n", (LONG)MAX_UNITS);
        goto out;
    }
    snprintf(var, sizeof(var), "QRXImage/Unit%d", unit);
    {
        /* SetVar does not make the drawer of a variable in a drawer */
        BPTR d = Lock((STRPTR)"ENV:QRXImage", ACCESS_READ);
        if (!d)
            d = CreateDir((STRPTR)"ENV:QRXImage");
        if (d)
            UnLock(d);
    }
    if (!SetVar((STRPTR)var, (STRPTR)path, -1, GVF_GLOBAL_ONLY)) {
        pf("QRXMount: cannot set ENV:%s (is ENV: there?)\n", var);
        goto out;
    }
    for (i = 0; i < (ULONG)nparts; i++)
        ok += mount_part(&parts[i], (ULONG)unit, args[2] != 0);
    if (!ok)
        DeleteVar((STRPTR)var, GVF_GLOBAL_ONLY);
    if (ok && args[6]) {
        /* the handler formats its (inhibited) disk: ACTION_FORMAT through Format() */
        char dev[40];
        snprintf(dev, sizeof(dev), "%s:", parts[0].name);
        if (!Inhibit((STRPTR)dev, DOSTRUE) || !Format((STRPTR)dev, (STRPTR)args[6], parts[0].dostype)) {
            PrintFault(IoErr(), (STRPTR)"QRXMount: Format");
            ok = 0;
        }
        Inhibit((STRPTR)dev, DOSFALSE);
        if (ok) {
            wait_volume(dev);
            pf("%s formatted as %s\n", dev, (char *)args[6]);
        }
    }
    rc = ok ? RETURN_OK : RETURN_FAIL;
out:
    if (fh)
        Close(fh);
    if (buf)
        FreeVec(buf);
    if (fib)
        FreeDosObject(DOS_FIB, fib);
    FreeArgs(rda);
    return rc;
}
