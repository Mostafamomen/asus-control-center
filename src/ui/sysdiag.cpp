/* ui/sysdiag.cpp - the Testing section
 *
 * Every automated test is one entry of the diagnostics registry
 * (src/diag/diag.h). The page lists the registry, so a test can be run on
 * its own, a whole category can be run, or everything can be run at once,
 * and each row shows the same four things the engine records: what was
 * checked, what was detected, why it has this status, and what can be done.
 *
 * The five outcomes of the section map onto the engine's four states:
 *   Passed      = Healthy
 *   Warning     = Attention
 *   Failed      = Problem
 *   Not Tested  = the test ran but could not read anything
 *   Skipped     = the test was not part of the last run
 * Readings (ACC_DIAG_FACT) are listed as "Detected" and are never counted
 * as passes.
 *
 * The interactive tests (screen, keyboard) cannot be automated: they open a
 * window and the user judges the result. They are kept apart and never
 * counted as automated results.
 *
 * Nothing here writes to hardware, and nothing here runs as root.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sysdiag.h"
#include "theme.h"
#include "mcui.h"
#include "window.h"
#include "../diag/diag.h"
#include "../i18n/i18n.h"

#include <adwaita.h>
#include <string.h>
#include <stdarg.h>

/* ------------------------------------------------------ interactive test
 * state (owned by this file; the engine never touches a window) --------- */

static GtkWidget *sd_screen_val, *sd_screen_pill;
static GtkWidget *sd_kbd_val,    *sd_kbd_pill;

/* ------------------------------------------------------------- helpers -- */

static void
sd_pill (GtkWidget *pill, const gchar *text, const gchar *tone)
{
  if (!pill)
    return;
  gtk_label_set_text (GTK_LABEL (pill), text);
  static const gchar *tones[] = { "on", "off", "soon", "bad" };
  for (gsize i = 0; i < G_N_ELEMENTS (tones); i++)
    gtk_widget_remove_css_class (pill, tones[i]);
  gtk_widget_add_css_class (pill, tone);
}

static void
sd_set (GtkWidget *lbl, const gchar *fmt, ...)
{
  if (!lbl)
    return;
  va_list ap;
  va_start (ap, fmt);
  gchar *s = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  gtk_label_set_text (GTK_LABEL (lbl), s);
  g_free (s);
}

/* Build one diagnostic card.
 * If launch_label is non-NULL, a "Launch Test" button is shown instead of Run.
 */
static GtkWidget *
sd_card (const gchar *icon, AccStr title,
         GtkWidget **out_val, GtkWidget **out_pill,
         GCallback btn_cb, gpointer btn_data,
         AccStr btn_label)
{
  GtkWidget *c = mc_card ();
  gtk_widget_set_size_request (c, 340, -1);
  gtk_widget_set_hexpand (c, TRUE);

  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *im = gtk_image_new_from_icon_name (icon);
  gtk_image_set_pixel_size (GTK_IMAGE (im), 18);
  gtk_widget_add_css_class (im, "cardicon");
  gtk_widget_set_valign (im, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (head), im);
  gtk_box_append (GTK_BOX (head), mc_title (acc_tr (title)));

  GtkWidget *fill = gtk_label_new (NULL);
  gtk_widget_set_hexpand (fill, TRUE);
  gtk_box_append (GTK_BOX (head), fill);

  if (btn_cb)
    {
      GtkWidget *rb = gtk_button_new_with_label (acc_tr (btn_label));
      gtk_widget_add_css_class (rb, "actionbtn");
      gtk_widget_set_valign (rb, GTK_ALIGN_CENTER);
      g_signal_connect (rb, "clicked", btn_cb, btn_data);
      gtk_box_append (GTK_BOX (head), rb);
    }

  gtk_box_append (GTK_BOX (c), head);

  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_top (row, 4);
  GtkWidget *v = mc_label ("—", "val", 0);
  gtk_widget_set_hexpand (v, TRUE);
  gtk_label_set_wrap (GTK_LABEL (v), TRUE);
  gtk_box_append (GTK_BOX (row), v);
  GtkWidget *p = mc_label ("—", "pill off", 1);
  gtk_box_append (GTK_BOX (row), p);
  gtk_box_append (GTK_BOX (c), row);

  if (out_val)  *out_val  = v;
  if (out_pill) *out_pill = p;
  return c;
}

/* ---------------------------------------- screen test window ---------- */

static const gchar *sd_screen_colors[] = {
  "black", "white", "red", "green", "blue",
  "gray", "yellow", "cyan", "magenta", NULL
};
static gint sd_screen_idx = 0;
static GtkWidget *sd_screen_win = NULL;
static GtkWidget *sd_screen_area = NULL;
static GtkWidget *sd_screen_hint = NULL;

