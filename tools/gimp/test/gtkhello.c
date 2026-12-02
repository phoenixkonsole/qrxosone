/* GTK 3 on QRX OS One 64: a window with the usual widgets, for the GDK AROS backend */
#include <gtk/gtk.h>
static gboolean quit_later (gpointer d) { g_print ("gtkhello: %u frames drawn, quitting\n", GPOINTER_TO_UINT (d)); gtk_main_quit (); return FALSE; }
static guint frames;
static gboolean on_draw (GtkWidget *w, cairo_t *cr, gpointer d) { frames++; return FALSE; }
int main (int argc, char **argv)
{
  gint64 t0 = g_get_monotonic_time ();
  gtk_init (&argc, &argv);
  g_print ("gtkhello: gtk_init %.1f s, display %s\n", (g_get_monotonic_time () - t0) / 1e6,
           G_OBJECT_TYPE_NAME (gdk_display_get_default ()));
  GtkWidget *win = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title (GTK_WINDOW (win), "GTK 3 auf QRX OS One 64");
  gtk_window_set_default_size (GTK_WINDOW (win), 420, 260);
  g_signal_connect (win, "destroy", G_CALLBACK (gtk_main_quit), NULL);
  g_signal_connect (win, "draw", G_CALLBACK (on_draw), NULL);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *bar = gtk_menu_bar_new ();
  GtkWidget *file = gtk_menu_item_new_with_mnemonic ("_Datei");
  GtkWidget *menu = gtk_menu_new ();
  gtk_menu_shell_append (GTK_MENU_SHELL (menu), gtk_menu_item_new_with_label ("Öffnen…"));
  gtk_menu_item_set_submenu (GTK_MENU_ITEM (file), menu);
  gtk_menu_shell_append (GTK_MENU_SHELL (bar), file);
  gtk_box_pack_start (GTK_BOX (box), bar, FALSE, FALSE, 0);
  GtkWidget *label = gtk_label_new (NULL);
  gtk_label_set_markup (GTK_LABEL (label), "<b>Grüße</b> aus GTK 3.24 – Pango, Cairo, Intuition");
  gtk_box_pack_start (GTK_BOX (box), label, FALSE, FALSE, 6);
  GtkWidget *entry = gtk_entry_new (); gtk_entry_set_text (GTK_ENTRY (entry), "Text: äöü ß €");
  gtk_box_pack_start (GTK_BOX (box), entry, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), gtk_check_button_new_with_label ("Ankreuzfeld"), FALSE, FALSE, 0);
  GtkWidget *scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
  gtk_range_set_value (GTK_RANGE (scale), 42);
  gtk_box_pack_start (GTK_BOX (box), scale, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), gtk_button_new_with_label ("Knopf"), FALSE, FALSE, 0);
  gtk_container_set_border_width (GTK_CONTAINER (box), 8);
  gtk_container_add (GTK_CONTAINER (win), box);
  gtk_widget_show_all (win);
  g_print ("gtkhello: shown after %.1f s\n", (g_get_monotonic_time () - t0) / 1e6);
  g_timeout_add_seconds (argc > 1 ? atoi (argv[1]) : 30, quit_later, NULL);
  gtk_main ();
  g_print ("gtkhello: %u draws\n", frames);
  return 0;
}
