/* ui/pages.c - the seven feature pages with real controls (M2)
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Buttons call the polkit helper via control/ctl.c; every write shows a
 * toast (Applied / Failed-denied) in the current language. All sysfs
 * states are re-read every refresh and after every user action.
 */
#include "pages.h"
#include "controls.h"
#include "ring.h"
#include "theme.h"
#include "mcui.h"
#include "specs.h"
#include "monitor.h"
#include "battery_center.h"
#include "gpu_manage.h"
#include "gpu_center.h"
#include "../i18n/i18n.h"
#include "../control/backlight.h"
#include "../control/ctl.h"
#include "../control/asusd.h"
#include "../control/gfx.h"
#include "../control/muxreq.h"
#include "../control/nightlight.h"
#include "../control/touchpadctl.h"
#include "../control/hostcmd.h"
#include "../control/agent.h"
#include "../probe/probe.h"
#include "../probe/devs.h"
#include "../probe/battery.h"
#include "../probe/hwmon.h"
#include "../probe/cpuinfo.h"
#include "../probe/gpu.h"
#include "../probe/display.h"
#include "../probe/gpudev.h"
#include <adwaita.h>
#include <string.h>

/* ------------------------------------------------ module state ------- */
static gboolean s_sync = FALSE;      /* refresh guard for callbacks     */

/* battery page */
static AccRing   *f_bat_ring;
static GtkWidget *f_bat_status, *f_bat_whnow, *f_bat_whf, *f_bat_cyc;
static GtkWidget *f_bat_health;
static GtkWidget *f_lim_full, *f_lim_bal, *f_lim_life;
static GtkWidget *f_bat_limit, *f_bat_pol;
static GtkWidget *f_pol_std, *f_pol_bal, *f_pol_max;
static GtkWidget *f_bat_spin;      /* busy indicator for battery writes   */
static gint       s_bat_jobs = 0;  /* in-flight battery jobs (0 = idle)   */
/* writability last read from the firmware; the radios are only enabled when
 * the interface is writable AND no job is in flight */
static gboolean   s_bat_lim_w = FALSE, s_bat_pol_w = FALSE;
/* gpu page */
static GtkWidget *f_gpu_name, *f_gpu_bar, *f_gpu_util, *f_gpu_temp;
static GtkWidget *f_gpu_drv, *f_gpu_now, *f_gpu_vram, *f_gpu_power, *f_gpu_out;
static GtkWidget *f_gpu_notice, *f_gpu_notice_t, *f_gpu_notice_b;
static GtkWidget *f_gpu_cancel;    /* drop a queued switch */
static GtkWidget *f_gpu_pill;      /* live / queued status */
static GtkWidget *f_gpu_spin;      /* busy indicator */
static gint       s_gpu_jobs = 0;  /* in-flight MUX jobs (0 = idle)   */
static GtkWidget *f_gpu_hybrid, *f_gpu_ult, *f_gpu_eco;
static GtkWidget *f_gpu_eco_note;  /* why Integrated is (not) available */
static GtkWidget *f_gpu_pm;        /* NVIDIA runtime power state */
static gboolean   s_gpu_can_hybrid = TRUE, s_gpu_can_ultimate = TRUE;
static gint       s_gpu_live = -1; /* live MUX value, -1 unknown */
/* result of a request made before the last reboot, kept for this session
 * once read (the record itself is cleared so it is reported only once) */
static AccMuxReqState s_mux_result = ACC_MUXREQ_NONE;
static gint       s_mux_result_mode = -1;
static gchar     *s_mux_result_reason = NULL;
/* display page */
static GtkWidget *f_dsp_res;
static GtkWidget *f_bl_slider, *f_bl_pct;
static GtkWidget *f_dsp_model, *f_dsp_outputs;
static gint64     s_out_at = 0;
static gint64     s_bl_touch = 0;   /* ms of last backlight slider drag */
/* perf page */
static AccRing   *f_perf_ring;
static GtkWidget *f_fan_cpu, *f_fan_gpu, *f_perf_temp;
static GtkWidget *f_perf_q, *f_perf_b, *f_perf_p, *f_kbd_cur, *f_kbd[4];
static GtkWidget *f_perf_spin, *f_perf_act, *f_perf_ac, *f_perf_bat;
static GtkWidget *f_perf_note;
static gboolean   s_perf_can_q = TRUE, s_perf_can_b = TRUE, s_perf_can_p = TRUE;
static gint       s_perf_jobs = 0;   /* in-flight profile jobs          */
/* CPU priority selector on the GPU page: the very same firmware profile,
 * so both pages are driven by one state and one job counter. */
static GtkWidget *f_cpu_q, *f_cpu_b, *f_cpu_p;
static GtkWidget *f_cpu_spin, *f_cpu_act;

/* defined with the perf page below, used by the GPU page's CPU selector */
static void prof_caps_update (void);
static void perf_cb (GtkCheckButton *b, gpointer idx);
/* settings page */
static GtkWidget *f_helper;
static GtkWidget *f_agent;
/* support page */
/* ------------------------------------------------ helpers ------------
 * Thin local aliases over the reusable MyASUS UI kit (ui/mcui.h) — the
 * library owns the widget construction and the CSS-class contract. */
static GtkWidget *
w_lbl (const gchar *text, const gchar *cls, int xalign)
{
  return mc_label (text, cls, xalign);
}

static GtkWidget *
w_row (const gchar *title, GtkWidget **out_val)
{
  return mc_row (title, out_val);
}

static GtkWidget *
w_picard (const gchar *title)
{
  return mc_panel (title);
}

/* --- MyASUS-style 3-column setting block: icon | text | controls ------- */
static GtkWidget *
w_feat (const gchar *icon, const gchar *title, const gchar *desc,
        GtkWidget **out_ctl)
{
  return mc_feature (icon, title, desc, out_ctl);
}


/* MyASUS pages open with an uppercase group label above the cards */
static GtkWidget *
w_page_titled (GtkWidget *child, AccStr group)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_box_append (GTK_BOX (box), mc_group (acc_tr (group)));
  gtk_box_append (GTK_BOX (box), child);
  return mc_page (box);
}

static void
w_done (gboolean ok)
{
  acc_ui_toast (acc_tr (ok ? ACC_T_WROK : ACC_T_WRERR));
}

/* Battery writes have their own failure messages. The generic toast hid
 * whether the user dismissed polkit, the firmware refused the value, or the
 * interface is read-only. The exact helper/pkexec stderr is kept in
 * acc_ctl_last_error() and logged for diagnosis. */
static void
battery_done (gboolean ok, gboolean policy)
{
  if (ok)
    {
      acc_ui_toast (acc_tr (ACC_T_WROK));
      return;
    }

  gint code = acc_ctl_last_exit ();
  const gchar *e = acc_ctl_last_error ();
  if (e && *e)
    g_printerr ("battery %s: %s (exit %d)\n",
                policy ? "charging policy" : "charge limit", e, code);

  if (code == 126)
    acc_ui_toast (acc_tr (ACC_T_ERR_AUTH));
  else if (code == 127)
    acc_ui_toast (acc_tr (ACC_T_BAT_AUTH_FAIL));
  else if (code == 4)
    acc_ui_toast (acc_tr (ACC_T_BAT_ERR_FW));
  else if (code == 1 && e && strstr (e, "not installed"))
    acc_ui_toast (acc_tr (ACC_T_BAT_HELPER_FAIL));
  else if (code == 1)
    acc_ui_toast (acc_tr (ACC_T_BAT_RO));
  else if (code == 2 || code < 0)
    acc_ui_toast (acc_tr (ACC_T_BAT_HELPER_FAIL));
  else
    acc_ui_toast (acc_tr (ACC_T_WRERR));
}

/* --- busy indicator for the async apply jobs -------------------------
 * The hardware write runs on a short g_timeout so GTK can paint this
 * spinner first; the job stops it when the service answered. */
static void
w_busy (GtkWidget *spin, gboolean on)
{
  if (!spin)
    return;
  if (on)
    gtk_spinner_start (GTK_SPINNER (spin));
  else
    gtk_spinner_stop (GTK_SPINNER (spin));
  gtk_widget_set_visible (spin, on);
}

static GtkWidget *
w_spin (void)
{
  GtkWidget *s = gtk_spinner_new ();
  gtk_widget_set_valign (s, GTK_ALIGN_CENTER);
  gtk_widget_set_visible (s, FALSE);
  return s;
}

/* helpers around stored ring pointers */
static void
w_ring_big (AccRing *r, const gchar *s)
{
  if (r)
    acc_ring_set_big (r, s);
}

static void
w_ring_val (AccRing *r, gdouble v)
{
  if (r)
    acc_ring_set_value (r, v);
}

/* touchpad on/off — through the desktop's own setting */
static void
touchpad_cb (GtkSwitch *sw, GParamSpec *ps, gpointer u)
{
  (void) ps;
  (void) u;
  acc_touchpad_set (gtk_switch_get_active (sw));
}

/* eye-care toggle — DE-aware: GNOME night-light or KDE Night Color */
static void
eyecare_cb (GtkSwitch *sw, GParamSpec *ps, gpointer u)
{
  (void) ps;
  (void) u;
  acc_nightlight_set (gtk_switch_get_active (sw));
}

/* the night light's colour temperature, in Kelvin */
static void
nl_temp_cb (GtkRange *rng, gpointer label)
{
  gint kelvin = (gint) gtk_range_get_value (rng);
  if (!acc_nightlight_write_temperature ((guint) kelvin))
    return;
  if (label)
    gtk_label_set_text (GTK_LABEL (label), g_strdup_printf ("%d K", kelvin));
}

/* E-Reading: render the whole app window in grayscale (MyASUS Splendid
 * "E-Reading" mode) and remember the choice across launches. */
static void
eread_cb (GtkSwitch *sw, GParamSpec *ps, gpointer u)
{
  (void) ps;
  (void) u;
  gboolean on = gtk_switch_get_active (sw);
  mc_gray_set (on);
  acc_theme_save_gray (on);
}

/* ------------------------------------------------ battery page ------- */

/* Re-gate the radios: enabled only for a writable firmware interface and
 * only while no write is in flight (the polkit dialog freezes the loop, so
 * a second click must be impossible even before it returns). */
static void
bat_lock (gboolean on)
{
  if (f_lim_life)
    {
      gtk_widget_set_sensitive (f_lim_life, on && s_bat_lim_w);
      gtk_widget_set_sensitive (f_lim_bal,  on && s_bat_lim_w);
      gtk_widget_set_sensitive (f_lim_full, on && s_bat_lim_w);
    }
  if (f_pol_std)
    {
      gtk_widget_set_sensitive (f_pol_std, on && s_bat_pol_w);
      gtk_widget_set_sensitive (f_pol_bal, on && s_bat_pol_w);
      gtk_widget_set_sensitive (f_pol_max, on && s_bat_pol_w);
    }
}

/* Charge-limit and charging-policy writes follow the same deferred job
 * pattern as the GPU and performance controls: paint the spinner first,
 * run the (blocking, possibly polkit-prompting) helper call, then report
 * and re-read the hardware. */
typedef struct { gint value; gboolean policy; } BatJob;

/* One place that ends a battery job: clear the spinner, unlock the radios
 * and re-read the hardware. Refresh also consults s_bat_jobs, so a stale
 * frame can never leave the page "busy" or dimmed after the job is done. */
static void
bat_job_end (void)
{
  if (s_bat_jobs > 0)
    s_bat_jobs--;
  if (s_bat_jobs == 0)
    {
      w_busy (f_bat_spin, FALSE);
      bat_lock (TRUE);
    }
  acc_page_refresh (NULL);
}

static gboolean
bat_apply_job (gpointer data)
{
  BatJob *j = (BatJob *) data;
  battery_done (j->policy ? acc_ctl_set_charge_mode (j->value)
                          : acc_ctl_set_charge (j->value),
                j->policy);
  bat_job_end ();
  g_free (j);
  return G_SOURCE_REMOVE;
}

static void
bat_start_job (gint value, gboolean policy)
{
  s_bat_jobs++;
  bat_lock (FALSE);
  w_busy (f_bat_spin, TRUE);
  BatJob *j = g_new0 (BatJob, 1);
  j->value = value;
  j->policy = policy;
  g_timeout_add (80, bat_apply_job, j);
}

