/* A GIMP plug-in on QRX OS One 64: the plug-ins are one program, PROGDIR://gimp-plugins
 * (plug-ins/<name>/ is PROGDIR:, two levels up is lib/gimp/3.0). This stub stands in the
 * plug-in's place; it loads that program and runs it with its own arguments in a process of
 * its own, named after the plug-in, so the program sees the plug-in's name as argv[0] and picks
 * the plug-in. The stub waits for it and returns its return code.
 *
 * Not RunCommand in the stub's process: the program would share the stub's C library bases,
 * its exit handlers (atexit, GLib's) would run when the stub ends, after UnLoadSeg, in freed
 * code. A process of its own runs them at its own end; DOS unloads the program after that
 * (NP_FreeSeglist). NP_NotifyOnDeath: DOS signals the stub (SIGF_CHILD) as the very last
 * thing of the process, so no code of the stub runs in it. The return code does not come
 * back; the stub returns 0 when the program ran.
 *
 * GIMP itself does not use the stubs on QRX OS One 64: it starts gimp-plugins directly with
 * the plug-in's path as argv[0] (gimpplugin.c). They are there so that GIMP finds the plug-ins,
 * and so that a plug-in can be started by hand. */
#define QRX_AROS_NATIVE 1
#include <exec/types.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/dostags.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>

int main(void)
{
  STRPTR args = GetArgStr ();
  struct Process *me = (struct Process *) FindTask (NULL);
  char name[256];
  BPTR seg, home, dir;

  /* the plug-in's name: the command name the stub was started with, else its task name */
  if (!GetProgramName ((STRPTR) name, sizeof name) || !name[0])
    strncpy (name, me->pr_Task.tc_Node.ln_Name, sizeof name - 1), name[sizeof name - 1] = 0;

  seg = LoadSeg ((CONST_STRPTR) "PROGDIR://gimp-plugins");
  if (!seg)
    {
      PutStr ((CONST_STRPTR) "GIMP plug-in: cannot load PROGDIR://gimp-plugins\n");
      return RETURN_FAIL;
    }
  SetSignal (0, SIGF_CHILD);
  home = DupLock (GetProgramDir ());
  dir = DupLock (me->pr_CurrentDir);
  if (!CreateNewProcTags (NP_Seglist, (IPTR) seg, NP_FreeSeglist, TRUE,
                          NP_Name, (IPTR) name, NP_CommandName, (IPTR) name,
                          NP_Arguments, (IPTR) (args ? args : (STRPTR) "\n"),
                          NP_Input, (IPTR) Input (), NP_CloseInput, FALSE,
                          NP_Output, (IPTR) Output (), NP_CloseOutput, FALSE,
                          NP_Error, (IPTR) (me->pr_CES ? me->pr_CES : Output ()), NP_CloseError, FALSE,
                          NP_CurrentDir, (IPTR) dir, NP_HomeDir, (IPTR) home,
                          NP_Cli, TRUE, NP_StackSize, 4 * 1024 * 1024, NP_NotifyOnDeath, TRUE,
                          TAG_DONE))
    {
      UnLock (dir); UnLock (home); UnLoadSeg (seg);
      return RETURN_FAIL;
    }
  Wait (SIGF_CHILD);
  return RETURN_OK;
}
