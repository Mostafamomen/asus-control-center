/* ui/home.cpp - the Home dashboard
 *
 * The first page the app opens. It is deliberately a *summary*: every
 * number comes from the probes the rest of ASUSCraft already uses and
 * is refreshed by the single 2-second UI tick. Nothing here writes to
 * the hardware, polls on its own, or invents a value for a sensor that
 * the kernel does not expose.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "home.h"
#include "mcui.h"
#include "scans.h"
#include "specs.h"
#include "sysdiag.h"
#include "theme.h"
#include "window.h"
#include "../i18n/i18n.h"
#include "../probe/battery.h"
#include "../probe/cpuinfo.h"
#include "../probe/dmi.h"
#include "../probe/display.h"
#include "../probe/gpu.h"
#include "../probe/load.h"
#include "../probe/probe.h"
#include "../probe/sysinfo.h"
#include "../user/user.h"

#include <stdarg.h>
#include <string.h>

/* ------------------------------------------------------------------ state */
static GtkWidget *s_page;

/* hero */
static GtkWidget *s_hero_gpu;

/* live tiles */
static GtkWidget *s_t_cpu_temp, *s_t_cpu_temp_sub;
static GtkWidget *s_t_cpu_load, *s_t_cpu_load_sub;
static GtkWidget *s_t_mem, *s_t_mem_sub;
static GtkWidget *s_t_gpu, *s_t_gpu_sub;
static GtkWidget *s_t_bat, *s_t_bat_sub;
static GtkWidget *s_t_health, *s_t_health_sub;
static GtkWidget *s_t_disp, *s_t_disp_sub;
static GtkWidget *s_t_disk, *s_t_disk_sub;

/* battery overview */
static GtkWidget *s_bat_pct, *s_bat_state, *s_bat_bar;
static GtkWidget *s_bat_health, *s_bat_limit;

/* system diagnosis */
static GtkWidget *s_diag_pill, *s_diag_summary, *s_diag_stamp;

/* compact system information */
static GtkWidget *s_info_gpu, *s_info_ram, *s_info_disk, *s_info_disp;

/* display EDID is static for a session; re-read it only occasionally */
static DispInfo s_disp;
static gint64    s_disp_at;
static gint64    s_refresh_at;

/* ------------------------------------------------------------------ text */
static GtkWidget *
text (const gchar *s, const gchar *cls, gfloat xalign)
{
  GtkWidget *l = gtk_label_new (s);
  gtk_label_set_xalign (GTK_LABEL (l), xalign);
  if (cls)
    gtk_widget_add_css_class (l, cls);
  return l;
}

static void
set (GtkWidget *w, const gchar *fmt, ...)
{
  if (!w)
    return;
  va_list ap;
  va_start (ap, fmt);
  gchar *s = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  gtk_label_set_text (GTK_LABEL (w), s);
  gtk_widget_set_tooltip_text (w, s);
  g_free (s);
}

/* Colour a value without keeping a stale warning class around. */
static void
tone (GtkWidget *w, const gchar *cls)
{
  if (!w)
    return;
  gtk_widget_remove_css_class (w, "hot");
  gtk_widget_remove_css_class (w, "warn");
  if (cls)
    gtk_widget_add_css_class (w, cls);
}

static void
set_visible (GtkWidget *w, gboolean on)
{
  if (w)
    gtk_widget_set_visible (w, on);
}

static const gchar *
welcome_name (void)
{
  const gchar *n = acc_user_name ();
  if (n && *n)
    return n;
  const gchar *r = g_get_real_name ();
  if (r && *r)
    return r;
  return g_get_user_name ();
}

/* ------------------------------------------------------------------ pieces */
static GtkWidget *
card_head (const gchar *icon, const gchar *title, GtkWidget *end)
{
  GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 9);
  GtkWidget *im = gtk_image_new_from_icon_name (icon);
  gtk_image_set_pixel_size (GTK_IMAGE (im), 18);
  gtk_widget_add_css_class (im, "home-card-icon");
  gtk_widget_set_valign (im, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (h), im);

  GtkWidget *l = text (title, "home-card-title", 0);
  gtk_widget_set_hexpand (l, TRUE);
  gtk_widget_set_valign (l, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (h), l);

  if (end)
    {
      gtk_widget_set_valign (end, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (h), end);
    }
  return h;
}

static GtkWidget *
section_head (const gchar *title, const gchar *sub)
{
  GtkWidget *v = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_set_margin_start (v, 4);
  gtk_box_append (GTK_BOX (v), text (title, "home-section-title", 0));
  gtk_box_append (GTK_BOX (v), text (sub, "home-section-sub", 0));
  return v;
}