static void
sd_screen_apply_color (void)
{
  if (!sd_screen_area)
    return;
  gchar *css = g_strdup_printf ("drawingarea { background-color: %s; }",
                                sd_screen_colors[sd_screen_idx]);
  GtkCssProvider *prov = gtk_css_provider_new ();
  gtk_css_provider_load_from_string (prov, css);
  g_free (css);
  gtk_style_context_add_provider_for_display (
      gdk_display_get_default (),
      GTK_STYLE_PROVIDER (prov),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref (prov);
  gtk_widget_queue_draw (sd_screen_area);
  if (sd_screen_hint)
    {
      gchar *t = g_strdup_printf ("%s  (%d/%d)  —  %s",
                                  acc_tr (ACC_T_SCREEN_TEST_TITLE),
                                  sd_screen_idx + 1,
                                  9,
                                  acc_tr (ACC_T_SCREEN_TEST_HINT));
      gtk_label_set_text (GTK_LABEL (sd_screen_hint), t);
      g_free (t);
    }
}

static gboolean
screen_key_press (GtkEventControllerKey *ctl,
                  guint keyval, guint keycode, GdkModifierType state,
                  gpointer win)
{
  (void) ctl; (void) keycode; (void) state;
  if (!win)
    return FALSE;
  if (keyval == GDK_KEY_Escape || keyval == GDK_KEY_q || keyval == GDK_KEY_Q)
    {
      gtk_window_close (GTK_WINDOW (win));
      return TRUE;
    }
  if (keyval == GDK_KEY_Right || keyval == GDK_KEY_space || keyval == GDK_KEY_Return)
    {
      if (sd_screen_colors[sd_screen_idx + 1])
        {
          sd_screen_idx++;
          sd_screen_apply_color ();
        }
      return TRUE;
    }
  if (keyval == GDK_KEY_Left)
    {
      if (sd_screen_idx > 0)
        {
          sd_screen_idx--;
          sd_screen_apply_color ();
        }
      return TRUE;
    }
  return FALSE;
}

static void
screen_prev_cb (GtkButton *b, gpointer unused)
{
  (void) b; (void) unused;
  if (sd_screen_idx > 0)
    {
      sd_screen_idx--;
      sd_screen_apply_color ();
    }
}

static void
screen_next_cb (GtkButton *b, gpointer unused)
{
  (void) b; (void) unused;
  if (sd_screen_colors[sd_screen_idx + 1])
    {
      sd_screen_idx++;
      sd_screen_apply_color ();
    }
}

static void
screen_pass_cb (GtkButton *b, gpointer unused)
{
  (void) b; (void) unused;
  sd_set (sd_screen_val, "%s", acc_tr (ACC_T_SCREEN_TEST_PASS));
  sd_pill (sd_screen_pill, "PASS", "on");
  if (sd_screen_win)
    gtk_window_close (GTK_WINDOW (sd_screen_win));
}

static void
screen_fail_cb (GtkButton *b, gpointer unused)
{
  (void) b; (void) unused;
  sd_set (sd_screen_val, "%s", acc_tr (ACC_T_SCREEN_TEST_FAIL));
  sd_pill (sd_screen_pill, "WARN", "soon");
  if (sd_screen_win)
    gtk_window_close (GTK_WINDOW (sd_screen_win));
}

static void
screen_win_destroyed (GtkWidget *win, gpointer unused)
{
  (void) unused;
  /* a stale window from before a rebuild must not clobber a new one */
  if (sd_screen_win != win)
    return;
  sd_screen_win = NULL;
  sd_screen_area = NULL;
  sd_screen_hint = NULL;
}

static void
launch_screen_cb (GtkButton *b, gpointer unused)
{
  (void) b; (void) unused;

  if (sd_screen_win)
    {
      gtk_window_present (GTK_WINDOW (sd_screen_win));
      return;
    }

  sd_screen_idx = 0;

  GtkWidget *win = gtk_window_new ();
  gtk_window_set_title (GTK_WINDOW (win), acc_tr (ACC_T_SCREEN_TEST_TITLE));
  gtk_window_fullscreen (GTK_WINDOW (win));
  sd_screen_win = win;
  g_signal_connect (win, "destroy", G_CALLBACK (screen_win_destroyed), NULL);

  sd_screen_area = gtk_drawing_area_new ();
  gtk_widget_set_hexpand (sd_screen_area, TRUE);
  gtk_widget_set_vexpand (sd_screen_area, TRUE);

  GtkWidget *overlay = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (overlay), sd_screen_area);

  sd_screen_hint = gtk_label_new ("");
  gtk_widget_add_css_class (sd_screen_hint, "pagesub");
  gtk_widget_set_halign (sd_screen_hint, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (sd_screen_hint, GTK_ALIGN_START);
  gtk_widget_set_margin_top (sd_screen_hint, 24);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), sd_screen_hint);

  GtkWidget *ctrl = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_widget_set_halign (ctrl, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (ctrl, GTK_ALIGN_END);
  gtk_widget_set_margin_bottom (ctrl, 24);

  GtkWidget *prev = gtk_button_new_with_label (acc_tr (ACC_T_BACK));
  gtk_widget_add_css_class (prev, "actionbtn");
  g_signal_connect (prev, "clicked", G_CALLBACK (screen_prev_cb), NULL);
  gtk_box_append (GTK_BOX (ctrl), prev);

  GtkWidget *next = gtk_button_new_with_label (acc_tr (ACC_T_NEXT));
  gtk_widget_add_css_class (next, "actionbtn");
  g_signal_connect (next, "clicked", G_CALLBACK (screen_next_cb), NULL);
  gtk_box_append (GTK_BOX (ctrl), next);

  GtkWidget *pass = gtk_button_new_with_label (acc_tr (ACC_T_SCREEN_TEST_PASS));
  gtk_widget_add_css_class (pass, "primarybtn");
  g_signal_connect (pass, "clicked", G_CALLBACK (screen_pass_cb), NULL);
  gtk_box_append (GTK_BOX (ctrl), pass);

  GtkWidget *fail = gtk_button_new_with_label (acc_tr (ACC_T_SCREEN_TEST_FAIL));
  gtk_widget_add_css_class (fail, "actionbtn");
  g_signal_connect (fail, "clicked", G_CALLBACK (screen_fail_cb), NULL);
  gtk_box_append (GTK_BOX (ctrl), fail);

  GtkWidget *exitb = gtk_button_new_with_label (acc_tr (ACC_T_CANCEL));
  gtk_widget_add_css_class (exitb, "actionbtn");
  g_signal_connect (exitb, "clicked", G_CALLBACK (+[](GtkButton*,gpointer w){ gtk_window_close(GTK_WINDOW(w)); }), win);
  gtk_box_append (GTK_BOX (ctrl), exitb);

  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), ctrl);

  gtk_window_set_child (GTK_WINDOW (win), overlay);

  GtkEventController *key_ctl = gtk_event_controller_key_new ();
  g_signal_connect (key_ctl, "key-pressed",
                    G_CALLBACK (screen_key_press), win);
  gtk_widget_add_controller (win, key_ctl);

  gtk_window_present (GTK_WINDOW (win));
  sd_screen_apply_color ();

  sd_set (sd_screen_val, "%s", acc_tr (ACC_T_SCREEN_TEST_RUNNING));
  sd_pill (sd_screen_pill, "UNKNOWN", "off");
}

