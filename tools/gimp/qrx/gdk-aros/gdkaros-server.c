/* GDK - The GIMP Drawing Kit
 *
 * gdkaros-server.c: the AROS backend's window system side, on Intuition.
 * Copyright (C) 2026 QRX OS One contributors
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * The GDK side of this backend (gdkwindow-aros.c and the rest) comes from GTK's Broadway
 * backend: every toplevel is a cairo image surface, child windows are GDK's own. Where
 * Broadway sends the surfaces to a browser, this file puts them into Intuition windows on the
 * public screen (QRX OS One 64's desktop) and turns IDCMP messages into the same input
 * messages (aros-protocol.h) the GDK side already understands.
 *
 *  - A toplevel is an Intuition window with AmigaOS decorations (title bar, close, depth and
 *    size gadgets); GDK's position and size are those of the inner area. Temporary windows
 *    (menus, tooltips, popups) are borderless and do not take the input focus.
 *  - Drawing: the GDK side marks the painted region; after the frame it is copied into the
 *    window with WritePixelArray (the surface is ARGB32, which on this big-endian machine is
 *    the byte order RECTFMT_ARGB expects). Windows are simple refresh: a revealed part is
 *    copied again from the surface, without asking GTK to paint.
 *  - Input: all windows share one message port. Intuition reports mouse moves to the active
 *    window only, also outside it; positions are made screen relative, and the window under
 *    the pointer is found from the screen's layers. A pointer grab (GTK's menus) gets all
 *    pointer events; a button press makes an implicit grab until its release. Keys are
 *    translated with the keymap (MapRawKey) without Control and Alt, so Ctrl+S is "s" with
 *    GDK_CONTROL_MASK, as GTK expects. The wheel arrives as raw keys NM_WHEEL_*.
 *  - The GLib main loop waits for the port's signal together with its descriptors
 *    (aros_poll, installed with g_main_context_set_poll_func).
 */

#include "config.h"

#define QRX_AROS_NATIVE 1
#include <exec/types.h>
#include <exec/ports.h>
#include <devices/timer.h>
#include <devices/inputevent.h>
#include <devices/rawkeycodes.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <graphics/layers.h>
#include <cybergraphx/cybergraphics.h>
#include <dos/dos.h>
#include <intuition/intuitionbase.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/layers.h>
#include <proto/keymap.h>
#include <proto/cybergraphics.h>

#include "gdkaros-server.h"
#include "gdkprivate-aros.h"
#include "gdkkeysyms.h"

#include <glib.h>
#include <string.h>
#include <poll.h>

/* the libraries this file uses; opened by _gdk_aros_server_new */
struct Library *KeymapBase;
struct Library *CyberGfxBase;
struct Library *LayersBase;

typedef struct {
  gint32 id;
  struct Window *win;          /* NULL while hidden */
  gint x, y, width, height;    /* inner area, screen relative */
  gboolean is_temp;
  gboolean borderless;          /* no Intuition frame: temporary windows, splash, undecorated */
  gboolean visible;
  gboolean modal;
  gint32 transient_for;
  gboolean busy;
  char *title;
  cairo_surface_t *surface;    /* the last surface shown, for refreshes */
} ArosWin;

struct _GdkArosServer {
  GObject parent_instance;

  guint32 next_serial;
  gint32 next_id;
  GHashTable *windows;         /* id -> ArosWin */
  struct Screen *screen;
  struct MsgPort *port;
  struct MsgPort *timer_port;
  struct timerequest *timer_req;
  gboolean timer_open;
  guint32 last_seen_time;

  GQueue *pending;             /* ArosInputMsg made here (grab replies) */

  gint32 focus_id;             /* GDK's focused toplevel, never a temporary window */
  gint32 mouse_id;             /* the window under the pointer */
  gint32 root_x, root_y;
  guint32 buttons;             /* GDK_BUTTONn_MASK */
  guint32 qualifier;           /* the last Intuition qualifier */

  gint32 grab_id;              /* pointer grab, 0: none */
  gboolean grab_owner_events;
  gint32 implicit_grab_id;     /* from a button press until all buttons are up */

  GSource *source;
};

struct _GdkArosServerClass {
  GObjectClass parent_class;
};

static gboolean aros_source_dispatch_messages (GdkArosServer *server);

G_DEFINE_TYPE (GdkArosServer, gdk_aros_server, G_TYPE_OBJECT)

static void
gdk_aros_server_init (GdkArosServer *server)
{
  server->next_serial = 1;
  server->next_id = 1;
}

static void
gdk_aros_server_finalize (GObject *object)
{
  G_OBJECT_CLASS (gdk_aros_server_parent_class)->finalize (object);
}

static void
gdk_aros_server_class_init (GdkArosServerClass *class)
{
  GObjectClass *object_class = G_OBJECT_CLASS (class);
  object_class->finalize = gdk_aros_server_finalize;
}

static guint32
now_ms (void)
{
  return (guint32) (g_get_monotonic_time () / 1000);
}

/* ------------------------------------------------------------------ main loop */

static GdkArosServer *the_server;
static GPollFunc default_poll;

static gboolean
port_has_messages (struct MsgPort *port)
{
  return port && !IsListEmpty (&port->mp_MsgList);
}