static GtkWidget *
tile (const gchar *icon, const gchar *head,
      GtkWidget **out_val, GtkWidget **out_sub)
{
  GtkWidget *c = gtk_box_new (GTK_ORIENTATION_VERTICAL, 5);
  gtk_widget_add_css_class (c, "home-tile");
  gtk_widget_set_hexpand (c, TRUE);

  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 7);
  GtkWidget *im = gtk_image_new_from_icon_name (icon);
  gtk_image_set_pixel_size (GTK_IMAGE (im), 16);
  gtk_widget_add_css_class (im, "home-tile-icon");
  gtk_widget_set_valign (im, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (top), im);

  GtkWidget *hl = text (head, "home-tile-head", 0);
  gtk_label_set_ellipsize (GTK_LABEL (hl), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (hl, TRUE);
  gtk_widget_set_valign (hl, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (top), hl);
  gtk_box_append (GTK_BOX (c), top);

  GtkWidget *v = text ("—", "home-tile-value", 0);
  gtk_label_set_ellipsize (GTK_LABEL (v), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (v), 24);
  gtk_box_append (GTK_BOX (c), v);

  GtkWidget *sub = text ("", "home-tile-sub", 0);
  gtk_label_set_ellipsize (GTK_LABEL (sub), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (sub), 30);
  gtk_box_append (GTK_BOX (c), sub);

  if (out_val)
    *out_val = v;
  if (out_sub)
    *out_sub = sub;
  return c;
}

static GtkWidget *
detail_row (const gchar *label, GtkWidget **out_value)
{
  GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *l = text (label, "home-row-label", 0);
  gtk_widget_set_hexpand (l, TRUE);
  GtkWidget *v = text ("—", "home-row-value", 1);
  gtk_widget_set_hexpand (v, TRUE);
  gtk_box_append (GTK_BOX (h), l);
  gtk_box_append (GTK_BOX (h), v);
  if (out_value)
    *out_value = v;
  return h;
}

static GtkWidget *
icon_button (const gchar *icon, const gchar *label, const gchar *cls,
             GCallback cb, gpointer data)
{
  GtkWidget *b = gtk_button_new ();
  if (cls)
    gtk_widget_add_css_class (b, cls);

  GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 7);
  GtkWidget *im = gtk_image_new_from_icon_name (icon);
  gtk_image_set_pixel_size (GTK_IMAGE (im), 16);
  gtk_widget_set_valign (im, GTK_ALIGN_CENTER);
  GtkWidget *l = text (label, NULL, 0);
  gtk_widget_set_valign (l, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (h), im);
  gtk_box_append (GTK_BOX (h), l);
  gtk_button_set_child (GTK_BUTTON (b), h);
  if (cb)
    g_signal_connect (b, "clicked", cb, data);
  gtk_widget_set_tooltip_text (b, label);
  return b;
}

static GtkWidget *
picture_button (const gchar *icon, const gchar *label,
                GCallback cb, gpointer data)
{
  return icon_button (icon, label, "home-primary", cb, data);
}

static GtkWidget *
quick (const gchar *icon, const gchar *label, GCallback cb, gpointer data)
{
  GtkWidget *b = gtk_button_new ();
  gtk_widget_add_css_class (b, "home-qa");
  gtk_widget_set_hexpand (b, TRUE);

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 7);
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);

  GtkWidget *im = gtk_image_new_from_icon_name (icon);
  gtk_image_set_pixel_size (GTK_IMAGE (im), 24);
  gtk_widget_add_css_class (im, "home-qa-icon");
  gtk_widget_set_halign (im, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), im);

  GtkWidget *l = text (label, "home-qa-label", 0.5f);
  gtk_label_set_wrap (GTK_LABEL (l), TRUE);
  gtk_label_set_justify (GTK_LABEL (l), GTK_JUSTIFY_CENTER);
  gtk_label_set_max_width_chars (GTK_LABEL (l), 16);
  gtk_box_append (GTK_BOX (box), l);

  gtk_button_set_child (GTK_BUTTON (b), box);
  g_signal_connect (b, "clicked", cb, data);
  gtk_widget_set_tooltip_text (b, label);
  return b;
}

static GtkWidget *
hero_chip (const gchar *icon, const gchar *label, GtkWidget **out)
{
  GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (h, "home-chip");
  gtk_widget_set_halign (h, GTK_ALIGN_START);

  GtkWidget *im = gtk_image_new_from_icon_name (icon);
  gtk_image_set_pixel_size (GTK_IMAGE (im), 14);
  gtk_widget_set_valign (im, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (h), im);

  GtkWidget *l = text (label, "home-chip-label", 0);
  gtk_label_set_ellipsize (GTK_LABEL (l), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (l), 46);
  gtk_widget_set_valign (l, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (h), l);

  if (out)
    *out = l;
  return h;
}