/* ---------------------------------------- keyboard test dialog -------- */

static GtkWidget *sd_kbd_diag  = NULL;
static GtkWidget *sd_kbd_grid  = NULL;

static gboolean
kbd_key_press_cb (GtkEventControllerKey *ctl,
                  guint keyval, guint keycode, GdkModifierType state,
                  gpointer grid)
{
  (void) ctl; (void) keycode; (void) state; (void) grid;
  const gchar *name = gdk_keyval_name (keyval);
  if (!name)
    return FALSE;

  /* find existing label or create new one */
  GtkWidget *child = gtk_widget_get_first_child (GTK_WIDGET (grid));
  while (child)
    {
      GtkWidget *inner = gtk_flow_box_child_get_child (GTK_FLOW_BOX_CHILD (child));
      if (inner && GTK_IS_LABEL (inner))
        {
          const gchar *t = gtk_label_get_text (GTK_LABEL (inner));
          if (g_strcmp0 (t, name) == 0)
            {
              gtk_widget_add_css_class (inner, "on");
              return FALSE;
            }
        }
      child = gtk_widget_get_next_sibling (child);
    }

  GtkWidget *pill = mc_label (name, "pill on", 1);
  gtk_flow_box_append (GTK_FLOW_BOX (grid), pill);
  return FALSE;
}

static void
kbd_win_destroyed (GtkWidget *win, gpointer unused)
{
  (void) unused;
  if (sd_kbd_diag != win)
    return;
  sd_kbd_diag = NULL;
  sd_kbd_grid = NULL;
}

static void
launch_kbd_cb (GtkButton *b, gpointer unused)
{
  (void) b; (void) unused;

  if (sd_kbd_diag)
    {
      gtk_window_present (GTK_WINDOW (sd_kbd_diag));
      return;
    }

  GtkWidget *dlg = gtk_window_new ();
  gtk_window_set_title (GTK_WINDOW (dlg), acc_tr (ACC_T_KBD_TEST_TITLE));
  gtk_window_set_default_size (GTK_WINDOW (dlg), 560, 320);
  gtk_window_set_modal (GTK_WINDOW (dlg), FALSE);
  sd_kbd_diag = dlg;
  g_signal_connect (dlg, "destroy", G_CALLBACK (kbd_win_destroyed), NULL);

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_start (box, 16);
  gtk_widget_set_margin_end (box, 16);
  gtk_widget_set_margin_top (box, 16);
  gtk_widget_set_margin_bottom (box, 16);

  GtkWidget *hint = gtk_label_new (acc_tr (ACC_T_KBD_TEST_HINT));
  gtk_label_set_wrap (GTK_LABEL (hint), TRUE);
  gtk_widget_add_css_class (hint, "pagesub");
  gtk_box_append (GTK_BOX (box), hint);

  GtkWidget *flow = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (flow), 6);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (flow), 6);
  gtk_widget_set_vexpand (flow, TRUE);
  gtk_box_append (GTK_BOX (box), flow);
  sd_kbd_grid = flow;

  gtk_window_set_child (GTK_WINDOW (dlg), box);

  GtkEventController *key_ctl = gtk_event_controller_key_new ();
  g_signal_connect (key_ctl, "key-pressed",
                    G_CALLBACK (kbd_key_press_cb), flow);
  gtk_widget_add_controller (dlg, key_ctl);

  gtk_window_present (GTK_WINDOW (dlg));

  sd_set (sd_kbd_val, "%s", acc_tr (ACC_T_KBD_TEST_RUNNING));
  sd_pill (sd_kbd_pill, "UNKNOWN", "off");
}

