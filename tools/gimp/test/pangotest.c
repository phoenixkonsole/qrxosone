/* fontconfig + Pango + Cairo without a window: text into a PNG on T: */
#include <pango/pangocairo.h>
#include <fontconfig/fontconfig.h>
int main (void)
{
  gint64 t0 = g_get_monotonic_time ();
  FcConfig *c = FcInitLoadConfigAndFonts ();
  FcPattern *p = FcPatternCreate ();
  FcObjectSet *os = FcObjectSetBuild (FC_FAMILY, FC_FILE, NULL);
  FcFontSet *fs = FcFontList (c, p, os);
  g_print ("fontconfig: %d fonts, %.1f s\n", fs ? fs->nfont : -1, (g_get_monotonic_time () - t0) / 1e6);
  cairo_surface_t *s = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 400, 80);
  cairo_t *cr = cairo_create (s);
  cairo_set_source_rgb (cr, 1, 1, 1); cairo_paint (cr);
  cairo_set_source_rgb (cr, 0, 0, 0.5);
  PangoLayout *l = pango_cairo_create_layout (cr);
  PangoFontDescription *d = pango_font_description_from_string ("DejaVu Sans 20");
  pango_layout_set_font_description (l, d);
  pango_layout_set_text (l, "Grüße aus Pango €", -1);
  cairo_move_to (cr, 10, 20);
  pango_cairo_show_layout (cr, l);
  g_print ("text drawn %.1f s, png: %s\n", (g_get_monotonic_time () - t0) / 1e6,
           cairo_status_to_string (cairo_surface_write_to_png (s, "/T/pango.png")));
  return 0;
}