static GtkWidget *
laptop_art (void)
{
  GtkWidget *frame = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (frame, "home-art");
  gtk_widget_set_valign (frame, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (frame, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request (frame, 292, 196);

  gchar *path = acc_asset_path ("laptop-hero.png");
  GtkWidget *im;
  if (path)
    {
      im = gtk_picture_new_for_filename (path);
      gtk_picture_set_can_shrink (GTK_PICTURE (im), TRUE);
      gtk_picture_set_content_fit (GTK_PICTURE (im), GTK_CONTENT_FIT_CONTAIN);
      gtk_widget_set_size_request (im, 270, 172);
    }
  else
    im = mc_brand_mark_new (120);

  gtk_widget_set_halign (im, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (im, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (frame), im);
  g_free (path);
  return frame;
}

static void specs_cb (GtkButton *b, gpointer data);

static GtkWidget *
hero (void)
{
  GtkWidget *c = mc_card ();
  gtk_widget_add_css_class (c, "homehero");
  gtk_box_set_spacing (GTK_BOX (c), 0);

  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 24);
  gtk_box_append (GTK_BOX (c), row);

  GtkWidget *left = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_hexpand (left, TRUE);
  gtk_widget_set_valign (left, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (row), left);

  gtk_box_append (GTK_BOX (left), text ("ASUSCraft", "home-eyebrow", 0));

  gchar *welcome = g_strdup_printf (acc_tr (ACC_T_WELCOME), welcome_name ());
  GtkWidget *title = text (welcome, "home-hero-title", 0);
  gtk_label_set_wrap (GTK_LABEL (title), TRUE);
  gtk_box_append (GTK_BOX (left), title);
  g_free (welcome);

  gchar *model = dmi_product_name ();
  GtkWidget *ml = text (model, "home-hero-model", 0);
  gtk_label_set_wrap (GTK_LABEL (ml), TRUE);
  gtk_box_append (GTK_BOX (left), ml);
  g_free (model);

  gchar *vendor = dmi_vendor ();
  gchar *os = sysinfo_os ();
  gchar *meta = g_strdup_printf ("%s  ·  %s",
                                 vendor && *vendor ? vendor : "—",
                                 os && *os ? os : "—");
  GtkWidget *met = text (meta, "home-hero-meta", 0);
  gtk_label_set_wrap (GTK_LABEL (met), TRUE);
  gtk_box_append (GTK_BOX (left), met);
  g_free (meta);
  g_free (vendor);
  g_free (os);

  GtkWidget *chips = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_top (chips, 2);
  gchar *cpu = sysinfo_cpu ();
  gtk_box_append (GTK_BOX (chips),
                  hero_chip ("applications-system-symbolic",
                             cpu && *cpu ? cpu : acc_tr (ACC_T_UNAVAILABLE),
                             NULL));
  g_free (cpu);
  gtk_box_append (GTK_BOX (chips),
                  hero_chip ("applications-graphics-symbolic", "—",
                             &s_hero_gpu));
  gtk_box_append (GTK_BOX (left), chips);

  GtkWidget *acts = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_top (acts, 4);
  gtk_box_append (GTK_BOX (acts),
                  picture_button ("computer-symbolic",
                                  acc_tr (ACC_T_HOME_SYSINFO),
                                  G_CALLBACK (specs_cb),
                                  NULL));
  gtk_box_append (GTK_BOX (left), acts);

  gtk_box_append (GTK_BOX (row), laptop_art ());
  return c;
}

/* --------------------------------------------------------------- actions */
static void
nav_cb (GtkButton *b, gpointer data)
{
  (void) b;
  acc_ui_nav_to ((const gchar *) data);
}

static void
specs_cb (GtkButton *b, gpointer data)
{
  (void) data;
  GtkRoot *r = gtk_widget_get_root (GTK_WIDGET (b));
  acc_specs_show (GTK_IS_WINDOW (r) ? GTK_WINDOW (r) : NULL);
}

static void
diag_cb (GtkButton *b, gpointer data)
{
  (void) b;
  (void) data;
  /* Build the existing Diagnostics tab (lazily), show it, then start the
   * existing PC health engine. No second diagnostic implementation. */
  acc_scans_select ("diagnostics");
  acc_ui_nav_to ("scans");
  acc_sysdiag_run ();
}

/* ---------------------------------------------------------- quick actions */
static GtkWidget *
quick_actions (void)
{
  GtkWidget *c = mc_card ();
  gtk_widget_add_css_class (c, "homecard");
  gtk_box_set_spacing (GTK_BOX (c), 10);
  gtk_box_append (GTK_BOX (c),
                  card_head ("applications-utilities-symbolic",
                             acc_tr (ACC_T_QUICK_ACTIONS), NULL));
  GtkWidget *sub = text (acc_tr (ACC_T_HOME_QUICK_SUB),
                         "home-section-sub", 0);
  gtk_label_set_wrap (GTK_LABEL (sub), TRUE);
  gtk_box_append (GTK_BOX (c), sub);

  GtkWidget *flow = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (flow), TRUE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 2);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 6);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (flow), 10);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (flow), 10);

  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    quick ("battery-symbolic", acc_tr (ACC_T_TAB_BAT),
           G_CALLBACK (nav_cb), (gpointer) "battery"));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    quick ("applications-system-symbolic", acc_tr (ACC_T_TAB_PERF),
           G_CALLBACK (nav_cb), (gpointer) "performance"));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    quick ("applications-graphics-symbolic", acc_tr (ACC_T_TAB_GPU),
           G_CALLBACK (nav_cb), (gpointer) "gpu"));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    quick ("display-brightness-symbolic", acc_tr (ACC_T_TAB_DISP),
           G_CALLBACK (nav_cb), (gpointer) "display"));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    quick ("input-keyboard-symbolic", acc_tr (ACC_T_KBD_TOUCH),
           G_CALLBACK (nav_cb), (gpointer) "keyboard"));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    quick ("emblem-system-symbolic", acc_tr (ACC_T_NAV_DIAG),
           G_CALLBACK (diag_cb), NULL));

  gtk_box_append (GTK_BOX (c), flow);
  return c;
}

