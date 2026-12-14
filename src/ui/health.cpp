/* ui/health.cpp - PC Health dashboard
 *
 * The page is event-driven: it reads hardware only when the user asks for a
 * scan (or when it restores the newest saved report at start-up), so the
 * 2-second refresh of the rest of the app costs nothing here. The scan runs
 * in a worker thread; the widgets are only touched on the main thread.
 *
 * There is no health score. The header shows the four honest counts and a
 * sentence derived from them, and every row says what was checked, what was
 * detected and what to do.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "health.h"
#include "theme.h"
#include "mcui.h"
#include "window.h"
#include "../i18n/i18n.h"

#include <adwaita.h>

/* --------------------------------------------------------------- state -- */

static GtkWidget *h_status, *h_spin, *h_verdict;
static GtkWidget *h_count[4];       /* indexed by AccDiagStatus */
static GtkWidget *h_results, *h_history;
static GtkWidget *h_pdf;
static GtkButton *h_buttons[6];

static AccDiagReport *s_last = NULL;
static gboolean  s_running = FALSE;
static gboolean  s_saving = FALSE;
static guint     s_generation = 0;

typedef struct {
  guint  scope;
  guint  generation;
} ScanJob;

typedef struct {
  AccDiagReport *report;
  guint          generation;
} ScanDone;

/* ------------------------------------------------------------- helpers -- */

static const gchar *
status_class (AccDiagStatus s)
{
  switch (s)
    {
    case ACC_DIAG_HEALTHY:   return "on";
    case ACC_DIAG_ATTENTION: return "soon";
    case ACC_DIAG_PROBLEM:   return "bad";
    default:                return "off";
    }
}

static GtkWidget *
status_pill (AccDiagStatus s)
{
  GtkWidget *l = mc_label (acc_diag_status_label (s), "pill", 0);
  gtk_widget_add_css_class (l, status_class (s));
  return l;
}

static void
clear_box (GtkWidget *box)
{
  GtkWidget *c = gtk_widget_get_first_child (box);
  while (c)
    {
      GtkWidget *next = gtk_widget_get_next_sibling (c);
      gtk_box_remove (GTK_BOX (box), c);
      c = next;
    }
}

static void
set_status_text (const gchar *txt)
{
  if (h_status)
    gtk_label_set_text (GTK_LABEL (h_status), txt ? txt : "");
}

static void
set_busy (gboolean on)
{
  s_running = on;
  if (h_spin)
    {
      if (on) gtk_spinner_start (GTK_SPINNER (h_spin));
      else    gtk_spinner_stop (GTK_SPINNER (h_spin));
      gtk_widget_set_visible (h_spin, on);
    }
  for (int i = 0; i < 6; i++)
    if (h_buttons[i])
      gtk_widget_set_sensitive (GTK_WIDGET (h_buttons[i]), !on);
  if (h_pdf)
    gtk_widget_set_sensitive (h_pdf, !on && s_last != NULL);
}

/* -------------------------------------------------------------- render -- */

static gboolean s_auto_ran = FALSE;

static void
render_summary (const AccDiagReport *r)
{
  for (int i = 0; i < 4; i++)
    {
      if (!h_count[i])
        continue;
      guint n = acc_diag_count (r, (AccDiagStatus) i);
      gchar *s = g_strdup_printf ("%u", n);
      gtk_label_set_text (GTK_LABEL (h_count[i]), s);
      g_free (s);
    }
  if (!h_verdict)
    return;
  guint att = acc_diag_count (r, ACC_DIAG_ATTENTION);
  guint prb = acc_diag_count (r, ACC_DIAG_PROBLEM);
  gchar *v = prb
    ? g_strdup_printf ("%u check(s) found a problem, %u need attention.", prb, att)
    : att ? g_strdup_printf ("No problems; %u check(s) need attention.", att)
    : g_strdup ("No problems or attention items in the checks that ran.");
  gtk_label_set_text (GTK_LABEL (h_verdict), v);
  g_free (v);
}

