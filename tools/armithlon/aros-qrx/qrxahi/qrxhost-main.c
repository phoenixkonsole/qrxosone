/*
 * qrxhost.audio: the AHI driver of QRX OS One 64. AHI mixes in the guest; the slave process
 * hands each mixed buffer to the 68100EC64 board's sound ring (QEC64_AUDIO_*, see
 * upstream/armithlon/2.6/engine/include/qrx_ec64_board.h), which the engine plays on the host's
 * audio output at 48 kHz (or writes into a WAV file with --audio-wav). Playback only.
 * The 32-bit QRX OS One has the same driver on the ARMithlon door
 * (upstream/armithlon/2.6/engine/guest/aros/ahi/qrxhost_audio.c); the mode ID is the same.
 */

#include <config.h>

#include <devices/ahi.h>
#include <dos/dostags.h>
#include <exec/memory.h>
#include <libraries/ahi_sub.h>
#include <proto/ahi_sub.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/utility.h>

#include <stddef.h>

#include "library.h"
#include "DriverData.h"

/* The board's registers, in the CPU's device window (long mode) */
#define BOARD_Q(off) (*(volatile UQUAD *)(0xFFFFFFFF00000000ULL + (off)))
#define BOARD_L(off) (*(volatile ULONG *)(0xFFFFFFFF00000000ULL + (off)))
#define BOARD_MAGIC  0x5152584543363442ULL   /* "QRXEC64B" */
#define AUDIO_ADDR   0x0500u   /* .q */
#define AUDIO_FRAMES 0x0508u   /* .l */
#define AUDIO_GO     0x050Cu   /* .l write: queue; read: frames taken */
#define AUDIO_QUEUED 0x0510u   /* .l read */
#define AUDIO_RATE   0x0514u   /* .l read: 48000 */
#define AUDIO_RING   65536u

#define HOST_RATE 48000u
/* Keep this much queued on the host: 60 ms, clean with AROS's 20 ms Delay() (as the 32-bit
 * driver) */
#define QUEUE_TARGET_FRAMES 2880u

#define dd ((struct QRXHostData*) AudioCtrl->ahiac_DriverData)

#include <aros/asmcall.h>

AROS_UFP3(void, SlaveEntry,
          AROS_UFPA(STRPTR, argPtr, A0),
          AROS_UFPA(ULONG, argSize, D0),
          AROS_UFPA(struct ExecBase *, SysBase, A6));

#ifdef PROCGW
PROCGW( static, void,  slaveentry, SlaveEntry );
#else
#define slaveentry SlaveEntry
#endif

BOOL
QRXHostBoard( void )
{
  return BOARD_Q( 0 ) == BOARD_MAGIC && BOARD_L( AUDIO_RATE ) == HOST_RATE;
}

/******************************************************************************
** Custom driver init *********************************************************
******************************************************************************/

BOOL
DriverInit( struct DriverBase* AHIsubBase )
{
  struct QRXHostBase* QRXHostBase = (struct QRXHostBase*) AHIsubBase;

  QRXHostBase->dosbase = (struct DosLibrary *) OpenLibrary( DOSNAME, 37 );

  if( QRXHostBase->dosbase == NULL )
  {
    Req( "Unable to open 'dos.library' version 37.\n" );
    return FALSE;
  }

  // Without the board's sound ring the modes are not added
  if( !QRXHostBoard() )
  {
    return FALSE;
  }

  return TRUE;
}

VOID
DriverCleanup( struct DriverBase* AHIsubBase )
{
  struct QRXHostBase* QRXHostBase = (struct QRXHostBase*) AHIsubBase;

  CloseLibrary( (struct Library*) DOSBase );
}

/******************************************************************************
** AHIsub_AllocAudio **********************************************************
******************************************************************************/

ULONG
_AHIsub_AllocAudio( struct TagItem*         taglist,
                    struct AHIAudioCtrlDrv* AudioCtrl,
                    struct DriverBase*      AHIsubBase )
{
  struct QRXHostBase* QRXHostBase = (struct QRXHostBase*) AHIsubBase;