/* ---------------------------------------------------------------- model - */

/* One row of the page: the widgets that show one registry entry. */
typedef struct {
  GtkWidget    *pill;
  GtkWidget    *val;
  GtkWidget    *why;
  GtkWidget    *src;
  GtkWidget    *act;
  GtkWidget    *run;
  AccDiagKind   kind;
} TestRow;

static GHashTable *s_rows;      /* id -> TestRow*, NULL while the page is down */

static GtkWidget *s_run_all, *s_copy, *s_bar;
static GtkWidget *s_pill[5];    /* passed, warning, failed, not tested, skipped */
static GtkWidget *s_stamp, *s_prev, *s_report;

static gchar     *s_last_summary = NULL;
static gchar     *s_last_stamp = NULL;
static gchar     *s_prev_summary = NULL;
static gchar     *s_prev_stamp = NULL;
static gboolean   s_done_once = FALSE;
static gboolean   s_attention = FALSE;
static gboolean   s_busy = FALSE;
static guint      s_gen = 0;

/* The five outcomes of the Testing section, in display order. */
enum { OUT_PASSED = 0, OUT_WARNING, OUT_FAILED, OUT_NOT_TESTED, OUT_SKIPPED,
       OUT_COUNT };

static const gchar *
outcome_class (int o)
{
  switch (o)
    {
    case OUT_PASSED:     return "on";
    case OUT_WARNING:    return "soon";
    case OUT_FAILED:     return "bad";
    default:             return "off";
    }
}

static const gchar *
outcome_label (int o)
{
  switch (o)
    {
    case OUT_PASSED:     return acc_tr (ACC_T_TEST_PASSED);
    case OUT_WARNING:    return acc_tr (ACC_T_TEST_WARNING);
    case OUT_FAILED:     return acc_tr (ACC_T_TEST_FAILED);
    case OUT_NOT_TESTED: return acc_tr (ACC_T_TEST_NOTTESTED);
    default:             return acc_tr (ACC_T_TEST_SKIPPED);
    }
}

/* A check maps onto an outcome; a reading is "Detected" whatever it says,
 * because a readable string is not a pass. */
static int
status_outcome (AccDiagStatus s, AccDiagKind k)
{
  if (k == ACC_DIAG_FACT)
    return s == ACC_DIAG_NOT_TESTED ? OUT_NOT_TESTED : OUT_PASSED;
  switch (s)
    {
    case ACC_DIAG_HEALTHY:   return OUT_PASSED;
    case ACC_DIAG_ATTENTION: return OUT_WARNING;
    case ACC_DIAG_PROBLEM:   return OUT_FAILED;
    default:                 return OUT_NOT_TESTED;
    }
}

/* Timestamps are Latin digits and dashes: in an RTL page a bare string is
 * re-ordered into "09:46:16 14-12-2026". Isolate it as left-to-right text
 * so it reads the same in both languages. */
static gchar *
ltr (const gchar *s)
{
  return g_strdup_printf ("\u2066%s\u2069", s ? s : "");
}

static void
set_outcome_pill (GtkWidget *pill, const gchar *label, const gchar *tone)
{
  sd_pill (pill, label, tone);
}

/* ------------------------------------------------------------- run state - */

typedef struct {
  guint  gen;
  guint  scope;
  gchar *id;          /* NULL: run the scope */
} Job;

typedef struct {
  guint          gen;
  AccDiagResult *r;   /* one result, or NULL for the completion message */
  AccDiagReport *rep; /* completion message only                          */
  guint          done, total;
} Msg;

static void
msg_free (Msg *m)
{
  if (!m)
    return;
  acc_diag_result_free (m->r);
  acc_diag_report_free (m->rep);
  g_free (m);
}

static void
row_show (TestRow *row, const AccDiagResult *r)
{
  if (!row || !r)
    return;

  if (r->kind == ACC_DIAG_FACT)
    {
      /* "Detected", or "Not Tested" with the reason: never a pass count. */
      if (r->status == ACC_DIAG_NOT_TESTED)
        set_outcome_pill (row->pill, outcome_label (OUT_NOT_TESTED), "off");
      else
        set_outcome_pill (row->pill, acc_tr (ACC_T_TEST_DETECTED), "off");
    }
  else
    {
      int o = status_outcome (r->status, r->kind);
      set_outcome_pill (row->pill, outcome_label (o), outcome_class (o));
    }

  gtk_label_set_text (GTK_LABEL (row->val),
                      r->observed && *r->observed ? r->observed : "—");
  gtk_label_set_text (GTK_LABEL (row->why),
                      r->kind == ACC_DIAG_CHECK ? r->why : "");
  gtk_widget_set_visible (row->why, r->kind == ACC_DIAG_CHECK && r->why[0]);
  gchar *src = r->detail && *r->detail
    ? g_strdup_printf ("%s %s", acc_tr (ACC_T_TEST_SOURCE), r->detail)
    : NULL;
  gtk_label_set_text (GTK_LABEL (row->src), src ? src : "");
  gtk_widget_set_visible (row->src, src != NULL);
  g_free (src);
  /* the row has a result now: the same button re-runs only this test */
  gtk_button_set_label (GTK_BUTTON (row->run), acc_tr (ACC_T_TEST_RUN_AGAIN));
  gtk_label_set_text (GTK_LABEL (row->act), r->action ? r->action : "");
  gtk_widget_set_visible (row->act, r->action && *r->action);
}

