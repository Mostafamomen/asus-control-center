/* ui/window.cpp - main window frame: header, sidebar, stack, refresh glue
 *
 * The product opens on Home, then has two primary sections:
 *   Home     - read-only dashboard overview of this laptop
 *   Controls - every supported laptop setting
 *   Scans    - read-only detection, integration and capability results
 * Settings is a secondary page reached from the header menu, not a
 * primary navigation section.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "window.h"
#include "controls.h"
#include "home.h"
#include "health.h"
#include "scans.h"
#include "pages.h"
#include "theme.h"
#include "mcui.h"
#include "login.h"
#include "../i18n/i18n.h"
#include "../probe/battery.h"
#include "../probe/cpuinfo.h"
#include "../probe/devs.h"
#include "../probe/hwmon.h"
#include "../probe/dmi.h"
#include "../probe/probe.h"
#include "../user/user.h"

#include <adwaita.h>
#include <glib/gstdio.h>
#include <string.h>

/* set by the Makefile from VERSION */
#ifndef ACC_VERSION
#define ACC_VERSION "1.3.0"
#endif

#define APP_ID "io.github.asuscontrolcenter.AsusControlCenter"

/* name shown in the sidebar: the account created on the login page,
 * falling back to the OS user for odd cases (e.g. reset mid-session) */
static const gchar *
display_name (void)
{
  const gchar *n = acc_user_name ();
  if (n && *n)
    return n;
  const gchar *r = g_get_real_name ();
  if (r && *r)
    return r;
  return g_get_user_name ();
}

static AccUI *ui = NULL;
static GtkWidget *g_root = NULL;
static GtkWidget *g_toasts = NULL;
static GtkWidget *g_stack = NULL;
static GtkListBox *g_nav = NULL;
static GtkApplication *g_app = NULL;
static GtkCssProvider *g_theme = NULL;

/* collapsible sidebar: closed = icon rail, open = icons + text.
 * The open width is a fixed request (225-250px band); the nav labels
 * ellipsize and the scrolled nav never scrolls horizontally, so the
 * listbox natural width cannot push the sidebar wider than this. */
#define SIDE_OPEN_W   232
#define SIDE_CLOSED_W  60
static GtkWidget *g_side = NULL;        /* the sidebar box              */
static GtkWidget *g_uchip = NULL;       /* bottom user row              */
static GtkWidget *g_collapse_img = NULL;/* the toggle button's icon     */
static GPtrArray *g_navlabels = NULL;   /* nav texts to hide            */
static GPtrArray *g_navboxes = NULL;    /* nav rows to re-centre        */
static gboolean   s_collapsed = FALSE;
static gboolean   s_auto_collapsed = FALSE; /* narrow-window auto rail */
/* the refresh is paused while the window is not mapped (hidden), except
 * for the first call of each window, which fills the widgets */
static gboolean   s_refreshed = FALSE;

/* nested Controls navigation: the parent row expands/collapses the six
 * category rows underneath it. The rows themselves never rebuild a page;
 * they only switch the visible child of the Controls stack. */
#define CTRL_GROUPS 8
static GtkWidget *g_ctrl_parent = NULL;
static GtkWidget *g_ctrl_arrow = NULL;
static GtkWidget *g_ctrl_rows[CTRL_GROUPS];
static gboolean   s_ctrl_open = TRUE;

static void ctrl_apply_open (void);

/* [ui] sidebar_collapsed - read/written in the same settings.conf the
 * theme and language prefs use; every other key is preserved */
static gchar *
ui_pref_path (void)
{
  return g_build_filename (g_get_user_config_dir (),
                           "asus-control-center", "settings.conf", NULL);
}

static void
sidebar_load_pref (void)
{
  gchar *p = ui_pref_path ();
  GKeyFile *kf = g_key_file_new ();
  if (g_key_file_load_from_file (kf, p, G_KEY_FILE_NONE, NULL))
    s_collapsed = g_key_file_get_boolean (kf, "ui", "sidebar_collapsed", NULL);
  g_key_file_free (kf);
  g_free (p);
}

static void
sidebar_save_pref (gboolean collapsed)
{
  gchar *p = ui_pref_path ();
  GKeyFile *kf = g_key_file_new ();
  g_key_file_load_from_file (kf, p, G_KEY_FILE_NONE, NULL);
  g_key_file_set_boolean (kf, "ui", "sidebar_collapsed", collapsed);
  GError *e = NULL;
  if (!g_key_file_save_to_file (kf, p, &e))
    {
      g_printerr ("sidebar pref not saved: %s\n", e ? e->message : "?");
      g_clear_error (&e);
    }
  g_key_file_free (kf);
  g_free (p);
}

/* closed: icons only · open: icons + text */
static void
sidebar_apply (gboolean collapsed)
{
  s_collapsed = collapsed;

  if (g_side)
    gtk_widget_set_size_request (g_side,
                                 collapsed ? SIDE_CLOSED_W : SIDE_OPEN_W, -1);
  if (g_navlabels)
    for (guint i = 0; i < g_navlabels->len; i++)
      gtk_widget_set_visible ((GtkWidget *) g_ptr_array_index (g_navlabels, i),
                              !collapsed);
  if (g_navboxes)
    for (guint i = 0; i < g_navboxes->len; i++)
      gtk_widget_set_halign ((GtkWidget *) g_ptr_array_index (g_navboxes, i),
                             collapsed ? GTK_ALIGN_CENTER : GTK_ALIGN_FILL);
  if (g_uchip)
    gtk_widget_set_visible (g_uchip, !collapsed);
  if (g_collapse_img)
    gtk_image_set_from_icon_name (GTK_IMAGE (g_collapse_img),
                                  "sidebar-show-symbolic");
  if (g_collapse_img && gtk_widget_get_parent (g_collapse_img))
    gtk_widget_set_tooltip_text
      (gtk_widget_get_parent (g_collapse_img),
       acc_tr (collapsed ? ACC_T_SB_EXPAND : ACC_T_SB_COLLAPSE));
  ctrl_apply_open ();
}

