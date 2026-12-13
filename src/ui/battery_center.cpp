/* ui/battery_center.cpp - battery health report and history
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every number is either measured (read from the battery node) or
 * calculated from measured values; the report says which. Nothing is
 * invented: a missing field is shown as unavailable, never as zero.
 */
#include "battery_center.h"
#include "theme.h"
#include "mcui.h"
#include "../i18n/i18n.h"
#include "../probe/battery.h"
#include "../probe/history.h"
#include <math.h>
#include <string.h>

static GtkWidget *b_health, *b_wear, *b_design, *b_full, *b_now, *b_cycles;
static GtkWidget *b_avail, *b_warn, *b_action, *b_last;
static GtkWidget *h_info, *h_empty, *h_chart;

static GPtrArray *s_hist = NULL;
static gint64     s_hist_at = 0;
static gint64     s_last_record = 0;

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
  g_free (s);
}

static gchar *
stamp (gint64 ts)
{
  if (ts <= 0)
    return g_strdup ("—");
  GDateTime *dt = g_date_time_new_from_unix_local (ts);
  gchar *s = g_date_time_format (dt, "%Y-%m-%d %H:%M");
  g_date_time_unref (dt);
  return s;
}

/* health over time, from the stored samples; nothing is drawn from
 * data that was never collected */
static void
draw_history (GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
  (void) area;
  (void) data;
  if (!s_hist || s_hist->len < 2)
    return;

  GdkRGBA rgb;
  if (!gdk_rgba_parse (&rgb, acc_theme_col_accent ()))
    return;

  gdouble min = 1000, max = -1000;
  for (guint i = 0; i < s_hist->len; i++)
    {
      HistSample *s = (HistSample *) g_ptr_array_index (s_hist, i);
      if (s->wh_design <= 0 || s->wh_full <= 0)
        continue;
      gdouble v = s->wh_full / s->wh_design * 100.0;
      min = MIN (min, v);
      max = MAX (max, v);
    }
  if (max < min)
    return;
  if (max - min < 2)
    {
      min -= 1;
      max += 1;
    }

  cairo_set_line_width (cr, 2.0);
  cairo_set_source_rgba (cr, rgb.red, rgb.green, rgb.blue, 0.9);
  guint n = 0;
  for (guint i = 0; i < s_hist->len; i++)
    {
      HistSample *s = (HistSample *) g_ptr_array_index (s_hist, i);
      if (s->wh_design <= 0 || s->wh_full <= 0)
        continue;
      gdouble v = s->wh_full / s->wh_design * 100.0;
      gdouble x = 4 + (w - 8) * (gdouble) n / (s_hist->len - 1);
      gdouble y = h - 4 - (h - 8) * (v - min) / (max - min);
      if (n == 0)
        cairo_move_to (cr, x, y);
      else
        cairo_line_to (cr, x, y);
      n++;
    }
  cairo_stroke (cr);

  cairo_set_source_rgba (cr, rgb.red, rgb.green, rgb.blue, 0.25);
  cairo_set_line_width (cr, 1.0);
  cairo_move_to (cr, 2, h - 2);
  cairo_line_to (cr, w - 2, h - 2);
  cairo_stroke (cr);
}

GtkWidget *
acc_battery_center_card (void)
{
  GtkWidget *c = mc_panel (acc_tr (ACC_T_BAT_REPORT));

  gtk_box_append (GTK_BOX (c), mc_row (acc_tr (ACC_T_BAT_HEALTH), &b_health));
  gtk_box_append (GTK_BOX (c), mc_row (acc_tr (ACC_T_WEAR), &b_wear));
  gtk_box_append (GTK_BOX (c), mc_row (acc_tr (ACC_T_BAT_FULLCHG), &b_full));
  gtk_box_append (GTK_BOX (c), mc_row (acc_tr (ACC_T_BAT_NOW), &b_now));
  gtk_box_append (GTK_BOX (c), mc_row (acc_tr (ACC_T_BAT_CYCLES), &b_cycles));
  gtk_box_append (GTK_BOX (c), mc_row (acc_tr (ACC_T_BAT_FULL), &b_design));
  gtk_box_append (GTK_BOX (c), mc_row (acc_tr (ACC_T_LAST_SCAN), &b_last));

  b_avail = mc_label ("", "foot", 0);
  gtk_label_set_wrap (GTK_LABEL (b_avail), TRUE);
  gtk_box_append (GTK_BOX (c), b_avail);

  b_warn = mc_label ("", "warncare", 0);
  gtk_label_set_wrap (GTK_LABEL (b_warn), TRUE);
  gtk_box_append (GTK_BOX (c), b_warn);

  b_action = mc_label ("", "foot", 0);
  gtk_label_set_wrap (GTK_LABEL (b_action), TRUE);
  gtk_box_append (GTK_BOX (c), b_action);

  /* history: collected by this app only, clearly retained */
  GtkWidget *exp = gtk_expander_new (acc_tr (ACC_T_BAT_HISTORY));
  GtkWidget *hb = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  h_info = mc_label ("", "foot", 0);
  gtk_label_set_wrap (GTK_LABEL (h_info), TRUE);
  gtk_box_append (GTK_BOX (hb), h_info);

  h_empty = mc_label ("", "dim", 0);
  gtk_box_append (GTK_BOX (hb), h_empty);

  h_chart = gtk_drawing_area_new ();
  gtk_widget_set_size_request (h_chart, -1, 64);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (h_chart), draw_history,
                                  NULL, NULL);
  gtk_box_append (GTK_BOX (hb), h_chart);

  gtk_expander_set_child (GTK_EXPANDER (exp), hb);
  gtk_box_append (GTK_BOX (c), exp);
  return c;
}