/* -------------------------------------------------------- battery overview */
static GtkWidget *
battery_card (void)
{
  GtkWidget *c = mc_card ();
  gtk_widget_add_css_class (c, "homecard");
  gtk_box_set_spacing (GTK_BOX (c), 10);
  gtk_box_append (GTK_BOX (c),
                  card_head ("battery-symbolic",
                             acc_tr (ACC_T_BAT_OVERVIEW), NULL));

  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  s_bat_pct = text ("—", "home-bat-pct", 0);
  gtk_widget_set_valign (s_bat_pct, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (top), s_bat_pct);
  s_bat_state = text ("", "home-bat-state", 0);
  gtk_label_set_wrap (GTK_LABEL (s_bat_state), TRUE);
  gtk_widget_set_valign (s_bat_state, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (s_bat_state, TRUE);
  gtk_box_append (GTK_BOX (top), s_bat_state);
  gtk_box_append (GTK_BOX (c), top);

  s_bat_bar = gtk_progress_bar_new ();
  gtk_progress_bar_set_show_text (GTK_PROGRESS_BAR (s_bat_bar), FALSE);
  gtk_widget_add_css_class (s_bat_bar, "home-bar");
  gtk_box_append (GTK_BOX (c), s_bat_bar);

  GtkWidget *rows = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_top (rows, 2);
  gtk_box_append (GTK_BOX (rows),
                  detail_row (acc_tr (ACC_T_BAT_HEALTH), &s_bat_health));
  gtk_box_append (GTK_BOX (rows),
                  detail_row (acc_tr (ACC_T_LIMIT_SET), &s_bat_limit));
  gtk_box_append (GTK_BOX (c), rows);

  GtkWidget *go = icon_button ("emblem-system-symbolic",
                               acc_tr (ACC_T_BAT_SETTINGS),
                               "home-secondary",
                               G_CALLBACK (nav_cb), (gpointer) "battery");
  gtk_widget_set_halign (go, GTK_ALIGN_START);
  gtk_widget_set_margin_top (go, 2);
  gtk_box_append (GTK_BOX (c), go);
  return c;
}

/* ------------------------------------------------------------ diagnosis */
static void
diag_update (void)
{
  AccDiagState st = acc_sysdiag_state ();

  const gchar *pill;
  const gchar *cls;
  switch (st)
    {
    case ACC_DIAG_RUNNING:
      pill = acc_tr (ACC_T_HOME_DIAG_RUN);
      cls = "busy";
      break;
    case ACC_DIAG_OK:
      pill = acc_tr (ACC_T_HOME_DIAG_OK);
      cls = "ok";
      break;
    case ACC_DIAG_ATTN:
      pill = acc_tr (ACC_T_HOME_DIAG_ATTN);
      cls = "warn";
      break;
    case ACC_DIAG_NONE:
    default:
      pill = acc_tr (ACC_T_HOME_DIAG_NOTRUN);
      cls = "none";
      break;
    }

  if (s_diag_pill)
    {
      gtk_label_set_text (GTK_LABEL (s_diag_pill), pill);
      static const gchar *classes[] = { "none", "busy", "ok", "warn" };
      for (gsize i = 0; i < G_N_ELEMENTS (classes); i++)
        gtk_widget_remove_css_class (s_diag_pill, classes[i]);
      gtk_widget_add_css_class (s_diag_pill, cls);
    }

  const gchar *sum = NULL;
  if (st == ACC_DIAG_RUNNING)
    sum = acc_tr (ACC_T_SCAN_RUNNING);
  else if (st == ACC_DIAG_NONE)
    sum = acc_tr (ACC_T_DIAG_NONE);
  else
    sum = acc_sysdiag_last_summary ();

  if (s_diag_summary)
    gtk_label_set_text (GTK_LABEL (s_diag_summary),
                        sum && *sum ? sum : acc_tr (ACC_T_DIAG_NONE));

  const gchar *stamp = acc_sysdiag_last_stamp ();
  gboolean have_stamp = (st == ACC_DIAG_OK || st == ACC_DIAG_ATTN)
                        && stamp && *stamp;
  if (s_diag_stamp)
    {
      if (have_stamp)
        {
          gchar *line = g_strdup_printf ("%s · %s",
                                         acc_tr (ACC_T_LAST_SCAN), stamp);
          gtk_label_set_text (GTK_LABEL (s_diag_stamp), line);
          g_free (line);
        }
      gtk_widget_set_visible (s_diag_stamp, have_stamp);
    }
}

static GtkWidget *
diagnosis_card (void)
{
  GtkWidget *c = mc_card ();
  gtk_widget_add_css_class (c, "homecard");
  gtk_box_set_spacing (GTK_BOX (c), 10);

  s_diag_pill = text (acc_tr (ACC_T_HOME_DIAG_NOTRUN), "home-pill none", 0);
  gtk_box_append (GTK_BOX (c),
                  card_head ("emblem-system-symbolic",
                             acc_tr (ACC_T_DIAG_TITLE), s_diag_pill));

  GtkWidget *sub = text (acc_tr (ACC_T_SUB_DIAG), "home-section-sub", 0);
  gtk_label_set_wrap (GTK_LABEL (sub), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (sub), 52);
  gtk_box_append (GTK_BOX (c), sub);

  s_diag_summary = text (acc_tr (ACC_T_DIAG_NONE), "home-diag-summary", 0);
  gtk_label_set_wrap (GTK_LABEL (s_diag_summary), TRUE);
  gtk_box_append (GTK_BOX (c), s_diag_summary);

  s_diag_stamp = text ("", "home-diag-stamp", 0);
  gtk_widget_set_visible (s_diag_stamp, FALSE);
  gtk_box_append (GTK_BOX (c), s_diag_stamp);

  GtkWidget *go = icon_button ("view-refresh-symbolic",
                               acc_tr (ACC_T_RUN_DIAG),
                               "home-primary",
                               G_CALLBACK (diag_cb), NULL);
  gtk_widget_set_halign (go, GTK_ALIGN_START);
  gtk_widget_set_margin_top (go, 2);
  gtk_box_append (GTK_BOX (c), go);
  return c;
}

/* -------------------------------------------------------- system summary */
static GtkWidget *
info_item (const gchar *icon, const gchar *label,
           const gchar *value, GtkWidget **out_value)
{
  GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 9);

  GtkWidget *im = gtk_image_new_from_icon_name (icon);
  gtk_image_set_pixel_size (GTK_IMAGE (im), 17);
  gtk_widget_add_css_class (im, "home-info-icon");
  gtk_widget_set_valign (im, GTK_ALIGN_START);
  gtk_widget_set_margin_top (im, 2);
  gtk_box_append (GTK_BOX (h), im);

  GtkWidget *v = gtk_box_new (GTK_ORIENTATION_VERTICAL, 1);
  gtk_widget_set_hexpand (v, TRUE);
  gtk_box_append (GTK_BOX (v), text (label, "home-info-label", 0));

  GtkWidget *val = text (value && *value ? value : "—",
                         "home-info-value", 0);
  gtk_label_set_ellipsize (GTK_LABEL (val), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (val), 36);
  gtk_widget_set_hexpand (val, TRUE);
  if (value && *value)
    gtk_widget_set_tooltip_text (val, value);
  gtk_box_append (GTK_BOX (v), val);
  gtk_box_append (GTK_BOX (h), v);

  if (out_value)
    *out_value = val;
  return h;
}

