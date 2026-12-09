/* ui/apps_page.cpp - the application and game library
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Lists what is installed (desktop entries, Flatpak exports, Steam games)
 * with filters and a per-application GPU preference record. It never
 * launches, modifies or removes an application, and it does not claim that
 * an installed application is running or using a GPU.
 */
#include "apps_page.h"
#include "mcui.h"
#include "window.h"
#include "../i18n/i18n.h"
#include "../apps/apps.h"
#include "../apps/nvprocs.h"
#include <string.h>

/* -1 = all, otherwise an AccAppCategory */
static int        s_cat = -1;
static gboolean   s_nvidia_only = FALSE;
static gchar     *s_query = NULL;
static GtkWidget *s_list = NULL;
static GtkWidget *s_count = NULL;

static GtkWidget *
app_icon (const gchar *icon)
{
  if (icon && icon[0] == '/')
    return gtk_image_new_from_file (icon);
  if (icon && *icon)
    return gtk_image_new_from_icon_name (icon);
  return gtk_image_new_from_icon_name ("application-x-executable-symbolic");
}

static const gchar *
pref_label (const gchar *p)
{
  if (g_strcmp0 (p, "nvidia") == 0)     return "NVIDIA";
  if (g_strcmp0 (p, "integrated") == 0) return "Integrated";
  return acc_tr (ACC_T_AUTO);
}

/* the launch command dialog: the preference is only a record, the real
 * mechanism is the per-launch env prefix, which the user copies */
static void
cmd_dialog_cb (GObject *src, GAsyncResult *res, gpointer data)
{
  GtkAlertDialog *d = GTK_ALERT_DIALOG (src);
  gchar *cmd = (gchar *) data;
  GError *e = NULL;
  int idx = gtk_alert_dialog_choose_finish (d, res, &e);
  if (!e && idx == 0 && cmd)
    {
      GtkWidget *root = acc_ui_root ();
      if (root)
        gdk_clipboard_set_text (gtk_widget_get_clipboard (root), cmd);
    }
  g_clear_error (&e);
  g_free (cmd);
  g_object_unref (d);
}

static void
show_launch_cmd (GtkWidget *parent, const gchar *exec, const gchar *pref)
{
  gchar *cmd = gpu_offload_command (exec, pref);
  GtkAlertDialog *d = gtk_alert_dialog_new ("%s", acc_tr (ACC_T_GPU_PREF));
  gtk_alert_dialog_set_detail
    (d, cmd ? cmd
         : "PRIME render offload is not available on this machine. The "
           "preference is recorded, but no launch prefix can be generated.");
  const gchar *btns[] = { acc_tr (ACC_T_COPY_CMD), "Close", NULL };
  gtk_alert_dialog_set_buttons (d, cmd ? btns : btns + 1);
  GtkRoot *r = gtk_widget_get_root (parent);
  gtk_alert_dialog_choose (d, GTK_IS_WINDOW (r) ? GTK_WINDOW (r) : NULL,
                           NULL, cmd_dialog_cb, cmd);
}

/* the id lives on the button, so the callback needs no user data */
static void
pref_clicked (GtkButton *b, gpointer unused)
{
  (void) unused;
  const gchar *id = (const gchar *) g_object_get_data (G_OBJECT (b), "app-id");
  const gchar *exec = (const gchar *) g_object_get_data (G_OBJECT (b), "app-exec");
  if (!id)
    return;
  const gchar *cur = acc_app_gpu_pref (id);
  const gchar *next = g_strcmp0 (cur, "auto") == 0 ? "nvidia"
                     : g_strcmp0 (cur, "nvidia") == 0 ? "integrated"
                                                     : "auto";
  acc_app_gpu_pref_set (id, next);
  gtk_button_set_label (b, pref_label (next));
  if (g_strcmp0 (next, "auto") != 0)
    show_launch_cmd (GTK_WIDGET (b), exec, next);
}