static void
limit_cb (GtkCheckButton *b, gpointer pct){
  if (s_sync || !gtk_check_button_get_active (b))
    return;
  bat_start_job ((int) (gintptr) pct, FALSE);
}

/* charging policy: the same verified helper path as the charge limit */
static void
policy_cb (GtkCheckButton *b, gpointer mode)
{
  if (s_sync || !gtk_check_button_get_active (b))
    return;
  bat_start_job ((int) (gintptr) mode, TRUE);
}

GtkWidget *
acc_page_bat (AccUI *u)
{
  (void) u;
  GtkWidget *c = w_picard (acc_tr (ACC_T_PG_BAT));
  GtkWidget *li = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  f_bat_ring = ACC_RING (acc_ring_new (acc_theme_col_accent ()));
  gtk_widget_set_size_request (GTK_WIDGET (f_bat_ring), 108, 108);
  gtk_box_append (GTK_BOX (top), GTK_WIDGET (f_bat_ring));

  GtkWidget *right = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_valign (right, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (right), w_row (acc_tr (ACC_T_STATUS), &f_bat_status));
  gtk_box_append (GTK_BOX (right), w_row (acc_tr (ACC_T_BAT_NOW), &f_bat_whnow));
  gtk_box_append (GTK_BOX (right), w_row (acc_tr (ACC_T_BAT_FULL), &f_bat_whf));
  gtk_box_append (GTK_BOX (right), w_row (acc_tr (ACC_T_BAT_CYCLES), &f_bat_cyc));
  gtk_box_append (GTK_BOX (right),
                  w_row (acc_tr (ACC_T_BAT_HEALTH), &f_bat_health));
  gtk_box_append (GTK_BOX (top), right);
  gtk_box_append (GTK_BOX (li), top);

  /* Battery-Care-style block: icon + description left, controls right */
  GtkWidget *care = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  {
    GtkWidget *cim = gtk_image_new_from_icon_name ("battery-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (cim), 40);
    gtk_widget_add_css_class (cim, "cardicon");
    gtk_widget_set_valign (cim, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (care), cim);
  }
  {
    GtkWidget *cd = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append (GTK_BOX (cd), w_lbl (acc_tr (ACC_T_CARE), "cardtitle", 0));
    GtkWidget *csub = w_lbl (acc_tr (ACC_T_CARE_SUB), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (csub), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (csub), 24);
    gtk_box_append (GTK_BOX (cd), csub);
    gtk_widget_set_valign (cd, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (care), cd);
  }
  {
    GtkWidget *ctl = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand (ctl, TRUE);
    GtkWidget *setrow = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *setlbl = w_lbl (acc_tr (ACC_T_LIMIT_SET), "dim", 0);
    gtk_widget_set_hexpand (setlbl, TRUE);
    gtk_box_append (GTK_BOX (setrow), setlbl);
    f_bat_spin = w_spin ();
    gtk_box_append (GTK_BOX (setrow), f_bat_spin);
    gtk_box_append (GTK_BOX (ctl), setrow);
    GtkWidget *limrow = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous (GTK_BOX (limrow), TRUE);
    f_lim_life = gtk_check_button_new_with_label (acc_tr (ACC_T_LIMIT_LIFE));
    f_lim_bal  = gtk_check_button_new_with_label (acc_tr (ACC_T_LIMIT_BAL));
    f_lim_full = gtk_check_button_new_with_label (acc_tr (ACC_T_LIMIT_FULL));
    gtk_check_button_set_group (GTK_CHECK_BUTTON (f_lim_bal),
                                GTK_CHECK_BUTTON (f_lim_life));
    gtk_check_button_set_group (GTK_CHECK_BUTTON (f_lim_full),
                                GTK_CHECK_BUTTON (f_lim_life));
    g_signal_connect (f_lim_life, "toggled", G_CALLBACK (limit_cb),
                      (gpointer) (gintptr) 60);
    g_signal_connect (f_lim_bal,  "toggled", G_CALLBACK (limit_cb),
                      (gpointer) (gintptr) 80);
    g_signal_connect (f_lim_full, "toggled", G_CALLBACK (limit_cb),
                      (gpointer) (gintptr) 100);
    gtk_widget_add_css_class (f_lim_life, "optcard");
    gtk_widget_add_css_class (f_lim_bal,  "optcard");
    gtk_widget_add_css_class (f_lim_full, "optcard");
    gtk_box_append (GTK_BOX (limrow), f_lim_life);
    gtk_box_append (GTK_BOX (limrow), f_lim_bal);
    gtk_box_append (GTK_BOX (limrow), f_lim_full);
    gtk_widget_set_valign (f_lim_life, GTK_ALIGN_CENTER);
    gtk_widget_set_valign (f_lim_bal,  GTK_ALIGN_CENTER);
    gtk_widget_set_valign (f_lim_full, GTK_ALIGN_CENTER);
    /* gate on the EC file (name varies by kernel): no file or a 0444
     * attribute → no write, so no clickable card */
    gboolean any_readonly = FALSE;
    gchar *limf = acc_dev_charge_limit_file ();
    s_bat_lim_w = limf && acc_dev_file_root_writable (limf);
    if (!s_bat_lim_w)
      any_readonly = limf != NULL;
    g_free (limf);
    gtk_box_append (GTK_BOX (ctl), limrow);
    gtk_box_append (GTK_BOX (ctl), w_row (acc_tr (ACC_T_LIMIT_CUR), &f_bat_limit));
    gtk_box_append (GTK_BOX (ctl), w_row (acc_tr (ACC_T_CHG_POL), &f_bat_pol));

    /* charging policy: a real control where the firmware exposes it */
    GtkWidget *prow = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous (GTK_BOX (prow), TRUE);
    f_pol_std = gtk_check_button_new_with_label (acc_tr (ACC_T_POL_STD));
    f_pol_bal = gtk_check_button_new_with_label (acc_tr (ACC_T_POL_BAL));
    f_pol_max = gtk_check_button_new_with_label (acc_tr (ACC_T_POL_MAX));
    gtk_check_button_set_group (GTK_CHECK_BUTTON (f_pol_bal),
                                GTK_CHECK_BUTTON (f_pol_std));
    gtk_check_button_set_group (GTK_CHECK_BUTTON (f_pol_max),
                                GTK_CHECK_BUTTON (f_pol_std));
    g_signal_connect (f_pol_std, "toggled", G_CALLBACK (policy_cb),
                      GINT_TO_POINTER (0));
    g_signal_connect (f_pol_bal, "toggled", G_CALLBACK (policy_cb),
                      GINT_TO_POINTER (1));
    g_signal_connect (f_pol_max, "toggled", G_CALLBACK (policy_cb),
                      GINT_TO_POINTER (2));
    GtkWidget *pbtn[] = { f_pol_std, f_pol_bal, f_pol_max };
    for (guint i = 0; i < G_N_ELEMENTS (pbtn); i++)
      {
        gtk_widget_add_css_class (pbtn[i], "optcard");
        gtk_widget_set_valign (pbtn[i], GTK_ALIGN_CENTER);
        gtk_box_append (GTK_BOX (prow), pbtn[i]);
      }
    gchar *polf = acc_dev_wmi_file ("charge_mode");
    s_bat_pol_w = polf && acc_dev_file_root_writable (polf);
    if (!s_bat_pol_w)
      any_readonly = any_readonly || polf != NULL;
    g_free (polf);
    /* one gate for both groups: writable firmware and no job in flight */
    bat_lock (s_bat_jobs == 0);
    gtk_box_append (GTK_BOX (ctl), prow);
    if (any_readonly)
      gtk_box_append (GTK_BOX (ctl),
                      w_lbl (acc_tr (ACC_T_BAT_RO), "foot", 0));
    gtk_box_append (GTK_BOX (care), ctl);
  }
  gtk_box_append (GTK_BOX (li), care);

  gtk_box_append (GTK_BOX (li), w_lbl (acc_tr (ACC_T_LIMIT_HINT), "foot", 0));
  gtk_box_append (GTK_BOX (li), acc_battery_center_card ());
  gtk_box_append (GTK_BOX (c), li);
  return w_page_titled (c, ACC_T_NAV_FANS);
}

/* ------------------------------------------------ gpu page ----------- */

/* Hybrid/Ultimate move the firmware MUX. Integrated (iGPU only) needs a
 * firmware dGPU power switch that this firmware does not have, so its card
 * is shown disabled with the reason (see control/gfx.h). */
static void
gpu_radios_sensitive (gboolean on)
{
  if (f_gpu_hybrid)
    gtk_widget_set_sensitive (f_gpu_hybrid, on && s_gpu_can_hybrid);
  if (f_gpu_ult)
    gtk_widget_set_sensitive (f_gpu_ult, on && s_gpu_can_ultimate);
  if (f_gpu_eco)
    gtk_widget_set_sensitive (f_gpu_eco, FALSE);
}

/* job modes are the two MUX values */
enum { GPU_JOB_ULT = 0, GPU_JOB_HYBRID = 1 };

typedef struct { gint mode; } GpuJob;

/* One place that ends a MUX job: clear the spinner, unlock the radios and
 * re-read the hardware. Refreshes also consult s_gpu_jobs, so a stale
 * frame can never leave the page "busy" or dimmed after the job is done. */
static void
gpu_job_end (void)
{
  if (s_gpu_jobs > 0)
    s_gpu_jobs--;
  if (s_gpu_jobs == 0)
    {
      w_busy (f_gpu_spin, FALSE);
      gpu_radios_sensitive (TRUE);
    }
  acc_page_refresh (NULL);
}

static const gchar *
mux_name (gint mode)
{
  return acc_tr (mode == 0 ? ACC_T_GPU_ULT : ACC_T_GPU_HYBRID);
}

static void
gpu_toast_fmt (AccStr fmt, gint mode)
{
  gchar *t = g_strdup_printf (acc_tr (fmt), mux_name (mode));
  acc_ui_toast (t);
  g_free (t);
}

static gboolean
gpu_apply_job (gpointer data)
{
  GpuJob *j = (GpuJob *) data;
  gint mode = j->mode;
  gchar *svc_err = NULL;
  /* a new request replaces whatever the last boot reported */
  s_mux_result = ACC_MUXREQ_NONE;

  /* 1) the firmware write itself, through the whitelisted polkit helper.
   *    The firmware applies it at the next boot; on this laptop it is the
   *    path that actually switches. Exit 0 = confirmed (value or
   *    pending_reboot), 5 = written but unconfirmed, 4 = refused. */
  gboolean tried = acc_ctl_available () && !acc_ctl_helper_stale ();
  gboolean ok = tried && acc_ctl_set_gpu_mux (mode);
  gint c = tried ? acc_ctl_last_exit () : -1;

  if (ok || c == 5)
    {
      /* do NOT also queue it in asusd: a second write of the same value
       * at shutdown is refused (-EIO) and only produces an error */
      acc_muxreq_record (mode, FALSE);
      gpu_toast_fmt (ok ? ACC_T_MUX_ACCEPTED : ACC_T_MUX_UNCONFIRMED, mode);
      goto out;
    }
  if (c == 127 || c == 126)              /* polkit prompt dismissed */
    {
      acc_ui_toast (acc_tr (ACC_T_ERR_AUTH));
      goto out;
    }

  /* 2) the firmware refused the write now. asusd can queue it for
   *    shutdown, after the NVIDIA stack is unloaded. Never on battery:
   *    the EC refuses it there too. */
  if (c == 4 && !acc_dev_on_ac ())
    {
      acc_ui_toast (acc_tr (ACC_T_GPU_AC));
      goto out;
    }
  if (c == 4 && acc_asusd_available ()
      && acc_asusd_set_gpu_mux (mode, &svc_err))
    {
      acc_muxreq_record (mode, TRUE);
      acc_ui_toast (acc_tr (ACC_T_MUX_QUEUE_WARN));
      goto out;
    }

  acc_ui_toast (acc_tr (svc_err ? ACC_T_ERR_SERVICE : ACC_T_ERR_FW));

out:
  g_free (svc_err);
  gpu_job_end ();
  g_free (j);
  return G_SOURCE_REMOVE;
}

static void
gpu_start_job (gint mode)
{
  s_gpu_jobs++;
  gpu_radios_sensitive (FALSE);
  w_busy (f_gpu_spin, TRUE);
  GpuJob *j = g_new0 (GpuJob, 1);
  j->mode = mode;
  g_timeout_add (80, gpu_apply_job, j);
}

/* Cancel a switch that waits for the restart.
 * - asusd queue: asusd has no "clear" call; queueing the live mode makes
 *   the shutdown write a no-op request and QueuedGpuValue == CurrentValue.
 * - direct write: write the live mode back through the helper, which the
 *   firmware accepts like any other MUX write. */
static gboolean
gpu_cancel_job (gpointer data)
{
  (void) data;
  AsusdGpuState gs;
  gboolean ok = FALSE;

  if (acc_asusd_gpu (&gs) && gs.queued >= 0 && gs.queued != gs.current
      && gs.current >= 0)
    ok = acc_asusd_set_gpu_mux (gs.current, NULL);
  else if (s_gpu_live == 0 || s_gpu_live == 1)
    ok = acc_ctl_set_gpu_mux (s_gpu_live) || acc_ctl_last_exit () == 5;

  if (ok)
    acc_muxreq_clear ();
  acc_ui_toast (acc_tr (ok ? ACC_T_GPU_CANCEL_OK : ACC_T_ERR_SERVICE));
  gpu_job_end ();
  return G_SOURCE_REMOVE;
}

static void
gpu_cancel_cb (GtkButton *b, gpointer data)
{
  (void) b;
  (void) data;
  s_gpu_jobs++;
  gpu_radios_sensitive (FALSE);
  w_busy (f_gpu_spin, TRUE);
  g_timeout_add (80, gpu_cancel_job, NULL);
}

/* Ultimate rewires the internal panel: ask first. data = job mode. */
static void
gpu_confirm_cb (GObject *src, GAsyncResult *res, gpointer data)
{
  GError *e = NULL;
  int choice = gtk_alert_dialog_choose_finish (GTK_ALERT_DIALOG (src),
                                               res, &e);
  if (e || choice != 0)
    {
      g_clear_error (&e);
      acc_page_refresh (NULL);   /* snap the radio back to the real mode */
      return;
    }
  gpu_start_job (GPOINTER_TO_INT (data));
}

static void
gpu_mode_cb (GtkCheckButton *b, gpointer data)
{
  if (s_sync || !gtk_check_button_get_active (b))
    return;

  gint mode = GPOINTER_TO_INT (data);

  /* an old helper cannot report an accepted MUX write: say so */
  if (acc_ctl_helper_stale ())
    {
      acc_ui_toast (acc_tr (ACC_T_HELPER_STALE));
      acc_page_refresh (NULL);
      return;
    }

  if (mode == GPU_JOB_HYBRID)    /* the safe direction, no dialog */
    {
      gpu_start_job (GPU_JOB_HYBRID);
      return;
    }

  GtkAlertDialog *d = gtk_alert_dialog_new ("%s",
                                            acc_tr (ACC_T_GPU_SWITCH_T));
  const gchar *btns[] = { acc_tr (ACC_T_SWITCH),
                          acc_tr (ACC_T_CANCEL), NULL };
  gtk_alert_dialog_set_buttons (d, btns);
  gtk_alert_dialog_set_cancel_button (d, 1);
  gtk_alert_dialog_set_default_button (d, 1);
  gtk_alert_dialog_set_detail (d, acc_tr (ACC_T_GPU_SWITCH_B));
  gtk_alert_dialog_choose (d, GTK_WINDOW (acc_ui_root ()), NULL,
                           gpu_confirm_cb, GINT_TO_POINTER (mode));
  g_object_unref (d);
}

GtkWidget *
acc_page_gpu (AccUI *u)
{
  (void) u;
  GtkWidget *c = w_picard (acc_tr (ACC_T_PG_GPU));
  GtkWidget *li = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  /* GPU-mode block: icon + description left, live state + controls right */
  GtkWidget *gr0 = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  {
    GtkWidget *cim = gtk_image_new_from_icon_name
      ("video-display-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (cim), 40);
    gtk_widget_add_css_class (cim, "cardicon");
    gtk_widget_set_valign (cim, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (gr0), cim);
  }
  {
    GtkWidget *cd = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append (GTK_BOX (cd),
                    w_lbl (acc_tr (ACC_T_GPU_MODE), "cardtitle", 0));
    GtkWidget *csub = w_lbl (acc_tr (ACC_T_GPU_HINT), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (csub), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (csub), 24);
    gtk_box_append (GTK_BOX (cd), csub);
    GtkWidget *note = w_lbl (acc_tr (ACC_T_GPU_NS_HINT), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (note), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (note), 24);
    gtk_box_append (GTK_BOX (cd), note);
    gtk_widget_set_valign (cd, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (gr0), cd);
  }
  {
    GtkWidget *ctl = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand (ctl, TRUE);

    /* hardware name + live/queued pill + busy indicator */
    GtkWidget *nrow = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    f_gpu_name = w_lbl ("—", "cardtitle", 0);
    gtk_widget_set_hexpand (f_gpu_name, TRUE);
    f_gpu_pill = w_lbl ("", "pill", 0);
    gtk_widget_set_visible (f_gpu_pill, FALSE);
    f_gpu_spin = w_spin ();
    gtk_box_append (GTK_BOX (nrow), f_gpu_name);
    gtk_box_append (GTK_BOX (nrow), f_gpu_pill);
    gtk_box_append (GTK_BOX (nrow), f_gpu_spin);
    gtk_box_append (GTK_BOX (ctl), nrow);

    gtk_box_append (GTK_BOX (ctl),
                    w_row (acc_tr (ACC_T_GPU_DRV), &f_gpu_drv));
    gtk_box_append (GTK_BOX (ctl),
                    w_row (acc_tr (ACC_T_GPU_NOW), &f_gpu_now));

    f_gpu_hybrid = gtk_check_button_new_with_label (acc_tr (ACC_T_GPU_HYBRID));
    f_gpu_ult    = gtk_check_button_new_with_label (acc_tr (ACC_T_GPU_ULT));
    f_gpu_eco    = gtk_check_button_new_with_label (acc_tr (ACC_T_GPU_ECO));
    gtk_check_button_set_group (GTK_CHECK_BUTTON (f_gpu_ult),
                                GTK_CHECK_BUTTON (f_gpu_hybrid));
    gtk_check_button_set_group (GTK_CHECK_BUTTON (f_gpu_eco),
                                GTK_CHECK_BUTTON (f_gpu_hybrid));
    g_signal_connect (f_gpu_hybrid, "toggled", G_CALLBACK (gpu_mode_cb),
                      GINT_TO_POINTER (1));
    g_signal_connect (f_gpu_ult,    "toggled", G_CALLBACK (gpu_mode_cb),
                      GINT_TO_POINTER (GPU_JOB_ULT));
    /* Integrated has no handler: it is never offered (see gfx.h) */
    GtkWidget *gr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous (GTK_BOX (gr), TRUE);
    gtk_widget_add_css_class (f_gpu_hybrid, "optcard");
    gtk_widget_add_css_class (f_gpu_ult,    "optcard");
    gtk_widget_add_css_class (f_gpu_eco,    "optcard");
    gtk_widget_set_valign (f_gpu_hybrid, GTK_ALIGN_CENTER);
    gtk_widget_set_valign (f_gpu_ult,    GTK_ALIGN_CENTER);
    gtk_widget_set_valign (f_gpu_eco,    GTK_ALIGN_CENTER);
    gtk_box_append (GTK_BOX (gr), f_gpu_hybrid);
    gtk_box_append (GTK_BOX (gr), f_gpu_ult);
    gtk_box_append (GTK_BOX (gr), f_gpu_eco);

    /* no MUX node → the two real modes cannot work, so show them disabled */
    gchar *muxf = acc_dev_wmi_file ("gpu_mux_mode");
    s_gpu_can_hybrid = s_gpu_can_ultimate = (muxf != NULL);
    g_free (muxf);
    gtk_box_append (GTK_BOX (ctl), gr);

    /* the refresh fills in why Integrated is (not) available */
    f_gpu_eco_note = w_lbl (acc_tr (ACC_T_IGPU_WHY), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (f_gpu_eco_note), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (f_gpu_eco_note), 30);
    gtk_box_append (GTK_BOX (ctl), f_gpu_eco_note);
    gtk_box_append (GTK_BOX (ctl), w_row (acc_tr (ACC_T_DGPU_PM), &f_gpu_pm));

    /* CPU priority: exactly the same three firmware profiles as the
     * Power & Performance page, beside the MUX switch. One live state,
     * one job counter, so changing it on either page updates both. */
    prof_caps_update ();
    {
      GtkWidget *pr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
      gtk_widget_add_css_class (pr, "prio");
      gtk_box_append (GTK_BOX (pr),
                      w_lbl (acc_tr (ACC_T_CPU_PRIO), "dim", 0));
      f_cpu_act = w_lbl ("—", "val", 1);
      gtk_box_append (GTK_BOX (pr), f_cpu_act);
      f_cpu_spin = w_spin ();
      gtk_box_append (GTK_BOX (pr), f_cpu_spin);
      gtk_box_append (GTK_BOX (pr), mc_spacer ());

      f_cpu_q = gtk_check_button_new_with_label (acc_tr (ACC_T_PERF_QUIET));
      f_cpu_b = gtk_check_button_new_with_label (acc_tr (ACC_T_PERF_BAL));
      f_cpu_p = gtk_check_button_new_with_label (acc_tr (ACC_T_PERF_BOOST));
      gtk_check_button_set_group (GTK_CHECK_BUTTON (f_cpu_b),
                                  GTK_CHECK_BUTTON (f_cpu_q));
      gtk_check_button_set_group (GTK_CHECK_BUTTON (f_cpu_p),
                                  GTK_CHECK_BUTTON (f_cpu_q));
      g_signal_connect (f_cpu_q, "toggled", G_CALLBACK (perf_cb),
                        GINT_TO_POINTER (ACC_PROF_QUIET));
      g_signal_connect (f_cpu_b, "toggled", G_CALLBACK (perf_cb),
                        GINT_TO_POINTER (ACC_PROF_BALANCED));
      g_signal_connect (f_cpu_p, "toggled", G_CALLBACK (perf_cb),
                        GINT_TO_POINTER (ACC_PROF_PERFORMANCE));
      GtkWidget *pbtn[] = { f_cpu_q, f_cpu_b, f_cpu_p };
      for (guint i = 0; i < G_N_ELEMENTS (pbtn); i++)
        {
          gtk_widget_add_css_class (pbtn[i], "optcard");
          gtk_widget_add_css_class (pbtn[i], "compact");
          gtk_widget_set_valign (pbtn[i], GTK_ALIGN_CENTER);
          gtk_box_append (GTK_BOX (pr), pbtn[i]);
        }

      /* no advertised profile at all → hide the block instead of showing
       * three dead buttons */
      gboolean any = s_perf_can_q || s_perf_can_b || s_perf_can_p;
      gtk_widget_set_visible (pr, any);
      gtk_box_append (GTK_BOX (ctl), pr);

      GtkWidget *ph = w_lbl (acc_tr (ACC_T_CPU_PRIO_HINT), "foot", 0);
      gtk_label_set_wrap (GTK_LABEL (ph), TRUE);
      gtk_label_set_width_chars (GTK_LABEL (ph), 40);
      gtk_widget_set_visible (ph, any);
      gtk_box_append (GTK_BOX (ctl), ph);
    }

    /* queued / restart notice: never claim a mode is live before it is.
     * Blue = informational (queued, needs a restart), amber = the user has
     * to act before the change can happen. */
    f_gpu_notice = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class (f_gpu_notice, "notice");
    gtk_widget_set_visible (f_gpu_notice, FALSE);
    f_gpu_notice_t = w_lbl ("", "noticehead", 0);
    gtk_label_set_wrap (GTK_LABEL (f_gpu_notice_t), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (f_gpu_notice_t), 32);
    f_gpu_notice_b = w_lbl ("", "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (f_gpu_notice_b), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (f_gpu_notice_b), 32);
    f_gpu_cancel = gtk_button_new_with_label (acc_tr (ACC_T_GPU_CANCEL_Q));
    gtk_widget_add_css_class (f_gpu_cancel, "actionbtn");
    gtk_widget_set_halign (f_gpu_cancel, GTK_ALIGN_START);
    gtk_widget_set_visible (f_gpu_cancel, FALSE);
    g_signal_connect (f_gpu_cancel, "clicked", G_CALLBACK (gpu_cancel_cb),
                      NULL);
    gtk_box_append (GTK_BOX (f_gpu_notice), f_gpu_notice_t);
    gtk_box_append (GTK_BOX (f_gpu_notice), f_gpu_notice_b);
    gtk_box_append (GTK_BOX (f_gpu_notice), f_gpu_cancel);
    gtk_box_append (GTK_BOX (ctl), f_gpu_notice);

    gpu_radios_sensitive (TRUE);
    gtk_box_append (GTK_BOX (gr0), ctl);
  }
  gtk_box_append (GTK_BOX (li), gr0);
  gtk_box_append (GTK_BOX (li), acc_gpu_manage_card ());

  /* read-only telemetry; each row is "—" when the tool cannot read it */
  f_gpu_bar = gtk_progress_bar_new ();
  gtk_widget_set_size_request (f_gpu_bar, 240, 6);
  gtk_widget_set_halign (f_gpu_bar, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (li), w_row (acc_tr (ACC_T_GPU_UTIL), &f_gpu_util));
  gtk_box_append (GTK_BOX (li), f_gpu_bar);
  gtk_box_append (GTK_BOX (li), w_row (acc_tr (ACC_T_GPU_VRAM), &f_gpu_vram));
  gtk_box_append (GTK_BOX (li), w_row (acc_tr (ACC_T_GPU_TEMP), &f_gpu_temp));
  gtk_box_append (GTK_BOX (li), w_row (acc_tr (ACC_T_GPU_POWER), &f_gpu_power));
  gtk_box_append (GTK_BOX (li), w_row (acc_tr (ACC_T_GPU_OUT), &f_gpu_out));
  gtk_box_append (GTK_BOX (li), acc_gpu_center_card ());
  gtk_box_append (GTK_BOX (c), li);
  return w_page_titled (c, ACC_T_NAV_GPU);
}

/* ------------------------------------------------ display page ------- */
/* the normal hardware backlight, on its own */
static void
bl_cb (GtkRange *rng)
{
  if (s_sync)
    return;
  s_bl_touch = g_get_monotonic_time () / 1000;
  acc_backlight_set (gtk_range_get_value (rng));
}

GtkWidget *
acc_page_disp (AccUI *u)
{
  (void) u;
  GtkWidget *c = w_picard (acc_tr (ACC_T_PG_DISP));
  GtkWidget *li = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  GtkWidget *block = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  {
    GtkWidget *cim = gtk_image_new_from_icon_name
      ("display-brightness-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (cim), 40);
    gtk_widget_add_css_class (cim, "cardicon");
    gtk_widget_set_valign (cim, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (block), cim);
  }
  {
    GtkWidget *cd = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append (GTK_BOX (cd),
                    w_lbl (acc_tr (ACC_T_PG_DISP), "cardtitle", 0));
    gtk_widget_set_valign (cd, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (block), cd);
  }
  {
    GtkWidget *ctl = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand (ctl, TRUE);
    gtk_box_append (GTK_BOX (ctl),
                    w_row (acc_tr (ACC_T_DISPLAY_SET), &f_dsp_res));
    gtk_box_append (GTK_BOX (ctl), w_row ("Model", &f_dsp_model));
    gtk_box_append (GTK_BOX (ctl), mc_group (acc_tr (ACC_T_HW_DISPLAY)));
    f_dsp_outputs = gtk_box_new (GTK_ORIENTATION_VERTICAL, 3);
    gtk_box_append (GTK_BOX (ctl), f_dsp_outputs);

    /* the normal hardware backlight */
    GtkWidget *bl = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    /* both slider labels share one width so the two tracks line up */
    GtkWidget *bl_l = w_lbl (acc_tr (ACC_T_HWRO), "dim", 0);
    gtk_label_set_width_chars (GTK_LABEL (bl_l), 16);
    gtk_box_append (GTK_BOX (bl), bl_l);
    f_bl_slider = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL,
                                            (gdouble) 1, (gdouble) 100, 1);
    gtk_scale_set_draw_value (GTK_SCALE (f_bl_slider), FALSE);
    gtk_widget_set_hexpand (f_bl_slider, TRUE);
    f_bl_pct = w_lbl ("—", "val", 1);
    gtk_box_append (GTK_BOX (bl), f_bl_slider);
    gtk_box_append (GTK_BOX (bl), f_bl_pct);
    gtk_box_append (GTK_BOX (ctl), bl);
    gdouble blv = acc_backlight_get ();
    if (blv >= 0)
      {
        gtk_range_set_value (GTK_RANGE (f_bl_slider), blv);
        g_signal_connect (f_bl_slider, "value-changed",
                          G_CALLBACK (bl_cb), NULL);
      }
    else
      gtk_widget_set_sensitive (f_bl_slider, FALSE);

    gtk_box_append (GTK_BOX (block), ctl);
  }
  gtk_box_append (GTK_BOX (li), block);

  /* Eye-care block — MyASUS "Splendid / Eye Care" equivalent, mapped to
   * GNOME's night-light so the toggle does something real. */
  {
    GtkWidget *ctl;
    GtkWidget *row = w_feat ("night-light-symbolic",
                             acc_tr (ACC_T_OLED_EYE),
                             acc_tr (ACC_T_OLED_HINT), &ctl);
    GtkWidget *sr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *fill = w_lbl (NULL, NULL, 0);
    gtk_widget_set_hexpand (fill, TRUE);
    GtkWidget *sw = gtk_switch_new ();
    gtk_switch_set_active (GTK_SWITCH (sw), acc_nightlight_get ());
    gtk_widget_set_valign (sw, GTK_ALIGN_CENTER);
    g_signal_connect (sw, "state-set", G_CALLBACK (eyecare_cb), NULL);
    gtk_box_append (GTK_BOX (sr), fill);
    gtk_box_append (GTK_BOX (sr), sw);
    gtk_box_append (GTK_BOX (ctl), sr);

    /* the colour temperature, where the desktop has one */
    AccNightLight nl = acc_nightlight_read ();
    if (nl.available && nl.has_temperature)
      {
        GtkWidget *tr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *tl = w_lbl (acc_tr (ACC_T_NL_TEMP), "dim", 0);
        gtk_label_set_width_chars (GTK_LABEL (tl), 16);
        gtk_box_append (GTK_BOX (tr), tl);
        GtkWidget *scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL,
                                                     1700, 4700, 50);
        gtk_scale_set_draw_value (GTK_SCALE (scale), FALSE);
        gtk_widget_set_hexpand (scale, TRUE);
        GtkWidget *tv = w_lbl ("—", "val", 1);
        gtk_box_append (GTK_BOX (tr), scale);
        gtk_box_append (GTK_BOX (tr), tv);
        gtk_range_set_value (GTK_RANGE (scale), nl.temperature);
        gtk_label_set_text (GTK_LABEL (tv),
                            g_strdup_printf ("%u K", nl.temperature));
        g_signal_connect (scale, "value-changed", G_CALLBACK (nl_temp_cb), tv);
        gtk_box_append (GTK_BOX (ctl), tr);
      }
    gtk_box_append (GTK_BOX (li), row);
  }

  /* E-Reading block — MyASUS Splendid's black-and-white mode */
  {
    GtkWidget *ctl;
    GtkWidget *row = w_feat ("applications-graphics-symbolic",
                             acc_tr (ACC_T_EREAD),
                             acc_tr (ACC_T_EREAD_SUB), &ctl);
    GtkWidget *sr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append (GTK_BOX (sr), mc_spacer ());
    GtkWidget *sw = mc_switch (acc_theme_gray_pref ());
    g_signal_connect (sw, "state-set", G_CALLBACK (eread_cb), NULL);
    gtk_box_append (GTK_BOX (sr), sw);
    gtk_box_append (GTK_BOX (ctl), sr);
    gtk_box_append (GTK_BOX (li), row);
  }

  gtk_box_append (GTK_BOX (c), li);
  return w_page_titled (c, ACC_T_GRP_AV);
}

/* ------------------------------------------------ perf page ---------- */
static const gchar *
prof_label (AccProfile p)
{
  switch (p)
    {
    case ACC_PROF_QUIET:       return acc_tr (ACC_T_PERF_QUIET);
    case ACC_PROF_BALANCED:    return acc_tr (ACC_T_PERF_BAL);
    case ACC_PROF_PERFORMANCE: return acc_tr (ACC_T_PERF_BOOST);
    case ACC_PROF_LOW_POWER:   return acc_tr (ACC_T_PROF_LOWPOWER);
    default:                   return "—";
    }
}

static void
perf_lock (gboolean on)
{
  if (f_perf_q)
    gtk_widget_set_sensitive (f_perf_q, on && s_perf_can_q);
  if (f_perf_b)
    gtk_widget_set_sensitive (f_perf_b, on && s_perf_can_b);
  if (f_perf_p)
    gtk_widget_set_sensitive (f_perf_p, on && s_perf_can_p);
  if (f_cpu_q)
    gtk_widget_set_sensitive (f_cpu_q, on && s_perf_can_q);
  if (f_cpu_b)
    gtk_widget_set_sensitive (f_cpu_b, on && s_perf_can_b);
  if (f_cpu_p)
    gtk_widget_set_sensitive (f_cpu_p, on && s_perf_can_p);
}

typedef struct { AccProfile p; } ProfJob;

static gboolean
perf_apply_job (gpointer data)
{
  ProfJob *j = (ProfJob *) data;
  /* asusd must actually expose the platform interface, not merely run:
   * on other machines it may be installed for a different subsystem */
  AsusdProfileState probe;
  gboolean asusd = acc_asusd_profiles (&probe);
  gchar *err = NULL;
  gboolean ok = FALSE;

  if (asusd)
    ok = acc_asusd_set_profile (j->p, &err);
  else
    {
      const gchar *key = acc_profile_key (j->p);
      ok = key != NULL && acc_ctl_set_perf (key);
    }

  if (ok)
    acc_ui_toast (acc_tr (ACC_T_WROK));
  else if (asusd)
    acc_ui_toast (acc_tr (ACC_T_ERR_SERVICE));
  else if (acc_ctl_last_exit () == 127)
    acc_ui_toast (acc_tr (ACC_T_ERR_AUTH));
  else
    acc_ui_toast (acc_tr (ACC_T_WRERR));

  g_free (err);
  if (s_perf_jobs > 0)
    s_perf_jobs--;
  if (s_perf_jobs == 0)
    {
      w_busy (f_perf_spin, FALSE);
      w_busy (f_cpu_spin, FALSE);
      perf_lock (TRUE);
    }
  acc_page_refresh (NULL);
  g_free (j);
  return G_SOURCE_REMOVE;
}

static void
perf_cb (GtkCheckButton *b, gpointer idx)
{
  if (s_sync || !gtk_check_button_get_active (b))
    return;

  /* paint the spinner before the (fast) service round-trip */
  s_perf_jobs++;
  perf_lock (FALSE);
  w_busy (f_perf_spin, TRUE);
  w_busy (f_cpu_spin, TRUE);
  ProfJob *j = g_new0 (ProfJob, 1);
  j->p = (AccProfile) GPOINTER_TO_INT (idx);
  g_timeout_add (80, perf_apply_job, j);
}

/* Gate the three options on what this firmware/service really advertises,
 * so a profile that would do nothing is never offered as if it worked. */
static void
prof_caps_update (void)
{
  s_perf_can_q = s_perf_can_b = s_perf_can_p = FALSE;

  AsusdProfileState ps;
  if (acc_asusd_profiles (&ps) && ps.has_choices)
    {
      s_perf_can_q = ps.choice_quiet;
      s_perf_can_b = ps.choice_balanced;
      s_perf_can_p = ps.choice_performance;
      return;
    }

  gchar *ch = acc_read_trim ("/sys/firmware/acpi/platform_profile_choices");
  if (ch && *ch)
    {
      s_perf_can_q = strstr (ch, "quiet") != NULL;
      s_perf_can_b = strstr (ch, "balanced") != NULL;
      s_perf_can_p = strstr (ch, "performance") != NULL;
    }
  g_free (ch);
}

/* One reader for both pages: captions and radios follow the LIVE profile,
 * never the last request. Works whichever page is currently built. */
static void
prof_refresh (void)
{
  AsusdProfileState ps;
  gboolean asusd = acc_asusd_profiles (&ps);
  AccProfile act = ACC_PROF_UNKNOWN;

  if (asusd)
    {
      act = ps.active;
      if (f_perf_act)
        {
          gtk_label_set_text (GTK_LABEL (f_perf_act), prof_label (ps.active));
          gtk_label_set_text (GTK_LABEL (f_perf_ac), prof_label (ps.on_ac));
          gtk_label_set_text (GTK_LABEL (f_perf_bat), prof_label (ps.on_bat));
          gtk_label_set_text (GTK_LABEL (f_perf_note),
                              acc_tr ((ps.change_on_ac && ps.change_on_bat)
                                      ? ACC_T_PROF_AUTO : ACC_T_PROF_MANUAL));
        }
      if (ps.has_choices)
        {
          s_perf_can_q = ps.choice_quiet;
          s_perf_can_b = ps.choice_balanced;
          s_perf_can_p = ps.choice_performance;
        }
    }
  else
    {
      gchar *cur = acc_read_trim ("/sys/firmware/acpi/platform_profile");
      if (g_strcmp0 (cur, "quiet") == 0)
        act = ACC_PROF_QUIET;
      else if (g_strcmp0 (cur, "balanced") == 0)
        act = ACC_PROF_BALANCED;
      else if (g_strcmp0 (cur, "performance") == 0)
        act = ACC_PROF_PERFORMANCE;
      g_free (cur);

      if (f_perf_act)
        {
          gtk_label_set_text (GTK_LABEL (f_perf_act), prof_label (act));
          gtk_label_set_text (GTK_LABEL (f_perf_ac), "—");
          gtk_label_set_text (GTK_LABEL (f_perf_bat), "—");
          gtk_label_set_text (GTK_LABEL (f_perf_note),
                              acc_tr (ACC_T_PROF_SRC_SYSFS));
        }
    }

  if (f_cpu_act)
    gtk_label_set_text (GTK_LABEL (f_cpu_act), prof_label (act));

  if (f_perf_q)
    {
      gtk_check_button_set_active (GTK_CHECK_BUTTON (f_perf_q),
                                   act == ACC_PROF_QUIET);
      gtk_check_button_set_active (GTK_CHECK_BUTTON (f_perf_b),
                                   act == ACC_PROF_BALANCED);
      gtk_check_button_set_active (GTK_CHECK_BUTTON (f_perf_p),
                                   act == ACC_PROF_PERFORMANCE);
    }
  if (f_cpu_q)
    {
      gtk_check_button_set_active (GTK_CHECK_BUTTON (f_cpu_q),
                                   act == ACC_PROF_QUIET);
      gtk_check_button_set_active (GTK_CHECK_BUTTON (f_cpu_b),
                                   act == ACC_PROF_BALANCED);
      gtk_check_button_set_active (GTK_CHECK_BUTTON (f_cpu_p),
                                   act == ACC_PROF_PERFORMANCE);
    }

  if (s_perf_jobs == 0)
    {
      w_busy (f_perf_spin, FALSE);
      w_busy (f_cpu_spin, FALSE);
      perf_lock (TRUE);
    }
}

static void
kbd_cb (GtkCheckButton *b, gpointer lvl)
{
  if (s_sync || !gtk_check_button_get_active (b))
    return;
  w_done (acc_ctl_set_kbd ((int) (gintptr) lvl));
  acc_page_refresh (NULL);
}

GtkWidget *
acc_page_perf (AccUI *u)
{
  (void) u;
  GtkWidget *c = w_picard (acc_tr (ACC_T_PERF));
  GtkWidget *li = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  {
    GtkWidget *cim = gtk_image_new_from_icon_name
      ("applications-system-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (cim), 40);
    gtk_widget_add_css_class (cim, "cardicon");
    gtk_widget_set_valign (cim, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (top), cim);
  }
  {
    GtkWidget *cd = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append (GTK_BOX (cd),
                    w_lbl (acc_tr (ACC_T_CARD_FANS), "cardtitle", 0));
    GtkWidget *csub = w_lbl (acc_tr (ACC_T_DIAG_SUB), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (csub), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (csub), 24);
    gtk_box_append (GTK_BOX (cd), csub);
    gtk_widget_set_valign (cd, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (top), cd);
  }

  GtkWidget *readings = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  gtk_widget_set_hexpand (readings, TRUE);
  f_perf_ring = ACC_RING (acc_ring_new (acc_theme_col_warn ()));
  gtk_widget_set_size_request (GTK_WIDGET (f_perf_ring), 100, 100);
  gtk_widget_set_valign (GTK_WIDGET (f_perf_ring), GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (readings), GTK_WIDGET (f_perf_ring));

  GtkWidget *right = gtk_box_new (GTK_ORIENTATION_VERTICAL, 5);
  gtk_widget_set_valign (right, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (right, TRUE);
  gtk_box_append (GTK_BOX (right), w_row (acc_tr (ACC_T_FANS_CPU), &f_fan_cpu));
  gtk_box_append (GTK_BOX (right), w_row (acc_tr (ACC_T_FANS_GPU), &f_fan_gpu));
  gtk_box_append (GTK_BOX (right), w_row (acc_tr (ACC_T_TEMP), &f_perf_temp));
  gtk_box_append (GTK_BOX (readings), right);
  gtk_box_append (GTK_BOX (top), readings);
  gtk_box_append (GTK_BOX (li), top);

  /* Power-profile block: live state, configured AC/battery profiles and
   * the three profiles the firmware really advertises. asusd owns the
   * write when it is running (it also reapplies fan curves/EPP). */
  GtkWidget *sel = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  {
    GtkWidget *cim = gtk_image_new_from_icon_name
      ("weather-windy-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (cim), 40);
    gtk_widget_add_css_class (cim, "cardicon");
    gtk_widget_set_valign (cim, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (sel), cim);
  }
  {
    GtkWidget *cd = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append (GTK_BOX (cd),
                    w_lbl (acc_tr (ACC_T_PERF), "cardtitle", 0));
    GtkWidget *csub = w_lbl (acc_tr (ACC_T_PROF_HINT), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (csub), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (csub), 24);
    gtk_box_append (GTK_BOX (cd), csub);
    GtkWidget *note = w_lbl (acc_tr (ACC_T_FAN_NOTE), "warncare", 0);
    gtk_label_set_wrap (GTK_LABEL (note), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (note), 24);
    gtk_box_append (GTK_BOX (cd), note);
    gtk_widget_set_valign (cd, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (sel), cd);
  }
  GtkWidget *selctl = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_hexpand (selctl, TRUE);
  {
    /* one "Active now" row: dim caption, spinner while a job runs, value */
    GtkWidget *hd = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append (GTK_BOX (hd), w_lbl (acc_tr (ACC_T_PROF_ACTIVE), "dim", 0));
    f_perf_spin = w_spin ();
    gtk_box_append (GTK_BOX (hd), f_perf_spin);
    f_perf_act = w_lbl ("—", "val", 1);
    gtk_widget_set_hexpand (f_perf_act, TRUE);
    gtk_box_append (GTK_BOX (hd), f_perf_act);
    gtk_box_append (GTK_BOX (selctl), hd);
  }
  gtk_box_append (GTK_BOX (selctl),
                  w_row (acc_tr (ACC_T_PROF_ON_AC), &f_perf_ac));
  gtk_box_append (GTK_BOX (selctl),
                  w_row (acc_tr (ACC_T_PROF_ON_BAT), &f_perf_bat));

  f_perf_q = gtk_check_button_new_with_label (acc_tr (ACC_T_PERF_QUIET));
  f_perf_b = gtk_check_button_new_with_label (acc_tr (ACC_T_PERF_BAL));
  f_perf_p = gtk_check_button_new_with_label (acc_tr (ACC_T_PERF_BOOST));
  gtk_check_button_set_group (GTK_CHECK_BUTTON (f_perf_b),
                              GTK_CHECK_BUTTON (f_perf_q));
  gtk_check_button_set_group (GTK_CHECK_BUTTON (f_perf_p),
                              GTK_CHECK_BUTTON (f_perf_q));
  g_signal_connect (f_perf_q, "toggled", G_CALLBACK (perf_cb),
                    GINT_TO_POINTER (ACC_PROF_QUIET));
  g_signal_connect (f_perf_b, "toggled", G_CALLBACK (perf_cb),
                    GINT_TO_POINTER (ACC_PROF_BALANCED));
  g_signal_connect (f_perf_p, "toggled", G_CALLBACK (perf_cb),
                    GINT_TO_POINTER (ACC_PROF_PERFORMANCE));
  GtkWidget *pr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_set_homogeneous (GTK_BOX (pr), TRUE);
  gtk_widget_add_css_class (f_perf_q, "optcard");
  gtk_widget_add_css_class (f_perf_b, "optcard");
  gtk_widget_add_css_class (f_perf_p, "optcard");

  /* gate on the choices the firmware/service actually advertises */
  prof_caps_update ();
  gtk_widget_set_sensitive (f_perf_q, s_perf_can_q);
  gtk_widget_set_sensitive (f_perf_b, s_perf_can_b);
  gtk_widget_set_sensitive (f_perf_p, s_perf_can_p);
  gtk_widget_set_valign (f_perf_q, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (f_perf_b, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (f_perf_p, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (pr), f_perf_q);
  gtk_box_append (GTK_BOX (pr), f_perf_b);
  gtk_box_append (GTK_BOX (pr), f_perf_p);
  gtk_box_append (GTK_BOX (selctl), pr);

  /* explains where the profile comes from and whether AC/battery switching
   * is automatic — read from asusd, never assumed */
  f_perf_note = w_lbl ("", "foot", 0);
  gtk_label_set_wrap (GTK_LABEL (f_perf_note), TRUE);
  gtk_label_set_width_chars (GTK_LABEL (f_perf_note), 30);
  gtk_box_append (GTK_BOX (selctl), f_perf_note);

  gtk_box_append (GTK_BOX (sel), selctl);
  gtk_box_append (GTK_BOX (li), sel);
  gtk_box_append (GTK_BOX (li), acc_monitor_card ());

  gtk_box_append (GTK_BOX (c), li);
  return w_page_titled (c, ACC_T_NAV_FANS);
}

/* ------------------------------------------------ keyboard page ------- */
GtkWidget *
acc_page_kbd (AccUI *u)
{
  (void) u;
  GtkWidget *c = w_picard (acc_tr (ACC_T_KBD));
  GtkWidget *li = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  /* keyboard backlight, 0..3 like the BIOS value */
  GtkWidget *kbox = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  {
    GtkWidget *cim = gtk_image_new_from_icon_name ("input-keyboard-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (cim), 40);
    gtk_widget_add_css_class (cim, "cardicon");
    gtk_widget_set_valign (cim, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (kbox), cim);
  }
  {
    GtkWidget *cd = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append (GTK_BOX (cd),
                    w_lbl (acc_tr (ACC_T_KBD), "cardtitle", 0));
    GtkWidget *csub = w_lbl (acc_tr (ACC_T_KBD_HINT), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (csub), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (csub), 24);
    gtk_box_append (GTK_BOX (cd), csub);
    gtk_widget_set_valign (cd, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (kbox), cd);
  }
  GtkWidget *kctl = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_hexpand (kctl, TRUE);
  {
    GtkWidget *kt = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    f_kbd_cur = w_lbl ("—", "val", 1);
    gtk_widget_set_hexpand (f_kbd_cur, TRUE);
    gtk_box_append (GTK_BOX (kt), w_lbl (acc_tr (ACC_T_KBD), "dim", 0));
    gtk_box_append (GTK_BOX (kt), f_kbd_cur);
    gtk_box_append (GTK_BOX (kctl), kt);
  }
  GtkWidget *krow = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_set_homogeneous (GTK_BOX (krow), TRUE);
  for (int i = 0; i < 4; i++)
    {
      if (i == 0)
        f_kbd[0] = gtk_check_button_new_with_label (acc_tr (ACC_T_KBD_OFF));
      else
        {
          gchar *l = g_strdup_printf ("%d", i);
          f_kbd[i] = gtk_check_button_new_with_label (l);
          g_free (l);
        }
      if (i)
        gtk_check_button_set_group (GTK_CHECK_BUTTON (f_kbd[i]),
                                    GTK_CHECK_BUTTON (f_kbd[0]));
      g_signal_connect (f_kbd[i], "toggled", G_CALLBACK (kbd_cb),
                        (gpointer) (gintptr) i);
      gtk_widget_add_css_class (f_kbd[i], "optcard");
      gtk_widget_set_valign (f_kbd[i], GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (krow), f_kbd[i]);
    }
  /* gate on what the EC actually exposes (see --specs) */
  {
    gchar *kf = acc_dev_kbd_led_file ();
    if (!kf)
      for (int i = 0; i < 4; i++)
        gtk_widget_set_sensitive (f_kbd[i], FALSE);
    g_free (kf);
  }

  gtk_box_append (GTK_BOX (kctl), krow);
  gtk_box_append (GTK_BOX (kbox), kctl);
  gtk_box_append (GTK_BOX (li), kbox);

  gtk_box_append (GTK_BOX (c), li);
  return w_page_titled (c, ACC_T_KBD);
}

/* ------------------------------------------------ touchpad page ------- */
GtkWidget *
acc_page_touchpad (AccUI *u)
{
  (void) u;
  GtkWidget *c = w_picard (acc_tr (ACC_T_TOUCHPAD));
  GtkWidget *li = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  /* touchpad block — Input Device group, through the desktop setting */
  {
    GtkWidget *ctl;
    GtkWidget *row = w_feat ("input-touchpad-symbolic",
                             acc_tr (ACC_T_TOUCHPAD),
                             acc_tr (ACC_T_TOUCHPAD_SUB), &ctl);
    GtkWidget *sr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *fill = w_lbl (NULL, NULL, 0);
    gtk_widget_set_hexpand (fill, TRUE);
    GtkWidget *sw = gtk_switch_new ();
    gtk_switch_set_active (GTK_SWITCH (sw), acc_touchpad_get ());
    gtk_widget_set_valign (sw, GTK_ALIGN_CENTER);
    g_signal_connect (sw, "state-set", G_CALLBACK (touchpad_cb), NULL);
    gtk_box_append (GTK_BOX (sr), fill);
    gtk_box_append (GTK_BOX (sr), sw);
    gtk_box_append (GTK_BOX (ctl), sr);
    /* the desktop may not offer a switch at all: say so instead of
     * pretending the hardware is under our control */
    if (!acc_touchpad_available ())
      {
        gtk_widget_set_sensitive (sw, FALSE);
        GtkWidget *why = w_lbl (acc_tr (ACC_T_TOUCHPAD_UNSUPPORTED), "foot", 0);
        gtk_label_set_wrap (GTK_LABEL (why), TRUE);
        gtk_label_set_width_chars (GTK_LABEL (why), 30);
        gtk_box_append (GTK_BOX (ctl), why);
      }
    gtk_box_append (GTK_BOX (li), row);
  }

  gtk_box_append (GTK_BOX (c), li);
  return w_page_titled (c, ACC_T_TOUCHPAD);
}

/* ------------------------------------------------ settings page ------ */
static void
lang_cb2 (GtkButton *b, gpointer user)
{
  (void) b;
  (void) user;
  acc_ui_lang_toggle ();
}

static void
theme_sw_cb (GtkSwitch *sw, GParamSpec *ps, gpointer user)
{
  (void) ps;
  (void) user;
  if (s_sync)
    return;
  if (gtk_switch_get_active (sw) != acc_theme_is_dark ())
    acc_ui_theme_toggle ();   /* rebuilds the UI in the new skin */
}

/* ask the bus again whether the host agent is there */
static void
agent_check_cb (GtkButton *b, gpointer user)
{
  (void) b;
  (void) user;
  acc_agent_reset ();
  acc_agent_state ();
  acc_page_refresh (NULL);
}

static void
autostart_cb (GtkSwitch *sw, GParamSpec *ps, gpointer user)
{
  (void) ps;
  (void) user;
  if (s_sync)
    return;
  gchar *err = NULL;
  gboolean on = gtk_switch_get_active (sw);
  if (!acc_autostart_set (on, &err))
    {
      g_printerr ("autostart: %s\n", err ? err : "?");
      acc_ui_toast (acc_tr (ACC_T_WRERR));
      gtk_switch_set_active (sw, !on);
    }
  g_free (err);
}

static void
notify_cb (GtkSwitch *sw, GParamSpec *ps, gpointer user)
{
  (void) ps;
  (void) user;
  if (s_sync)
    return;
  acc_pref_set_notifications (gtk_switch_get_active (sw));
}

GtkWidget *
acc_page_settings (AccUI *u)
{
  GtkWidget *c = w_picard (acc_tr (ACC_T_NAV_SET));
  GtkWidget *li = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  GtkWidget *block = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  {
    GtkWidget *cim = gtk_image_new_from_icon_name
      ("emblem-system-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (cim), 40);
    gtk_widget_add_css_class (cim, "cardicon");
    gtk_widget_set_valign (cim, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (block), cim);
  }
  {
    GtkWidget *cd = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append (GTK_BOX (cd),
                    w_lbl (acc_tr (ACC_T_NAV_SET), "cardtitle", 0));
    GtkWidget *csub = w_lbl (acc_tr (ACC_T_M2_NOTICE), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (csub), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (csub), 24);
    gtk_box_append (GTK_BOX (cd), csub);
    gtk_widget_set_valign (cd, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (block), cd);
  }
  {
    GtkWidget *ctl = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand (ctl, TRUE);

    /* privileged helper status */
    f_helper = w_lbl ("—", "val", 0);
    gtk_widget_set_hexpand (f_helper, TRUE);
    GtkWidget *helper_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append (GTK_BOX (helper_row),
                    w_lbl (acc_tr (ACC_T_CAP_HELPER), "dim", 0));
    gtk_box_append (GTK_BOX (helper_row), f_helper);
    gtk_box_append (GTK_BOX (ctl), helper_row);

    /* the host agent: what it is for, and whether it is there */
    f_agent = w_lbl ("—", "val", 0);
    gtk_widget_set_hexpand (f_agent, TRUE);
    GtkWidget *agent_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append (GTK_BOX (agent_row),
                    w_lbl (acc_tr (ACC_T_AGENT), "dim", 0));
    gtk_box_append (GTK_BOX (agent_row), f_agent);
    GtkWidget *agent_chk = gtk_button_new_with_label
      (acc_tr (ACC_T_AGENT_CHECK));
    gtk_widget_add_css_class (agent_chk, "actionbtn");
    gtk_widget_set_valign (agent_chk, GTK_ALIGN_CENTER);
    g_signal_connect (agent_chk, "clicked", G_CALLBACK (agent_check_cb), NULL);
    gtk_box_append (GTK_BOX (agent_row), agent_chk);
    gtk_box_append (GTK_BOX (ctl), agent_row);

    GtkWidget *agent_hint = w_lbl (acc_tr (ACC_T_AGENT_HINT), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (agent_hint), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (agent_hint), 34);
    gtk_box_append (GTK_BOX (ctl), agent_hint);

    /* a Flatpak build says so plainly */
    if (acc_agent_sandboxed ())
      {
        GtkWidget *sb = w_lbl (acc_tr (ACC_T_SANDBOX), "foot", 0);
        gtk_label_set_wrap (GTK_LABEL (sb), TRUE);
        gtk_label_set_width_chars (GTK_LABEL (sb), 34);
        gtk_box_append (GTK_BOX (ctl), sb);
      }

    /* static build version — accurate, not read from the hardware */
    GtkWidget *ver_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append (GTK_BOX (ver_row), w_lbl (acc_tr (ACC_T_VER), "dim", 0));
    gtk_box_append (GTK_BOX (ver_row), w_lbl ("0.3", "val", 0));
    gtk_box_append (GTK_BOX (ctl), ver_row);

    /* language pill: EN <-> ع */
    GtkWidget *lang_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append (GTK_BOX (lang_row), w_lbl (acc_tr (ACC_T_LANG), "dim", 0));
    GtkWidget *langfill = w_lbl (NULL, NULL, 0);
    gtk_widget_set_hexpand (langfill, TRUE);
    gtk_box_append (GTK_BOX (lang_row), langfill);
    GtkWidget *lang = gtk_button_new_with_label ("EN / ع");
    gtk_widget_add_css_class (lang, "langpill");
    g_signal_connect (lang, "clicked", G_CALLBACK (lang_cb2), u);
    gtk_box_append (GTK_BOX (lang_row), lang);
    gtk_box_append (GTK_BOX (ctl), lang_row);

    /* theme row: same action as the header moon/sun button */
    GtkWidget *theme_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append (GTK_BOX (theme_row), w_lbl (acc_tr (ACC_T_THEME),
                                                "dim", 0));
    GtkWidget *theme_fill = w_lbl (NULL, NULL, 0);
    gtk_widget_set_hexpand (theme_fill, TRUE);
    gtk_box_append (GTK_BOX (theme_row), theme_fill);
    GtkWidget *tsw = gtk_switch_new ();
    gtk_switch_set_active (GTK_SWITCH (tsw), acc_theme_is_dark ());
    gtk_widget_set_valign (tsw, GTK_ALIGN_CENTER);
    g_signal_connect (tsw, "state-set", G_CALLBACK (theme_sw_cb), NULL);
    gtk_box_append (GTK_BOX (theme_row), tsw);
    gtk_box_append (GTK_BOX (ctl), theme_row);

    /* launch at login: writes/removes a per-user XDG autostart entry */
    GtkWidget *start_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *start_txt = gtk_box_new (GTK_ORIENTATION_VERTICAL, 1);
    gtk_box_append (GTK_BOX (start_txt),
                    w_lbl (acc_tr (ACC_T_AUTOSTART), "dim", 0));
    GtkWidget *start_sub = w_lbl (acc_tr (ACC_T_AUTOSTART_SUB), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (start_sub), TRUE);
    gtk_box_append (GTK_BOX (start_txt), start_sub);
    gtk_widget_set_hexpand (start_txt, TRUE);
    gtk_box_append (GTK_BOX (start_row), start_txt);
    GtkWidget *start_sw = gtk_switch_new ();
    gtk_switch_set_active (GTK_SWITCH (start_sw), acc_autostart_enabled ());
    gtk_widget_set_valign (start_sw, GTK_ALIGN_CENTER);
    g_signal_connect (start_sw, "state-set", G_CALLBACK (autostart_cb), NULL);
    gtk_box_append (GTK_BOX (start_row), start_sw);
    gtk_box_append (GTK_BOX (ctl), start_row);

    /* notifications: persisted and honoured by the toast layer */
    GtkWidget *notify_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *notify_txt = gtk_box_new (GTK_ORIENTATION_VERTICAL, 1);
    gtk_box_append (GTK_BOX (notify_txt),
                    w_lbl (acc_tr (ACC_T_NOTIFY), "dim", 0));
    GtkWidget *notify_sub = w_lbl (acc_tr (ACC_T_NOTIFY_SUB), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (notify_sub), TRUE);
    gtk_box_append (GTK_BOX (notify_txt), notify_sub);
    gtk_widget_set_hexpand (notify_txt, TRUE);
    gtk_box_append (GTK_BOX (notify_row), notify_txt);
    GtkWidget *notify_sw = gtk_switch_new ();
    gtk_switch_set_active (GTK_SWITCH (notify_sw), acc_pref_notifications ());
    gtk_widget_set_valign (notify_sw, GTK_ALIGN_CENTER);
    g_signal_connect (notify_sw, "state-set", G_CALLBACK (notify_cb), NULL);
    gtk_box_append (GTK_BOX (notify_row), notify_sw);
    gtk_box_append (GTK_BOX (ctl), notify_row);

    gtk_box_append (GTK_BOX (block), ctl);
  }
  gtk_box_append (GTK_BOX (li), block);

  /* About / support card — the MyASUS "customer support" block */
  GtkWidget *about = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  {
    GtkWidget *cim = gtk_image_new_from_icon_name ("help-about-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (cim), 40);
    gtk_widget_add_css_class (cim, "cardicon");
    gtk_widget_set_valign (cim, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (about), cim);
  }
  {
    GtkWidget *cd = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append (GTK_BOX (cd),
                    w_lbl (acc_tr (ACC_T_ABOUT), "cardtitle", 0));
    GtkWidget *csub = w_lbl (acc_tr (ACC_T_DESC), "foot", 0);
    gtk_label_set_wrap (GTK_LABEL (csub), TRUE);
    gtk_label_set_width_chars (GTK_LABEL (csub), 24);
    gtk_box_append (GTK_BOX (cd), csub);
    gtk_widget_set_valign (cd, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (about), cd);
  }
  {
    GtkWidget *ctl = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand (ctl, TRUE);
    GtkWidget *web = gtk_link_button_new_with_label
      ("https://www.asus.com/support/", acc_tr (ACC_T_OPEN_WEB));
    gtk_widget_add_css_class (web, "primarybtn");
    gtk_widget_set_halign (web, GTK_ALIGN_END);
    gtk_box_append (GTK_BOX (ctl), web);
    gtk_box_append (GTK_BOX (about), ctl);
  }
  gtk_box_append (GTK_BOX (li), about);

  gtk_box_append (GTK_BOX (c), li);
  return w_page_titled (c, ACC_T_GRP_GEN);
}

/* a Controls group that is not on screen keeps its last values; the refresh
 * only touches the visible group (and is re-run when the user switches). */
static gboolean
group_visible (const gchar *name)
{
  const gchar *tab = acc_controls_tab ();
  return !tab || g_strcmp0 (tab, name) == 0;
}

static void
refresh_battery (void)
{
  gchar buf[128];
  /* battery page */
  if (f_bat_status && group_visible ("battery"))
    {
      BatInfo b;
      battery_read (&b);
      w_ring_val (f_bat_ring, b.capacity > 0 ? b.capacity / 100.0 : 0.0);
      w_ring_big (f_bat_ring,
                  b.capacity >= 0
                  ? (g_snprintf (buf, sizeof buf, "%d%%", b.capacity), buf)
                  : "—");
      g_snprintf (buf, sizeof buf, "%d%% %s",
                  b.capacity >= 0 ? b.capacity : 0, acc_status_tr (b.status));
      gtk_label_set_text (GTK_LABEL (f_bat_status), buf);
      g_snprintf (buf, sizeof buf, "%.1f Wh", b.wh_now);
      gtk_label_set_text (GTK_LABEL (f_bat_whnow), b.wh_now > 0 ? buf : "—");
      g_snprintf (buf, sizeof buf, "%.0f Wh", b.wh_design);
      gtk_label_set_text (GTK_LABEL (f_bat_whf), b.wh_design > 0 ? buf : "—");
      g_snprintf (buf, sizeof buf, "%d", b.cycle_count);
      gtk_label_set_text (GTK_LABEL (f_bat_cyc), b.cycle_count >= 0 ? buf : "—");
      /* honest health number: full-charge capacity vs design capacity.
       * wh_now is the current charge and must never be used here. */
      gtk_label_set_text (GTK_LABEL (f_bat_health),
                          (b.wh_full > 0 && b.wh_design > 0)
                          ? (g_snprintf (buf, sizeof buf, "%.0f%%",
                                         b.wh_full / b.wh_design * 100.0), buf)
                          : "—");

      gchar *thrf = acc_dev_charge_limit_file ();
      int thr = thrf ? acc_read_int (thrf, -1) : -1;
      s_bat_lim_w = thrf && acc_dev_file_root_writable (thrf);
      g_free (thrf);
      /* one mapping for the radios and the "Active limit" row; an
       * unreadable value (-1) matches no preset and fakes nothing */
      switch (battery_limit_preset (thr))
        {
        case 100:
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f_lim_full), TRUE);
          break;
        case 80:
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f_lim_bal), TRUE);
          break;
        case 60:
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f_lim_life), TRUE);
          break;
        default:
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f_lim_full), FALSE);
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f_lim_bal),  FALSE);
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f_lim_life), FALSE);
          break;
        }
      /* the kernel uses 0 for "no limit", which is a full charge */
      int shown = thr == 0 ? 100 : thr;
      gtk_label_set_text (GTK_LABEL (f_bat_limit),
                          thr >= 0
                          ? (g_snprintf (buf, sizeof buf, "%d%%", shown), buf)
                          : "—");
      gchar *polf = acc_dev_wmi_file ("charge_mode");
      int pol = polf ? acc_read_int (polf, -1) : -1;
      s_bat_pol_w = polf && acc_dev_file_root_writable (polf);
      g_free (polf);
      gtk_label_set_text (GTK_LABEL (f_bat_pol),
                          pol == 0 ? acc_tr (ACC_T_POL_STD)
                          : pol == 1 ? acc_tr (ACC_T_POL_BAL)
                          : pol == 2 ? acc_tr (ACC_T_POL_MAX) : "—");
      if (f_pol_std)
        {
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f_pol_std), pol == 0);
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f_pol_bal), pol == 1);
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f_pol_max), pol == 2);
        }
      /* both writability flags are fresh: re-gate once, keeping any
       * in-flight job's lock */
      bat_lock (s_bat_jobs == 0);
    }

}

