/* qrx_wbhandler.c: QRXDesktop is the Workbench (included at the end of qrx_shell.c).
 *
 * workbench.library sends the requests a Workbench application carries out to the port given to
 * RegisterWorkbench(): open a drawer (OpenWorkbenchObject() on a directory, the WBOPEN of
 * programs and of ARexx), an object changed (UpdateWorkbench()), the Workbench screen is shown or
 * hidden. Drawers open in QRX Drive. Only one program can be the Workbench at a time; where
 * another one already is (Wanderer on a borrowed screen), QRXDesktop stays an ordinary program.
 * Programs with icons start through OpenWorkbenchObject() (qrx_open_path in build-desktop.py), so
 * they get a WBStartup message, their ToolTypes and the stack size of their icon. */
#include <workbench/handler.h>

static struct MsgPort *wbh_port;
static int wbh_registered;

static void qrx_wb_register(void)
{
    if (!WorkbenchBase) WorkbenchBase = OpenLibrary((STRPTR)"workbench.library", 44);
    if (!WorkbenchBase) return;
    wbh_port = CreateMsgPort();
    if (!wbh_port) return;
    wbh_registered = RegisterWorkbench(wbh_port) ? 1 : 0;
    if (!wbh_registered) {
        DeleteMsgPort(wbh_port);
        wbh_port = NULL;
    }
}

static ULONG qrx_wb_sigmask(void)
{
    return wbh_registered ? 1UL << wbh_port->mp_SigBit : 0;
}

static void qrx_wb_handle(void)
{
    struct WBHandlerMessage *m;
    if (!wbh_registered) return;
    while ((m = (struct WBHandlerMessage *)GetMsg(wbh_port)) != NULL) {
        char name[FILE_PATH_LEN];
        name[0] = 0;
        if (m->wbhm_Type == WBHM_TYPE_OPEN && m->wbhm_Data.Open.Name)
            tb_copy(name, sizeof(name), (const char *)m->wbhm_Data.Open.Name);
        else if (m->wbhm_Type == WBHM_TYPE_UPDATE && m->wbhm_Data.Update.Name)
            tb_copy(name, sizeof(name), (const char *)m->wbhm_Data.Update.Name);
        ReplyMsg((struct Message *)m);
        if (m->wbhm_Type == WBHM_TYPE_OPEN && name[0]) {
            open_filemanager(name);
        } else if (m->wbhm_Type == WBHM_TYPE_UPDATE && g_files) {
            /* the drawer shown in QRX Drive may have changed */
            qrx_load_directory(g_files_path);
            redraw_filemanager();
            qrx_scan_desktop();
            redraw_desktop();
        }
    }
}

static void qrx_wb_unregister(void)
{
    struct Message *m;
    if (wbh_registered) {
        UnregisterWorkbench(wbh_port);
        wbh_registered = 0;
    }
    if (wbh_port) {
        while ((m = GetMsg(wbh_port)) != NULL) ReplyMsg(m);
        DeleteMsgPort(wbh_port);
        wbh_port = NULL;
    }
    if (WorkbenchBase) {
        CloseLibrary(WorkbenchBase);
        WorkbenchBase = NULL;
    }
}