static GtkWidget *
system_card (void)
{
  GtkWidget *c = mc_card ();
  gtk_widget_add_css_class (c, "homecard");
  gtk_box_set_spacing (GTK_BOX (c), 12);
  gtk_box_append (GTK_BOX (c),
                  card_head ("computer-symbolic",
                             acc_tr (ACC_T_HOME_SYSINFO), NULL));

  gchar *cpu = sysinfo_cpu ();
  gchar *bios = dmi_bios_version ();
  gchar *kernel = acc_read_trim ("/proc/sys/kernel/osrelease");

  GtkWidget *grid = gtk_grid_new ();
  gtk_grid_set_column_spacing (GTK_GRID (grid), 26);
  gtk_grid_set_row_spacing (GTK_GRID (grid), 14);
  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);

  GtkWidget *items[7];
  items[0] = info_item ("applications-system-symbolic",
                        acc_tr (ACC_T_HW_PROC), cpu, NULL);
  items[1] = info_item ("applications-graphics-symbolic",
                        acc_tr (ACC_T_HW_GPU), "—", &s_info_gpu);
  items[2] = info_item ("media-memory-symbolic",
                        acc_tr (ACC_T_HW_MEM), "—", &s_info_ram);
  items[3] = info_item ("drive-harddisk-symbolic",
                        acc_tr (ACC_T_HW_STORAGE), "—", &s_info_disk);
  items[4] = info_item ("video-display-symbolic",
                        acc_tr (ACC_T_HW_DISPLAY), "—", &s_info_disp);
  items[5] = info_item ("application-x-firmware-symbolic",
                        acc_tr (ACC_T_BIOS), bios, NULL);
  items[6] = info_item ("utilities-system-monitor-symbolic",
                        acc_tr (ACC_T_KERNEL), kernel, NULL);

  for (guint i = 0; i < G_N_ELEMENTS (items); i++)
    gtk_grid_attach (GTK_GRID (grid), items[i], i % 2, i / 2, 1, 1);

  gtk_box_append (GTK_BOX (c), grid);
  g_free (cpu);
  g_free (bios);
  g_free (kernel);
  return c;
}