static gboolean
matches (const AccApp *a, GHashTable *nv_names, const gchar *needle)
{
  if (s_cat >= 0 && (int) a->cat != s_cat)
    return FALSE;
  if (needle && *needle)
    {
      gchar *hay = g_utf8_casefold (a->name, -1);
      gboolean ok = strstr (hay, needle) != NULL;
      g_free (hay);
      if (!ok)
        return FALSE;
    }
  if (s_nvidia_only)
    {
      gchar *base = acc_app_exec_basename (a);
      gboolean ok = base && g_hash_table_contains (nv_names, base);
      g_free (base);
      if (!ok && g_strcmp0 (acc_app_gpu_pref (a->id), "nvidia") != 0)
        return FALSE;
    }
  return TRUE;
}

static void
rebuild (void)
{
  if (!s_list)
    return;
  GtkWidget *ch = gtk_widget_get_first_child (s_list);
  while (ch)
    {
      GtkWidget *next = gtk_widget_get_next_sibling (ch);
      gtk_box_remove (GTK_BOX (s_list), ch);
      ch = next;
    }

  GPtrArray *apps = acc_apps_cached ();
  GPtrArray *nv = nvprocs_read ();
  GHashTable *names = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < nv->len; i++)
    g_hash_table_add (names, ((NvProc *) g_ptr_array_index (nv, i))->name);

  gchar *needle = s_query && *s_query ? g_utf8_casefold (s_query, -1) : NULL;

  gint shown = 0;
  for (guint i = 0; i < apps->len; i++)
    {
      AccApp *a = (AccApp *) g_ptr_array_index (apps, i);
      if (!matches (a, names, needle))
        continue;

      GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
      gtk_widget_add_css_class (row, "approw");

      GtkWidget *ic = app_icon (a->icon);
      gtk_image_set_pixel_size (GTK_IMAGE (ic), 18);
      gtk_widget_set_valign (ic, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (row), ic);

      GtkWidget *nm = mc_label (a->name, "val", 0);
      gtk_label_set_ellipsize (GTK_LABEL (nm), PANGO_ELLIPSIZE_END);
      gtk_widget_set_hexpand (nm, TRUE);
      if (a->exec)
        gtk_widget_set_tooltip_text (nm, a->exec);
      gtk_box_append (GTK_BOX (row), nm);

      gtk_box_append (GTK_BOX (row), mc_label (a->source, "dim", 0));
      gtk_box_append (GTK_BOX (row),
                      mc_label (acc_app_category_label (a->cat), "dim", 0));
      if (a->running)
        gtk_box_append (GTK_BOX (row),
                        mc_label (acc_tr (ACC_T_RUNNING), "supok", 0));

      GtkWidget *pb = gtk_button_new_with_label
        (pref_label (acc_app_gpu_pref (a->id)));
      gtk_widget_add_css_class (pb, "actionbtn");
      gtk_widget_set_tooltip_text
        (pb, "Recorded preference. On Linux it is applied at launch through "
             "PRIME render offload; it never changes the global GPU mode.");
      g_object_set_data_full (G_OBJECT (pb), "app-id", g_strdup (a->id), g_free);
      if (a->exec)
        g_object_set_data_full (G_OBJECT (pb), "app-exec",
                                g_strdup (a->exec), g_free);
      g_signal_connect (pb, "clicked", G_CALLBACK (pref_clicked), NULL);
      gtk_box_append (GTK_BOX (row), pb);

      gtk_box_append (GTK_BOX (s_list), row);
      shown++;
    }
  g_free (needle);

  if (s_count)
    {
      gchar *txt = g_strdup_printf ("%d / %u", shown, apps->len);
      gtk_label_set_text (GTK_LABEL (s_count), txt);
      g_free (txt);
    }
  if (shown == 0)
    gtk_box_append (GTK_BOX (s_list),
                    mc_label ("No application matches this filter.", "foot", 0));

  g_hash_table_destroy (names);
  nvprocs_free (nv);
}

