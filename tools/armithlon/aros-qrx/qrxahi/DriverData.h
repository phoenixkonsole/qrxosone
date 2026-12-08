#ifndef AHI_Drivers_QRXHost_DriverData_h
#define AHI_Drivers_QRXHost_DriverData_h

#include <exec/libraries.h>
#include <dos/dos.h>
#include <proto/dos.h>

#include "DriverBase.h"

struct QRXHostBase
{
    struct DriverBase driverbase;
    struct DosLibrary* dosbase;
};

#define DRIVERBASE_SIZEOF (sizeof (struct QRXHostBase))

#define DOSBase (*(struct DosLibrary**) &QRXHostBase->dosbase)

struct QRXHostData
{
    struct DriverData   driverdata;
    BYTE                mastersignal;
    BYTE                slavesignal;
    struct Process*     mastertask;
    struct Process*     slavetask;
    struct QRXHostBase* ahisubbase;
    APTR                mixbuffer;
    ULONG*              frames;     /* the mix as board frames when it is not 16-bit stereo */
};

#endif /* AHI_Drivers_QRXHost_DriverData_h */