/* The main loop's poll: the descriptors (pipes, sockets) through poll() without waiting,
 * and in between a wait on the window port's signal, at most 10 ms at a time so the
 * descriptors are looked at again. Returns as soon as either has something. */
static gint
aros_poll (GPollFD *fds, guint nfds, gint timeout)
{
  GdkArosServer *s = the_server;
  gint64 end = timeout > 0 ? g_get_monotonic_time () + (gint64) timeout * 1000 : 0;

  for (;;)
    {
      gint r = default_poll (fds, nfds, 0);
      gint64 now;
      ULONG sigs, got;
      guint slice;

      if (r != 0)
        return r;
      if (!s || port_has_messages (s->port))
        return 0;
      if (timeout == 0)
        return 0;
      now = g_get_monotonic_time ();
      if (timeout > 0 && now >= end)
        return 0;
      slice = 10;
      if (timeout > 0 && (end - now) / 1000 < slice)
        slice = (guint) ((end - now) / 1000) + 1;

      sigs = (1UL << s->port->mp_SigBit) | SIGBREAKF_CTRL_C;
      if (s->timer_open)
        {
          s->timer_req->tr_node.io_Command = TR_ADDREQUEST;
          s->timer_req->tr_time.tv_secs = 0;
          s->timer_req->tr_time.tv_micro = slice * 1000;
          SendIO ((struct IORequest *) s->timer_req);
          sigs |= 1UL << s->timer_port->mp_SigBit;
          got = Wait (sigs);
          if (!CheckIO ((struct IORequest *) s->timer_req))
            AbortIO ((struct IORequest *) s->timer_req);
          WaitIO ((struct IORequest *) s->timer_req);
        }
      else
        {
          Delay (1);
          got = SetSignal (0, 0) & sigs;
        }
      if (got & SIGBREAKF_CTRL_C)
        {
          SetSignal (0, SIGBREAKF_CTRL_C);
          return 0;
        }
      /* the port's signal stays set while messages wait; the check above sees them */
    }
}

static gboolean
aros_source_prepare (GSource *source, gint *timeout)
{
  GdkArosServer *s = the_server;
  *timeout = -1;
  return s && (port_has_messages (s->port) || !g_queue_is_empty (s->pending));
}

static gboolean
aros_source_check (GSource *source)
{
  GdkArosServer *s = the_server;
  return s && (port_has_messages (s->port) || !g_queue_is_empty (s->pending));
}

static gboolean
aros_source_dispatch (GSource *source, GSourceFunc callback, gpointer data)
{
  GdkArosServer *s = the_server;
  ArosInputMsg *m;

  gdk_threads_enter ();
  while ((m = g_queue_pop_head (s->pending)))
    {
      _gdk_aros_events_got_input (m);
      g_free (m);
    }
  aros_source_dispatch_messages (s);
  gdk_threads_leave ();
  return TRUE;
}

static GSourceFuncs aros_source_funcs = {
  aros_source_prepare, aros_source_check, aros_source_dispatch, NULL
};

GdkArosServer *
_gdk_aros_server_new (const char *display, GError **error)
{
  GdkArosServer *server;
  struct Screen *scr;

  (void) display;
  if (!KeymapBase) KeymapBase = OpenLibrary ((CONST_STRPTR) "keymap.library", 0);
  if (!CyberGfxBase) CyberGfxBase = OpenLibrary ((CONST_STRPTR) "cybergraphics.library", 0);
  if (!LayersBase) LayersBase = OpenLibrary ((CONST_STRPTR) "layers.library", 0);
  if (!CyberGfxBase)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                           "cybergraphics.library is missing: no true colour screen");
      return NULL;
    }
  scr = LockPubScreen (NULL);
  if (!scr)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "no public screen to open windows on");
      return NULL;
    }

  server = g_object_new (GDK_TYPE_AROS_SERVER, NULL);
  server->screen = scr;
  server->windows = g_hash_table_new (NULL, NULL);
  server->pending = g_queue_new ();
  server->port = CreateMsgPort ();
  server->timer_port = CreateMsgPort ();
  if (server->timer_port)
    server->timer_req = (struct timerequest *) CreateIORequest (server->timer_port, sizeof (struct timerequest));
  if (server->timer_req &&
      OpenDevice ((CONST_STRPTR) TIMERNAME, UNIT_MICROHZ, (struct IORequest *) server->timer_req, 0) == 0)
    server->timer_open = TRUE;

  the_server = server;
  server->source = g_source_new (&aros_source_funcs, sizeof (GSource));
  g_source_set_name (server->source, "GDK AROS Intuition");
  g_source_set_priority (server->source, GDK_PRIORITY_EVENTS);
  g_source_set_can_recurse (server->source, TRUE);
  g_source_attach (server->source, NULL);

  default_poll = g_main_context_get_poll_func (NULL);
  g_main_context_set_poll_func (NULL, aros_poll);
  return server;
}

void
_gdk_aros_server_screen_size (GdkArosServer *server, int *width, int *height)
{
  *width = server->screen->Width;
  *height = server->screen->Height;
}

void
_gdk_aros_server_flush (GdkArosServer *server)
{
}