static void
filter_cb (GtkToggleButton *b, gpointer data)
{
  if (!gtk_toggle_button_get_active (b))
    return;
  s_cat = GPOINTER_TO_INT (data);
  s_nvidia_only = FALSE;
  rebuild ();
}

static void
nvidia_cb (GtkToggleButton *b, gpointer data)
{
  (void) data;
  if (!gtk_toggle_button_get_active (b))
    return;
  s_cat = -1;
  s_nvidia_only = TRUE;
  rebuild ();
}

static void
search_cb (GtkSearchEntry *e, gpointer data)
{
  (void) data;
  g_free (s_query);
  s_query = g_strdup (gtk_editable_get_text (GTK_EDITABLE (e)));
  rebuild ();
}

GtkWidget *
acc_apps_page (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_append (GTK_BOX (head), mc_group (acc_tr (ACC_T_APP_LIBRARY)));
  gtk_box_append (GTK_BOX (head), mc_spacer ());
  s_count = mc_label ("", "dim", 1);
  gtk_box_append (GTK_BOX (head), s_count);
  gtk_box_append (GTK_BOX (box), head);

  GtkWidget *search = gtk_search_entry_new ();
  gtk_search_entry_set_placeholder_text (GTK_SEARCH_ENTRY (search),
                                        acc_tr (ACC_T_SEARCH));
  g_signal_connect (search, "search-changed", G_CALLBACK (search_cb), NULL);
  gtk_box_append (GTK_BOX (box), search);

  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class (bar, "hubbar");
  gtk_widget_set_halign (bar, GTK_ALIGN_START);

  GtkToggleButton *group = NULL;
  struct { const gchar *txt; int cat; } defs[] = {
    { acc_tr (ACC_T_ALL), -1 },
    { acc_app_category_label (ACC_APP_CAT_GAME), ACC_APP_CAT_GAME },
    { acc_app_category_label (ACC_APP_CAT_GRAPHICS), ACC_APP_CAT_GRAPHICS },
    { acc_app_category_label (ACC_APP_CAT_AV), ACC_APP_CAT_AV },
    { acc_app_category_label (ACC_APP_CAT_DEV), ACC_APP_CAT_DEV },
    { acc_app_category_label (ACC_APP_CAT_UTILITY), ACC_APP_CAT_UTILITY },
  };
  for (guint i = 0; i < G_N_ELEMENTS (defs); i++)
    {
      GtkWidget *b = gtk_toggle_button_new_with_label (defs[i].txt);
      gtk_widget_add_css_class (b, "hubtab");
      if (group)
        gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (b), group);
      else
        {
          group = GTK_TOGGLE_BUTTON (b);
          gtk_toggle_button_set_active (group, TRUE);
        }
      g_signal_connect (b, "toggled", G_CALLBACK (filter_cb),
                        GINT_TO_POINTER (defs[i].cat));
      gtk_box_append (GTK_BOX (bar), b);
    }
  {
    GtkWidget *nv = gtk_toggle_button_new_with_label
      (acc_tr (ACC_T_FILTER_NVIDIA));
    gtk_widget_add_css_class (nv, "hubtab");
    gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (nv), group);
    g_signal_connect (nv, "toggled", G_CALLBACK (nvidia_cb), NULL);
    gtk_box_append (GTK_BOX (bar), nv);
  }
  gtk_box_append (GTK_BOX (box), bar);

  s_list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_add_css_class (s_list, "card");
  gtk_widget_set_margin_top (s_list, 6);
  gtk_box_append (GTK_BOX (box), s_list);

  rebuild ();
  return mc_page (box);
}

void
acc_apps_page_teardown (void)
{
  s_list = NULL;
  s_count = NULL;
  g_free (s_query);
  s_query = NULL;
  s_cat = -1;
  s_nvidia_only = FALSE;
}
