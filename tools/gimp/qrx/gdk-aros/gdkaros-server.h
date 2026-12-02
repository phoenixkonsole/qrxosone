#ifndef __GDK_AROS_SERVER__
#define __GDK_AROS_SERVER__

#include <gdk/gdktypes.h>
#include "aros-protocol.h"

typedef struct _GdkArosServer GdkArosServer;
typedef struct _GdkArosServerClass GdkArosServerClass;

#define GDK_TYPE_AROS_SERVER              (gdk_aros_server_get_type())
#define GDK_AROS_SERVER(object)           (G_TYPE_CHECK_INSTANCE_CAST ((object), GDK_TYPE_AROS_SERVER, GdkArosServer))
#define GDK_AROS_SERVER_CLASS(klass)      (G_TYPE_CHECK_CLASS_CAST ((klass), GDK_TYPE_AROS_SERVER, GdkArosServerClass))
#define GDK_IS_AROS_SERVER(object)        (G_TYPE_CHECK_INSTANCE_TYPE ((object), GDK_TYPE_AROS_SERVER))
#define GDK_IS_AROS_SERVER_CLASS(klass)   (G_TYPE_CHECK_CLASS_TYPE ((klass), GDK_TYPE_AROS_SERVER))
#define GDK_AROS_SERVER_GET_CLASS(obj)    (G_TYPE_INSTANCE_GET_CLASS ((obj), GDK_TYPE_AROS_SERVER, GdkArosServerClass))

GdkArosServer *_gdk_aros_server_new                      (const char         *display,
								  GError            **error);
void               _gdk_aros_server_flush                    (GdkArosServer  *server);
void               _gdk_aros_server_sync                     (GdkArosServer  *server);
gulong             _gdk_aros_server_get_next_serial          (GdkArosServer  *server);
guint32            _gdk_aros_server_get_last_seen_time       (GdkArosServer  *server);
gboolean           _gdk_aros_server_lookahead_event          (GdkArosServer  *server,
								  const char         *types);
void               _gdk_aros_server_query_mouse              (GdkArosServer  *server,
								  guint32            *toplevel,
								  gint32             *root_x,
								  gint32             *root_y,
								  guint32            *mask);
GdkGrabStatus      _gdk_aros_server_grab_pointer             (GdkArosServer  *server,
								  gint                id,
								  gboolean            owner_events,
								  guint32             event_mask,
								  guint32             time_);
guint32            _gdk_aros_server_ungrab_pointer           (GdkArosServer  *server,
								  guint32             time_);
gint32             _gdk_aros_server_get_mouse_toplevel       (GdkArosServer  *server);
guint32            _gdk_aros_server_new_window               (GdkArosServer  *server,
								  int                 x,
								  int                 y,
								  int                 width,
								  int                 height,
								  gboolean            is_temp);
void               _gdk_aros_server_destroy_window           (GdkArosServer  *server,
								  gint                id);
gboolean           _gdk_aros_server_window_show              (GdkArosServer  *server,
								  gint                id);
gboolean           _gdk_aros_server_window_hide              (GdkArosServer  *server,
								  gint                id);
void               _gdk_aros_server_window_focus             (GdkArosServer  *server,
								  gint                id);
void               _gdk_aros_server_window_set_transient_for (GdkArosServer  *server,
								  gint                id,
								  gint                parent);
void               _gdk_aros_server_set_show_keyboard        (GdkArosServer  *server,
								  gboolean            show_keyboard);
gboolean           _gdk_aros_server_window_translate         (GdkArosServer  *server,
								  gint                id,
								  cairo_region_t     *area,
								  gint                dx,
								  gint                dy);
cairo_surface_t   *_gdk_aros_server_create_surface           (int                 width,
								  int                 height);
void               _gdk_aros_server_window_update            (GdkArosServer  *server,
								  gint                id,
								  cairo_surface_t    *surface,
								  const cairo_region_t *region);
/* QRX OS One 64 (Intuition): calls Broadway does not have */
void               _gdk_aros_server_screen_size              (GdkArosServer  *server,
								  int                *width,
								  int                *height);
void               _gdk_aros_server_window_frame             (GdkArosServer  *server,
								  gint                id,
								  int *left, int *top, int *right, int *bottom);
void               _gdk_aros_server_window_set_title         (GdkArosServer  *server,
								  gint                id,
								  const char         *title);
void               _gdk_aros_server_window_set_borderless (GdkArosServer  *server,
								  gint                id,
								  gboolean            borderless);
void               _gdk_aros_server_window_set_busy          (GdkArosServer  *server,
								  gint                id,
								  gboolean            busy);
void               _gdk_aros_server_window_raise             (GdkArosServer  *server,
								  gint                id);
void               _gdk_aros_server_window_lower             (GdkArosServer  *server,
								  gint                id);
void               _gdk_aros_server_beep                     (GdkArosServer  *server);
gboolean           _gdk_aros_server_window_move_resize       (GdkArosServer  *server,
								  gint                id,
								  gboolean            with_move,
								  int                 x,
								  int                 y,
								  int                 width,
								  int                 height);
void               _gdk_aros_server_window_set_modal_hint    (GdkArosServer  *server,
								  gint                id,
								  gboolean            modal_hint);

#endif /* __GDK_AROS_SERVER__ */
