#ifndef __AROS_PROTOCOL_H__
#define __AROS_PROTOCOL_H__

#include <glib.h>

typedef struct  {
    gint32 x, y;
    gint32 width, height;
} ArosRect;

typedef enum {
  AROS_EVENT_ENTER = 'e',
  AROS_EVENT_LEAVE = 'l',
  AROS_EVENT_POINTER_MOVE = 'm',
  AROS_EVENT_BUTTON_PRESS = 'b',
  AROS_EVENT_BUTTON_RELEASE = 'B',
  AROS_EVENT_TOUCH = 't',
  AROS_EVENT_SCROLL = 's',
  AROS_EVENT_KEY_PRESS = 'k',
  AROS_EVENT_KEY_RELEASE = 'K',
  AROS_EVENT_GRAB_NOTIFY = 'g',
  AROS_EVENT_UNGRAB_NOTIFY = 'u',
  AROS_EVENT_CONFIGURE_NOTIFY = 'w',
  AROS_EVENT_DELETE_NOTIFY = 'W',
  AROS_EVENT_SCREEN_SIZE_CHANGED = 'd',
  AROS_EVENT_FOCUS = 'f'
} ArosEventType;

typedef enum {
  AROS_OP_GRAB_POINTER = 'g',
  AROS_OP_UNGRAB_POINTER = 'u',
  AROS_OP_NEW_SURFACE = 's',
  AROS_OP_SHOW_SURFACE = 'S',
  AROS_OP_HIDE_SURFACE = 'H',
  AROS_OP_RAISE_SURFACE = 'r',
  AROS_OP_LOWER_SURFACE = 'R',
  AROS_OP_DESTROY_SURFACE = 'd',
  AROS_OP_MOVE_RESIZE = 'm',
  AROS_OP_SET_TRANSIENT_FOR = 'p',
  AROS_OP_PUT_RGB = 'i',
  AROS_OP_REQUEST_AUTH = 'l',
  AROS_OP_AUTH_OK = 'L',
  AROS_OP_DISCONNECTED = 'D',
  AROS_OP_PUT_BUFFER = 'b',
  AROS_OP_SET_SHOW_KEYBOARD = 'k',
} ArosOpType;

typedef struct {
  guint32 type;
  guint32 serial;
  guint64 time;
} ArosInputBaseMsg;

typedef struct {
  ArosInputBaseMsg base;
  guint32 mouse_window_id; /* The real window, not taking grabs into account */
  guint32 event_window_id;
  gint32 root_x;
  gint32 root_y;
  gint32 win_x;
  gint32 win_y;
  guint32 state;
} ArosInputPointerMsg;

typedef struct {
  ArosInputPointerMsg pointer;
  guint32 mode;
} ArosInputCrossingMsg;

typedef struct {
  ArosInputPointerMsg pointer;
  guint32 button;
} ArosInputButtonMsg;

typedef struct {
  ArosInputPointerMsg pointer;
  gint32 dir;
} ArosInputScrollMsg;

typedef struct {
  ArosInputBaseMsg base;
  guint32 touch_type;
  guint32 event_window_id;
  guint32 sequence_id;
  guint32 is_emulated;
  gint32 root_x;
  gint32 root_y;
  gint32 win_x;
  gint32 win_y;
  guint32 state;
} ArosInputTouchMsg;

typedef struct {
  ArosInputBaseMsg base;
  guint32 window_id;
  guint32 state;
  gint32 key;
} ArosInputKeyMsg;

typedef struct {
  ArosInputBaseMsg base;
  gint32 res;
} ArosInputGrabReply;

typedef struct {
  ArosInputBaseMsg base;
  gint32 id;
  gint32 x;
  gint32 y;
  gint32 width;
  gint32 height;
} ArosInputConfigureNotify;

typedef struct {
  ArosInputBaseMsg base;
  guint32 width;
  guint32 height;
} ArosInputScreenResizeNotify;

typedef struct {
  ArosInputBaseMsg base;
  gint32 id;
} ArosInputDeleteNotify;

typedef struct {
  ArosInputBaseMsg base;
  gint32 new_id;
  gint32 old_id;
} ArosInputFocusMsg;

typedef union {
  ArosInputBaseMsg base;
  ArosInputPointerMsg pointer;
  ArosInputCrossingMsg crossing;
  ArosInputButtonMsg button;
  ArosInputScrollMsg scroll;
  ArosInputTouchMsg touch;
  ArosInputKeyMsg key;
  ArosInputGrabReply grab_reply;
  ArosInputConfigureNotify configure_notify;
  ArosInputDeleteNotify delete_notify;
  ArosInputScreenResizeNotify screen_resize_notify;
  ArosInputFocusMsg focus;
} ArosInputMsg;