void
_gdk_aros_server_sync (GdkArosServer *server)
{
  WaitBlit ();
}

gulong
_gdk_aros_server_get_next_serial (GdkArosServer *server)
{
  return server->next_serial;
}

guint32
_gdk_aros_server_get_last_seen_time (GdkArosServer *server)
{
  return server->last_seen_time;
}

gboolean
_gdk_aros_server_lookahead_event (GdkArosServer *server, const char *types)
{
  /* whether a mouse move or button event waits: used to skip intermediate moves while
   * dragging a window frame; Intuition does that itself here */
  return FALSE;
}

void
_gdk_aros_server_set_show_keyboard (GdkArosServer *server, gboolean show)
{
}

/* ------------------------------------------------------------------ windows */

static ArosWin *
win_of (GdkArosServer *s, gint32 id)
{
  return g_hash_table_lookup (s->windows, GINT_TO_POINTER (id));
}

static void
outer_borders (GdkArosServer *s, ArosWin *w, int *l, int *t, int *r, int *b)
{
  if (w->win)
    {
      *l = w->win->BorderLeft; *t = w->win->BorderTop; *r = w->win->BorderRight; *b = w->win->BorderBottom;
    }
  else if (w->is_temp || w->borderless)
    *l = *t = *r = *b = 0;
  else
    {
      /* before the window opens: the screen's border sizes, a title bar of the screen font
       * and the size gadget in the bottom border */
      struct Screen *scr = s->screen;
      *l = scr->WBorLeft;
      *t = scr->WBorTop + (scr->Font ? scr->Font->ta_YSize : 8) + 1;
      *r = scr->WBorRight;
      *b = scr->WBorBottom + 8;
    }
}

void
_gdk_aros_server_window_frame (GdkArosServer *server, gint id, int *l, int *t, int *r, int *b)
{
  ArosWin *w = win_of (server, id);
  if (!w) { *l = *t = *r = *b = 0; return; }
  outer_borders (server, w, l, t, r, b);
}

guint32
_gdk_aros_server_new_window (GdkArosServer *server, int x, int y, int width, int height, gboolean is_temp)
{
  ArosWin *w = g_new0 (ArosWin, 1);
  w->id = server->next_id++;
  w->x = x; w->y = y;
  w->width = MAX (width, 1); w->height = MAX (height, 1);
  w->is_temp = is_temp;
  g_hash_table_insert (server->windows, GINT_TO_POINTER (w->id), w);
  server->next_serial++;
  return w->id;
}

/* closes an Intuition window that shares the port: its waiting messages go first */
static void
close_window_safely (struct Window *win)
{
  struct IntuiMessage *msg;
  struct Node *succ;

  Forbid ();
  msg = (struct IntuiMessage *) win->UserPort->mp_MsgList.lh_Head;
  while ((succ = msg->ExecMessage.mn_Node.ln_Succ))
    {
      if (msg->IDCMPWindow == win)
        {
          Remove ((struct Node *) msg);
          ReplyMsg ((struct Message *) msg);
        }
      msg = (struct IntuiMessage *) succ;
    }
  win->UserPort = NULL;
  ModifyIDCMP (win, 0);
  Permit ();
  CloseWindow (win);
}

#define AROS_IDCMP (IDCMP_MOUSEMOVE | IDCMP_MOUSEBUTTONS | IDCMP_RAWKEY | IDCMP_ACTIVEWINDOW | \
                    IDCMP_INACTIVEWINDOW | IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW | IDCMP_CLOSEWINDOW | \
                    IDCMP_REFRESHWINDOW)

static void blit (ArosWin *w, int x, int y, int width, int height);

static gboolean
open_window (GdkArosServer *s, ArosWin *w)
{
  int l, t, r, b;
  struct Window *win;

  outer_borders (s, w, &l, &t, &r, &b);
  if (w->is_temp || w->borderless)
    win = OpenWindowTags (NULL,
                          WA_PubScreen, (IPTR) s->screen,
                          WA_Left, w->x, WA_Top, w->y,
                          WA_Width, w->width, WA_Height, w->height,
                          WA_Borderless, TRUE, WA_Activate, !w->is_temp,
                          WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                          WA_SimpleRefresh, TRUE, WA_NoCareRefresh, FALSE,
                          WA_AutoAdjust, TRUE,
                          WA_IDCMP, 0,
                          TAG_DONE);
  else
    win = OpenWindowTags (NULL,
                          WA_PubScreen, (IPTR) s->screen,
                          WA_Left, MAX (w->x - l, 0), WA_Top, MAX (w->y - t, 0),
                          WA_InnerWidth, w->width, WA_InnerHeight, w->height,
                          WA_Title, (IPTR) (w->title ? w->title : ""),
                          WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE,
                          WA_SizeGadget, TRUE, WA_SizeBBottom, TRUE,
                          WA_MinWidth, 64, WA_MinHeight, 32, WA_MaxWidth, ~0, WA_MaxHeight, ~0,
                          WA_Activate, TRUE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                          WA_SimpleRefresh, TRUE, WA_NoCareRefresh, FALSE,
                          WA_NewLookMenus, TRUE, WA_AutoAdjust, TRUE,
                          WA_IDCMP, 0,
                          TAG_DONE);
  if (!win)
    return FALSE;
  win->UserPort = s->port;
  win->UserData = (APTR) w;
  ModifyIDCMP (win, AROS_IDCMP);
  w->win = win;
  if (w->busy)
    SetWindowPointer (win, WA_BusyPointer, TRUE, TAG_DONE);
  /* where Intuition put it (AutoAdjust), as GDK coordinates */
  w->x = win->LeftEdge + win->BorderLeft;
  w->y = win->TopEdge + win->BorderTop;
  if (w->surface)
    blit (w, 0, 0, w->width, w->height);
  return TRUE;
}

