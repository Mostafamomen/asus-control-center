/* ui/gpu_manage.cpp - the GPU management card under Graphics
 *
 * Read-only discovery is always on. Switching is only offered when the
 * tools and the daemon are really there, only for a mode the daemon
 * reports as supported, and only after the confirmation dialog. Nothing
 * here ever switches automatically, and the driver state is shown
 * separately from the PCI power state so "unloaded" is never mistaken
 * for "powered off".
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "gpu_manage.h"
#include "theme.h"
#include "mcui.h"
#include "window.h"
#include "../i18n/i18n.h"
#include "../control/gfx.h"
#include "../probe/gpu.h"
#include "../probe/gpudev.h"

#include <adwaita.h>
#include <stdarg.h>

/* --------------------------------------------------------------- state -- */

static GtkWidget *gm_backend, *gm_mode, *gm_modes, *gm_vendor, *gm_status;
static GtkWidget *gm_wiring, *gm_wiring_note;
static GtkWidget *gm_pending, *gm_driver, *gm_power, *gm_switcheroo;
static GtkWidget *gm_switch, *gm_hint, *gm_spin;
static gboolean s_busy = FALSE;

static void
set (GtkWidget *l, const gchar *fmt, ...)
{
  if (!l)
    return;
  va_list ap;
  va_start (ap, fmt);
  gchar *s = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  gtk_label_set_text (GTK_LABEL (l), s);
  g_free (s);
}

/* ------------------------------------------------------------- switching -- */

typedef struct {
  gchar *mode;
} SwitchJob;

typedef struct {
  gboolean ok;
  gchar   *mode;
  gchar   *err;
} SwitchDone;

static void
switch_done (SwitchDone *d)
{
  if (d->ok)
    {
      gchar *msg = g_strdup_printf
        ("%s: %s. Log out or reboot if the screen does not come back.",
         d->mode, "mode requested");
      acc_ui_toast (msg);
      g_free (msg);
    }
  else
    {
      gchar *msg = g_strdup_printf ("%s: %s",
                                    acc_tr (ACC_T_GPU_SWITCH),
                                    d->err ? d->err : "?");
      acc_ui_toast (msg);
      g_free (msg);
    }
  s_busy = FALSE;
  if (gm_spin)
    {
      gtk_spinner_stop (GTK_SPINNER (gm_spin));
      gtk_widget_set_visible (gm_spin, FALSE);
    }
  if (gm_switch)
    gtk_widget_set_sensitive (gm_switch, TRUE);
  acc_gpu_manage_refresh ();
  g_free (d->mode);
  g_free (d->err);
  g_free (d);
}

static gpointer
switch_thread (gpointer p)
{
  SwitchJob *j = (SwitchJob *) p;
  SwitchDone *d = g_new0 (SwitchDone, 1);
  d->mode = g_strdup (j->mode);
  gchar *err = NULL;
  d->ok = acc_gpu_set_mode (j->mode, &err);
  d->err = err;
  g_free (j->mode);
  g_free (j);
  g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, +[] (gpointer q) -> gboolean {
    switch_done ((SwitchDone *) q);
    return G_SOURCE_REMOVE;
  }, d, NULL);
  return NULL;
}

static void
do_switch (GtkButton *b, gpointer data)
{
  (void) b;
  GtkWidget *dialog = (GtkWidget *) data;
  GtkDropDown *dd = GTK_DROP_DOWN
    (g_object_get_data (G_OBJECT (dialog), "dropdown"));
  GtkStringObject *item =
    (GtkStringObject *) gtk_drop_down_get_selected_item (dd);
  const gchar *mode = item ? gtk_string_object_get_string (item) : NULL;
  gtk_window_destroy (GTK_WINDOW (dialog));

  if (!mode || !*mode || s_busy)
    return;
  s_busy = TRUE;
  if (gm_switch)
    gtk_widget_set_sensitive (gm_switch, FALSE);
  if (gm_spin)
    {
      gtk_widget_set_visible (gm_spin, TRUE);
      gtk_spinner_start (GTK_SPINNER (gm_spin));
    }
  SwitchJob *j = g_new0 (SwitchJob, 1);
  j->mode = g_strdup (mode);
  g_thread_unref (g_thread_new ("acc-gpu-switch", switch_thread, j));
}