void
acc_battery_center_refresh (void)
{
  if (!b_health)
    return;

  BatInfo b;
  battery_read (&b);
  gint64 now = g_get_monotonic_time () / G_USEC_PER_SEC;

  gdouble health = (b.ok && b.wh_full > 0 && b.wh_design > 0)
    ? b.wh_full / b.wh_design * 100.0 : -1.0;

  if (health >= 0)
    {
      set (b_health, "%.0f%%", health);
      set (b_wear, "%.0f%%", 100.0 - health);
    }
  else
    {
      set (b_health, "—");
      set (b_wear, "—");
    }

  set (b_design, b.wh_design > 0 ? "%.1f Wh" : "—", b.wh_design);
  set (b_full, b.wh_full > 0 ? "%.1f Wh" : "—", b.wh_full);
  set (b_now, b.wh_now >= 0 ? "%.1f Wh" : "—", b.wh_now);
  set (b_cycles, b.cycle_count >= 0 ? "%d" : "—", b.cycle_count);

  GDateTime *dt = g_date_time_new_now_local ();
  gchar *hm = g_date_time_format (dt, "%H:%M");
  g_date_time_unref (dt);
  gtk_label_set_text (GTK_LABEL (b_last), hm);
  g_free (hm);

  /* what could actually be read */
  GString *av = g_string_new (NULL);
  g_string_append_printf (av, "%s: %s\n%s: %s\n%s: %s",
                          acc_tr (ACC_T_MEASURED), "Wh now / full / design",
                          acc_tr (ACC_T_CALCULATED), "health, wear",
                          acc_tr (ACC_T_STATUS),
                          b.ok ? b.status : acc_tr (ACC_T_UNAVAILABLE));
  gtk_label_set_text (GTK_LABEL (b_avail), av->str);
  g_string_free (av, TRUE);

  if (!b.ok || b.wh_full <= 0 || b.wh_design <= 0)
    {
      gtk_label_set_text (GTK_LABEL (b_warn),
                          "Capacity data is not available on this machine, "
                          "so battery health cannot be calculated.");
      gtk_label_set_text (GTK_LABEL (b_action), "");
    }
  else if (health < 80.0)
    {
      set (b_warn, "Battery health is %.0f%% (below 80%%).", health);
      gtk_label_set_text (GTK_LABEL (b_action),
                          "Consider a battery replacement or ASUS support "
                          "before relying on long battery life.");
    }
  else
    {
      set (b_warn, "Battery health is %.0f%% (normal range).", health);
      gtk_label_set_text (GTK_LABEL (b_action),
                          b.threshold < 0
                          ? "The charge limit could not be read on this machine."
                          : b.threshold == 0
                            ? "No charge limit is set. Keeping the battery near "
                              "100% for long periods ages it faster."
                            : "A charge limit is set, which slows wear.");
    }
  if (b.cycle_count > 500)
    gtk_label_set_text (GTK_LABEL (b_action),
                        "The cycle count is above 500; capacity loss is normal at this point.");

  /* one sample an hour at most (the UI says so); the file read is
   * throttled further below */
  if (now - s_last_record > 3600)
    {
      acc_hist_record (&b);
      s_last_record = now;
    }

  if (!s_hist || now - s_hist_at > 60)
    {
      acc_hist_free (s_hist);
      s_hist = acc_hist_read ();
      s_hist_at = now;

      if (s_hist->len == 0)
        {
          gtk_label_set_text (GTK_LABEL (h_info),
                              "No samples yet. One sample is stored per hour "
                              "of use; the newest 720 samples are kept.");
          gtk_widget_set_visible (h_empty, TRUE);
          gtk_widget_set_visible (h_chart, FALSE);
        }
      else
        {
          HistSample *first = (HistSample *) g_ptr_array_index (s_hist, 0);
          HistSample *last = (HistSample *) g_ptr_array_index
            (s_hist, s_hist->len - 1);
          gchar *a = stamp (first->ts), *z = stamp (last->ts);
          gchar *info = g_strdup_printf
            ("%u samples stored locally (kept: newest 720). %s → %s",
             s_hist->len, a, z);
          gtk_label_set_text (GTK_LABEL (h_info), info);
          g_free (info);
          g_free (a);
          g_free (z);
          gtk_widget_set_visible (h_empty, s_hist->len < 2);
          gtk_label_set_text (GTK_LABEL (h_empty),
                              "The trend appears after the second sample.");
          gtk_widget_set_visible (h_chart, s_hist->len >= 2);
          gtk_widget_queue_draw (h_chart);
        }
    }
}

void
acc_battery_center_teardown (void)
{
  b_health = b_wear = b_design = b_full = b_now = b_cycles = NULL;
  b_avail = b_warn = b_action = b_last = NULL;
  h_info = h_empty = h_chart = NULL;
  acc_hist_free (s_hist);
  s_hist = NULL;
  s_hist_at = 0;
  s_last_record = 0;
}