static gboolean
row_apply (gpointer data)
{
  Msg *m = (Msg *) data;
  if (m->gen != s_gen || !m->r)
    {
      msg_free (m);
      return G_SOURCE_REMOVE;
    }
  if (s_rows)
    {
      TestRow *row = (TestRow *) g_hash_table_lookup (s_rows, m->r->id);
      row_show (row, m->r);
    }
  if (s_bar && m->total > 0)
    gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (s_bar),
                                   (gdouble) m->done / (gdouble) m->total);
  msg_free (m);
  return G_SOURCE_REMOVE;
}

static void
progress_cb (const AccDiagResult *r, guint done, guint total, gpointer u)
{
  Job *j = (Job *) u;
  Msg *m = g_new0 (Msg, 1);
  m->gen = j->gen;
  m->r = acc_diag_result_copy (r);
  m->done = done;
  m->total = total;
  g_idle_add (row_apply, m);
}

/* Localised five-outcome line for the last run: the four states over the
 * checks that ran, plus how many catalogue checks it did not cover. */
static gchar *
outcome_summary (const AccDiagReport *rep, guint *counts)
{
  guint n[4] = { 0, 0, 0, 0 };
  guint checks = 0;
  if (rep)
    for (guint i = 0; i < rep->results->len; i++)
      {
        const AccDiagResult *r =
          (const AccDiagResult *) g_ptr_array_index (rep->results, i);
        if (r->kind != ACC_DIAG_CHECK)
          continue;
        n[r->status]++;
        checks++;
      }
  guint total = acc_diag_scope_check_count (ACC_DIAG_ALL);
  guint skipped = total > checks ? total - checks : 0;

  counts[OUT_PASSED]     = n[ACC_DIAG_HEALTHY];
  counts[OUT_WARNING]    = n[ACC_DIAG_ATTENTION];
  counts[OUT_FAILED]     = n[ACC_DIAG_PROBLEM];
  counts[OUT_NOT_TESTED] = n[ACC_DIAG_NOT_TESTED];
  counts[OUT_SKIPPED]    = skipped;

  return g_strdup_printf ("%s %u · %s %u · %s %u · %s %u · %s %u",
                          acc_tr (ACC_T_TEST_PASSED), counts[OUT_PASSED],
                          acc_tr (ACC_T_TEST_WARNING), counts[OUT_WARNING],
                          acc_tr (ACC_T_TEST_FAILED), counts[OUT_FAILED],
                          acc_tr (ACC_T_TEST_NOTTESTED), counts[OUT_NOT_TESTED],
                          acc_tr (ACC_T_TEST_SKIPPED), counts[OUT_SKIPPED]);
}

static gboolean
run_done (gpointer data)
{
  Msg *m = (Msg *) data;
  if (m->gen != s_gen)
    {
      msg_free (m);
      return G_SOURCE_REMOVE;
    }

  s_busy = FALSE;
  s_done_once = TRUE;

  guint counts[OUT_COUNT] = { 0 };
  gchar *sum = outcome_summary (m->rep, counts);
  const gchar *stamp = m->rep && m->rep->stamp ? m->rep->stamp : "";

  /* keep the run before this one so the page can show a previous result */
  g_free (s_prev_summary);
  g_free (s_prev_stamp);
  s_prev_summary = s_last_summary;
  s_prev_stamp = s_last_stamp;
  s_last_summary = sum;
  s_last_stamp = g_strdup (stamp);

  s_attention = counts[OUT_WARNING] > 0 || counts[OUT_FAILED] > 0;

  for (int o = 0; o < OUT_COUNT; o++)
    if (s_pill[o])
      {
        gchar *t = g_strdup_printf ("%s %u", outcome_label (o), counts[o]);
        set_outcome_pill (s_pill[o], t, outcome_class (o));
        g_free (t);
      }

  if (s_bar)
    {
      gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (s_bar), 1.0);
      gtk_widget_set_visible (s_bar, FALSE);
    }
  if (s_run_all)
    {
      gtk_widget_set_sensitive (s_run_all, TRUE);
      gtk_button_set_label (GTK_BUTTON (s_run_all), acc_tr (ACC_T_TEST_RUN_ALL));
    }
  if (s_stamp)
    {
      gchar *iso = ltr (stamp);
      gchar *t = g_strdup_printf ("%s %s", acc_tr (ACC_T_TEST_LAST), iso);
      gtk_label_set_text (GTK_LABEL (s_stamp), t);
      g_free (t);
      g_free (iso);
    }
  if (s_prev)
    {
      if (s_prev_summary && *s_prev_summary)
        {
          gchar *iso = ltr (s_prev_stamp ? s_prev_stamp : "");
          gchar *t = g_strdup_printf ("%s %s — %s", acc_tr (ACC_T_TEST_PREV),
                                      iso, s_prev_summary);
          g_free (iso);
          gtk_label_set_text (GTK_LABEL (s_prev), t);
          gtk_widget_set_visible (s_prev, TRUE);
          g_free (t);
        }
      else
        gtk_widget_set_visible (s_prev, FALSE);
    }
  if (s_report)
    {
      gchar *txt = acc_diag_text (m->rep);
      gtk_label_set_text (GTK_LABEL (s_report), txt ? txt : "");
      g_free (txt);
    }

  msg_free (m);
  return G_SOURCE_REMOVE;
}