static void
switch_cb (GtkButton *b, gpointer data)
{
  (void) b; (void) data;
  if (s_busy)
    return;

  AccGpuManage m;
  acc_gpu_manage_read (&m);
  gchar **modes = acc_gpu_mode_list (m.supported);
  if (!modes[0])
    {
      g_strfreev (modes);
      acc_ui_toast (acc_tr (ACC_T_GPU_NO_TOOLS));
      return;
    }

  GtkWidget *win = gtk_window_new ();
  gtk_window_set_title (GTK_WINDOW (win), acc_tr (ACC_T_GPU_MANAGE));
  gtk_window_set_modal (GTK_WINDOW (win), TRUE);
  gtk_window_set_default_size (GTK_WINDOW (win), 420, -1);
  if (acc_ui_root ())
    gtk_window_set_transient_for (GTK_WINDOW (win), GTK_WINDOW (acc_ui_root ()));

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_top (box, 20);
  gtk_widget_set_margin_bottom (box, 20);
  gtk_widget_set_margin_start (box, 20);
  gtk_widget_set_margin_end (box, 20);

  GtkWidget *t = mc_label (acc_tr (ACC_T_GPU_CONFIRM_T), "sectionhead", 0);
  gtk_label_set_wrap (GTK_LABEL (t), TRUE);
  gtk_box_append (GTK_BOX (box), t);

  GtkWidget *w = mc_label (acc_tr (ACC_T_GPU_CONFIRM_B), "warncare", 0);
  gtk_label_set_wrap (GTK_LABEL (w), TRUE);
  gtk_box_append (GTK_BOX (box), w);

  GtkStringList *sl = gtk_string_list_new (NULL);
  for (int i = 0; modes[i]; i++)
    gtk_string_list_append (sl, modes[i]);
  GtkWidget *dd = gtk_drop_down_new (G_LIST_MODEL (sl), NULL);
  g_object_unref (sl);
  gtk_box_append (GTK_BOX (box), dd);

  GtkWidget *btns = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign (btns, GTK_ALIGN_END);
  GtkWidget *cancel = gtk_button_new_with_label ("Cancel");
  gtk_widget_add_css_class (cancel, "actionbtn");
  g_signal_connect_swapped (cancel, "clicked", G_CALLBACK (gtk_window_destroy),
                            win);
  GtkWidget *go = gtk_button_new_with_label (acc_tr (ACC_T_GPU_CONFIRM));
  gtk_widget_add_css_class (go, "primarybtn");
  g_object_set_data (G_OBJECT (win), "dropdown", dd);
  g_signal_connect (go, "clicked", G_CALLBACK (do_switch), win);
  gtk_box_append (GTK_BOX (btns), cancel);
  gtk_box_append (GTK_BOX (btns), go);
  gtk_box_append (GTK_BOX (box), btns);

  gtk_window_set_child (GTK_WINDOW (win), box);
  gtk_window_present (GTK_WINDOW (win));
  g_strfreev (modes);
}

/* --------------------------------------------------------------- refresh -- */

void
acc_gpu_manage_refresh (void)
{
  if (!gm_backend)
    return;

  AccGpuManage m;
  acc_gpu_manage_read (&m);

  set (gm_backend, "%s",
       m.supergfxctl_installed
       ? (m.supergfxd_running ? "supergfxctl (supergfxd active)"
                              : "supergfxctl (supergfxd not running)")
       : acc_tr (ACC_T_GPU_NO_TOOLS));
  set (gm_mode, "%s", m.mode[0] ? m.mode : "—");
  gchar *modes = m.supported[0] ? g_strdup (m.supported) : g_strdup ("—");
  set (gm_modes, "%s", modes);
  g_free (modes);
  set (gm_vendor, "%s", m.vendor[0] ? m.vendor : "—");
  set (gm_status, "%s", m.status[0] ? m.status : "—");
  set (gm_pending, "%s / %s",
       m.pending_action[0] ? m.pending_action : "—",
       m.pending_mode[0] ? m.pending_mode : "—");

  if (m.nvidia_loaded)
    set (gm_driver, "nvidia %s (loaded)",
         m.nvidia_version[0] ? m.nvidia_version : "?");
  else if (m.nouveau_loaded)
    set (gm_driver, "%s", "nouveau (open-source driver)");
  else
    set (gm_driver, "%s", "not loaded");

  /* How the machine is actually wired, cross-checked from the firmware
   * MUX, supergfxctl and the DRM connector, and how a change takes
   * effect. The daemon's own "mode" string alone is not enough. */
  {
    AccGpuProbe probe;
    acc_gpu_probe (&probe);
    AccGpuVerdict v = acc_gpu_classify (&probe);
    gchar *w = g_strdup_printf ("%s%s", acc_gpu_mode_label (v.mode),
                                v.confident ? "" : " (unconfirmed)");
    set (gm_wiring, "%s", w);
    g_free (w);
    if (gm_wiring_note)
      {
        gchar *n = g_strdup_printf ("%s%s%s",
                                    v.evidence[0] ? v.evidence : "",
                                    v.conflict ? ". " : "",
                                    v.conflict
                                    ? "The sources disagree; check the wiring "
                                      "in the firmware and with supergfxctl -g."
                                    : "");
        if (v.note[0])
          {
            gchar *t = g_strdup_printf ("%s %s", n[0] ? n : "", v.note);
            g_free (n);
            n = t;
          }
        gtk_label_set_text (GTK_LABEL (gm_wiring_note), n);
        g_free (n);
      }
  }

  AccGfxState gs;
  acc_gfx_state (&gs);
  set (gm_power, "%s",
       gs.pm == ACC_DGPU_PM_SUSPENDED ? "runtime suspended (D3, PCI)"
       : gs.pm == ACC_DGPU_PM_ACTIVE ? "active (PCI)"
       : "unknown (PCI)");
  set (gm_switcheroo, "%s",
       m.switcheroo
       ? (m.switcheroo_gpus >= 0
          ? "switcheroo-control available"
          : "switcheroo-control available (GPU list unreadable)")
       : "not available");

  gchar **mode_list = acc_gpu_mode_list (m.supported);
  gboolean can = m.supergfxctl_installed && m.supergfxd_running
                 && mode_list[0] != NULL;
  g_strfreev (mode_list);
  if (gm_switch)
    gtk_widget_set_sensitive (gm_switch, can && !s_busy);

  if (gm_hint)
    {
      gchar *h = !m.supergfxctl_installed
        ? g_strdup (acc_tr (ACC_T_GPU_NO_TOOLS))
        : !m.supergfxd_running
          ? g_strdup ("supergfxd is not running: no mode can be switched.")
          : can
            ? g_strdup ("A mode switch needs confirmation and may require logging out.")
            : g_strdup ("The daemon reports no supported mode.");
      gtk_label_set_text (GTK_LABEL (gm_hint), h);
      g_free (h);
    }
}