static void
sidebar_toggle_cb (GtkButton *b, gpointer user)
{
  (void) b;
  (void) user;
  s_auto_collapsed = FALSE; /* manual choice wins over auto-collapse */
  sidebar_apply (!s_collapsed);
  sidebar_save_pref (s_collapsed);
}

/* Narrow windows get the icon rail automatically so the content keeps
 * most of the width; widening the window reopens it. Hysteresis stops
 * oscillation at the boundary, and a manual toggle clears the flag.
 * Checked from the existing 2-second refresh tick: GTK4 widgets have
 * no connectable "size-allocate" signal, and this adds no new timer. */
static void
sidebar_auto_check (void)
{
  gint w = gtk_widget_get_width (g_root);
  if (w <= 0)
    return;
  if (w < 860 && !s_collapsed)
    {
      sidebar_apply (TRUE);
      s_auto_collapsed = TRUE;
    }
  else if (w >= 940 && s_auto_collapsed)
    {
      sidebar_apply (FALSE);
      s_auto_collapsed = FALSE;
    }
}

static void
about_cb (GtkButton *b, gpointer user)
{
  (void) b;
  (void) user;
  AdwAboutDialog *d = ADW_ABOUT_DIALOG (adw_about_dialog_new ());
  adw_about_dialog_set_application_name (d, "ASUS Control Center");
  adw_about_dialog_set_version (d, ACC_VERSION);
  adw_about_dialog_set_comments (d, acc_tr (ACC_T_DESC));
  adw_about_dialog_set_license_type (d, GTK_LICENSE_GPL_3_0);
  adw_about_dialog_set_application_icon (d, APP_ID);
  adw_dialog_present (ADW_DIALOG (d), g_root);
}

static void
refresh_cb (GtkButton *b, gpointer user)
{
  (void) b;
  (void) user;
  acc_ui_refresh ();
}

/* Sign out: forget the "stay signed in" flag, close the dashboard and show
 * the login page again. The local account (name + hash) is kept. */
static void
signout_cb (GtkButton *b, gpointer user)
{
  (void) b;
  (void) user;
  acc_user_sign_out ();
  acc_ui_destroy ();
  acc_login_show (g_app);
}

static void
theme_cb (GtkButton *b, gpointer user)
{
  (void) b;
  (void) user;
  acc_ui_theme_toggle ();
}

/* Every old page id resolves to Home, one of the two primary sections,
 * or Settings. The Controls page then selects the matching group. */
static const gchar *
resolve_page (const gchar *page)
{
  if (!page)
    return NULL;
  if (g_strcmp0 (page, "home") == 0)
    return "home";
  if (g_strcmp0 (page, "health") == 0
      || g_strcmp0 (page, "pchealth") == 0
      || g_strcmp0 (page, "pc-health") == 0)
    return "health";
  if (g_strcmp0 (page, "controls") == 0
      || g_strcmp0 (page, "customization") == 0
      || g_strcmp0 (page, "battery") == 0
      || g_strcmp0 (page, "performance") == 0
      || g_strcmp0 (page, "gpu") == 0
      || g_strcmp0 (page, "display") == 0
      || g_strcmp0 (page, "keyboard") == 0
      || g_strcmp0 (page, "touchpad") == 0)
    return "controls";
  if (g_strcmp0 (page, "scans") == 0
      || g_strcmp0 (page, "diagnosis") == 0
      || g_strcmp0 (page, "hardware") == 0
      || g_strcmp0 (page, "system") == 0
      || g_strcmp0 (page, "systest") == 0
      || g_strcmp0 (page, "support") == 0)
    return "scans";
  if (g_strcmp0 (page, "settings") == 0)
    return "settings";
  return NULL;
}

static void
nav_select (const gchar *page)
{
  if (!g_nav)
    return;
  if (g_strcmp0 (page, "settings") == 0)
    {
      gtk_list_box_unselect_all (g_nav);
      return;
    }

  /* When several sidebar rows belong to Controls, the one matching the
   * group currently shown wins; the parent row is the fallback. */
  const gchar *tab = g_strcmp0 (page, "controls") == 0
    ? acc_controls_tab () : NULL;
  GtkListBoxRow *fallback = NULL;
  for (int i = 0; ; i++)
    {
      GtkListBoxRow *row = gtk_list_box_get_row_at_index (g_nav, i);
      if (!row)
        break;
      const gchar *p = (const gchar *) g_object_get_data (G_OBJECT (row), "page");
      if (g_strcmp0 (p, page) != 0)
        continue;
      const gchar *rt = (const gchar *) g_object_get_data (G_OBJECT (row), "tab");
      if (tab && rt && g_strcmp0 (rt, tab) == 0)
        {
          gtk_list_box_select_row (g_nav, row);
          return;
        }
      if (!rt && !fallback)
        fallback = row;
    }
  if (fallback)
    gtk_list_box_select_row (g_nav, fallback);
}

/* --page: remember the requested section until the UI exists. */
static gchar *s_start_page = NULL;