static void
refresh_gpu (void)
{
  gchar buf[128];
  /* gpu page */
  if (f_gpu_name && group_visible ("gpu"))
    {
      GpuInfo g;
      gpu_read (&g);
      gtk_label_set_text (GTK_LABEL (f_gpu_name),
                          g.ok && g.short_name[0] ? g.short_name : "—");

      if (g.util_pct >= 0)
        {
          g_snprintf (buf, sizeof buf, "%d%%", g.util_pct);
          gtk_label_set_text (GTK_LABEL (f_gpu_util), buf);
          gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (f_gpu_bar),
                                         g.util_pct / 100.0);
        }
      else
        {
          gtk_label_set_text (GTK_LABEL (f_gpu_util), "—");
          gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (f_gpu_bar), 0.0);
        }

      if (g.mem_total_gb > 0)
        {
          if (g.mem_used_gb >= 0)
            g_snprintf (buf, sizeof buf, "%.1f / %.1f GB",
                        g.mem_used_gb, g.mem_total_gb);
          else
            g_snprintf (buf, sizeof buf, "%.1f GB", g.mem_total_gb);
          gtk_label_set_text (GTK_LABEL (f_gpu_vram), buf);
        }
      else
        gtk_label_set_text (GTK_LABEL (f_gpu_vram), "—");

      gtk_label_set_text (GTK_LABEL (f_gpu_temp),
                          g.temp_c > 0
                          ? (g_snprintf (buf, sizeof buf, "%.0f°C",
                                         g.temp_c), buf)
                          : "—");
      gtk_label_set_text (GTK_LABEL (f_gpu_power),
                          g.power_w > 0
                          ? (g_snprintf (buf, sizeof buf, "%.0f W",
                                         g.power_w), buf)
                          : "—");
      gtk_label_set_text (GTK_LABEL (f_gpu_out),
                          g.display_active == 1 ? acc_tr (ACC_T_GPU_OUT_YES)
                          : g.display_active == 0 ? acc_tr (ACC_T_GPU_OUT_NO)
                          : "—");

      /* driver state is a fact (/proc/modules); the MUX value is a
       * separate firmware setting — never conflate the two */
      gboolean nv = acc_ctl_nvidia_loaded ();
      if (g.driver[0])
        {
          g_snprintf (buf, sizeof buf, "%s · %s", g.driver,
                      acc_tr (nv ? ACC_T_DRV_ON : ACC_T_DRV_OFF));
          gtk_label_set_text (GTK_LABEL (f_gpu_drv), buf);
        }
      else
        gtk_label_set_text (GTK_LABEL (f_gpu_drv),
                            acc_tr (nv ? ACC_T_DRV_ON : ACC_T_DRV_OFF));

      gchar *muxf = acc_dev_wmi_file ("gpu_mux_mode");
      int mux = muxf ? acc_read_int (muxf, -1) : -1;
      g_free (muxf);

      AsusdGpuState gs;
      gboolean has_gs = acc_asusd_gpu (&gs);

      s_gpu_live = mux;

      AccGfxState gx;
      acc_gfx_state (&gx);
      if (f_gpu_eco_note)
        {
          GString *why = g_string_new (acc_tr (gx.has_dgpu_disable
                                               ? ACC_T_IGPU_FW_UNVERIFIED
                                               : ACC_T_IGPU_WHY));
          if (gx.supergfxd_running)
            g_string_append_printf (why, "\n%s", acc_tr (ACC_T_IGPU_SGFX));
          gtk_label_set_text (GTK_LABEL (f_gpu_eco_note), why->str);
          g_string_free (why, TRUE);
        }
      if (f_gpu_pm)
        {
          gchar *pm = NULL;
          if (gx.pm == ACC_DGPU_PM_SUSPENDED)
            pm = g_strdup (acc_tr (ACC_T_DGPU_SLEEP));
          else if (gx.pm == ACC_DGPU_PM_ACTIVE && gx.holders[0])
            pm = g_strdup_printf (acc_tr (ACC_T_DGPU_AWAKE_BY), gx.holders);
          else if (gx.pm == ACC_DGPU_PM_ACTIVE)
            pm = g_strdup (acc_tr (ACC_T_DGPU_AWAKE));
          gtk_label_set_text (GTK_LABEL (f_gpu_pm), pm ? pm : "—");
          g_free (pm);
        }

      gtk_label_set_text (GTK_LABEL (f_gpu_now),
                          mux == 0 ? acc_tr (ACC_T_GPU_ULT)
                          : mux == 1 ? acc_tr (ACC_T_GPU_HYBRID)
                          : "—");

      /* asusd's PossibleValues narrows what the sysfs node allows */
      if (has_gs && (gs.allow_hybrid || gs.allow_ultimate))
        {
          s_gpu_can_hybrid = gs.allow_hybrid;
          s_gpu_can_ultimate = gs.allow_ultimate;
        }

      /* The radio always follows the LIVE firmware value: a pending change
       * is a request, not a state, and the note below spells it out. */
      if (mux == 0)
        gtk_check_button_set_active (GTK_CHECK_BUTTON (f_gpu_ult), TRUE);
      else if (mux == 1)
        gtk_check_button_set_active (GTK_CHECK_BUTTON (f_gpu_hybrid), TRUE);

      /* only re-enable while no apply job is in flight; the counter is the
       * single source of truth, so a lost/queued timeout cannot leave the
       * page stuck with a spinner and dead radios */
      gpu_radios_sensitive (s_gpu_jobs == 0);
      if (s_gpu_jobs == 0)
        w_busy (f_gpu_spin, FALSE);

      if (f_gpu_pill)
        {
          gtk_label_set_text (GTK_LABEL (f_gpu_pill),
                              mux >= 0 ? acc_tr (ACC_T_GPU_LIVE) : "");
          gtk_widget_set_visible (f_gpu_pill, mux >= 0);
        }

      /* a request from an earlier boot: verified or failed, said once */
      AccMuxReq rq;
      acc_muxreq_check (mux, &rq);
      if (rq.state == ACC_MUXREQ_VERIFIED || rq.state == ACC_MUXREQ_FAILED)
        {
          s_mux_result = rq.state;
          s_mux_result_mode = rq.mode;
          g_free (s_mux_result_reason);
          s_mux_result_reason = g_strdup (rq.reason);
          acc_muxreq_clear ();
        }
      gboolean rpend = rq.state == ACC_MUXREQ_PENDING && rq.mode != mux;
      g_free (rq.reason);

      if (f_gpu_notice)
        {
          gboolean stale = acc_ctl_helper_stale ();
          gboolean pend = acc_dev_pending_reboot ();
          gboolean qpend = has_gs && gs.queued >= 0 && gs.queued != gs.current;
          const gchar *kind = NULL;
          gchar *head = NULL, *body = NULL;

          if (stale)
            {
              kind = "warn";
              head = g_strdup (acc_tr (ACC_T_HELPER_STALE));
            }
          else if (qpend)
            {
              /* say which mode is queued: the queue is a request, not a
               * live state, and the user must know what will be applied */
              head = g_strdup_printf ("%s · %s", mux_name (gs.queued),
                                      acc_tr (ACC_T_GPU_NEXT));
              if (gs.shutdown_ready)
                {
                  kind = "info";
                  body = g_strdup_printf ("%s\n%s\n%s\n%s",
                                          acc_tr (ACC_T_GPU_STEP1),
                                          acc_tr (ACC_T_GPU_STEP2),
                                          acc_tr (ACC_T_GPU_STEP3),
                                          acc_tr (ACC_T_GPU_REVERT));
                }
              else if (!gs.shutdown_known)
                {
                  /* the state could not be read: say so, do not guess */
                  kind = "warn";
                  body = g_strdup (acc_tr (ACC_T_GPU_HOOK_UNKNOWN));
                }
              else
                {
                  kind = "warn";
                  body = g_strdup (acc_tr (ACC_T_GPU_NO_HOOK));
                }
            }
          else if (rpend)
            {
              kind = "info";
              head = g_strdup_printf ("%s · %s", mux_name (rq.mode),
                                      acc_tr (ACC_T_GPU_AFTER));
              body = g_strdup (acc_tr (ACC_T_MUX_RESTART_STEP));
            }
          else if (s_mux_result == ACC_MUXREQ_VERIFIED)
            {
              kind = "info";
              head = g_strdup_printf (acc_tr (ACC_T_MUX_VERIFIED),
                                      mux_name (s_mux_result_mode));
            }
          else if (s_mux_result == ACC_MUXREQ_FAILED)
            {
              kind = "warn";
              head = g_strdup_printf (acc_tr (ACC_T_MUX_FAILED),
                                      mux_name (s_mux_result_mode),
                                      mux_name (mux));
              if (s_mux_result_reason)
                body = g_strdup_printf (acc_tr (ACC_T_MUX_REASON),
                                        s_mux_result_reason);
            }
          else if (pend)
            {
              kind = "info";
              head = g_strdup (acc_tr (ACC_T_GPU_PENDING));
            }

          /* the supergfxd leftover is a separate, standing problem */
          if (gx.supergfx_leftover)
            {
              gchar *b2 = body ? g_strdup_printf ("%s\n\n%s", body,
                                                  acc_tr (ACC_T_IGPU_LEFTOVER))
                               : g_strdup (acc_tr (ACC_T_IGPU_LEFTOVER));
              g_free (body);
              body = b2;
              kind = "warn";
              if (!head)
                head = g_strdup (acc_tr (ACC_T_GPU_MODE));
            }

          gtk_widget_remove_css_class (f_gpu_notice, "info");
          gtk_widget_remove_css_class (f_gpu_notice, "warn");
          if (kind)
            gtk_widget_add_css_class (f_gpu_notice, kind);
          gtk_label_set_text (GTK_LABEL (f_gpu_notice_t), head ? head : "");
          gtk_label_set_text (GTK_LABEL (f_gpu_notice_b), body ? body : "");
          gtk_widget_set_visible (f_gpu_notice_b, body != NULL);
          gtk_widget_set_visible (f_gpu_cancel, qpend || rpend);
          gtk_widget_set_visible (f_gpu_notice, head != NULL);
          g_free (head);
          g_free (body);
        }
    }

  if (group_visible ("gpu"))
    acc_gpu_manage_refresh ();
}

