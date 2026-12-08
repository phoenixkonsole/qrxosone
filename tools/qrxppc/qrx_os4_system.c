/*
 * QRXOS4: dos SystemTagList for AmigaOS 4 programs. A command whose program is an AmigaOS 4
 * executable runs through QRXOS4 again (7-Zip's GUI starts itself as its worker that way);
 * other commands go to the system's shell in QRX OS One (on the host there is none).
 */
#include "qrx_os4.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __AROS__
#include <proto/dos.h>
#include <dos/dostags.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

/* the program of a command line (quoted or not) and the rest after it */
static void split_command(const char *cmd, char *prog, size_t n, const char **rest)
{
    size_t i = 0;
    while (*cmd == ' ' || *cmd == '\t')
        cmd++;
    if (*cmd == '"') {
        cmd++;
        while (*cmd && *cmd != '"' && i + 1 < n)
            prog[i++] = *cmd++;
        if (*cmd == '"')
            cmd++;
    } else {
        while (*cmd && *cmd != ' ' && *cmd != '\t' && i + 1 < n)
            prog[i++] = *cmd++;
    }
    prog[i] = 0;
    *rest = cmd;
}

/* SYS_Output: the host path of the program's file handle (a BPTR). For an asynchronous
 * command the handle belongs to the command from now on (dos closes it when it ends), so it is
 * closed here and the command writes to its file by name. */
static const char *output_path(qrx_mos_t *m, uint32_t fh, int async, char *buf, size_t n)
{
    uint32_t g = fh << 2, idx;
    qrx_mos_file_t *f;
    if (!fh || !qrx_mos_valid(m, g, 44))
        return NULL;
    idx = qrx_mos_rd32(m, g + 36);                              /* fh_Args */
    if (idx == 0 || idx > QRX_MOS_MAX_FILES || !m->files[idx - 1].used || m->files[idx - 1].guest != g)
        return NULL;
    f = &m->files[idx - 1];
    if (!f->host || f->is_std)
        return NULL;
    snprintf(buf, n, "%s", f->host);
    if (f->fp)
        fflush(f->fp);
    if (async) {
        if (f->fp)
            fclose(f->fp);
        free(f->host);
        memset(f, 0, sizeof(*f));
    }
    return buf;
}

const char *qrx_os4_log_path;   /* --log of this QRXOS4, for the programs it starts */
static unsigned qrx_os4_children;

/* (command, async, SYS_Output handle or 0): the return code (async: 0 when started), -1 when it
 * could not start */
int32_t qrx_os4_system(qrx_mos_t *m, const char *cmd, int async, uint32_t outfh)
{
    char outbuf[1024];
    const char *outp;
    char prog[512], host[1024], line[4096];
    const char *rest;
    uint8_t *data;
    uint32_t len = 0;
    int os4;
    split_command(cmd, prog, sizeof(prog), &rest);
    data = prog[0] ? qrx_os4_read_all(m, prog, &len) : NULL;
    os4 = data && qrx_os4_is_os4(data, len);
    free(data);
    if (os4 && !qrx_mos_host_path(m, prog, host, sizeof(host)))   /* nonzero when it found one */
        os4 = 0;
    outp = output_path(m, outfh, async, outbuf, sizeof(outbuf));
#ifdef __AROS__
    {
        BPTR in, out;
        LONG rc;
        if (os4) {
            /* the program as large as this one (a launcher's 112 MB program does not fit the
             * default), and its log next to this one's */
            int k = snprintf(line, sizeof(line), "C:QRXOS4 --mem %u", (unsigned)(m->mem_size >> 20));
            if (qrx_os4_log_path && k > 0 && (size_t)k < sizeof(line))
                k += snprintf(line + k, sizeof(line) - (size_t)k, " --log \"%s.%u\"", qrx_os4_log_path,
                              ++qrx_os4_children);
            if (k > 0 && (size_t)k < sizeof(line))
                snprintf(line + k, sizeof(line) - (size_t)k, " \"%s\"%s", host, rest);
        }
        else
            snprintf(line, sizeof(line), "%s", cmd);
        if (outp) {
            size_t k = strlen(line);
            snprintf(line + k, sizeof(line) - k, " >\"%s\"", outp);
        }
        qrx_mos_log(m, "SystemTagList(\"%s\")%s", line, async ? " (asynchronous)" : "");
        in = Open((CONST_STRPTR)"NIL:", MODE_OLDFILE);
        out = Open((CONST_STRPTR)"NIL:", MODE_NEWFILE);
        rc = SystemTags((CONST_STRPTR)line, SYS_Input, (IPTR)in, SYS_Output, (IPTR)out,
                        SYS_Asynch, (IPTR)(async ? TRUE : FALSE), TAG_DONE);
        if (!async || rc == -1) {
            Close(in);
            Close(out);
        }
        return async && rc != -1 ? 0 : (int32_t)rc;
    }
#else
    {
        char self[1024];
        size_t n = 0;
        uint32_t i;
        ssize_t k;
        if (!os4) {
            qrx_mos_log(m, "SystemTagList(\"%s\") refused: no Amiga shell on the host", cmd);
            return -1;
        }
        k = readlink("/proc/self/exe", self, sizeof(self) - 1);
        if (k <= 0)
            return -1;
        self[k] = 0;
        n += (size_t)snprintf(line + n, sizeof(line) - n, "'%s' --mem %u", self, (unsigned)(m->mem_size >> 20));
        for (i = 0; i < m->nassigns && n < sizeof(line); i++)
            n += (size_t)snprintf(line + n, sizeof(line) - n, " --assign '%s=%s'", m->assigns[i].name,
                                  m->assigns[i].path);
        if (n < sizeof(line))
            n += (size_t)snprintf(line + n, sizeof(line) - n, " '%s'%s </dev/null >'%s' 2>/dev/null%s", host, rest,
                                  outp ? outp : "/dev/null", async ? " &" : "");
        qrx_mos_log(m, "SystemTagList: %s", line);
        {
            int rc = system(line);
            return async ? 0 : (rc == -1 ? -1 : WEXITSTATUS(rc));
        }
    }
#endif
}