void
_gdk_aros_server_destroy_window (GdkArosServer *server, gint id)
{
  ArosWin *w = win_of (server, id);
  if (!w)
    return;
  if (w->win)
    close_window_safely (w->win);
  if (server->grab_id == id) server->grab_id = 0;
  if (server->implicit_grab_id == id) server->implicit_grab_id = 0;
  if (server->mouse_id == id) server->mouse_id = 0;
  if (server->focus_id == id) server->focus_id = 0;
  if (w->surface)
    cairo_surface_destroy (w->surface);
  g_free (w->title);
  g_hash_table_remove (server->windows, GINT_TO_POINTER (id));
  g_free (w);
  server->next_serial++;
}

gboolean
_gdk_aros_server_window_show (GdkArosServer *server, gint id)
{
  ArosWin *w = win_of (server, id);
  server->next_serial++;
  if (!w || w->visible)
    return FALSE;
  w->visible = TRUE;
  return open_window (server, w);
}

gboolean
_gdk_aros_server_window_hide (GdkArosServer *server, gint id)
{
  ArosWin *w = win_of (server, id);
  server->next_serial++;
  if (!w || !w->visible)
    return FALSE;
  w->visible = FALSE;
  if (w->win)
    {
      close_window_safely (w->win);
      w->win = NULL;
    }
  if (server->implicit_grab_id == id) server->implicit_grab_id = 0;
  if (server->mouse_id == id) server->mouse_id = 0;
  return TRUE;
}

void
_gdk_aros_server_window_focus (GdkArosServer *server, gint id)
{
  ArosWin *w = win_of (server, id);
  if (w && w->win && !w->is_temp)
    {
      ActivateWindow (w->win);
      WindowToFront (w->win);
    }
}

void
_gdk_aros_server_window_raise (GdkArosServer *server, gint id)
{
  ArosWin *w = win_of (server, id);
  if (w && w->win)
    WindowToFront (w->win);
}

void
_gdk_aros_server_window_lower (GdkArosServer *server, gint id)
{
  ArosWin *w = win_of (server, id);
  if (w && w->win)
    WindowToBack (w->win);
}

void
_gdk_aros_server_window_set_transient_for (GdkArosServer *server, gint id, gint parent)
{
  ArosWin *w = win_of (server, id);
  if (w)
    w->transient_for = parent;
}

void
_gdk_aros_server_window_set_modal_hint (GdkArosServer *server, gint id, gboolean modal_hint)
{
  ArosWin *w = win_of (server, id);
  if (w)
    w->modal = modal_hint;
}

void
_gdk_aros_server_window_set_title (GdkArosServer *server, gint id, const char *title)
{
  ArosWin *w = win_of (server, id);
  gchar *t;
  if (!w)
    return;
  /* Intuition draws titles in the screen's 8-bit font: Latin-1 */
  t = title ? g_convert_with_fallback (title, -1, "ISO-8859-1", "UTF-8", "?", NULL, NULL, NULL) : NULL;
  if (!t)
    t = g_strdup (title ? title : "");
  if (w->win)
    SetWindowTitles (w->win, (CONST_STRPTR) t, (CONST_STRPTR) ~0);
  g_free (w->title);
  w->title = t;     /* Intuition keeps the pointer */
}

/* frame or not: GTK says it before showing the window (decorations, type hint); for a window that
 * is already open the frame changes by opening it again */
void
_gdk_aros_server_window_set_borderless (GdkArosServer *server, gint id, gboolean borderless)
{
  ArosWin *w = win_of (server, id);
  if (!w || w->is_temp || w->borderless == borderless)
    return;
  w->borderless = borderless;
  if (w->win)
    {
      close_window_safely (w->win);
      w->win = NULL;
      open_window (server, w);
    }
}

void
_gdk_aros_server_window_set_busy (GdkArosServer *server, gint id, gboolean busy)
{
  ArosWin *w = win_of (server, id);
  if (!w || w->busy == busy)
    return;
  w->busy = busy;
  if (w->win)
    SetWindowPointer (w->win, WA_BusyPointer, busy, TAG_DONE);
}

void
_gdk_aros_server_beep (GdkArosServer *server)
{
  DisplayBeep (server->screen);
}