static void
refresh_display (void)
{
  gchar buf[128];
  /* display page */
  if (f_dsp_res && group_visible ("display"))
    {
      DispInfo d;
      display_read (&d);
      gtk_label_set_text (GTK_LABEL (f_dsp_res),
                          d.ok ? (g_snprintf (buf, sizeof buf,
                                              "%d × %d @ %.0f Hz",
                                              d.width, d.height, d.refresh_hz), buf)
                               : "—");
      if (f_dsp_model)
        gtk_label_set_text (GTK_LABEL (f_dsp_model),
                            d.model[0] ? d.model : "—");
      gint64 now = g_get_monotonic_time () / G_USEC_PER_SEC;
      if (f_dsp_outputs && now - s_out_at > 30)
        {
          s_out_at = now;
          GtkWidget *ch = gtk_widget_get_first_child (f_dsp_outputs);
          while (ch)
            {
              GtkWidget *next = gtk_widget_get_next_sibling (ch);
              gtk_box_remove (GTK_BOX (f_dsp_outputs), ch);
              ch = next;
            }
          DisplayOut outs[16];
          gint n = display_outputs_read (outs, 16);
          for (gint i = 0; i < n; i++)
            {
              gchar *v = display_out_summary (&outs[i]);
              GtkWidget *vl = NULL;
              gtk_box_append (GTK_BOX (f_dsp_outputs),
                              w_row (outs[i].connector, &vl));
              if (vl)
                gtk_label_set_text (GTK_LABEL (vl), v);
              g_free (v);
            }
          if (n == 0)
            gtk_box_append (GTK_BOX (f_dsp_outputs),
                            w_lbl ("No display connector was found.", "foot", 0));
          display_outputs_clear (outs, n);
        }
      if (d.backlight_max > 0 && d.backlight_now >= 0)
        {
          gdouble bl = d.backlight_now * 100.0 / d.backlight_max;
          /* 3 s hands-off after a user drag; the Fn keys and GNOME's
           * own slider move this one too */
          if (g_get_monotonic_time () / 1000 - s_bl_touch >= 3000)
            gtk_range_set_value (GTK_RANGE (f_bl_slider), bl);
          g_snprintf (buf, sizeof buf, "%.0f%%", bl);
          gtk_label_set_text (GTK_LABEL (f_bl_pct), buf);
        }
    }

}