/* --screenshot: render the documentation pages to PNG after boot, then
 * quit. Only used on a headless display (Broadway) by the docs tooling. */
static gchar   *s_shot_dir = NULL;
static gboolean s_shot_failed = FALSE;

void
acc_ui_set_screenshot_dir (const gchar *dir)
{
  g_free (s_shot_dir);
  s_shot_dir = g_strdup (dir);
}

gboolean
acc_ui_screenshot_failed (void)
{
  return s_shot_failed;
}

gboolean
acc_ui_screenshot_mode (void)
{
  return s_shot_dir != NULL;
}

void
acc_ui_set_start_page (const gchar *page)
{
  g_free (s_start_page);
  s_start_page = g_strdup (page);
}

void
acc_ui_nav_to (const gchar *page)
{
  const gchar *target = resolve_page (page);
  if (!target)
    return;
  if (g_strcmp0 (target, "controls") == 0)
    acc_controls_select (page);
  if (g_strcmp0 (target, "scans") == 0)
    acc_scans_select (g_strcmp0 (page, "diagnosis") == 0
                      || g_strcmp0 (page, "systest") == 0
                      ? "diagnostics" : "overview");
  if (g_strcmp0 (target, "health") == 0)
    acc_health_on_show ();
  if (g_stack)
    gtk_stack_set_visible_child_name (GTK_STACK (g_stack), target);
  nav_select (target);
  /* the section just opened may have been hidden for a long time */
  acc_ui_refresh ();
}

/* Load the stylesheet matching the saved light/dark preference from the
 * source tree (dev) or next to the binary (installed). Replaces any
 * provider applied by a previous boot (theme/language rebuilds). */
static void
acc_theme_load (void)
{
  if (g_theme)
    {
      gtk_style_context_remove_provider_for_display
        (gdk_display_get_default (), GTK_STYLE_PROVIDER (g_theme));
      g_object_unref (g_theme);
      g_theme = NULL;
    }
  gchar *css = acc_theme_css_path ();
  if (css && acc_path_exists (css))
    {
      g_theme = g_object_ref_sink (gtk_css_provider_new ());
      gtk_css_provider_load_from_path (g_theme, css);
      /* USER priority, not APPLICATION: libadwaita installs its own
       * stylesheet above APPLICATION, so our MyASUS rules used to lose
       * the cascade even though the file parsed fine. */
      gtk_style_context_add_provider_for_display
        (gdk_display_get_default (), GTK_STYLE_PROVIDER (g_theme),
         GTK_STYLE_PROVIDER_PRIORITY_USER);
    }
  g_free (css);
}

void
acc_ui_toast (const gchar *msg)
{
  if (!g_toasts || !msg || !acc_pref_notifications ())
    return;
  AdwToast *t = adw_toast_new (msg);
  adw_toast_set_timeout (t, 3);
  adw_toast_overlay_add_toast (ADW_TOAST_OVERLAY (g_toasts), t);
}

const gchar *
acc_status_tr (const gchar *hw_status)
{
  if (!hw_status || !*hw_status)
    return "";
  if (strcmp (hw_status, "Charging") == 0)
    return acc_tr (ACC_T_ST_CHG);
  if (strcmp (hw_status, "Discharging") == 0)
    return acc_tr (ACC_T_ST_DIS);
  if (strcmp (hw_status, "Full") == 0)
    return acc_tr (ACC_T_ST_FULL);
  return hw_status;
}

static GtkWidget *
lbl_x (const gchar *text, const gchar *cls, int xalign, gboolean wrap)
{
  GtkWidget *l = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (l), xalign);
  gtk_label_set_wrap (GTK_LABEL (l), wrap);
  if (cls)
    gtk_widget_add_css_class (l, cls);
  return l;
}

static GtkWidget *
mk_nav_row (const gchar *icon, AccStr txt, const gchar *page,
            const gchar *tab, gint indent, GtkWidget **out_arrow)
{
  GtkWidget *row = gtk_list_box_row_new ();
  GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_top (h, 3);
  gtk_widget_set_margin_bottom (h, 3);
  gtk_widget_set_margin_start (h, indent);
  gtk_widget_set_margin_end (h, 10);
  GtkWidget *img = gtk_image_new_from_icon_name (icon);
  gtk_image_set_pixel_size (GTK_IMAGE (img), tab ? 16 : 18);
  gtk_widget_set_valign (img, GTK_ALIGN_CENTER);
  GtkWidget *lab = gtk_label_new (acc_tr (txt));
  gtk_label_set_xalign (GTK_LABEL (lab), 0.0);
  /* ellipsize + cap keeps the row natural width inside the fixed
   * sidebar width, in Arabic as well as English */
  gtk_label_set_ellipsize (GTK_LABEL (lab), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (lab), 26);
  gtk_widget_set_hexpand (lab, TRUE);
  gtk_widget_set_valign (lab, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (h), img);
  gtk_box_append (GTK_BOX (h), lab);
  if (out_arrow)
    {
      GtkWidget *ar = gtk_image_new_from_icon_name ("pan-down-symbolic");
      gtk_image_set_pixel_size (GTK_IMAGE (ar), 12);
      gtk_widget_add_css_class (ar, "dim");
      gtk_widget_set_valign (ar, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (h), ar);
      *out_arrow = ar;
    }
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), h);
  if (tab)
    gtk_widget_add_css_class (row, "navchild");
  /* the icon stays as a tooltip label when the sidebar is collapsed */
  gtk_widget_set_tooltip_text (row, acc_tr (txt));
  if (g_navlabels)
    {
      g_ptr_array_add (g_navlabels, lab);
      g_ptr_array_add (g_navboxes, h);
    }
  g_object_set_data_full (G_OBJECT (row), "page", g_strdup (page), g_free);
  if (tab)
    g_object_set_data (G_OBJECT (row), "tab", (gpointer) tab);
  return row;
}