gboolean
_gdk_aros_server_window_move_resize (GdkArosServer *server, gint id, gboolean with_move,
                                     int x, int y, int width, int height)
{
  ArosWin *w = win_of (server, id);
  int l, t, r, b;

  server->next_serial++;
  if (!w)
    return FALSE;
  if (with_move)
    {
      w->x = x;
      w->y = y;
    }
  w->width = MAX (width, 1);
  w->height = MAX (height, 1);
  if (!w->win)
    return TRUE;
  outer_borders (server, w, &l, &t, &r, &b);
  ChangeWindowBox (w->win, with_move ? MAX (w->x - l, 0) : w->win->LeftEdge,
                   with_move ? MAX (w->y - t, 0) : w->win->TopEdge,
                   w->width + l + r, w->height + t + b);
  return TRUE;
}

cairo_surface_t *
_gdk_aros_server_create_surface (int width, int height)
{
  return cairo_image_surface_create (CAIRO_FORMAT_ARGB32, MAX (width, 1), MAX (height, 1));
}

/* copies a part of the window's surface into the window */
static void
blit (ArosWin *w, int x, int y, int width, int height)
{
  int sw, sh;
  unsigned char *data;
  struct Window *win = w->win;

  if (!win || !w->surface)
    return;
  sw = cairo_image_surface_get_width (w->surface);
  sh = cairo_image_surface_get_height (w->surface);
  if (x < 0) { width += x; x = 0; }
  if (y < 0) { height += y; y = 0; }
  if (x + width > sw) width = sw - x;
  if (y + height > sh) height = sh - y;
  /* only the inner area: the borders are Intuition's */
  if (x + width > win->Width - win->BorderLeft - win->BorderRight)
    width = win->Width - win->BorderLeft - win->BorderRight - x;
  if (y + height > win->Height - win->BorderTop - win->BorderBottom)
    height = win->Height - win->BorderTop - win->BorderBottom - y;
  if (width <= 0 || height <= 0)
    return;
  cairo_surface_flush (w->surface);
  data = cairo_image_surface_get_data (w->surface);
  WritePixelArray (data, x, y, cairo_image_surface_get_stride (w->surface), win->RPort,
                   win->BorderLeft + x, win->BorderTop + y, width, height, RECTFMT_ARGB);
}

void
_gdk_aros_server_window_update (GdkArosServer *server, gint id, cairo_surface_t *surface,
                                const cairo_region_t *region)
{
  ArosWin *w = win_of (server, id);
  if (!w || !surface)
    return;
  if (w->surface != surface)
    {
      if (w->surface)
        cairo_surface_destroy (w->surface);
      w->surface = cairo_surface_reference (surface);
      region = NULL;   /* a new surface: everything */
    }
  if (!w->win)
    return;
  if (!region)
    blit (w, 0, 0, cairo_image_surface_get_width (surface), cairo_image_surface_get_height (surface));
  else
    {
      int i, n = cairo_region_num_rectangles (region);
      for (i = 0; i < n; i++)
        {
          cairo_rectangle_int_t rc;
          cairo_region_get_rectangle (region, i, &rc);
          blit (w, rc.x, rc.y, rc.width, rc.height);
        }
    }
  server->next_serial++;
}

gboolean
_gdk_aros_server_window_translate (GdkArosServer *server, gint id, cairo_region_t *area, gint dx, gint dy)
{
  return FALSE;   /* the GDK side redraws; there is no copy on the server */
}

/* ------------------------------------------------------------------ pointer */

static guint32
gdk_state_of (GdkArosServer *s, UWORD q)
{
  guint32 st = 0;
  if (q & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) st |= GDK_SHIFT_MASK;
  if (q & IEQUALIFIER_CAPSLOCK) st |= GDK_LOCK_MASK;
  if (q & IEQUALIFIER_CONTROL) st |= GDK_CONTROL_MASK;
  if (q & (IEQUALIFIER_LALT | IEQUALIFIER_RALT)) st |= GDK_MOD1_MASK;
  if (q & (IEQUALIFIER_LCOMMAND | IEQUALIFIER_RCOMMAND)) st |= GDK_META_MASK | GDK_MOD4_MASK;
  return st | s->buttons;
}

/* our visible window at a screen position, from the screen's layers (they know the order) */
static ArosWin *
window_at (GdkArosServer *s, int rx, int ry)
{
  struct Layer *layer;
  struct Window *win;
  ArosWin *w;

  LockLayerInfo (&s->screen->LayerInfo);
  layer = WhichLayer (&s->screen->LayerInfo, rx, ry);
  UnlockLayerInfo (&s->screen->LayerInfo);
  if (!layer || !(win = layer->Window))
    return NULL;
  w = (ArosWin *) win->UserData;
  if (!w || win_of (s, w->id) != w || w->win != win)
    return NULL;
  /* the borders belong to Intuition */
  if (rx < w->x || ry < w->y || rx >= w->x + w->width || ry >= w->y + w->height)
    return NULL;
  return w;
}

static ArosInputMsg *
new_msg (GdkArosServer *s, guint32 type)
{
  ArosInputMsg *m = g_new0 (ArosInputMsg, 1);
  m->base.type = type;
  m->base.serial = s->next_serial;
  m->base.time = s->last_seen_time;
  return m;
}

static void
send_msg (ArosInputMsg *m)
{
  _gdk_aros_events_got_input (m);
  g_free (m);
}

