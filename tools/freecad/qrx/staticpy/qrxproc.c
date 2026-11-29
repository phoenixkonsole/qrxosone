/* _qrxproc: starting programs from Python on QRX OS One 64 (AROS), for subprocess.Popen.
 *
 * AROS has no fork(): a program is started by dos.library's SystemTags(), which runs a command line
 * through the shell in a new process and, synchronously, returns its return code. Python's
 * subprocess module (patches/python3.13, the "aros" branch of Popen) calls
 *
 *     _qrxproc.run(command_line, cwd, stdin_fd, stdout_fd, stderr_fd) -> return code
 *
 * with the AROS command line already quoted, cwd as an AROS path or None, and POSIX descriptors
 * (-1: NIL:) whose DOS file handles the C library gives out (__get_default_file). The GIL is
 * released while the program runs, so other Python threads (and FreeCAD's GUI) go on.
 * Returns -1 when the program could not be started (as SystemTags does).
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <proto/dos.h>
#include <proto/exec.h>
#include <dos/dostags.h>
#include <stdio.h>

static BPTR handle_for(int fd, BPTR *opened, LONG mode)
{
    long fh = 0;
    if (fd >= 0 && __get_default_file(fd, &fh) == 0 && fh)
        return (BPTR)fh;
    *opened = Open((CONST_STRPTR)"NIL:", mode);
    return *opened;
}

static PyObject *qrxproc_run(PyObject *self, PyObject *args)
{
    const char *cmd, *cwd = NULL;
    int in_fd = -1, out_fd = -1, err_fd = -1;
    (void)self;
    if (!PyArg_ParseTuple(args, "sziii", &cmd, &cwd, &in_fd, &out_fd, &err_fd))
        return NULL;

    BPTR in_open = BNULL, out_open = BNULL, err_open = BNULL, dir = BNULL;
    BPTR in = handle_for(in_fd, &in_open, MODE_OLDFILE);
    BPTR out = handle_for(out_fd, &out_open, MODE_NEWFILE);
    BPTR err = handle_for(err_fd, &err_open, MODE_NEWFILE);
    if (cwd && *cwd) {
        dir = Lock((CONST_STRPTR)cwd, SHARED_LOCK);
        if (!dir) {
            if (in_open) Close(in_open);
            if (out_open) Close(out_open);
            if (err_open) Close(err_open);
            errno = ENOENT;
            return PyErr_SetFromErrnoWithFilename(PyExc_FileNotFoundError, cwd);
        }
    }
    LONG rc;
    Py_BEGIN_ALLOW_THREADS
    /* NP_CurrentDir: the new process owns (and unlocks) the lock */
    rc = SystemTags((CONST_STRPTR)cmd,
                    SYS_Input, (IPTR)in, SYS_Output, (IPTR)out, SYS_Error, (IPTR)err,
                    SYS_Asynch, FALSE, SYS_UserShell, TRUE,
                    dir ? NP_CurrentDir : TAG_IGNORE, (IPTR)dir,
                    TAG_END);
    Py_END_ALLOW_THREADS
    if (rc == -1 && dir)
        UnLock(dir);
    if (in_open) Close(in_open);
    if (out_open) Close(out_open);
    if (err_open) Close(err_open);
    return PyLong_FromLong(rc);
}

static PyMethodDef qrxproc_methods[] = {
    {"run", qrxproc_run, METH_VARARGS,
     "run(command_line, cwd, stdin_fd, stdout_fd, stderr_fd) -> return code (-1: not started)"},
    {NULL, NULL, 0, NULL}
};

static struct PyModuleDef qrxproc_module = {
    PyModuleDef_HEAD_INIT, "_qrxproc", "Starting programs on AROS (SystemTags)", -1, qrxproc_methods
};

PyMODINIT_FUNC PyInit__qrxproc(void)
{
    return PyModule_Create(&qrxproc_module);
}