/* one result row: status + title, then what/where/how, then the action */
static GtkWidget *
result_row (const AccDiagResult *x)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 3);
  gtk_widget_add_css_class (box, "diagrow");

  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_valign (head, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (head), status_pill (x->status));
  GtkWidget *title = mc_label (x->title, "cardtitle", 0);
  gtk_label_set_wrap (GTK_LABEL (title), TRUE);
  gtk_widget_set_hexpand (title, TRUE);
  gtk_box_append (GTK_BOX (head), title);
  gtk_box_append (GTK_BOX (box), head);

  if (x->observed && *x->observed)
    {
      GtkWidget *l = mc_label (x->observed, "val", 0);
      gtk_label_set_wrap (GTK_LABEL (l), TRUE);
      gtk_label_set_xalign (GTK_LABEL (l), 0);
      gtk_box_append (GTK_BOX (box), l);
    }
  if (x->detail && *x->detail)
    {
      GtkWidget *l = mc_label (x->detail, "foot", 0);
      gtk_label_set_wrap (GTK_LABEL (l), TRUE);
      gtk_box_append (GTK_BOX (box), l);
    }
  if (x->action && *x->action)
    {
      GtkWidget *l = mc_label (x->action, "diagaction", 0);
      gtk_label_set_wrap (GTK_LABEL (l), TRUE);
      gtk_box_append (GTK_BOX (box), l);
    }
  return box;
}

static void
render_results (const AccDiagReport *r)
{
  if (!h_results)
    return;
  clear_box (h_results);
  if (!r || r->results->len == 0)
    {
      gtk_box_append (GTK_BOX (h_results),
                      mc_label (acc_tr (ACC_T_HEALTH_NEVER), "dim", 0));
      return;
    }

  for (guint cat = 0; cat < ACC_DIAG_CAT_COUNT; cat++)
    {
      guint n = 0, prob = 0, att = 0;
      for (guint i = 0; i < r->results->len; i++)
        {
          const AccDiagResult *x =
            (const AccDiagResult *) g_ptr_array_index (r->results, i);
          if (x->category != (AccDiagCategory) cat)
            continue;
          n++;
          if (x->status == ACC_DIAG_PROBLEM) prob++;
          if (x->status == ACC_DIAG_ATTENTION) att++;
        }
      if (!n)
        continue;

      gchar *head = g_strdup_printf ("%s", acc_diag_category_label ((AccDiagCategory) cat));
      GtkWidget *card = mc_panel (head);
      g_free (head);

      /* the category's own tally, no invented score */
      gchar *tally = g_strdup_printf ("%u check(s)%s%s", n,
                                      prob ? " · problem" : "",
                                      att ? " · attention" : "");
      GtkWidget *tl = mc_label (tally, "foot", 0);
      gtk_box_append (GTK_BOX (card), tl);
      g_free (tally);

      for (guint i = 0; i < r->results->len; i++)
        {
          const AccDiagResult *x =
            (const AccDiagResult *) g_ptr_array_index (r->results, i);
          if (x->category == (AccDiagCategory) cat)
            gtk_box_append (GTK_BOX (card), result_row (x));
        }
      gtk_box_append (GTK_BOX (h_results), card);
    }
}

static void
show_report (AccDiagReport *r, gboolean own)
{
  if (!r)
    return;
  if (own)
    {
      acc_diag_report_free (s_last);
      s_last = r;
    }
  render_summary (r);
  render_results (r);
  if (h_status && r->stamp)
    {
      gchar *s = g_strdup_printf ("%s: %s", acc_tr (ACC_T_HEALTH_LAST),
                                  r->stamp);
      set_status_text (s);
      g_free (s);
    }
  if (h_pdf)
    gtk_widget_set_sensitive (h_pdf, TRUE);
}

/* -------------------------------------------------------------- history -- */

static void refresh_history (void);

static void open_text_dialog (const gchar *title, const gchar *text);

/* The ids passed to the history buttons are owned by the signal closure,
 * not by the (rebuilt) list rows. */
static void
free_data (gpointer data, GClosure *closure)
{
  (void) closure;
  g_free (data);
}

static void
free_pair (gpointer data, GClosure *closure)
{
  (void) closure;
  g_ptr_array_unref ((GPtrArray *) data);
}