static void
fill_pointer (GdkArosServer *s, ArosInputMsg *m, ArosWin *target, ArosWin *under)
{
  m->pointer.mouse_window_id = under ? under->id : 0;
  m->pointer.event_window_id = target ? target->id : 0;
  m->pointer.root_x = s->root_x;
  m->pointer.root_y = s->root_y;
  m->pointer.win_x = target ? s->root_x - target->x : s->root_x;
  m->pointer.win_y = target ? s->root_y - target->y : s->root_y;
  m->pointer.state = gdk_state_of (s, (UWORD) s->qualifier);
}

/* where pointer events go: the grab, the implicit grab of a pressed button, or the window
 * under the pointer */
static ArosWin *
pointer_target (GdkArosServer *s, ArosWin *under)
{
  if (s->grab_id)
    {
      if (s->grab_owner_events && under)
        return under;
      return win_of (s, s->grab_id);
    }
  if (s->implicit_grab_id)
    return win_of (s, s->implicit_grab_id);
  return under;
}

static void
crossing (GdkArosServer *s, ArosWin *under)
{
  gint32 id = under ? under->id : 0;
  if (id == s->mouse_id)
    return;
  if (s->mouse_id)
    {
      ArosWin *old = win_of (s, s->mouse_id);
      if (old)
        {
          ArosInputMsg *m = new_msg (s, AROS_EVENT_LEAVE);
          fill_pointer (s, m, old, under);
          m->crossing.mode = GDK_CROSSING_NORMAL;
          send_msg (m);
        }
    }
  s->mouse_id = id;
  if (under)
    {
      ArosInputMsg *m = new_msg (s, AROS_EVENT_ENTER);
      fill_pointer (s, m, under, under);
      m->crossing.mode = GDK_CROSSING_NORMAL;
      send_msg (m);
    }
}

void
_gdk_aros_server_query_mouse (GdkArosServer *server, guint32 *toplevel, gint32 *root_x, gint32 *root_y,
                              guint32 *mask)
{
  ArosWin *under;
  server->root_x = server->screen->MouseX;
  server->root_y = server->screen->MouseY;
  under = window_at (server, server->root_x, server->root_y);
  if (toplevel) *toplevel = under ? under->id : 0;
  if (root_x) *root_x = server->root_x;
  if (root_y) *root_y = server->root_y;
  if (mask) *mask = gdk_state_of (server, (UWORD) server->qualifier);
}

gint32
_gdk_aros_server_get_mouse_toplevel (GdkArosServer *server)
{
  ArosWin *under = window_at (server, server->screen->MouseX, server->screen->MouseY);
  return under ? under->id : 0;
}

GdkGrabStatus
_gdk_aros_server_grab_pointer (GdkArosServer *server, gint id, gboolean owner_events,
                               guint32 event_mask, guint32 time_)
{
  ArosInputMsg *m;
  if (server->grab_id && server->grab_id != id)
    return GDK_GRAB_ALREADY_GRABBED;
  server->grab_id = id;
  server->grab_owner_events = owner_events;
  server->next_serial++;
  m = new_msg (server, AROS_EVENT_GRAB_NOTIFY);
  g_queue_push_tail (server->pending, m);
  return GDK_GRAB_SUCCESS;
}

guint32
_gdk_aros_server_ungrab_pointer (GdkArosServer *server, guint32 time_)
{
  guint32 serial;
  ArosInputMsg *m;
  server->grab_id = 0;
  serial = server->next_serial++;
  m = new_msg (server, AROS_EVENT_UNGRAB_NOTIFY);
  g_queue_push_tail (server->pending, m);
  return serial;
}

/* ------------------------------------------------------------------ keys */

