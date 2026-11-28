/* appstream-lite for QRX OS One 64: the part of AppStream's API that GIMP uses, without the
 * library (it needs libxmlb, libyaml, libcurl). Parsing always fails with "not supported", so
 * GIMP's extensions (.gex) are not available; nothing else in GIMP depends on it. */
#ifndef QRX_APPSTREAM_LITE_H
#define QRX_APPSTREAM_LITE_H
#include <glib-object.h>
#include <gio/gio.h>
G_BEGIN_DECLS
#define AS_MAJOR_VERSION 1
#define AS_MINOR_VERSION 0
#define AS_MICRO_VERSION 0
#define AS_CHECK_VERSION(a, b, c) ((a) < 1 || ((a) == 1 && (b) == 0 && (c) == 0))
typedef enum { AS_FORMAT_KIND_UNKNOWN, AS_FORMAT_KIND_XML, AS_FORMAT_KIND_YAML } AsFormatKind;
typedef enum { AS_COMPONENT_KIND_UNKNOWN, AS_COMPONENT_KIND_GENERIC, AS_COMPONENT_KIND_DESKTOP_APP,
               AS_COMPONENT_KIND_CONSOLE_APP, AS_COMPONENT_KIND_WEB_APP, AS_COMPONENT_KIND_ADDON } AsComponentKind;
typedef enum { AS_RELATION_ITEM_KIND_UNKNOWN, AS_RELATION_ITEM_KIND_ID } AsRelationItemKind;
typedef enum { AS_SCREENSHOT_KIND_UNKNOWN, AS_SCREENSHOT_KIND_DEFAULT, AS_SCREENSHOT_KIND_EXTRA } AsScreenshotKind;
typedef struct _AsComponent AsComponent;
typedef struct _AsComponentBox AsComponentBox;
typedef struct _AsImage AsImage;
typedef struct _AsRelation AsRelation;
typedef struct _AsRelease AsRelease;
typedef struct _AsReleaseList AsReleaseList;
typedef struct _AsScreenshot AsScreenshot;
#define AS_TYPE_METADATA (as_metadata_get_type ())
G_DECLARE_FINAL_TYPE (AsMetadata, as_metadata, AS, METADATA, GObject)
AsMetadata      *as_metadata_new (void);
gboolean         as_metadata_parse_file (AsMetadata *m, GFile *file, AsFormatKind format, GError **error);
gboolean         as_metadata_parse_bytes (AsMetadata *m, GBytes *bytes, AsFormatKind format, GError **error);
AsComponentBox  *as_metadata_get_components (AsMetadata *m);
AsComponent     *as_component_box_index (AsComponentBox *box, guint i);
const gchar     *as_component_get_name (AsComponent *c);
const gchar     *as_component_get_summary (AsComponent *c);
const gchar     *as_component_get_description (AsComponent *c);
const gchar     *as_component_get_id (AsComponent *c);
AsComponentKind  as_component_get_kind (AsComponent *c);
const gchar     *as_component_kind_to_string (AsComponentKind k);
GPtrArray       *as_component_get_extends (AsComponent *c);
GPtrArray       *as_component_get_requires (AsComponent *c);
GHashTable      *as_component_get_custom (AsComponent *c);
AsReleaseList   *as_component_get_releases (AsComponent *c);
AsReleaseList   *as_component_get_releases_plain (AsComponent *c);
GPtrArray       *as_component_get_screenshots (AsComponent *c);
GPtrArray       *as_component_get_screenshots_all (AsComponent *c);
gboolean         as_release_list_is_empty (AsReleaseList *l);
AsRelease       *as_release_list_index (AsReleaseList *l, guint i);
const gchar     *as_release_get_version (AsRelease *r);
AsRelationItemKind as_relation_get_item_kind (AsRelation *r);
const gchar     *as_relation_item_kind_to_string (AsRelationItemKind k);
const gchar     *as_relation_get_value_str (AsRelation *r);
gboolean         as_relation_version_compare (AsRelation *r, const gchar *version, GError **error);
AsScreenshotKind as_screenshot_get_kind (AsScreenshot *s);
const gchar     *as_screenshot_get_caption (AsScreenshot *s);
AsImage         *as_screenshot_get_image (AsScreenshot *s, guint width, guint height, guint scale);
const gchar     *as_image_get_url (AsImage *i);
G_END_DECLS
#endif