static void
history_open_cb (GtkButton *b, gpointer data)
{
  (void) b;
  AccDiagReport *r = acc_diag_history_load ((const gchar *) data);
  if (!r)
    {
      acc_ui_toast (acc_tr (ACC_T_HEALTH_SAVE_FAILED));
      return;
    }
  gchar *txt = acc_diag_text (r);
  open_text_dialog ((const gchar *) data, txt);
  g_free (txt);
  acc_diag_report_free (r);
}

static void
history_compare_cb (GtkButton *b, gpointer data)
{
  (void) b;
  /* data is a GPtrArray* snapshot: the entry at index 0 is the clicked one,
   * index 1 the next older one (if any) */
  GPtrArray *ids = (GPtrArray *) data;
  const gchar *newer = (const gchar *) g_ptr_array_index (ids, 0);
  const gchar *older = ids->len > 1 ? (const gchar *) g_ptr_array_index (ids, 1) : NULL;
  if (!older)
    {
      open_text_dialog (acc_tr (ACC_T_HEALTH_COMPARE),
                        "There is no older scan to compare with.");
      return;
    }
  AccDiagReport *a = acc_diag_history_load (older);
  AccDiagReport *z = acc_diag_history_load (newer);
  gchar *cmp = acc_diag_compare (a, z);
  open_text_dialog (acc_tr (ACC_T_HEALTH_COMPARE), cmp);
  g_free (cmp);
  acc_diag_report_free (a);
  acc_diag_report_free (z);
}

static void
history_delete_cb (GtkButton *b, gpointer data)
{
  (void) b;
  gchar *err = NULL;
  if (!acc_diag_history_delete ((const gchar *) data, &err))
    g_printerr ("history delete: %s\n", err ? err : "?");
  g_free (err);
  refresh_history ();
}

static void
refresh_history (void)
{
  if (!h_history)
    return;
  clear_box (h_history);
  GPtrArray *list = acc_diag_history_list ();
  if (list->len == 0)
    {
      gtk_box_append (GTK_BOX (h_history),
                      mc_label (acc_tr (ACC_T_HEALTH_NO_HISTORY), "dim", 0));
      acc_diag_history_free_list (list);
      return;
    }

  for (guint i = 0; i < list->len; i++)
    {
      AccDiagEntry *e = (AccDiagEntry *) g_ptr_array_index (list, i);
      GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
      gtk_widget_add_css_class (row, "histrow");

      GtkWidget *when = mc_label (e->stamp, "val", 0);
      gtk_label_set_ellipsize (GTK_LABEL (when), PANGO_ELLIPSIZE_END);
      gtk_widget_set_size_request (when, 150, -1);
      gtk_box_append (GTK_BOX (row), when);

      GtkWidget *sum = mc_label (e->summary, "dim", 0);
      gtk_label_set_ellipsize (GTK_LABEL (sum), PANGO_ELLIPSIZE_END);
      gtk_widget_set_hexpand (sum, TRUE);
      gtk_box_append (GTK_BOX (row), sum);

      GtkWidget *op = gtk_button_new_with_label (acc_tr (ACC_T_HEALTH_OPEN));
      GtkWidget *cmp = gtk_button_new_with_label (acc_tr (ACC_T_HEALTH_COMPARE));
      GtkWidget *del = gtk_button_new_with_label (acc_tr (ACC_T_HEALTH_DELETE));
      GtkWidget *btns[3] = { op, cmp, del };
      for (int k = 0; k < 3; k++)
        {
          gtk_widget_add_css_class (btns[k], "actionbtn");
          gtk_widget_set_valign (btns[k], GTK_ALIGN_CENTER);
          gtk_box_append (GTK_BOX (row), btns[k]);
        }
      g_signal_connect_data (op, "clicked", G_CALLBACK (history_open_cb),
                             g_strdup (e->id), free_data, (GConnectFlags) 0);
      g_signal_connect_data (del, "clicked", G_CALLBACK (history_delete_cb),
                             g_strdup (e->id), free_data, (GConnectFlags) 0);
      GPtrArray *pair = g_ptr_array_new_with_free_func (g_free);
      g_ptr_array_add (pair, g_strdup (e->id));
      if (i + 1 < list->len)
        g_ptr_array_add (pair, g_strdup
                         (((AccDiagEntry *) g_ptr_array_index (list, i + 1))->id));
      g_signal_connect_data (cmp, "clicked", G_CALLBACK (history_compare_cb),
                             pair, free_pair, (GConnectFlags) 0);

      gtk_box_append (GTK_BOX (h_history), row);
    }
  acc_diag_history_free_list (list);
}

