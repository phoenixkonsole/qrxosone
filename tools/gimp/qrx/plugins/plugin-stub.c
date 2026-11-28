/* A GIMP plug-in on QRX OS One 64: the plug-ins are one program, PROGDIR://gimp-plugins
 * (plug-ins/<name>/ is PROGDIR:, two levels up is lib/gimp/3.0). This stub stands in the
 * plug-in's place; it loads that program and runs it in its own process with its own
 * arguments, so the program sees the plug-in's name as argv[0] and picks the plug-in. */
#define QRX_AROS_NATIVE 1
#include <exec/types.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <string.h>

int main(void)
{
  STRPTR args = GetArgStr ();
  BPTR seg = LoadSeg ((CONST_STRPTR) "PROGDIR://gimp-plugins");
  LONG rc;

  if (!seg)
    {
      PutStr ((CONST_STRPTR) "GIMP plug-in: cannot load PROGDIR://gimp-plugins\n");
      return RETURN_FAIL;
    }
  rc = RunCommand (seg, 4 * 1024 * 1024, args ? args : (STRPTR) "\n", args ? strlen ((char *) args) : 1);
  UnLoadSeg (seg);
  return rc;
}