static void
refresh_perf (void)
{
  gchar buf[128];
  /* perf page */
  if (f_fan_cpu && group_visible ("performance"))
    {
      HwInfo h;
      hwmon_read (&h);
      w_ring_val (f_perf_ring, h.t_cpu > 0 ? h.t_cpu / 100.0 : 0.0);
      if (f_perf_ring)
        acc_ring_set_big (f_perf_ring,
                          h.t_cpu > 0
                          ? (g_snprintf (buf, sizeof buf, "%.0f°C", h.t_cpu), buf)
                          : "—");
      gtk_label_set_text (GTK_LABEL (f_fan_cpu),
                          h.fan_cpu >= 0
                          ? (g_snprintf (buf, sizeof buf, "%d RPM", h.fan_cpu), buf)
                          : "—");
      gtk_label_set_text (GTK_LABEL (f_fan_gpu),
                          h.fan_gpu >= 0
                          ? (g_snprintf (buf, sizeof buf, "%d RPM", h.fan_gpu), buf)
                          : "—");
      gtk_label_set_text (GTK_LABEL (f_perf_temp),
                          h.t_board > 0
                          ? (g_snprintf (buf, sizeof buf, "%.0f°C", h.t_board), buf)
                          : "—");
    }

}

static void
refresh_profile (void)
{
  /* the same live profile feeds the CPU-priority selector on the GPU page,
   * so sync captions and radios whichever of the two pages is visible */
  if (group_visible ("performance") || group_visible ("gpu"))
    prof_refresh ();

}