  // The host mixes the ring with every other sound itself: several AHI
  // clients at once are fine.
  AudioCtrl->ahiac_DriverData = AllocVec( sizeof( struct QRXHostData ),
                                          MEMF_CLEAR | MEMF_PUBLIC );

  if( dd == NULL )
  {
    return AHISF_ERROR;
  }

  dd->slavesignal  = -1;
  dd->mastersignal = AllocSignal( -1 );
  dd->mastertask   = (struct Process*) FindTask( NULL );
  dd->ahisubbase   = QRXHostBase;

  if( dd->mastersignal == -1 )
  {
    return AHISF_ERROR;
  }

  // The board plays 48 kHz only
  AudioCtrl->ahiac_MixFreq = HOST_RATE;

  return ( AHISF_KNOWSTEREO |
           AHISF_MIXING |
           AHISF_TIMING );
}

/******************************************************************************
** AHIsub_FreeAudio ***********************************************************
******************************************************************************/

void
_AHIsub_FreeAudio( struct AHIAudioCtrlDrv* AudioCtrl,
                   struct DriverBase*      AHIsubBase )
{
  if( AudioCtrl->ahiac_DriverData != NULL )
  {
    if( dd->mastersignal != -1 )
    {
      FreeSignal( dd->mastersignal );
    }
    FreeVec( AudioCtrl->ahiac_DriverData );
    AudioCtrl->ahiac_DriverData = NULL;
  }
}

void
_AHIsub_Disable( struct AHIAudioCtrlDrv* AudioCtrl,
                 struct DriverBase*      AHIsubBase )
{
  Forbid();
}

void
_AHIsub_Enable( struct AHIAudioCtrlDrv* AudioCtrl,
                struct DriverBase*      AHIsubBase )
{
  Permit();
}

/******************************************************************************
** AHIsub_Start ***************************************************************
******************************************************************************/

ULONG
_AHIsub_Start( ULONG                   flags,
               struct AHIAudioCtrlDrv* AudioCtrl,
               struct DriverBase*      AHIsubBase )
{
  struct QRXHostBase* QRXHostBase = (struct QRXHostBase*) AHIsubBase;

  AHIsub_Stop( flags, AudioCtrl );

  if( flags & AHISF_RECORD )
  {
    return AHIE_UNKNOWN;
  }

  if( flags & AHISF_PLAY )
  {
    struct TagItem proctags[] =
    {
      { NP_Entry,     (IPTR) &slaveentry },
      { NP_Name,      (IPTR) LibName     },
      { NP_Priority,  10                 },
      { NP_StackSize, 32768              },
      { TAG_DONE,     0                  }
    };

    dd->mixbuffer = AllocVec( AudioCtrl->ahiac_BuffSize, MEMF_ANY | MEMF_PUBLIC );

    if( dd->mixbuffer == NULL ) return AHIE_NOMEM;

    if( AudioCtrl->ahiac_BuffType != AHIST_S16S )
    {
      dd->frames = AllocVec( AudioCtrl->ahiac_BuffSamples * 4 + 16, MEMF_ANY | MEMF_PUBLIC );

      if( dd->frames == NULL ) return AHIE_NOMEM;
    }

    Forbid();

    dd->slavetask = CreateNewProc( proctags );

    if( dd->slavetask != NULL )
    {
      dd->slavetask->pr_Task.tc_UserData = AudioCtrl;
    }

    Permit();

    if( dd->slavetask == NULL )
    {
      return AHIE_NOMEM;
    }

    Wait( 1L << dd->mastersignal );  // Wait for the slave to come alive

    if( dd->slavetask == NULL )      // Is it alive or dead?
    {
      return AHIE_UNKNOWN;
    }
  }

  return AHIE_OK;
}

void
_AHIsub_Update( ULONG                   flags,
                struct AHIAudioCtrlDrv* AudioCtrl,
                struct DriverBase*      AHIsubBase )
{
}

/******************************************************************************
** AHIsub_Stop ****************************************************************
******************************************************************************/