/* The nested list is shown when Controls is open and the sidebar is not
 * collapsed; the arrow mirrors the state. */
static void
ctrl_apply_open (void)
{
  for (int i = 0; i < CTRL_GROUPS; i++)
    if (g_ctrl_rows[i])
      gtk_widget_set_visible (g_ctrl_rows[i], s_ctrl_open && !s_collapsed);
  if (g_ctrl_arrow)
    gtk_image_set_from_icon_name (GTK_IMAGE (g_ctrl_arrow),
                                  s_ctrl_open ? "pan-down-symbolic"
                                              : "go-next-symbolic");
}

static void
on_nav (GtkListBox *l2, GtkListBoxRow *row, gpointer stack)
{
  (void) l2;
  if (!row)
    return;
  const gchar *p = (const gchar *) g_object_get_data (G_OBJECT (row), "page");
  const gchar *tab = (const gchar *) g_object_get_data (G_OBJECT (row), "tab");
  if (!p)
    return;
  if (tab)
    acc_controls_select (tab);
  gtk_stack_set_visible_child_name (GTK_STACK (stack), p);
  if (g_strcmp0 (p, "home") == 0)
    acc_home_refresh ();
}

/* A click on the Controls parent expands or collapses its categories.
 * Clicking it while the sidebar is collapsed re-opens the sidebar first. */
static void
on_nav_activated (GtkListBox *l2, GtkListBoxRow *row, gpointer data)
{
  (void) l2;
  (void) data;
  if (!row || GTK_WIDGET (row) != g_ctrl_parent)
    return;
  if (s_collapsed)
    {
      s_auto_collapsed = FALSE;
      sidebar_apply (FALSE);
      sidebar_save_pref (FALSE);
      s_ctrl_open = TRUE;
    }
  else
    s_ctrl_open = !s_ctrl_open;
  ctrl_apply_open ();
}

static void
on_lang_clicked (GtkButton *b2, gpointer user)
{
  (void) b2;
  (void) user;
  acc_ui_lang_toggle ();
}

void
acc_ui_lang_toggle (void)
{
  acc_i18n_toggle ();
  acc_ui_destroy ();
  gtk_widget_set_default_direction (acc_i18n_dir ());
  acc_ui_boot (g_app);
}

void
acc_ui_theme_toggle (void)
{
  acc_theme_save_pref (!acc_theme_is_dark ());
  acc_ui_destroy ();
  acc_ui_boot (g_app);
}

void
acc_ui_apply_theme (void)
{
  /* Read the persisted skin BEFORE forcing the libadwaita color scheme.
   * On a cold start s_dark was still FALSE here, so a saved dark theme
   * used to open with white header bar / sidebar / buttons. */
  acc_theme_load_pref ();

  /* libadwaita widgets (header bar, toasts, scrollbars, checkbox
   * indicators, dialogs) follow the system color scheme; force the
   * scheme matching the saved skin so they match on any desktop. */
  adw_style_manager_set_color_scheme
    (adw_style_manager_get_default (),
     acc_theme_is_dark () ? ADW_COLOR_SCHEME_FORCE_DARK
                          : ADW_COLOR_SCHEME_FORCE_LIGHT);

  acc_theme_load ();
}

static GtkWidget *
menu_item (const gchar *icon, const gchar *label, GCallback cb)
{
  GtkWidget *b = gtk_button_new ();
  gtk_widget_add_css_class (b, "flat");
  GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *im = gtk_image_new_from_icon_name (icon);
  gtk_widget_set_valign (im, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (h), im);
  gtk_box_append (GTK_BOX (h), lbl_x (label, NULL, 0, FALSE));
  gtk_button_set_child (GTK_BUTTON (b), h);
  g_signal_connect (b, "clicked", cb, NULL);
  return b;
}

static void
settings_cb (GtkButton *b, gpointer user)
{
  (void) b;
  (void) user;
  acc_ui_nav_to ("settings");
}

/* ---------------------------------------------------- screenshot mode -- */

/* Drain pending main-context work for a while: layout, probes and the
 * async jobs of a page all settle without a visible window. */
static void
pump_context (guint ms)
{
  gint64 end = g_get_monotonic_time () + (gint64) ms * 1000;
  do
    {
      while (g_main_context_iteration (NULL, FALSE))
        ;
      g_usleep (10 * 1000);
    }
  while (g_get_monotonic_time () < end);
}