static void
refresh_keyboard (void)
{
  gchar buf[128];
  /* keyboard backlight: honest level read from the LED class device; the
   * four level cards are disabled when this unit has no such LED */
  if (f_kbd_cur && group_visible ("keyboard"))
    {
      gchar *kf = acc_dev_kbd_led_file ();
      gint lvl = kf ? acc_read_int (kf, -1) : -1;
      g_free (kf);

      if (lvl >= 0)
        g_snprintf (buf, sizeof buf, "%d / %d", lvl, 3);
      gtk_label_set_text (GTK_LABEL (f_kbd_cur), lvl >= 0 ? buf : "—");
      for (int i = 0; i < 4; i++)
        {
          gtk_widget_set_sensitive (f_kbd[i], lvl >= 0);
          if (lvl == i)
            gtk_check_button_set_active (GTK_CHECK_BUTTON (f_kbd[i]), TRUE);
        }
    }

}

static void
refresh_settings (void)
{
  /* settings page */
  if (f_helper)
    {
      /* in a sandbox the helper lives on the host: the agent stands in
       * for it, so the row says what is actually there */
      if (acc_agent_sandboxed ())
        {
          AccAgentState st = acc_agent_state ();
          gtk_label_set_text (GTK_LABEL (f_helper),
                              st == ACC_AGENT_CONNECTED ? acc_tr (ACC_T_HELPER_OK)
                              : st == ACC_AGENT_READY ? acc_tr (ACC_T_AGENT_READY)
                                                     : acc_tr (ACC_T_AGENT_NO));
        }
      else
        gtk_label_set_text (GTK_LABEL (f_helper),
                            !acc_ctl_available () ? acc_tr (ACC_T_HELPER_NO)
                            : acc_ctl_helper_stale () ? acc_tr (ACC_T_HELPER_STALE)
                                                      : acc_tr (ACC_T_HELPER_OK));
    }

  if (f_agent)
    {
      AccAgentState st = acc_agent_state ();
      gchar *text = NULL;
      if (st == ACC_AGENT_CONNECTED)
        {
          const gchar *v = acc_agent_version ();
          text = v && *v ? g_strdup_printf ("%s (%s)",
                                            acc_tr (ACC_T_AGENT_OK), v)
                         : g_strdup (acc_tr (ACC_T_AGENT_OK));
        }
      else if (st == ACC_AGENT_READY)
        text = g_strdup (acc_tr (ACC_T_AGENT_READY));
      else
        text = g_strdup (acc_tr (ACC_T_AGENT_NO));
      gtk_label_set_text (GTK_LABEL (f_agent), text);
      /* why it is not connected: not installed, incompatible, timed out */
      const gchar *why = acc_agent_last_error ();
      gtk_widget_set_tooltip_text (f_agent,
                                  st != ACC_AGENT_CONNECTED && why && *why
                                  ? why : NULL);
      g_free (text);
    }

}