/* ------------------------------------------------------------------ page */
GtkWidget *
acc_home_page (AccUI *u)
{
  (void) u;
  s_refresh_at = 0;
  s_disp_at = 0;

  GtkWidget *body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16);
  gtk_widget_add_css_class (body, "homepage");

  gtk_box_append (GTK_BOX (body), hero ());
  gtk_box_append (GTK_BOX (body),
                  section_head (acc_tr (ACC_T_HOME_LIVE),
                                acc_tr (ACC_T_HOME_LIVE_SUB)));

  GtkWidget *flow = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (flow), TRUE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 2);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 4);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (flow), 12);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (flow), 12);

  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    tile ("weather-clear-symbolic", acc_tr (ACC_T_HOME_CPU_TEMP),
          &s_t_cpu_temp, &s_t_cpu_temp_sub));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    tile ("utilities-system-monitor-symbolic", acc_tr (ACC_T_TILE_CPU),
          &s_t_cpu_load, &s_t_cpu_load_sub));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    tile ("media-memory-symbolic", acc_tr (ACC_T_TILE_MEM),
          &s_t_mem, &s_t_mem_sub));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    tile ("applications-graphics-symbolic", acc_tr (ACC_T_CARD_GPU),
          &s_t_gpu, &s_t_gpu_sub));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    tile ("battery-symbolic", acc_tr (ACC_T_CARD_BATTERY),
          &s_t_bat, &s_t_bat_sub));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    tile ("battery-symbolic", acc_tr (ACC_T_BAT_HEALTH),
          &s_t_health, &s_t_health_sub));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    tile ("video-display-symbolic", acc_tr (ACC_T_HW_DISPLAY),
          &s_t_disp, &s_t_disp_sub));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    tile ("drive-harddisk-symbolic", acc_tr (ACC_T_HW_STORAGE),
          &s_t_disk, &s_t_disk_sub));
  gtk_box_append (GTK_BOX (body), flow);

  gtk_box_append (GTK_BOX (body), quick_actions ());

  GtkWidget *cols = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  gtk_box_set_homogeneous (GTK_BOX (cols), TRUE);
  gtk_box_append (GTK_BOX (cols), battery_card ());
  gtk_box_append (GTK_BOX (cols), diagnosis_card ());
  gtk_box_append (GTK_BOX (body), cols);

  gtk_box_append (GTK_BOX (body), system_card ());

  s_page = mc_page (body);
  diag_update ();
  return s_page;
}

/* --------------------------------------------------------------- refresh */
static gboolean
home_visible (void)
{
  if (!s_page)
    return FALSE;
  GtkWidget *parent = gtk_widget_get_parent (s_page);
  if (!parent || !GTK_IS_STACK (parent))
    return FALSE;
  return gtk_stack_get_visible_child (GTK_STACK (parent)) == s_page;
}