/* Render one widget to a PNG through the software (cairo) renderer. */
static gboolean
render_widget_png (GtkWidget *w, const gchar *path)
{
  gint width = gtk_widget_get_width (w);
  gint height = gtk_widget_get_height (w);
  if (width <= 0 || height <= 0)
    {
      g_printerr ("screenshot %s: the widget has no size\n", path);
      return FALSE;
    }

  GtkWidgetPaintable *paintable =
    GTK_WIDGET_PAINTABLE (gtk_widget_paintable_new (w));
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  gdk_paintable_snapshot (GDK_PAINTABLE (paintable), snapshot,
                          width, height);
  GskRenderNode *node = gtk_snapshot_free_to_node (snapshot);
  if (!node)
    {
      /* the window may still be mapping on the first page: the caller
       * retries once, so this is not an error yet */
      g_object_unref (paintable);
      return FALSE;
    }

  GError *err = NULL;
  gboolean ok = FALSE;
  GskRenderer *renderer = gsk_cairo_renderer_new ();
  if (gsk_renderer_realize (renderer, NULL, &err))
    {
      graphene_rect_t viewport = GRAPHENE_RECT_INIT (0.0f, 0.0f,
                                                     (float) width,
                                                     (float) height);
      GdkTexture *tex = gsk_renderer_render_texture (renderer, node,
                                                    &viewport);
      if (tex)
        {
          ok = gdk_texture_save_to_png (tex, path);
          g_object_unref (tex);
        }
      gsk_renderer_unrealize (renderer);
    }
  if (!ok)
    g_printerr ("screenshot %s failed%s%s\n", path,
                err ? ": " : "", err ? err->message : "");
  g_clear_error (&err);
  g_object_unref (renderer);
  gsk_render_node_unref (node);
  g_object_unref (paintable);
  return ok;
}

/* The documentation set: one PNG per section, in whichever skin the
 * saved preference selects. */
static void
capture_pages (const gchar *dir)
{
  static const struct { const gchar *page; const gchar *name; } shots[] = {
    { "home",        "home"        },
    { "health",      "health"      },
    { "battery",     "battery"     },
    { "gpu",         "gpu"         },
    { "performance", "performance" },
    { "display",     "display"     },
    { "device",      "system"      },
    { "scans",       "support"     },
    { "diagnosis",   "diagnostics" },
    { "settings",    "settings"    },
  };

  if (g_mkdir_with_parents (dir, 0755) != 0)
    {
      g_printerr ("screenshot: cannot create %s\n", dir);
      s_shot_failed = TRUE;
      return;
    }

  for (gsize i = 0; i < G_N_ELEMENTS (shots); i++)
    {
      acc_ui_nav_to (shots[i].page);
      acc_ui_refresh ();
      gtk_widget_queue_draw (g_root);
      /* the GPU group spawns supergfxctl and the long pages allocate their
       * scrolled child only on a later frame, so lay out, then lay out
       * again before snapshotting */
      pump_context (1500);
      gtk_widget_queue_draw (g_root);
      pump_context (1500);
      /* PC Health and Testing start a read-only scan of their own: give
       * them time to finish so the capture shows results, not progress */
      if (g_strcmp0 (shots[i].page, "diagnosis") == 0
          || g_strcmp0 (shots[i].page, "health") == 0)
        pump_context (8000);
      gchar *path = g_strdup_printf ("%s/%s.png", dir, shots[i].name);
      /* the first page is captured while the window is still mapping:
       * one more frame is enough, and a retry costs nothing */
      if (!render_widget_png (g_root, path))
        {
          gtk_widget_queue_draw (g_root);
          pump_context (1500);
          if (!render_widget_png (g_root, path))
            {
              g_printerr ("screenshot %s failed\n", path);
              s_shot_failed = TRUE;
            }
        }
      g_free (path);
    }
}

/* The refresh loop exists only while the window is on screen: minimising,
 * hiding or closing it stops the timer, showing it starts it again. */
static guint s_tick = 0;

static gboolean
tick_cb (gpointer user)
{
  (void) user;
  acc_ui_refresh ();
  return G_SOURCE_CONTINUE;
}

static void
tick_update (void)
{
  gboolean on = g_root && gtk_widget_get_mapped (g_root);
  if (on && !s_tick)
    s_tick = g_timeout_add_seconds (2, tick_cb, NULL);
  else if (!on && s_tick)
    {
      g_source_remove (s_tick);
      s_tick = 0;
    }
}

static void
tick_map_cb (GtkWidget *w, gpointer d)
{
  (void) w; (void) d;
  tick_update ();
}

static void
tick_unmap_cb (GtkWidget *w, gpointer d)
{
  (void) w; (void) d;
  tick_update ();
}