static void
refresh_centers (void)
{
  if (group_visible ("performance"))
    acc_monitor_refresh ();
  if (group_visible ("battery"))
    acc_battery_center_refresh ();
  if (group_visible ("gpu"))
    acc_gpu_center_refresh ();

}

void
acc_page_refresh (AccUI *u)
{
  s_sync = TRUE;
  (void) u;

  /* one snapshot per tick: the probes are read once and shared by every
   * page and monitor in this refresh, never carried over from the last */
  battery_invalidate ();
  hwmon_invalidate ();
  cpuinfo_invalidate ();

  refresh_battery ();
  refresh_gpu ();
  refresh_display ();
  refresh_perf ();
  refresh_profile ();
  refresh_keyboard ();
  refresh_settings ();
  refresh_centers ();
  s_sync = FALSE;
}

void
acc_page_teardown (void)
{
  acc_monitor_teardown ();
  acc_battery_center_teardown ();
  acc_gpu_center_teardown ();
  acc_gpu_manage_teardown ();
  s_sync = FALSE;
  f_bat_ring = NULL; f_perf_ring = NULL;
  f_bat_status = f_bat_whnow = f_bat_whf = f_bat_cyc = NULL;
  f_bat_health = NULL;
  f_lim_full = f_lim_bal = f_lim_life = NULL;
  f_bat_spin = NULL;
  s_bat_jobs = 0;
  s_bat_lim_w = s_bat_pol_w = FALSE;
  f_bat_limit = f_bat_pol = NULL;
  f_pol_std = f_pol_bal = f_pol_max = NULL;
  f_gpu_name = f_gpu_bar = f_gpu_util = f_gpu_temp = NULL;
  f_gpu_drv = f_gpu_now = f_gpu_vram = f_gpu_power = f_gpu_out = NULL;
  f_gpu_spin = NULL;
  f_gpu_notice = f_gpu_notice_t = f_gpu_notice_b = NULL;
  f_gpu_cancel = f_gpu_pill = NULL;
  s_gpu_jobs = 0;
  f_gpu_hybrid = f_gpu_ult = f_gpu_eco = NULL;
  f_gpu_eco_note = NULL;
  f_dsp_res = NULL;
  f_dsp_model = f_dsp_outputs = NULL;
  s_out_at = 0;
  f_bl_slider = f_bl_pct = NULL;
  f_fan_cpu = f_fan_gpu = f_perf_temp = NULL;
  f_perf_q = f_perf_b = f_perf_p = NULL;
  f_perf_spin = f_perf_act = f_perf_ac = f_perf_bat = f_perf_note = NULL;
  f_cpu_q = f_cpu_b = f_cpu_p = NULL;
  f_cpu_spin = f_cpu_act = NULL;
  s_perf_jobs = 0;
  f_kbd_cur = NULL;
  for (int i = 0; i < 4; i++)
    f_kbd[i] = NULL;
  f_helper = NULL;
  f_agent = NULL;
}