static guint32
keyval_of_special (UWORD code)
{
  switch (code)
    {
    case RAWKEY_ESCAPE: return GDK_KEY_Escape;
    case RAWKEY_BACKSPACE: return GDK_KEY_BackSpace;
    case RAWKEY_TAB: return GDK_KEY_Tab;
    case RAWKEY_RETURN: return GDK_KEY_Return;
    case RAWKEY_KP_ENTER: return GDK_KEY_KP_Enter;
    case RAWKEY_DELETE: return GDK_KEY_Delete;
    case RAWKEY_INSERT: return GDK_KEY_Insert;
    case RAWKEY_HOME: return GDK_KEY_Home;
    case RAWKEY_END: return GDK_KEY_End;
    case RAWKEY_PAGEUP: return GDK_KEY_Page_Up;
    case RAWKEY_PAGEDOWN: return GDK_KEY_Page_Down;
    case RAWKEY_HELP: return GDK_KEY_Help;
    case RAWKEY_UP: return GDK_KEY_Up;
    case RAWKEY_DOWN: return GDK_KEY_Down;
    case RAWKEY_LEFT: return GDK_KEY_Left;
    case RAWKEY_RIGHT: return GDK_KEY_Right;
    case RAWKEY_F1: return GDK_KEY_F1;
    case RAWKEY_F2: return GDK_KEY_F2;
    case RAWKEY_F3: return GDK_KEY_F3;
    case RAWKEY_F4: return GDK_KEY_F4;
    case RAWKEY_F5: return GDK_KEY_F5;
    case RAWKEY_F6: return GDK_KEY_F6;
    case RAWKEY_F7: return GDK_KEY_F7;
    case RAWKEY_F8: return GDK_KEY_F8;
    case RAWKEY_F9: return GDK_KEY_F9;
    case RAWKEY_F10: return GDK_KEY_F10;
    case RAWKEY_F11: return GDK_KEY_F11;
    case RAWKEY_F12: return GDK_KEY_F12;
    case RAWKEY_LSHIFT: return GDK_KEY_Shift_L;
    case RAWKEY_RSHIFT: return GDK_KEY_Shift_R;
    case RAWKEY_CAPSLOCK: return GDK_KEY_Caps_Lock;
    case RAWKEY_CONTROL: return GDK_KEY_Control_L;
    case RAWKEY_LALT: return GDK_KEY_Alt_L;
    case RAWKEY_RALT: return GDK_KEY_Alt_R;
    case RAWKEY_LAMIGA: return GDK_KEY_Meta_L;
    case RAWKEY_RAMIGA: return GDK_KEY_Meta_R;
    case RAWKEY_PAUSE: return GDK_KEY_Pause;
    case RAWKEY_PRTSCREEN: return GDK_KEY_Print;
    case RAWKEY_SCRLOCK: return GDK_KEY_Scroll_Lock;
    case RAWKEY_NUMLOCK: return GDK_KEY_Num_Lock;
    case RAWKEY_KP_PLUS: return GDK_KEY_KP_Add;
    case RAWKEY_KP_MINUS: return GDK_KEY_KP_Subtract;
    case RAWKEY_KP_MULTIPLY: return GDK_KEY_KP_Multiply;
    case RAWKEY_KP_DIVIDE: return GDK_KEY_KP_Divide;
    default: return 0;
    }
}

static guint32
keyval_of (UWORD code, UWORD qual)
{
  guint32 kv = keyval_of_special (code);
  struct InputEvent ie;
  char buf[8];
  LONG n;

  if (kv)
    return kv;
  if (!KeymapBase)
    return 0;
  memset (&ie, 0, sizeof ie);
  ie.ie_Class = IECLASS_RAWKEY;
  ie.ie_Code = code;
  /* the character of the key with Shift and Caps Lock only: Control and Alt are modifiers */
  ie.ie_Qualifier = qual & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT | IEQUALIFIER_CAPSLOCK | IEQUALIFIER_NUMERICPAD);
  n = MapRawKey (&ie, (STRPTR) buf, sizeof buf, NULL);
  if (n == 1)
    {
      unsigned char c = (unsigned char) buf[0];      /* the keymap gives Latin-1 */
      if (c == 0x7f) return GDK_KEY_Delete;
      if (c >= 0x20)
        return gdk_unicode_to_keyval (c);
    }
  return 0;
}

/* ------------------------------------------------------------------ messages */

static void
handle_pointer (GdkArosServer *s, struct IntuiMessage *im)
{
  struct Window *win = im->IDCMPWindow;
  ArosWin *under, *target;
  ArosInputMsg *m;

  s->root_x = win->LeftEdge + im->MouseX;
  s->root_y = win->TopEdge + im->MouseY;
  under = window_at (s, s->root_x, s->root_y);

  if (im->Class == IDCMP_MOUSEMOVE)
    {
      crossing (s, under);
      target = pointer_target (s, under);
      if (!target)
        return;
      m = new_msg (s, AROS_EVENT_POINTER_MOVE);
      fill_pointer (s, m, target, under);
      send_msg (m);
      return;
    }

  /* IDCMP_MOUSEBUTTONS */
  {
    gboolean press;
    guint button;
    guint32 mask;
    switch (im->Code)
      {
      case SELECTDOWN: press = TRUE; button = 1; break;
      case SELECTUP: press = FALSE; button = 1; break;
      case MIDDLEDOWN: press = TRUE; button = 2; break;
      case MIDDLEUP: press = FALSE; button = 2; break;
      case MENUDOWN: press = TRUE; button = 3; break;
      case MENUUP: press = FALSE; button = 3; break;
      default: return;
      }
    mask = button == 1 ? GDK_BUTTON1_MASK : button == 2 ? GDK_BUTTON2_MASK : GDK_BUTTON3_MASK;
    crossing (s, under);
    target = pointer_target (s, under);
    if (press && !target && !s->grab_id)
      return;
    if (press && !s->grab_id && !s->implicit_grab_id && target)
      s->implicit_grab_id = target->id;
    m = new_msg (s, press ? AROS_EVENT_BUTTON_PRESS : AROS_EVENT_BUTTON_RELEASE);
    fill_pointer (s, m, target, under);   /* the state from before the change, as on X11 */
    m->button.button = button;
    if (target)
      send_msg (m);
    else
      g_free (m);
    if (press)
      s->buttons |= mask;
    else
      s->buttons &= ~mask;
    if (!s->buttons)
      s->implicit_grab_id = 0;
  }
}