typedef enum {
  AROS_REQUEST_NEW_WINDOW,
  AROS_REQUEST_FLUSH,
  AROS_REQUEST_SYNC,
  AROS_REQUEST_QUERY_MOUSE,
  AROS_REQUEST_DESTROY_WINDOW,
  AROS_REQUEST_SHOW_WINDOW,
  AROS_REQUEST_HIDE_WINDOW,
  AROS_REQUEST_SET_TRANSIENT_FOR,
  AROS_REQUEST_UPDATE,
  AROS_REQUEST_MOVE_RESIZE,
  AROS_REQUEST_GRAB_POINTER,
  AROS_REQUEST_UNGRAB_POINTER,
  AROS_REQUEST_FOCUS_WINDOW,
  AROS_REQUEST_SET_SHOW_KEYBOARD,
  AROS_REQUEST_SET_MODAL_HINT
} ArosRequestType;

typedef struct {
  guint32 size;
  guint32 serial;
  guint32 type;
} ArosRequestBase, ArosRequestFlush, ArosRequestSync, ArosRequestQueryMouse;

typedef struct {
  ArosRequestBase base;
  guint32 id;
} ArosRequestDestroyWindow, ArosRequestShowWindow, ArosRequestHideWindow, ArosRequestFocusWindow;

typedef struct {
  ArosRequestBase base;
  guint32 id;
  guint32 parent;
} ArosRequestSetTransientFor;

typedef struct {
  ArosRequestBase base;
  guint32 id;
  gint32 dx;
  gint32 dy;
  guint32 n_rects;
  ArosRect rects[1];
} ArosRequestTranslate;

typedef struct {
  ArosRequestBase base;
  guint32 id;
  char name[36];
  guint32 width;
  guint32 height;
} ArosRequestUpdate;

typedef struct {
  ArosRequestBase base;
  guint32 id;
  guint32 owner_events;
  guint32 event_mask;
  guint32 time_;
} ArosRequestGrabPointer;

typedef struct {
  ArosRequestBase base;
  guint32 time_;
} ArosRequestUngrabPointer;

typedef struct {
  ArosRequestBase base;
  gint32 x;
  gint32 y;
  guint32 width;
  guint32 height;
  guint32 is_temp;
} ArosRequestNewWindow;

typedef struct {
  ArosRequestBase base;
  guint32 id;
  guint32 with_move;
  gint32 x;
  gint32 y;
  guint32 width;
  guint32 height;
} ArosRequestMoveResize;

typedef struct {
  ArosRequestBase base;
  guint32 show_keyboard;
} ArosRequestSetShowKeyboard;

typedef struct {
  ArosRequestBase base;
  guint32 id;
  gboolean modal_hint;
} ArosRequestSetModalHint;

typedef union {
  ArosRequestBase base;
  ArosRequestNewWindow new_window;
  ArosRequestFlush flush;
  ArosRequestSync sync;
  ArosRequestQueryMouse query_mouse;
  ArosRequestDestroyWindow destroy_window;
  ArosRequestShowWindow show_window;
  ArosRequestHideWindow hide_window;
  ArosRequestSetTransientFor set_transient_for;
  ArosRequestUpdate update;
  ArosRequestMoveResize move_resize;
  ArosRequestGrabPointer grab_pointer;
  ArosRequestUngrabPointer ungrab_pointer;
  ArosRequestTranslate translate;
  ArosRequestFocusWindow focus_window;
  ArosRequestSetShowKeyboard set_show_keyboard;
  ArosRequestSetModalHint set_modal_hint;
} ArosRequest;

typedef enum {
  AROS_REPLY_EVENT,
  AROS_REPLY_SYNC,
  AROS_REPLY_QUERY_MOUSE,
  AROS_REPLY_NEW_WINDOW,
  AROS_REPLY_GRAB_POINTER,
  AROS_REPLY_UNGRAB_POINTER
} ArosReplyType;

typedef struct {
  guint32 size;
  guint32 in_reply_to;
  guint32 type;
} ArosReplyBase, ArosReplySync;

typedef struct {
  ArosReplyBase base;
  guint32 id;
} ArosReplyNewWindow;

typedef struct {
  ArosReplyBase base;
  guint32 status;
} ArosReplyGrabPointer, ArosReplyUngrabPointer;

typedef struct {
  ArosReplyBase base;
  guint32 toplevel;
  gint32 root_x;
  gint32 root_y;
  guint32 mask;
} ArosReplyQueryMouse;

typedef struct {
  ArosReplyBase base;
  ArosInputMsg msg;
} ArosReplyEvent;

typedef union {
  ArosReplyBase base;
  ArosReplyEvent event;
  ArosReplyQueryMouse query_mouse;
  ArosReplyNewWindow new_window;
  ArosReplyGrabPointer grab_pointer;
  ArosReplyUngrabPointer ungrab_pointer;
} ArosReply;

#endif /* __AROS_PROTOCOL_H__ */