/* -------------------------------------------------------------- dialogs -- */

static void
open_text_dialog (const gchar *title, const gchar *text)
{
  GtkWidget *win = gtk_window_new ();
  gtk_window_set_title (GTK_WINDOW (win), title ? title : "");
  gtk_window_set_default_size (GTK_WINDOW (win), 760, 620);
  gtk_window_set_modal (GTK_WINDOW (win), TRUE);
  if (acc_ui_root ())
    gtk_window_set_transient_for (GTK_WINDOW (win),
                                  GTK_WINDOW (acc_ui_root ()));

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_top (box, 12);
  gtk_widget_set_margin_bottom (box, 12);
  gtk_widget_set_margin_start (box, 12);
  gtk_widget_set_margin_end (box, 12);

  GtkWidget *sw = gtk_scrolled_window_new ();
  gtk_widget_set_vexpand (sw, TRUE);
  GtkWidget *tv = gtk_text_view_new ();
  gtk_text_view_set_editable (GTK_TEXT_VIEW (tv), FALSE);
  gtk_text_view_set_monospace (GTK_TEXT_VIEW (tv), TRUE);
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (tv), GTK_WRAP_WORD_CHAR);
  gtk_text_buffer_set_text
    (gtk_text_view_get_buffer (GTK_TEXT_VIEW (tv)), text ? text : "", -1);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (sw), tv);
  gtk_box_append (GTK_BOX (box), sw);

  GtkWidget *close = gtk_button_new_with_label ("Close");
  gtk_widget_add_css_class (close, "actionbtn");
  gtk_widget_set_halign (close, GTK_ALIGN_END);
  g_signal_connect_swapped (close, "clicked", G_CALLBACK (gtk_window_destroy),
                            win);
  gtk_box_append (GTK_BOX (box), close);
  gtk_window_set_child (GTK_WINDOW (win), box);
  gtk_window_present (GTK_WINDOW (win));
}