void
acc_ui_boot (GtkApplication *app)
{
  g_app = app;
  s_refreshed = FALSE;

  /* the window was rebuilt (theme / language switch): start with empty
   * registries so no stale widget pointers survive */
  if (g_navlabels)
    {
      g_ptr_array_set_size (g_navlabels, 0);
      g_ptr_array_set_size (g_navboxes, 0);
    }
  else
    {
      g_navlabels = g_ptr_array_new ();
      g_navboxes = g_ptr_array_new ();
    }

  /* login page and main window share one skin */
  acc_ui_apply_theme ();

  g_root = GTK_WIDGET (adw_application_window_new (app));
  gtk_window_set_title (GTK_WINDOW (g_root), "ASUS Control Center");
  gtk_window_set_default_size (GTK_WINDOW (g_root), 1180, 760);

  ui = g_new0 (AccUI, 1);

  /* toast overlay wraps everything */
  g_toasts = adw_toast_overlay_new ();

  GtkWidget *tv = adw_toolbar_view_new ();
  GtkWidget *bar = gtk_header_bar_new ();

  /* Primary app branding belongs in the window chrome, not the sidebar. */
  GtkWidget *brand = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_valign (brand, GTK_ALIGN_CENTER);
  {
    GtkWidget *mark = mc_brand_mark_new (30);
    gtk_box_append (GTK_BOX (brand), mark);
  }
  {
    GtkWidget *col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_valign (col, GTK_ALIGN_CENTER);
    GtkWidget *name = gtk_label_new ("ASUS Control Center");
    gtk_widget_add_css_class (name, "appbrand");
    gtk_label_set_xalign (GTK_LABEL (name), 0.0);
    GtkWidget *tag = gtk_label_new ("Intelligent ASUS Laptop Management");
    gtk_widget_add_css_class (tag, "apptagline");
    gtk_label_set_xalign (GTK_LABEL (tag), 0.0);
    gtk_box_append (GTK_BOX (col), name);
    gtk_box_append (GTK_BOX (col), tag);
    gtk_box_append (GTK_BOX (brand), col);
  }
  gtk_header_bar_pack_start (GTK_HEADER_BAR (bar), brand);

  /* open/close the sidebar: closed keeps the icons, open adds the text */
  GtkWidget *cbtn = gtk_button_new ();
  {
    GtkWidget *ci = gtk_image_new_from_icon_name ("sidebar-show-symbolic");
    gtk_widget_set_valign (ci, GTK_ALIGN_CENTER);
    gtk_button_set_child (GTK_BUTTON (cbtn), ci);
    g_collapse_img = ci;
  }
  gtk_widget_add_css_class (cbtn, "flat");
  gtk_widget_set_tooltip_text (cbtn, acc_tr (ACC_T_SB_COLLAPSE));
  gtk_accessible_update_property (GTK_ACCESSIBLE (cbtn),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  acc_tr (ACC_T_SB_COLLAPSE), -1);
  g_signal_connect (cbtn, "clicked", G_CALLBACK (sidebar_toggle_cb), NULL);
  gtk_header_bar_pack_start (GTK_HEADER_BAR (bar), cbtn);

  /* Keep the laptop model centered between the brand and header actions. */
  GtkWidget *hbcol = gtk_box_new (GTK_ORIENTATION_VERTICAL, 1);
  gtk_widget_set_halign (hbcol, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (hbcol, GTK_ALIGN_CENTER);
  {
    gchar *m = dmi_product_name ();
    GtkWidget *msub = lbl_x (m, "hbsub", 0, FALSE);
    gtk_label_set_ellipsize (GTK_LABEL (msub), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars (GTK_LABEL (msub), 40);
    gtk_box_append (GTK_BOX (hbcol), msub);
    g_free (m);
  }
  gtk_header_bar_set_title_widget (GTK_HEADER_BAR (bar), hbcol);

  GtkWidget *langbtn = gtk_button_new_with_label ("EN / ع");
  gtk_widget_add_css_class (langbtn, "langpill");
  g_signal_connect (langbtn, "clicked", G_CALLBACK (on_lang_clicked), NULL);
  gtk_header_bar_pack_end (GTK_HEADER_BAR (bar), langbtn);

  GtkWidget *rbtn = gtk_button_new ();
  {
    GtkWidget *ri = gtk_image_new_from_icon_name ("view-refresh-symbolic");
    gtk_widget_set_valign (ri, GTK_ALIGN_CENTER);
    gtk_button_set_child (GTK_BUTTON (rbtn), ri);
  }
  gtk_widget_add_css_class (rbtn, "flat");
  gtk_widget_set_tooltip_text (rbtn, acc_tr (ACC_T_TT_REFRESH));
  gtk_accessible_update_property (GTK_ACCESSIBLE (rbtn),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  acc_tr (ACC_T_REFRESH), -1);
  g_signal_connect (rbtn, "clicked", G_CALLBACK (refresh_cb), NULL);
  gtk_header_bar_pack_end (GTK_HEADER_BAR (bar), rbtn);

  GtkWidget *tbtn = gtk_button_new ();
  {
    GtkWidget *ti = gtk_image_new_from_icon_name
      (acc_theme_is_dark () ? "weather-clear-symbolic"
                            : "weather-clear-night-symbolic");
    gtk_widget_set_valign (ti, GTK_ALIGN_CENTER);
    gtk_button_set_child (GTK_BUTTON (tbtn), ti);
  }
  gtk_widget_add_css_class (tbtn, "flat");
  gtk_widget_set_tooltip_text (tbtn, acc_tr (ACC_T_TT_THEME));
  gtk_accessible_update_property (GTK_ACCESSIBLE (tbtn),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  acc_tr (ACC_T_THEME), -1);
  g_signal_connect (tbtn, "clicked", G_CALLBACK (theme_cb), NULL);
  gtk_header_bar_pack_end (GTK_HEADER_BAR (bar), tbtn);

  GtkWidget *mbtn = gtk_menu_button_new ();
  gtk_widget_add_css_class (mbtn, "flat");
  {
    GtkWidget *mi = gtk_image_new_from_icon_name ("open-menu-symbolic");
    gtk_widget_set_valign (mi, GTK_ALIGN_CENTER);
    gtk_menu_button_set_child (GTK_MENU_BUTTON (mbtn), mi);
  }
  gtk_widget_set_tooltip_text (mbtn, acc_tr (ACC_T_TT_MENU));
  gtk_accessible_update_property (GTK_ACCESSIBLE (mbtn),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  acc_tr (ACC_T_TT_MENU), -1);
  {
    GtkWidget *pop = gtk_popover_new ();
    GtkWidget *pbox = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top (pbox, 6);
    gtk_widget_set_margin_bottom (pbox, 6);
    gtk_widget_set_margin_start (pbox, 6);
    gtk_widget_set_margin_end (pbox, 6);

    /* Settings is secondary: it lives in this menu, not in the sidebar. */
    gtk_box_append (GTK_BOX (pbox),
                    menu_item ("emblem-system-symbolic",
                               acc_tr (ACC_T_NAV_SET),
                               G_CALLBACK (settings_cb)));
    gtk_box_append (GTK_BOX (pbox),
                    menu_item ("help-about-symbolic", acc_tr (ACC_T_ABOUT),
                               G_CALLBACK (about_cb)));

    /* sign out: returns to the login page and stops auto sign-in */
    GtkWidget *sb = menu_item ("system-log-out-symbolic",
                               acc_tr (ACC_T_LOGOUT),
                               G_CALLBACK (signout_cb));
    gtk_widget_set_tooltip_text (sb, acc_tr (ACC_T_LOGOUT_SUB));
    gtk_box_append (GTK_BOX (pbox), sb);

    gtk_popover_set_child (GTK_POPOVER (pop), pbox);
    gtk_menu_button_set_popover (GTK_MENU_BUTTON (mbtn), pop);
  }
  gtk_header_bar_pack_end (GTK_HEADER_BAR (bar), mbtn);

  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (tv), bar);

  GtkWidget *root_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (root_box, "accroot");

  GtkWidget *body = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_vexpand (body, TRUE);

  /* ---------------- sidebar ---------------- */
  GtkWidget *side = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (side, "acside");
  g_side = side;
  gtk_widget_set_size_request (side, SIDE_OPEN_W, -1);
  gtk_widget_set_hexpand (side, FALSE); /* fixed rail; stack takes the rest */

  GtkListBox *nav = GTK_LIST_BOX (gtk_list_box_new ());
  g_nav = nav;
  gtk_widget_add_css_class (GTK_WIDGET (nav), "acnav");
  gtk_list_box_set_selection_mode (nav, GTK_SELECTION_SINGLE);
  /* Home first, then the two primary sections. Controls carries its
   * groups as a nested list underneath it; the rows only switch stack
   * children, so no page is ever rebuilt by navigating. */
  gtk_list_box_append (nav, mk_nav_row ("go-home-symbolic", ACC_T_NAV_HOME,
                                        "home", NULL, 10, NULL));
  gtk_list_box_append (nav, mk_nav_row ("utilities-system-monitor-symbolic",
                                        ACC_T_NAV_HEALTH, "health", NULL, 10,
                                        NULL));
  g_ctrl_parent = mk_nav_row ("emblem-system-symbolic", ACC_T_NAV_CONTROLS,
                              "controls", NULL, 10, &g_ctrl_arrow);
  gtk_list_box_append (nav, g_ctrl_parent);
  {
    struct { const gchar *icon; AccStr txt; const gchar *tab; } groups[] = {
      { "battery-symbolic",            ACC_T_TAB_BAT,  "battery"     },
      { "applications-system-symbolic", ACC_T_TAB_PERF, "performance" },
      { "video-display-symbolic",      ACC_T_TAB_GPU,  "gpu"         },
      { "display-brightness-symbolic", ACC_T_TAB_DISP, "display"     },
      { "input-keyboard-symbolic",     ACC_T_KBD,      "keyboard"    },
      { "input-touchpad-symbolic",     ACC_T_TOUCHPAD, "touchpad"    },
      { "system-file-manager-symbolic", ACC_T_APP_LIBRARY, "apps"      },
      { "preferences-desktop-peripherals-symbolic",
        ACC_T_DEVICE_CENTER, "device" },
    };
    for (guint i = 0; i < G_N_ELEMENTS (groups); i++)
      {
        g_ctrl_rows[i] = mk_nav_row (groups[i].icon, groups[i].txt,
                                     "controls", groups[i].tab, 28, NULL);
        gtk_list_box_append (nav, g_ctrl_rows[i]);
      }
  }
  gtk_list_box_append (nav, mk_nav_row ("applications-utilities-symbolic",
                                        ACC_T_NAV_SCANS, "scans",
                                        NULL, 10, NULL));

  GtkWidget *stack = gtk_stack_new ();
  g_stack = stack;
  /* A crossfade is ticked by the frame clock. A headless capture has no
   * compositor driving it, so the transition would stay frozen on the old
   * page and the screenshot would show the wrong one. */
  gtk_stack_set_transition_type (GTK_STACK (stack),
                                 acc_ui_screenshot_mode ()
                                 ? GTK_STACK_TRANSITION_TYPE_NONE
                                 : GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_widget_set_hexpand (stack, TRUE);
  /* pages sit on a raised panel with a rounded corner (MyASUS 4 frame) */
  gtk_widget_add_css_class (stack, "pagepanel");
  gtk_widget_set_overflow (stack, GTK_OVERFLOW_HIDDEN);
  gtk_stack_add_named (GTK_STACK (stack), acc_home_page (ui), "home");
  gtk_stack_add_named (GTK_STACK (stack), acc_health_page (ui), "health");
  gtk_stack_add_named (GTK_STACK (stack), acc_controls_page (ui), "controls");
  gtk_stack_add_named (GTK_STACK (stack), acc_scans_page (ui), "scans");
  g_signal_connect (g_root, "map", G_CALLBACK (tick_map_cb), NULL);
  g_signal_connect (g_root, "unmap", G_CALLBACK (tick_unmap_cb), NULL);
  gtk_stack_set_visible_child_name (GTK_STACK (stack), "home");
  /* secondary page, reachable from the header menu only */
  gtk_stack_add_named (GTK_STACK (stack), acc_page_settings (ui), "settings");

  /* restore the collapsed/expanded state from the last session */
  sidebar_load_pref ();

  g_signal_connect (nav, "row-selected", G_CALLBACK (on_nav), stack);
  g_signal_connect (nav, "row-activated", G_CALLBACK (on_nav_activated), NULL);
  GtkListBoxRow *first = gtk_list_box_get_row_at_index (nav, 0);
  if (first)
    gtk_list_box_select_row (nav, first);

  GtkWidget *navscroll = gtk_scrolled_window_new ();
  /* never let the listbox demand more than the fixed sidebar width */
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (navscroll),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (navscroll),
                                 GTK_WIDGET (nav));
  gtk_widget_set_vexpand (navscroll, TRUE);
  gtk_widget_set_hexpand (navscroll, FALSE);
  gtk_box_append (GTK_BOX (side), navscroll);

  /* user chip (display-only) */
  GtkWidget *uchip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 7);
  g_uchip = uchip;
  gtk_widget_add_css_class (uchip, "userchip");
  gtk_widget_set_margin_start (uchip, 10);
  gtk_widget_set_margin_end (uchip, 10);
  gtk_widget_set_margin_bottom (uchip, 8);
  GtkWidget *uav = gtk_image_new_from_icon_name ("avatar-default-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (uav), 22);
  gtk_widget_add_css_class (uav, "avring");
  gtk_widget_set_valign (uav, GTK_ALIGN_CENTER);
  GtkWidget *ulab = gtk_label_new (display_name ());
  gtk_widget_set_hexpand (ulab, TRUE);
  gtk_box_append (GTK_BOX (uchip), uav);
  gtk_box_append (GTK_BOX (uchip), ulab);
  GtkWidget *pwr = gtk_image_new_from_icon_name ("system-shutdown-symbolic");
  gtk_widget_set_valign (pwr, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (uchip), pwr);
  gtk_box_append (GTK_BOX (side), uchip);

  GtkWidget *sep = gtk_separator_new (GTK_ORIENTATION_VERTICAL);
  gtk_widget_add_css_class (sep, "sidesep");
  gtk_box_append (GTK_BOX (body), side);
  gtk_box_append (GTK_BOX (body), sep);
  gtk_box_append (GTK_BOX (body), stack);

  gtk_box_append (GTK_BOX (root_box), tv);
  adw_toolbar_view_set_content (ADW_TOOLBAR_VIEW (tv), body);
  adw_toast_overlay_set_child (ADW_TOAST_OVERLAY (g_toasts), root_box);
  /* AdwApplicationWindow requires its own content setter:
   * gtk_window_set_child() on it triggers a libadwaita fatal assertion.
   * The whole window sits inside the MyASUS grayscale ("E-Reading")
   * wrapper so the Display page can switch the UI to black & white. */
  mc_gray_set (acc_theme_gray_pref ());
  adw_application_window_set_content (ADW_APPLICATION_WINDOW (g_root),
                                      mc_gray_new (g_toasts));

  gtk_window_present (GTK_WINDOW (g_root));

  /* every widget exists now: apply the saved sidebar state once */
  sidebar_apply (s_collapsed);

  /* --page: open on a specific section (also after a sign-in, because
   * acc_ui_boot() runs again then). Applied once: a later theme or
   * language rebuild must not yank the user back to it. */
  if (s_start_page)
    {
      gchar *page = g_steal_pointer (&s_start_page);
      acc_ui_nav_to (page);
      g_free (page);
    }

  acc_ui_refresh ();

  /* --screenshot: render the documentation set offscreen and quit. The
   * window is never shown to a person (the caller runs on a headless
   * Broadway display). */
  if (s_shot_dir)
    {
      capture_pages (s_shot_dir);
      g_application_quit (G_APPLICATION (g_app));
    }
}

GtkWidget *
acc_ui_root (void)
{
  return g_root;
}

void
acc_ui_destroy (void)
{
  if (s_tick)
    {
      g_source_remove (s_tick);
      s_tick = 0;
    }
  acc_home_teardown ();
  acc_health_teardown ();
  acc_page_teardown ();
  acc_controls_teardown ();
  acc_scans_teardown ();
  g_side = NULL;
  g_uchip = NULL;
  g_collapse_img = NULL;
  g_ctrl_parent = NULL;
  g_ctrl_arrow = NULL;
  for (int i = 0; i < CTRL_GROUPS; i++)
    g_ctrl_rows[i] = NULL;
  g_stack = NULL;
  if (g_root)
    gtk_window_destroy (GTK_WINDOW (g_root));
  g_root = NULL;
  g_toasts = NULL;
  g_free (ui);
  ui = NULL;
}

gboolean
acc_ui_section_visible (const gchar *name)
{
  if (!g_stack || !name)
    return TRUE;   /* nothing built yet: do not hide anything */
  return g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (g_stack)),
                    name) == 0;
}

void
acc_ui_refresh (void)
{
  if (!ui || !g_root)
    return;
  sidebar_auto_check ();
  /* no point in reading hardware and repainting a hidden window */
  if (s_refreshed && !gtk_widget_get_mapped (g_root))
    return;
  ui->syncing = TRUE;
  /* one snapshot per tick, as before */
  battery_invalidate ();
  hwmon_invalidate ();
  cpuinfo_invalidate ();
  /* Only the section on screen does periodic work. Hidden pages keep
   * their last values and are refreshed the moment they are shown. */
  if (acc_ui_section_visible ("home"))
    acc_home_refresh ();
  else if (acc_ui_section_visible ("health")
           || acc_ui_section_visible ("scans"))
    ;   /* both only run on request: nothing to poll */
  else
    acc_page_refresh (NULL);   /* controls and settings */
  ui->syncing = FALSE;
  s_refreshed = TRUE;
}