/* ---------------------------------------------------------------- build -- */

GtkWidget *
acc_gpu_manage_card (void)
{
  GtkWidget *c = mc_panel (acc_tr (ACC_T_GPU_MANAGE));

  gtk_box_append (GTK_BOX (c),
                  mc_row (acc_tr (ACC_T_GPU_BACKEND), &gm_backend));
  gtk_box_append (GTK_BOX (c),
                  mc_row (acc_tr (ACC_T_GPU_MODE), &gm_mode));
  gtk_box_append (GTK_BOX (c),
                  mc_row (acc_tr (ACC_T_GPU_WIRING), &gm_wiring));
  gm_wiring_note = mc_label ("", "foot", 0);
  gtk_label_set_wrap (GTK_LABEL (gm_wiring_note), TRUE);
  gtk_label_set_xalign (GTK_LABEL (gm_wiring_note), 0.0);
  gtk_box_append (GTK_BOX (c), gm_wiring_note);
  gtk_box_append (GTK_BOX (c),
                  mc_row (acc_tr (ACC_T_GPU_MODES), &gm_modes));
  gtk_box_append (GTK_BOX (c),
                  mc_row (acc_tr (ACC_T_GPU_DRIVER), &gm_driver));
  gtk_box_append (GTK_BOX (c), mc_row ("Vendor", &gm_vendor));
  gtk_box_append (GTK_BOX (c), mc_row ("Power status", &gm_status));
  gtk_box_append (GTK_BOX (c),
                  mc_row (acc_tr (ACC_T_GPU_POWER_STATE), &gm_power));
  gtk_box_append (GTK_BOX (c), mc_row ("Pending", &gm_pending));
  gtk_box_append (GTK_BOX (c), mc_row ("App GPU selection", &gm_switcheroo));

  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gm_spin = gtk_spinner_new ();
  gtk_widget_set_valign (gm_spin, GTK_ALIGN_CENTER);
  gtk_widget_set_visible (gm_spin, FALSE);
  gtk_box_append (GTK_BOX (row), gm_spin);
  gm_hint = mc_label ("", "foot", 0);
  gtk_label_set_wrap (GTK_LABEL (gm_hint), TRUE);
  gtk_widget_set_hexpand (gm_hint, TRUE);
  gtk_box_append (GTK_BOX (row), gm_hint);
  gm_switch = gtk_button_new_with_label (acc_tr (ACC_T_GPU_SWITCH));
  gtk_widget_add_css_class (gm_switch, "actionbtn");
  g_signal_connect (gm_switch, "clicked", G_CALLBACK (switch_cb), NULL);
  gtk_box_append (GTK_BOX (row), gm_switch);
  gtk_box_append (GTK_BOX (c), row);

  GtkWidget *note = mc_label
    ("The driver state and the PCI power state are different things: a "
     "suspended GPU is powered down by the kernel even while its driver "
     "stays loaded, and an unloaded driver does not prove the GPU is off.",
     "foot", 0);
  gtk_label_set_wrap (GTK_LABEL (note), TRUE);
  gtk_box_append (GTK_BOX (c), note);

  /* When a change takes effect is asked about more than anything else. */
  GtkWidget *when = mc_label (acc_tr (ACC_T_GPU_APPLIES), "foot", 0);
  gtk_label_set_wrap (GTK_LABEL (when), TRUE);
  gtk_box_append (GTK_BOX (c), when);
  gchar *sgfx = g_find_program_in_path ("supergfxctl");
  if (sgfx)
    {
      g_free (sgfx);
      GtkWidget *lo = mc_label (acc_tr (ACC_T_GPU_NEEDS_LOGOUT), "foot", 0);
      gtk_label_set_wrap (GTK_LABEL (lo), TRUE);
      gtk_box_append (GTK_BOX (c), lo);
    }

  acc_gpu_manage_refresh ();
  return c;
}

void
acc_gpu_manage_teardown (void)
{
  gm_backend = gm_mode = gm_modes = gm_vendor = gm_status = NULL;
  gm_wiring = gm_wiring_note = NULL;
  gm_pending = gm_driver = gm_power = gm_switcheroo = NULL;
  gm_switch = gm_hint = gm_spin = NULL;
  s_busy = FALSE;
}