/* PDF: let the user choose where to save it */
static void
pdf_saved (GObject *src, GAsyncResult *res, gpointer data)
{
  (void) data;
  GtkFileDialog *d = GTK_FILE_DIALOG (src);
  GError *err = NULL;
  GFile *file = gtk_file_dialog_save_finish (d, res, &err);
  s_saving = FALSE;
  if (!file)
    {
      if (err && !g_error_matches (err, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        acc_ui_toast (acc_tr (ACC_T_HEALTH_SAVE_FAILED));
      g_clear_error (&err);
      return;
    }
  gchar *path = g_file_get_path (file);
  gchar *perr = NULL;
  gboolean ok = s_last && acc_diag_pdf_save (s_last, path, &perr);
  if (!ok)
    {
      g_printerr ("PDF: %s\n", perr ? perr : "?");
      acc_ui_toast (acc_tr (ACC_T_HEALTH_SAVE_FAILED));
    }
  else
    acc_ui_toast (acc_tr (ACC_T_HEALTH_SAVED));
  g_free (perr);
  g_free (path);
  g_object_unref (file);
}

static void
pdf_cb (GtkButton *b, gpointer data)
{
  (void) b; (void) data;
  if (!s_last || s_saving)
    return;
  s_saving = TRUE;
  GtkFileDialog *d = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (d, acc_tr (ACC_T_HEALTH_PDF_TITLE));
  gchar *name = g_strdup_printf ("ASUSCraft-PC-Health-%s.pdf",
                                 s_last->id ? s_last->id : "report");
  gtk_file_dialog_set_initial_name (d, name);
  g_free (name);
  gtk_file_dialog_save (d, acc_ui_root () ? GTK_WINDOW (acc_ui_root ()) : NULL,
                        NULL, pdf_saved, NULL);
  g_object_unref (d);
}

/* --------------------------------------------------------------- worker -- */

static gpointer
scan_thread (gpointer data)
{
  ScanJob *j = (ScanJob *) data;
  ScanDone *done = g_new0 (ScanDone, 1);
  done->report = acc_diag_run (j->scope);
  done->generation = j->generation;
  g_free (j);
  g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, +[] (gpointer p) -> gboolean {
    ScanDone *d = (ScanDone *) p;
    if (d->generation == s_generation)
      {
        show_report (d->report, TRUE);
        gchar *id = NULL, *err = NULL;
        acc_diag_history_save (d->report, &id, &err);
        g_free (id);
        g_free (err);
        refresh_history ();
      }
    else
      acc_diag_report_free (d->report);
    set_busy (FALSE);
    g_free (d);
    return G_SOURCE_REMOVE;
  }, done, NULL);
  return NULL;
}

void
acc_health_run_scope (guint scope)
{
  if (s_running || s_saving || !h_results)
    return;
  ScanJob *j = g_new0 (ScanJob, 1);
  j->scope = scope ? scope : ACC_DIAG_ALL;
  j->generation = s_generation;
  set_busy (TRUE);
  set_status_text (acc_tr (ACC_T_HEALTH_SCANNING));
  g_thread_unref (g_thread_new ("acc-health-scan", scan_thread, j));
}

/* The dashboard shows the machine as it is now: the first time the page is
 * opened, run the quick scope once (read-only). A saved scan already on
 * screen is left alone, and the user can re-run any scope at any time. */
void
acc_health_on_show (void)
{
  if (s_auto_ran || s_last || s_running || !h_results)
    return;
  s_auto_ran = TRUE;
  acc_health_run_scope (ACC_DIAG_QUICK);
}

/* ----------------------------------------------------------- page build -- */

static GtkWidget *
scope_button (const gchar *label, guint scope, gboolean primary)
{
  GtkWidget *b = gtk_button_new_with_label (label);
  gtk_widget_add_css_class (b, primary ? "primarybtn" : "actionbtn");
  g_signal_connect (b, "clicked", G_CALLBACK (+[] (GtkButton *btn,
                                                  gpointer data) {
    (void) btn;
    acc_health_run_scope ((guint) (guintptr) data);
  }), (gpointer) (guintptr) scope);
  return b;
}

GtkWidget *
acc_health_page (AccUI *u)
{
  (void) u;
  s_generation++;
  acc_diag_report_free (s_last);
  s_last = NULL;
  s_running = FALSE;

  GtkWidget *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (root, "accpage");
  gtk_box_append (GTK_BOX (root),
                  mc_page_head (acc_tr (ACC_T_NAV_HEALTH),
                                acc_tr (ACC_T_HEALTH_SUB)));

  GtkWidget *scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  GtkWidget *body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_top (body, 4);
  gtk_widget_set_margin_bottom (body, 24);
  gtk_widget_set_margin_start (body, 24);
  gtk_widget_set_margin_end (body, 24);

  /* toolbar: the six scopes of the engine */
  GtkWidget *tools = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  h_buttons[0] = GTK_BUTTON (scope_button (acc_tr (ACC_T_HEALTH_QUICK),
                                          ACC_DIAG_QUICK, TRUE));
  h_buttons[1] = GTK_BUTTON (scope_button (acc_tr (ACC_T_HEALTH_FULL),
                                          ACC_DIAG_ALL, FALSE));
  gtk_box_append (GTK_BOX (tools), GTK_WIDGET (h_buttons[0]));
  gtk_box_append (GTK_BOX (tools), GTK_WIDGET (h_buttons[1]));
  gtk_box_append (GTK_BOX (tools), mc_spacer ());
  h_spin = gtk_spinner_new ();
  gtk_widget_set_valign (h_spin, GTK_ALIGN_CENTER);
  gtk_widget_set_visible (h_spin, FALSE);
  gtk_box_append (GTK_BOX (tools), h_spin);
  h_pdf = gtk_button_new_with_label (acc_tr (ACC_T_HEALTH_PDF));
  gtk_widget_add_css_class (h_pdf, "actionbtn");
  gtk_widget_set_sensitive (h_pdf, FALSE);
  g_signal_connect (h_pdf, "clicked", G_CALLBACK (pdf_cb), NULL);
  gtk_box_append (GTK_BOX (tools), h_pdf);
  gtk_box_append (GTK_BOX (body), tools);

  GtkWidget *tools2 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  const struct { AccStr txt; guint scope; } more[] = {
    { ACC_T_HEALTH_BATTERY,  ACC_DIAG_BATTERY  },
    { ACC_T_HEALTH_GRAPHICS, ACC_DIAG_GRAPHICS },
    { ACC_T_HEALTH_STORAGE,  ACC_DIAG_STORAGE  },
    { ACC_T_HEALTH_SECURITY, ACC_DIAG_SECURITY },
  };
  for (guint i = 0; i < G_N_ELEMENTS (more); i++)
    {
      h_buttons[2 + i] = GTK_BUTTON (scope_button (acc_tr (more[i].txt),
                                                   more[i].scope, FALSE));
      gtk_box_append (GTK_BOX (tools2), GTK_WIDGET (h_buttons[2 + i]));
    }
  gtk_box_append (GTK_BOX (body), tools2);

  h_status = mc_label (acc_tr (ACC_T_HEALTH_NEVER), "foot", 0);
  gtk_box_append (GTK_BOX (body), h_status);

  /* the four counts + a sentence, never a score */
  GtkWidget *overview = mc_card ();
  GtkWidget *counts = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  const gchar *cls[4] = { "on", "soon", "bad", "off" };
  for (int i = 0; i < 4; i++)
    {
      GtkWidget *cell = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
      GtkWidget *p = mc_label (acc_diag_status_label ((AccDiagStatus) i),
                               "pill", 0);
      gtk_widget_add_css_class (p, cls[i]);
      gtk_widget_set_halign (p, GTK_ALIGN_START);
      gtk_box_append (GTK_BOX (cell), p);
      h_count[i] = mc_label ("0", "tileval", 0);
      gtk_box_append (GTK_BOX (cell), h_count[i]);
      gtk_widget_set_hexpand (cell, TRUE);
      gtk_box_append (GTK_BOX (counts), cell);
    }
  gtk_box_append (GTK_BOX (overview), counts);
  h_verdict = mc_label ("", "dim", 0);
  gtk_label_set_wrap (GTK_LABEL (h_verdict), TRUE);
  gtk_box_append (GTK_BOX (overview), h_verdict);
  gtk_box_append (GTK_BOX (body), overview);

  h_results = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  gtk_box_append (GTK_BOX (body), h_results);

  /* history: local only, expandable */
  GtkWidget *exp = gtk_expander_new (acc_tr (ACC_T_HEALTH_HISTORY));
  h_history = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_expander_set_child (GTK_EXPANDER (exp), h_history);
  gtk_box_append (GTK_BOX (body), exp);

  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), body);
  /* The page root is a plain box: without this the scrolled area is given
   * its natural height instead of the space that is left, and the cards
   * collapse into a strip at the top of the page. */
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_box_append (GTK_BOX (root), scroll);

  /* restore the newest saved scan without touching hardware */
  GPtrArray *list = acc_diag_history_list ();
  if (list->len > 0)
    {
      AccDiagEntry *e = (AccDiagEntry *) g_ptr_array_index (list, 0);
      AccDiagReport *r = acc_diag_history_load (e->id);
      if (r)
        show_report (r, TRUE);
    }
  acc_diag_history_free_list (list);
  refresh_history ();

  s_auto_ran = FALSE;
  return root;
}

void
acc_health_teardown (void)
{
  s_generation++;
  s_running = FALSE;
  s_saving = FALSE;
  acc_diag_report_free (s_last);
  s_last = NULL;
  h_status = h_spin = h_verdict = h_results = h_history = h_pdf = NULL;
  for (int i = 0; i < 4; i++)
    h_count[i] = NULL;
  for (int i = 0; i < 6; i++)
    h_buttons[i] = NULL;
}