static void
refresh_cpu (const CpuInfo *c, const LoadInfo *l)
{
  if (c->temp_c > 0)
    {
      set (s_t_cpu_temp, "%.0f°C", c->temp_c);
      tone (s_t_cpu_temp, c->temp_c >= 92 ? "hot"
                         : c->temp_c >= 80 ? "warn" : NULL);
    }
  else
    {
      set (s_t_cpu_temp, "—");
      tone (s_t_cpu_temp, NULL);
    }

  if (c->freq_cur_mhz > 0 && c->logical > 0)
    set (s_t_cpu_temp_sub, "%.1f GHz · %d threads",
         c->freq_cur_mhz / 1000.0, c->logical);
  else if (c->logical > 0)
    set (s_t_cpu_temp_sub, "%d threads", c->logical);
  else
    set (s_t_cpu_temp_sub, "%s", acc_tr (ACC_T_UNAVAILABLE));

  if (l->cpu_pct >= 0)
    {
      set (s_t_cpu_load, "%.0f%%", l->cpu_pct);
      tone (s_t_cpu_load, l->cpu_pct >= 95 ? "warn" : NULL);
    }
  else
    {
      set (s_t_cpu_load, "—");
      tone (s_t_cpu_load, NULL);
    }

  set (s_t_cpu_load_sub, "%s",
       c->model[0] ? c->model : acc_tr (ACC_T_UNAVAILABLE));
}

static void
refresh_memory (const LoadInfo *l)
{
  if (l->mem_pct >= 0 && l->mem_total_gb > 0)
    {
      set (s_t_mem, "%.0f%%", l->mem_pct);
      set (s_t_mem_sub, "%.1f / %.1f GB",
           l->mem_total_gb * l->mem_pct / 100.0, l->mem_total_gb);
      tone (s_t_mem, l->mem_pct >= 95 ? "hot"
                      : l->mem_pct >= 85 ? "warn" : NULL);
      set (s_info_ram, "%.1f GB", l->mem_total_gb);
    }
  else
    {
      set (s_t_mem, "—");
      set (s_t_mem_sub, "%s", acc_tr (ACC_T_UNAVAILABLE));
      tone (s_t_mem, NULL);
      set (s_info_ram, "—");
    }
}

static void
refresh_gpu (const GpuInfo *g)
{
  const gchar *name = g->short_name[0] ? g->short_name
                                       : gpu_vendor_label ();
  if (!name || !*name)
    name = acc_tr (ACC_T_UNAVAILABLE);

  set (s_hero_gpu, "%s", name);
  set (s_t_gpu_sub, "%s", name);
  set (s_info_gpu, "%s", name);

  if (g->util_pct >= 0 && g->temp_c > 0)
    set (s_t_gpu, "%d%% · %.0f°C", g->util_pct, g->temp_c);
  else if (g->util_pct >= 0)
    set (s_t_gpu, "%d%%", g->util_pct);
  else if (g->temp_c > 0)
    set (s_t_gpu, "%.0f°C", g->temp_c);
  else
    set (s_t_gpu, "—");

  tone (s_t_gpu, g->temp_c >= 88 ? "hot"
                  : g->temp_c >= 80 ? "warn" : NULL);
}

static void
refresh_battery (const BatInfo *b)
{
  gboolean have = b->ok && b->capacity >= 0;

  if (have)
    {
      const gchar *state = b->status[0]
        ? acc_status_tr (b->status)
        : (b->ac_online ? acc_tr (ACC_T_AC_CONNECTED)
                        : acc_tr (ACC_T_ST_DIS));

      set (s_t_bat, "%d%%", b->capacity);
      set (s_t_bat_sub, "%s", state);
      tone (s_t_bat, (!b->ac_online && b->capacity <= 10) ? "warn" : NULL);

      set (s_bat_pct, "%d%%", b->capacity);
      set (s_bat_state, "%s", state);
      gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (s_bat_bar),
                                     CLAMP (b->capacity, 0, 100) / 100.0);
      set_visible (s_bat_bar, TRUE);
    }
  else
    {
      set (s_t_bat, "—");
      set (s_t_bat_sub, "%s", acc_tr (ACC_T_UNAVAILABLE));
      tone (s_t_bat, NULL);
      set (s_bat_pct, "—");
      set (s_bat_state, "%s", acc_tr (ACC_T_UNAVAILABLE));
      gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (s_bat_bar), 0.0);
      set_visible (s_bat_bar, FALSE);
    }

  if (b->wh_full > 0 && b->wh_design > 0)
    {
      gint pct = (gint) (b->wh_full * 100.0 / b->wh_design + 0.5);
      set (s_t_health, "%d%%", pct);
      set (s_t_health_sub, "%.1f / %.1f Wh", b->wh_full, b->wh_design);
      tone (s_t_health, pct < 60 ? "warn" : NULL);
      set (s_bat_health, "%d%%", pct);
    }
  else
    {
      set (s_t_health, "—");
      set (s_t_health_sub, "%s", acc_tr (ACC_T_UNAVAILABLE));
      tone (s_t_health, NULL);
      set (s_bat_health, "—");
    }

  if (b->has_threshold && b->threshold >= 0)
    set (s_bat_limit, "%d%%", b->threshold > 0 ? b->threshold : 100);
  else
    set (s_bat_limit, "—");
}

