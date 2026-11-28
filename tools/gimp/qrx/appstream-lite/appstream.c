/* appstream-lite, see appstream.h */
#include "appstream.h"
struct _AsMetadata { GObject parent; };
G_DEFINE_TYPE (AsMetadata, as_metadata, G_TYPE_OBJECT)
static void as_metadata_class_init (AsMetadataClass *k) { (void) k; }
static void as_metadata_init (AsMetadata *m) { (void) m; }
AsMetadata *as_metadata_new (void) { return g_object_new (AS_TYPE_METADATA, NULL); }
static gboolean unsupported (GError **error)
{
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                       "AppStream metadata (extensions) is not supported on QRX OS One 64");
  return FALSE;
}
gboolean as_metadata_parse_file (AsMetadata *m, GFile *f, AsFormatKind k, GError **e) { (void) m; (void) f; (void) k; return unsupported (e); }
gboolean as_metadata_parse_bytes (AsMetadata *m, GBytes *b, AsFormatKind k, GError **e) { (void) m; (void) b; (void) k; return unsupported (e); }
AsComponentBox *as_metadata_get_components (AsMetadata *m) { (void) m; return NULL; }
AsComponent *as_component_box_index (AsComponentBox *b, guint i) { (void) b; (void) i; return NULL; }
const gchar *as_component_get_name (AsComponent *c) { (void) c; return NULL; }
const gchar *as_component_get_summary (AsComponent *c) { (void) c; return NULL; }
const gchar *as_component_get_description (AsComponent *c) { (void) c; return NULL; }
const gchar *as_component_get_id (AsComponent *c) { (void) c; return NULL; }
AsComponentKind as_component_get_kind (AsComponent *c) { (void) c; return AS_COMPONENT_KIND_UNKNOWN; }
const gchar *as_component_kind_to_string (AsComponentKind k) { return k == AS_COMPONENT_KIND_ADDON ? "addon" : "unknown"; }
GPtrArray *as_component_get_extends (AsComponent *c) { (void) c; return NULL; }
GPtrArray *as_component_get_requires (AsComponent *c) { (void) c; return NULL; }
GHashTable *as_component_get_custom (AsComponent *c) { (void) c; return NULL; }
AsReleaseList *as_component_get_releases (AsComponent *c) { (void) c; return NULL; }
AsReleaseList *as_component_get_releases_plain (AsComponent *c) { (void) c; return NULL; }
GPtrArray *as_component_get_screenshots (AsComponent *c) { (void) c; return NULL; }
GPtrArray *as_component_get_screenshots_all (AsComponent *c) { (void) c; return NULL; }
gboolean as_release_list_is_empty (AsReleaseList *l) { (void) l; return TRUE; }
AsRelease *as_release_list_index (AsReleaseList *l, guint i) { (void) l; (void) i; return NULL; }
const gchar *as_release_get_version (AsRelease *r) { (void) r; return NULL; }
AsRelationItemKind as_relation_get_item_kind (AsRelation *r) { (void) r; return AS_RELATION_ITEM_KIND_UNKNOWN; }
const gchar *as_relation_item_kind_to_string (AsRelationItemKind k) { return k == AS_RELATION_ITEM_KIND_ID ? "id" : "unknown"; }
const gchar *as_relation_get_value_str (AsRelation *r) { (void) r; return NULL; }
gboolean as_relation_version_compare (AsRelation *r, const gchar *v, GError **e) { (void) r; (void) v; return unsupported (e); }
AsScreenshotKind as_screenshot_get_kind (AsScreenshot *s) { (void) s; return AS_SCREENSHOT_KIND_UNKNOWN; }
const gchar *as_screenshot_get_caption (AsScreenshot *s) { (void) s; return NULL; }
AsImage *as_screenshot_get_image (AsScreenshot *s, guint w, guint h, guint sc) { (void) s; (void) w; (void) h; (void) sc; return NULL; }
const gchar *as_image_get_url (AsImage *i) { (void) i; return NULL; }