void
_AHIsub_Stop( ULONG                   flags,
              struct AHIAudioCtrlDrv* AudioCtrl,
              struct DriverBase*      AHIsubBase )
{
  if( flags & AHISF_PLAY )
  {
    if( dd->slavetask != NULL )
    {
      if( dd->slavesignal != -1 )
      {
        Signal( (struct Task*) dd->slavetask, 1L << dd->slavesignal );
      }

      Wait( 1L << dd->mastersignal );            // Wait for the slave to end
    }

    FreeVec( dd->mixbuffer );
    dd->mixbuffer = NULL;
    FreeVec( dd->frames );
    dd->frames = NULL;
  }
}

/******************************************************************************
** AHIsub_GetAttr *************************************************************
******************************************************************************/

IPTR
_AHIsub_GetAttr( ULONG                   attribute,
                 LONG                    argument,
                 IPTR                    def,
                 struct TagItem*         taglist,
                 struct AHIAudioCtrlDrv* AudioCtrl,
                 struct DriverBase*      AHIsubBase )
{
  switch( attribute )
  {
    case AHIDB_Bits:
      return 16;

    case AHIDB_Frequencies:
      return 1;

    case AHIDB_Frequency:   // Index->Frequency
      return HOST_RATE;

    case AHIDB_Index:       // Frequency->Index
      return 0;

    case AHIDB_Author:
      return (IPTR) "QRX OS One";

    case AHIDB_Copyright:
      return (IPTR) "(C) 2026 QRX";

    case AHIDB_Version:
      return (IPTR) LibIDString;

    case AHIDB_Record:
      return FALSE;

    case AHIDB_Realtime:
      return TRUE;

    case AHIDB_MaxChannels:
      return 128;

    case AHIDB_Outputs:
      return 1;

    case AHIDB_Output:
      return (IPTR) "Host";

    case AHIDB_Inputs:
      return 0;

    default:
      return def;
  }
}

ULONG
_AHIsub_HardwareControl( ULONG                   attribute,
                         LONG                    argument,
                         struct AHIAudioCtrlDrv* AudioCtrl,
                         struct DriverBase*      AHIsubBase )
{
  return 0;
}

/* All channel work stays in AHI's own mixer */

ULONG
_AHIsub_SetVol( UWORD channel, Fixed volume, sposition pan, struct AHIAudioCtrlDrv* AudioCtrl,
                ULONG flags, struct DriverBase* AHIsubBase )
{
  return AHIS_UNKNOWN;
}

ULONG
_AHIsub_SetFreq( UWORD channel, ULONG freq, struct AHIAudioCtrlDrv* AudioCtrl, ULONG flags,
                 struct DriverBase* AHIsubBase )
{
  return AHIS_UNKNOWN;
}

ULONG
_AHIsub_SetSound( UWORD channel, UWORD sound, ULONG offset, LONG length,
                  struct AHIAudioCtrlDrv* AudioCtrl, ULONG flags, struct DriverBase* AHIsubBase )
{
  return AHIS_UNKNOWN;
}

ULONG
_AHIsub_SetEffect( APTR effect, struct AHIAudioCtrlDrv* AudioCtrl, struct DriverBase* AHIsubBase )
{
  return AHIS_UNKNOWN;
}

ULONG
_AHIsub_LoadSound( UWORD sound, ULONG type, APTR info, struct AHIAudioCtrlDrv* AudioCtrl,
                   struct DriverBase* AHIsubBase )
{
  return AHIS_UNKNOWN;
}

ULONG
_AHIsub_UnloadSound( UWORD sound, struct AHIAudioCtrlDrv* AudioCtrl, struct DriverBase* AHIsubBase )
{
  return AHIS_UNKNOWN;
}

/******************************************************************************
** The slave process **********************************************************
******************************************************************************/

#undef SysBase

static void Slave( struct ExecBase* SysBase );

AROS_UFH3(void, SlaveEntry,
          AROS_UFHA(STRPTR, argPtr, A0),
          AROS_UFHA(ULONG, argSize, D0),
          AROS_UFHA(struct ExecBase *, SysBase, A6))
{
  AROS_USERFUNC_INIT
  Slave( SysBase );
  AROS_USERFUNC_EXIT
}