static void
refresh_display (void)
{
  if (s_disp.ok && s_disp.width > 0 && s_disp.height > 0)
    {
      set (s_t_disp, "%d × %d", s_disp.width, s_disp.height);
      if (s_disp.refresh_hz > 0 && s_disp.model[0])
        set (s_t_disp_sub, "%.0f Hz · %s", s_disp.refresh_hz, s_disp.model);
      else if (s_disp.refresh_hz > 0)
        set (s_t_disp_sub, "%.0f Hz", s_disp.refresh_hz);
      else
        set (s_t_disp_sub, "%s", s_disp.model[0] ? s_disp.model
                                                 : acc_tr (ACC_T_UNAVAILABLE));

      if (s_disp.refresh_hz > 0)
        set (s_info_disp, "%d × %d · %.0f Hz",
             s_disp.width, s_disp.height, s_disp.refresh_hz);
      else
        set (s_info_disp, "%d × %d", s_disp.width, s_disp.height);
    }
  else
    {
      set (s_t_disp, "—");
      set (s_t_disp_sub, "%s", acc_tr (ACC_T_UNAVAILABLE));
      set (s_info_disp, "—");
    }
}

static void
refresh_storage (const LoadInfo *l)
{
  if (l->disk_pct >= 0 && l->disk_total_gb > 0)
    {
      set (s_t_disk, "%.0f%%", l->disk_pct);
      set (s_t_disk_sub, "%.0f / %.0f GB",
           l->disk_used_gb, l->disk_total_gb);
      tone (s_t_disk, l->disk_pct >= 90 ? "hot" : NULL);
      set (s_info_disk, "%.0f GB", l->disk_total_gb);
    }
  else
    {
      set (s_t_disk, "—");
      set (s_t_disk_sub, "%s", acc_tr (ACC_T_UNAVAILABLE));
      tone (s_t_disk, NULL);
      set (s_info_disk, "—");
    }
}

void
acc_home_refresh (void)
{
  if (!s_page || !home_visible ())
    return;

  /* A navigation into Home and the 2-second tick can land together;
   * coalesce them so one tick never reads the probes twice. */
  gint64 now = g_get_monotonic_time ();
  if (s_refresh_at && now - s_refresh_at < 200 * 1000)
    return;
  s_refresh_at = now;

  BatInfo b;
  memset (&b, 0, sizeof b);
  battery_read (&b);

  CpuInfo c;
  memset (&c, 0, sizeof c);
  cpuinfo_read (&c);

  LoadInfo l;
  memset (&l, 0, sizeof l);
  acc_load_read (&l);

  GpuInfo g;
  memset (&g, 0, sizeof g);
  gpu_read (&g);

  /* EDID and the panel's preferred timing do not change between ticks. */
  if (s_disp_at == 0 || now - s_disp_at >= 30 * G_USEC_PER_SEC)
    {
      display_read (&s_disp);
      s_disp_at = now;
    }

  refresh_cpu (&c, &l);
  refresh_memory (&l);
  refresh_gpu (&g);
  refresh_battery (&b);
  refresh_display ();
  refresh_storage (&l);
  diag_update ();
}

void
acc_home_teardown (void)
{
  s_page = NULL;
  s_hero_gpu = NULL;
  s_t_cpu_temp = s_t_cpu_temp_sub = NULL;
  s_t_cpu_load = s_t_cpu_load_sub = NULL;
  s_t_mem = s_t_mem_sub = NULL;
  s_t_gpu = s_t_gpu_sub = NULL;
  s_t_bat = s_t_bat_sub = NULL;
  s_t_health = s_t_health_sub = NULL;
  s_t_disp = s_t_disp_sub = NULL;
  s_t_disk = s_t_disk_sub = NULL;
  s_bat_pct = s_bat_state = s_bat_bar = NULL;
  s_bat_health = s_bat_limit = NULL;
  s_diag_pill = s_diag_summary = s_diag_stamp = NULL;
  s_info_gpu = s_info_ram = s_info_disk = s_info_disp = NULL;
  memset (&s_disp, 0, sizeof s_disp);
  s_disp_at = 0;
  s_refresh_at = 0;
}