static gpointer
worker (gpointer data)
{
  Job *j = (Job *) data;
  AccDiagReport *rep = j->id ? acc_diag_run_one (j->id)
                             : acc_diag_run_with (j->scope, progress_cb, j);

  if (rep && j->id)
    {
      /* a single test: show its result, then finish the run */
      for (guint i = 0; i < rep->results->len; i++)
        {
          Msg *m = g_new0 (Msg, 1);
          m->gen = j->gen;
          m->r = acc_diag_result_copy ((const AccDiagResult *)
                                       g_ptr_array_index (rep->results, i));
          m->done = i + 1;
          m->total = rep->results->len;
          g_idle_add (row_apply, m);
        }
    }

  Msg *done = g_new0 (Msg, 1);
  done->gen = j->gen;
  done->rep = rep;
  g_idle_add (run_done, done);

  g_free (j->id);
  g_free (j);
  return NULL;
}

static void
start_run (guint scope, const gchar *id)
{
  if (s_busy)
    return;
  s_busy = TRUE;
  s_gen++;

  Job *j = g_new0 (Job, 1);
  j->gen = s_gen;
  j->scope = scope;
  j->id = g_strdup (id);

  if (s_run_all)
    {
      gtk_widget_set_sensitive (s_run_all, FALSE);
      gtk_button_set_label (GTK_BUTTON (s_run_all), acc_tr (ACC_T_TEST_RUNNING));
    }
  if (s_bar)
    {
      gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (s_bar), 0.0);
      gtk_widget_set_visible (s_bar, TRUE);
    }

  g_thread_unref (g_thread_new ("acc-tests", worker, j));
}

/* -------------------------------------------------------------- widgets - */

static void
run_test_cb (GtkButton *b, gpointer data)
{
  (void) b;
  const gchar *id = (const gchar *) data;
  start_run (0, id);
}

static void
run_all_cb (GtkButton *b, gpointer data)
{
  (void) b; (void) data;
  start_run (ACC_DIAG_ALL, NULL);
}

static void
run_category_cb (GtkButton *b, gpointer data)
{
  (void) b;
  start_run ((guint) GPOINTER_TO_UINT (data), NULL);
}

static void
nav_cb (GtkButton *b, gpointer data)
{
  (void) b;
  acc_ui_nav_to ((const gchar *) data);
}

static void
copy_cb (GtkButton *b, gpointer data)
{
  (void) b; (void) data;
  if (!s_report)
    return;
  const gchar *txt = gtk_label_get_text (GTK_LABEL (s_report));
  if (!txt || !*txt)
    return;
  GdkDisplay *disp = gdk_display_get_default ();
  if (!disp)
    return;
  gdk_clipboard_set_text (gdk_display_get_clipboard (disp), txt);
  acc_ui_toast (acc_tr (ACC_T_TT_COPY));
}

static void
free_id (gpointer data, GClosure *closure)
{
  (void) closure;
  g_free (data);
}

static GtkWidget *
test_row (const AccDiagDef *def)
{
  TestRow *row = g_new0 (TestRow, 1);
  row->kind = def->kind;

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 3);
  gtk_widget_add_css_class (box, "diagrow");

  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *title = mc_label (def->title, "cardtitle", 0);
  gtk_label_set_wrap (GTK_LABEL (title), TRUE);
  gtk_widget_set_hexpand (title, TRUE);
  gtk_box_append (GTK_BOX (head), title);

  row->pill = mc_label (acc_tr (ACC_T_TEST_NOTRUN), "pill off", 1);
  gtk_widget_set_valign (row->pill, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (head), row->pill);

  row->run = gtk_button_new_with_label (acc_tr (ACC_T_TEST_RUN));
  gtk_widget_add_css_class (row->run, "actionbtn");
  gtk_widget_set_valign (row->run, GTK_ALIGN_CENTER);
  g_signal_connect_data (row->run, "clicked", G_CALLBACK (run_test_cb),
                         g_strdup (def->id), free_id, (GConnectFlags) 0);
  gtk_box_append (GTK_BOX (head), row->run);
  gtk_box_append (GTK_BOX (box), head);

  row->val = mc_label ("", "val", 0);
  gtk_label_set_wrap (GTK_LABEL (row->val), TRUE);
  gtk_box_append (GTK_BOX (box), row->val);

  row->why = mc_label ("", "dim", 0);
  gtk_label_set_wrap (GTK_LABEL (row->why), TRUE);
  gtk_widget_set_visible (row->why, FALSE);
  gtk_box_append (GTK_BOX (box), row->why);

  row->src = mc_label ("", "dim", 0);
  gtk_label_set_wrap (GTK_LABEL (row->src), TRUE);
  gtk_widget_set_visible (row->src, FALSE);
  gtk_box_append (GTK_BOX (box), row->src);

  row->act = mc_label ("", "diagaction", 0);
  gtk_label_set_wrap (GTK_LABEL (row->act), TRUE);
  gtk_widget_set_visible (row->act, FALSE);
  gtk_box_append (GTK_BOX (box), row->act);

  if (s_rows)
    g_hash_table_insert (s_rows, g_strdup (def->id), row);
  return box;
}