/* The mix as board frames: big endian left << 16 | right */
static const ULONG*
Frames( struct AHIAudioCtrlDrv* AudioCtrl )
{
  ULONG n = AudioCtrl->ahiac_BuffSamples, i;
  ULONG* f = dd->frames;

  switch( AudioCtrl->ahiac_BuffType )
  {
    case AHIST_S16S:  // already the board's format
      return (const ULONG*) dd->mixbuffer;

    case AHIST_M16S:
    {
      const UWORD* s = dd->mixbuffer;
      for( i = 0; i < n; i++ ) f[ i ] = ( (ULONG) s[ i ] << 16 ) | s[ i ];
      break;
    }

    case AHIST_S32S:
    {
      const ULONG* s = dd->mixbuffer;
      for( i = 0; i < n; i++ ) f[ i ] = ( s[ 2 * i ] & 0xffff0000 ) | ( s[ 2 * i + 1 ] >> 16 );
      break;
    }

    case AHIST_M32S:
    {
      const ULONG* s = dd->mixbuffer;
      for( i = 0; i < n; i++ ) f[ i ] = ( s[ i ] & 0xffff0000 ) | ( s[ i ] >> 16 );
      break;
    }

    default:
      for( i = 0; i < n; i++ ) f[ i ] = 0;
      break;
  }

  return f;
}

static void
Slave( struct ExecBase* SysBase )
{
  struct AHIAudioCtrlDrv* AudioCtrl;
  struct QRXHostBase*     QRXHostBase;
  struct DriverBase*      AHIsubBase;   // UtilityBase (CallHookPkt) is in it
  ULONG                   stop;

  AudioCtrl   = (struct AHIAudioCtrlDrv*) FindTask( NULL )->tc_UserData;
  QRXHostBase = dd->ahisubbase;
  AHIsubBase  = (struct DriverBase*) QRXHostBase;

  dd->slavesignal = AllocSignal( -1 );

  if( dd->slavesignal != -1 )
  {
    // Everything set up. Tell the master we're alive and healthy.
    Signal( (struct Task*) dd->mastertask, 1L << dd->mastersignal );

    stop = SIGBREAKF_CTRL_C | ( 1L << dd->slavesignal );

    while( !( SetSignal( 0L, 0L ) & stop ) )
    {
      const ULONG* frames;
      ULONG        left;

      if( BOARD_L( AUDIO_QUEUED ) >= QUEUE_TARGET_FRAMES )
      {
        Delay( 1 );
        continue;
      }

      CallHookPkt( AudioCtrl->ahiac_PlayerFunc, AudioCtrl, NULL );
      CallHookPkt( AudioCtrl->ahiac_MixerFunc, AudioCtrl, dd->mixbuffer );

      frames = Frames( AudioCtrl );
      left   = AudioCtrl->ahiac_BuffSamples;

      // Frames that do not fit into the ring are dropped by the board: hand
      // over what it takes, and wait for room for the rest. A stop does not
      // drop the buffer just mixed: AHI has replied its requests already (the
      // last 20 ms of a CMD_WRITE followed by CloseDevice were lost).
      while( left != 0 )
      {
        ULONG n = left < AUDIO_RING / 2 ? left : AUDIO_RING / 2, took;

        BOARD_Q( AUDIO_ADDR )   = (UQUAD) (IPTR) frames;
        BOARD_L( AUDIO_FRAMES ) = n;
        BOARD_L( AUDIO_GO )     = 1;
        took = BOARD_L( AUDIO_GO );

        frames += took;
        left   -= took;

        if( took < n )
        {
          if( SetSignal( 0L, 0L ) & stop )
          {
            break;
          }
          Delay( 1 );
        }
      }
    }
  }

  FreeSignal( dd->slavesignal );
  dd->slavesignal = -1;

  Forbid();

  // Tell the master we're ending
  Signal( (struct Task*) dd->mastertask, 1L << dd->mastersignal );

  dd->slavetask = NULL;

  // Multitasking resumes when we are gone.
}