static void
handle_key (GdkArosServer *s, struct IntuiMessage *im)
{
  UWORD code = im->Code & ~IECODE_UP_PREFIX;
  gboolean up = (im->Code & IECODE_UP_PREFIX) != 0;
  ArosWin *focus;
  ArosInputMsg *m;
  guint32 kv;

  if (code == RAWKEY_NM_WHEEL_UP || code == RAWKEY_NM_WHEEL_DOWN)
    {
      struct Window *win = im->IDCMPWindow;
      ArosWin *under, *target;
      if (up)
        return;
      s->root_x = win->LeftEdge + im->MouseX;
      s->root_y = win->TopEdge + im->MouseY;
      under = window_at (s, s->root_x, s->root_y);
      target = pointer_target (s, under);
      if (!target)
        return;
      m = new_msg (s, AROS_EVENT_SCROLL);
      fill_pointer (s, m, target, under);
      m->scroll.dir = code == RAWKEY_NM_WHEEL_UP ? 0 : 1;
      send_msg (m);
      return;
    }
  if (code >= RAWKEY_NM_WHEEL_LEFT && code <= RAWKEY_NM_BUTTON_FOURTH)
    return;

  kv = keyval_of (code, im->Qualifier);
  if (!kv)
    return;
  /* keys belong to GDK's focus toplevel, also while a menu window is the active one */
  focus = win_of (s, s->focus_id);
  if (!focus)
    {
      struct Window *win = im->IDCMPWindow;
      focus = win ? (ArosWin *) win->UserData : NULL;
    }
  if (!focus)
    return;
  m = new_msg (s, up ? AROS_EVENT_KEY_RELEASE : AROS_EVENT_KEY_PRESS);
  m->key.window_id = focus->id;
  m->key.state = gdk_state_of (s, im->Qualifier);
  m->key.key = kv;
  send_msg (m);
}

static void
send_configure (GdkArosServer *s, ArosWin *w)
{
  struct Window *win = w->win;
  ArosInputMsg *m;
  w->x = win->LeftEdge + win->BorderLeft;
  w->y = win->TopEdge + win->BorderTop;
  w->width = MAX (win->Width - win->BorderLeft - win->BorderRight, 1);
  w->height = MAX (win->Height - win->BorderTop - win->BorderBottom, 1);
  m = new_msg (s, AROS_EVENT_CONFIGURE_NOTIFY);
  m->configure_notify.id = w->id;
  m->configure_notify.x = w->x;
  m->configure_notify.y = w->y;
  m->configure_notify.width = w->width;
  m->configure_notify.height = w->height;
  send_msg (m);
}

static void
send_focus (GdkArosServer *s, gint32 new_id)
{
  ArosInputMsg *m;
  if (new_id == s->focus_id)
    return;
  m = new_msg (s, AROS_EVENT_FOCUS);
  m->focus.old_id = s->focus_id;
  m->focus.new_id = new_id;
  s->focus_id = new_id;
  send_msg (m);
}

static gboolean
aros_source_dispatch_messages (GdkArosServer *s)
{
  struct IntuiMessage *im;

  while ((im = (struct IntuiMessage *) GetMsg (s->port)))
    {
      struct IntuiMessage copy = *im;
      struct Window *win = im->IDCMPWindow;
      ArosWin *w = win ? (ArosWin *) win->UserData : NULL;

      if (copy.Class == IDCMP_REFRESHWINDOW)
        {
          /* simple refresh: copy the revealed parts from the surface while the layer clips */
          BeginRefresh (win);
          if (w && w->surface)
            blit (w, 0, 0, w->width, w->height);
          EndRefresh (win, TRUE);
          ReplyMsg ((struct Message *) im);
          continue;
        }
      ReplyMsg ((struct Message *) im);
      if (!w || win_of (s, w->id) != w || w->win != win)
        continue;

      s->last_seen_time = now_ms ();
      s->qualifier = copy.Qualifier;
      s->next_serial++;

      switch (copy.Class)
        {
        case IDCMP_MOUSEMOVE:
        case IDCMP_MOUSEBUTTONS:
          handle_pointer (s, &copy);
          break;
        case IDCMP_RAWKEY:
          handle_key (s, &copy);
          break;
        case IDCMP_NEWSIZE:
        case IDCMP_CHANGEWINDOW:
          send_configure (s, w);
          break;
        case IDCMP_CLOSEWINDOW:
          {
            ArosInputMsg *m = new_msg (s, AROS_EVENT_DELETE_NOTIFY);
            m->delete_notify.id = w->id;
            send_msg (m);
          }
          break;
        case IDCMP_ACTIVEWINDOW:
          if (!w->is_temp)
            send_focus (s, w->id);
          break;
        case IDCMP_INACTIVEWINDOW:
          {
            /* another window of ours (a menu) keeps the focus where it is */
            struct Window *active = IntuitionBase->ActiveWindow;
            ArosWin *aw = active && active->UserPort == s->port ? (ArosWin *) active->UserData : NULL;
            if (!aw && s->focus_id == w->id)
              {
                send_focus (s, 0);
                if (s->grab_id)
                  {
                    /* the pointer left for another program: a menu would never close */
                    s->grab_id = 0;
                    g_queue_push_tail (s->pending, new_msg (s, AROS_EVENT_UNGRAB_NOTIFY));
                  }
                s->implicit_grab_id = 0;
                s->buttons = 0;
              }
          }
          break;
        }
    }
  return TRUE;
}