/* One category card: its name, a button that runs every test in it, and
 * one row per registry entry. */
static GtkWidget *
category_card (AccDiagCategory cat, AccStr name_key)
{
  GtkWidget *panel = mc_panel (acc_tr (name_key));

  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *note = mc_label ("", "dim", 0);
  gtk_widget_set_hexpand (note, TRUE);
  gtk_box_append (GTK_BOX (bar), note);
  GtkWidget *btn = gtk_button_new_with_label (acc_tr (ACC_T_TEST_RUN_CAT));
  gtk_widget_add_css_class (btn, "actionbtn");
  gtk_widget_set_valign (btn, GTK_ALIGN_CENTER);
  g_signal_connect (btn, "clicked", G_CALLBACK (run_category_cb),
                    GUINT_TO_POINTER (acc_diag_scope_for_category (cat)));
  gtk_box_append (GTK_BOX (bar), btn);
  gtk_box_append (GTK_BOX (panel), bar);

  for (guint i = 0; i < acc_diag_def_count (); i++)
    {
      const AccDiagDef *d = acc_diag_def_at (i);
      if (d->category == cat)
        gtk_box_append (GTK_BOX (panel), test_row (d));
    }
  return panel;
}

static GtkWidget *
summary_card (void)
{
  GtkWidget *panel = mc_panel (acc_tr (ACC_T_TEST_TITLE));

  GtkWidget *sub = mc_label (acc_tr (ACC_T_TEST_SUB), "pagesub", 0);
  gtk_label_set_wrap (GTK_LABEL (sub), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (sub), 90);
  gtk_box_append (GTK_BOX (panel), sub);

  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  s_run_all = gtk_button_new_with_label (acc_tr (ACC_T_TEST_RUN_ALL));
  gtk_widget_add_css_class (s_run_all, "primarybtn");
  g_signal_connect (s_run_all, "clicked", G_CALLBACK (run_all_cb), NULL);
  gtk_box_append (GTK_BOX (bar), s_run_all);

  s_copy = gtk_button_new_with_label (acc_tr (ACC_T_DIAG_COPY));
  gtk_widget_add_css_class (s_copy, "actionbtn");
  g_signal_connect (s_copy, "clicked", G_CALLBACK (copy_cb), NULL);
  gtk_box_append (GTK_BOX (bar), s_copy);

  GtkWidget *health = gtk_button_new_with_label (acc_tr (ACC_T_TEST_OPEN_HEALTH));
  gtk_widget_add_css_class (health, "actionbtn");
  g_signal_connect (health, "clicked", G_CALLBACK (nav_cb), (gpointer) "health");
  gtk_box_append (GTK_BOX (bar), health);
  gtk_box_append (GTK_BOX (panel), bar);

  GtkWidget *pills = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_margin_top (pills, 2);
  for (int o = 0; o < OUT_COUNT; o++)
    {
      gchar *t = g_strdup_printf ("%s 0", outcome_label (o));
      s_pill[o] = mc_label (t, "pill off", 0);
      g_free (t);
      gtk_box_append (GTK_BOX (pills), s_pill[o]);
    }
  gtk_box_append (GTK_BOX (panel), pills);

  s_bar = gtk_progress_bar_new ();
  gtk_widget_set_visible (s_bar, FALSE);
  gtk_box_append (GTK_BOX (panel), s_bar);

  s_stamp = mc_label (acc_tr (ACC_T_TEST_NEVER), "dim", 0);
  gtk_label_set_wrap (GTK_LABEL (s_stamp), TRUE);
  gtk_box_append (GTK_BOX (panel), s_stamp);

  s_prev = mc_label ("", "dim", 0);
  gtk_label_set_wrap (GTK_LABEL (s_prev), TRUE);
  gtk_widget_set_visible (s_prev, FALSE);
  gtk_box_append (GTK_BOX (panel), s_prev);

  GtkWidget *note = mc_label (acc_tr (ACC_T_TEST_COUNTS_NOTE), "dim", 0);
  gtk_label_set_wrap (GTK_LABEL (note), TRUE);
  gtk_box_append (GTK_BOX (panel), note);
  return panel;
}

static GtkWidget *
interactive_card (void)
{
  GtkWidget *panel = mc_panel (acc_tr (ACC_T_TEST_INTERACTIVE));
  GtkWidget *sub = mc_label (acc_tr (ACC_T_TEST_INTERACTIVE_SUB), "pagesub", 0);
  gtk_label_set_wrap (GTK_LABEL (sub), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (sub), 90);
  gtk_box_append (GTK_BOX (panel), sub);

  GtkWidget *flow = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (flow), TRUE);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (flow), 14);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (flow), 14);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 2);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 1);

  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    sd_card ("video-display-symbolic", ACC_T_CHECK_SCREEN,
             &sd_screen_val, &sd_screen_pill,
             G_CALLBACK (launch_screen_cb), NULL, ACC_T_LAUNCH_TEST));
  gtk_flow_box_append (GTK_FLOW_BOX (flow),
    sd_card ("input-keyboard-symbolic", ACC_T_CHECK_KBD,
             &sd_kbd_val, &sd_kbd_pill,
             G_CALLBACK (launch_kbd_cb), NULL, ACC_T_LAUNCH_TEST));
  gtk_box_append (GTK_BOX (panel), flow);
  return panel;
}

/* ------------------------------------------------------------ public API - */

void
acc_sysdiag_run (void)
{
  start_run (ACC_DIAG_ALL, NULL);
}

AccDiagState
acc_sysdiag_state (void)
{
  if (s_busy)
    return ACC_DIAG_RUNNING;
  if (!s_done_once)
    return ACC_DIAG_NONE;
  return s_attention ? ACC_DIAG_ATTN : ACC_DIAG_OK;
}

const gchar *
acc_sysdiag_last_summary (void)
{
  return s_last_summary ? s_last_summary : "";
}

const gchar *
acc_sysdiag_last_stamp (void)
{
  return s_last_stamp ? s_last_stamp : "";
}

/* -------------------------------------------------------------- page ---- */

GtkWidget *
acc_sysdiag_page (AccUI *u)
{
  (void) u;

  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 18);

  s_rows = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);

  gtk_box_append (GTK_BOX (page), summary_card ());

  static const struct { AccDiagCategory cat; AccStr key; } cats[] = {
    { ACC_DIAG_CAT_SYSTEM,  ACC_T_CAT_SYSTEM },
    { ACC_DIAG_CAT_CPU,     ACC_T_CAT_CPU },
    { ACC_DIAG_CAT_GPU,     ACC_T_CAT_GPU },
    { ACC_DIAG_CAT_STORAGE, ACC_T_CAT_STORAGE },
    { ACC_DIAG_CAT_BATTERY, ACC_T_CAT_BATTERY },
    { ACC_DIAG_CAT_COOLING, ACC_T_CAT_COOLING },
    { ACC_DIAG_CAT_DISPLAY, ACC_T_CAT_DISPLAY },
    { ACC_DIAG_CAT_SECURITY, ACC_T_CAT_SECURITY },
  };
  for (guint k = 0; k < G_N_ELEMENTS (cats); k++)
    gtk_box_append (GTK_BOX (page), category_card (cats[k].cat, cats[k].key));

  gtk_box_append (GTK_BOX (page), interactive_card ());

  {
    GtkWidget *panel = mc_panel (acc_tr (ACC_T_TEST_REPORT));
    s_report = mc_label ("", "diagreport", 0);
    gtk_label_set_wrap (GTK_LABEL (s_report), TRUE);
    gtk_label_set_selectable (GTK_LABEL (s_report), TRUE);
    gtk_label_set_xalign (GTK_LABEL (s_report), 0.0);
    gtk_box_append (GTK_BOX (panel), s_report);
    gtk_box_append (GTK_BOX (page), panel);
  }

  /* The lists are read-only, so the section starts with fresh results
   * instead of an empty grid; nothing is written and the user can re-run
   * any single test afterwards. */
  start_run (ACC_DIAG_ALL, NULL);

  return mc_page (page);
}

void
acc_sysdiag_teardown (void)
{
  s_gen++;              /* drop every in-flight result */
  s_busy = FALSE;

  if (s_rows)
    {
      g_hash_table_destroy (s_rows);
      s_rows = NULL;
    }

  s_run_all = s_copy = s_bar = s_stamp = s_prev = s_report = NULL;
  for (int o = 0; o < OUT_COUNT; o++)
    s_pill[o] = NULL;

  g_free (s_last_summary);
  g_free (s_last_stamp);
  g_free (s_prev_summary);
  g_free (s_prev_stamp);
  s_last_summary = s_last_stamp = s_prev_summary = s_prev_stamp = NULL;
  s_done_once = FALSE;
  s_attention = FALSE;

  sd_screen_val = sd_screen_pill = NULL;
  sd_kbd_val    = sd_kbd_pill    = NULL;

  /* close still-open test windows instead of orphaning them; their destroy
   * handlers are identity-guarded against clobbering a window created by
   * the rebuilt page */
  if (sd_screen_win)
    gtk_window_close (GTK_WINDOW (sd_screen_win));
  if (sd_kbd_diag)
    gtk_window_close (GTK_WINDOW (sd_kbd_diag));
  sd_screen_win = NULL;
  sd_screen_area = NULL;
  sd_screen_hint = NULL;
  sd_kbd_diag   = NULL;
  sd_kbd_grid   = NULL;
}
