/* main.c - application entry point
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <adwaita.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <string.h>
#include <sys/utsname.h>

#include "i18n/i18n.h"
#include "ui/window.h"
#include "ui/login.h"
#include "user/user.h"
#include "control/backlight.h"
#include "control/brightness.h"
#include "control/ctl.h"
#include "control/asusd.h"
#include "control/gfx.h"
#include "control/muxreq.h"
#include "control/softdim.h"
#include "control/nightlight.h"
#include "control/touchpadctl.h"
#include "control/commands.h"
#include "control/hostcmd.h"
#include "probe/probe.h"
#include "probe/desktop.h"
#include "probe/devs.h"
#include "probe/gpudev.h"
#include "probe/battery.h"
#include "diag/diag.h"
#include "probe/cpuinfo.h"
#include "probe/dmi.h"
#include "probe/hwmon.h"
#include "probe/gpu.h"
#include "probe/display.h"
#include "probe/sysinfo.h"

#define APP_ID "io.github.asuscontrolcenter.AsusControlCenter"

static guint refresh_src = 0;

static gboolean
refresh_tick (gpointer user)
{
  (void) user;
  acc_ui_refresh ();
  return G_SOURCE_CONTINUE;
}

/* ----------------------------------------------------- spec report ---- */
/* `--specs` (also `--self-test`) prints the full hardware picture and
 * which controls this exact machine supports. Read-only: nothing is
 * written. The login page opens this in a terminal. */

static void
r_field (const gchar *key, const gchar *value)
{
  g_print ("  %-16s %s\n", key, (value && *value) ? value : "—");
}

static void
r_cap (gboolean ok, const gchar *label, const gchar *detail)
{
  g_print ("  %s %-26s %s\n", ok ? "OK  " : "--  ", label,
           (detail && *detail) ? detail : "");
}

static const gchar *
prof_name (AccProfile p)
{
  switch (p)
    {
    case ACC_PROF_QUIET:       return "quiet";
    case ACC_PROF_BALANCED:    return "balanced";
    case ACC_PROF_PERFORMANCE: return "performance";
    case ACC_PROF_LOW_POWER:   return "low-power";
    default:                   return NULL;
    }
}

static gint
cpu_threads (void)
{
  gchar *txt = NULL;
  gint n = 0;
  if (g_file_get_contents ("/proc/cpuinfo", &txt, NULL, NULL))
    {
      for (const gchar *p = txt; (p = strstr (p, "processor")); p += 9)
        n++;
      g_free (txt);
    }
  return n;
}

static gboolean
nvidia_loaded (void)
{
  gchar *mods = NULL;
  gboolean found = FALSE;
  if (g_file_get_contents ("/proc/modules", &mods, NULL, NULL))
    {
      found = g_str_has_prefix (mods, "nvidia ")
        || strstr (mods, "\nnvidia ") != NULL;
      g_free (mods);
    }
  return found;
}

static void
self_test (void)
{
  gchar *s;
  struct utsname un;
  uname (&un);

  acc_brightness_init (NULL, NULL);   /* for the OLED dim availability line */

  g_print ("==========================================================\n");
  g_print ("  ASUSCraft — laptop report (read-only)\n");
  g_print ("==========================================================\n");

  /* ---------------- device ---------------- */
  g_print ("\nDEVICE\n");
  s = dmi_product_name ();
  r_field ("Model", s);
  g_free (s);
  s = dmi_vendor ();
  r_field ("Vendor", s);
  g_free (s);
  s = acc_read_trim ("/sys/class/dmi/id/product_serial");
  r_field ("Serial", s);
  g_free (s);
  s = dmi_bios_version ();
  r_field ("BIOS", s);
  g_free (s);
  s = acc_read_trim ("/sys/class/dmi/id/board_name");
  r_field ("Board", s);
  g_free (s);

  /* ---------------- processor / memory ---------------- */
  g_print ("\nPROCESSOR\n");
  s = sysinfo_cpu ();
  r_field ("CPU", s);
  g_free (s);
  g_print ("  %-16s %d\n", "Threads", cpu_threads ());
  r_field ("Architecture", un.machine);

  g_print ("\nMEMORY & STORAGE\n");
  gchar *ram = g_strdup_printf ("%.1f GB", sysinfo_ram_gb ());
  r_field ("RAM", ram);
  g_free (ram);
  s = sysinfo_nvme_model ();
  r_field ("NVMe", s);
  g_free (s);
  {
    guint64 total = 0, freeb = 0;
    GFile *root = g_file_new_for_path ("/");
    GFileInfo *fi = g_file_query_filesystem_info
      (root, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE ","
       G_FILE_ATTRIBUTE_FILESYSTEM_FREE, NULL, NULL);
    if (fi)
      {
        total = g_file_info_get_attribute_uint64
          (fi, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE);
        freeb = g_file_info_get_attribute_uint64
          (fi, G_FILE_ATTRIBUTE_FILESYSTEM_FREE);
        g_object_unref (fi);
      }
    g_object_unref (root);
    if (total)
      {
        gchar *disk = g_strdup_printf ("%.0f / %.0f GB",
                                       (total - freeb) / 1e9, total / 1e9);
        r_field ("Disk (/)", disk);
        g_free (disk);
      }
    else
      r_field ("Disk (/)", NULL);
  }

  /* ---------------- graphics ---------------- */
  g_print ("\nGRAPHICS\n");
  GpuInfo g;
  gpu_read (&g);
  r_field ("GPU vendor", gpu_vendor_label ());
  if (g.ok)
    {
      r_field ("GPU", g.short_name);
      gchar *mem = g_strdup_printf ("%.0f GB total (%.1f GB in use)",
                                    g.mem_total_gb, g.mem_used_gb);
      r_field ("Video memory", mem);
      g_free (mem);
    }
  else
    {
      r_field ("GPU", NULL);
      r_field ("Video memory", NULL);
    }
  r_field ("NVIDIA module", nvidia_loaded () ? "loaded" : "not loaded");
  s = acc_dev_wmi_file ("gpu_mux_mode");
  if (s)
    {
      gchar *v = acc_read_trim (s);
      g_free (s);
      s = v;
    }
  r_field ("MUX mode", s ? (g_strcmp0 (s, "0") == 0 ? "0 (ultimate/dGPU)"
                             : g_strcmp0 (s, "1") == 0 ? "1 (hybrid)"
                             : s) : NULL);
  g_free (s);
  /* which interface the value came from — kernel 6.17+ moved it to
   * asus-armoury, older kernels only have the platform file */
  {
    gchar *a = acc_dev_armoury_file ("gpu_mux_mode");
    r_field ("MUX interface", a ? "asus-armoury (firmware-attributes)"
                                : "asus-nb-wmi (legacy sysfs)");
    g_free (a);
  }
  r_field ("Restart pending", acc_dev_pending_reboot () ? "yes" : "no");

  /* ---------------- display ---------------- */
  g_print ("\nDISPLAY\n");
  DispInfo d;
  display_read (&d);
  if (d.ok)
    {
      s = g_strdup_printf ("%d × %d @ %.0f Hz", d.width, d.height,
                           d.refresh_hz);
      r_field ("Panel", s);
      g_free (s);
    }
  else
    r_field ("Panel", NULL);
  if (d.backlight_max > 0)
    {
      s = g_strdup_printf ("%d / %d", d.backlight_now, d.backlight_max);
      r_field ("Backlight", s);
      g_free (s);
    }
  else
    r_field ("Backlight", NULL);

  /* ---------------- battery ---------------- */
  g_print ("\nBATTERY\n");
  BatInfo b;
  battery_read (&b);
  if (b.ok)
    {
      s = g_strdup_printf ("%d%% (%s)", b.capacity, b.status);
      r_field ("Charge", s);
      g_free (s);
      s = g_strdup_printf ("%.1f Wh design / %.1f Wh full",
                           b.wh_design, b.wh_full);
      r_field ("Capacity", s);
      g_free (s);
      s = b.wh_design > 0
        ? g_strdup_printf ("%.0f%%", b.wh_full / b.wh_design * 100.0) : NULL;
      r_field ("Health", s);
      g_free (s);
      s = b.cycle_count >= 0 ? g_strdup_printf ("%d", b.cycle_count) : NULL;
      r_field ("Cycles", s);
      g_free (s);
      s = (b.has_threshold && b.threshold >= 0)
        ? g_strdup_printf ("%d%%", b.threshold > 0 ? b.threshold : 100)
        : NULL;
      r_field ("Charge limit", s);
      g_free (s);
    }
  else
    {
      r_field ("Charge", NULL);
      r_field ("Capacity", NULL);
      r_field ("Health", NULL);
      r_field ("Cycles", NULL);
      r_field ("Charge limit", NULL);
    }

  /* ---------------- system ---------------- */
  g_print ("\nSYSTEM\n");
  s = sysinfo_os ();
  r_field ("OS", s);
  g_free (s);
  r_field ("Kernel", un.release);

  /* ---------------- asusd service ---------------- */
  g_print ("\nASUSD SERVICE\n");
  r_field ("Service", acc_asusd_available () ? "running" : "not running");
  {
    AsusdProfileState ps;
    if (acc_asusd_profiles (&ps))
      {
        r_field ("Profile (live)", prof_name (ps.active));
        r_field ("Profile on AC", prof_name (ps.on_ac));
        r_field ("Profile on bat", prof_name (ps.on_bat));
        r_field ("Auto AC/battery", (ps.change_on_ac && ps.change_on_bat)
                                   ? "yes" : "no");
      }
    else
      {
        r_field ("Profile (live)", NULL);
        r_field ("Profile on AC", NULL);
        r_field ("Profile on bat", NULL);
        r_field ("Auto AC/battery", NULL);
      }
  }
  {
    AsusdGpuState gs;
    if (acc_asusd_gpu (&gs))
      {
        r_field ("MUX (asusd)", gs.current < 0 ? NULL
                  : gs.current == 0 ? "0 (ultimate/dGPU)" : "1 (hybrid)");
        r_field ("MUX queued", gs.queued < 0 ? "nothing"
                  : gs.queued == 0 ? "0 (ultimate/dGPU)" : "1 (hybrid)");
        r_field ("asus-shutdown", !gs.shutdown_known ? NULL
                  : gs.shutdown_ready ? "ready" : "disabled");
      }
    else
      {
        r_field ("MUX (asusd)", NULL);
        r_field ("MUX queued", NULL);
        r_field ("asus-shutdown", NULL);
      }
  }

  /* ---------------- capabilities ---------------- */
  g_print ("\nSUPPORTED CONTROLS\n");

  {
    gchar *ch = acc_read_trim
      ("/sys/firmware/acpi/platform_profile_choices");
    r_cap (ch != NULL, "Performance profiles",
           ch ? ch : "platform_profile not exposed");
    g_free (ch);
  }
  {
    gchar *f = acc_dev_charge_limit_file ();
    gboolean w = f && acc_dev_file_root_writable (f);
    r_cap (w, "Charge limit",
           w ? "60 / 80 / 100 % via polkit helper"
             : f ? "read-only on this firmware" : "not exposed");
    g_free (f);
  }
  {
    gchar *f = acc_dev_wmi_file ("charge_mode");
    gboolean w = f && acc_dev_file_root_writable (f);
    r_cap (w, "Charging policy",
           w ? "standard / balanced / max lifespan"
             : f ? "read-only on this firmware" : "not exposed");
    g_free (f);
  }
  {
    gchar *f = acc_dev_wmi_file ("gpu_mux_mode");
    r_cap (f != NULL, "GPU MUX switch",
           f ? "ultimate / hybrid (applies on reboot)" : "not exposed");
    g_free (f);
  }
  {
    gchar *f = acc_dev_wmi_file ("dgpu_disable");
    r_cap (f != NULL, "dGPU disable",
           f ? "eDP/ACPI flag present" : "not exposed");
    g_free (f);
  }
  {
    AccGfxState gx;
    acc_gfx_state (&gx);
    r_cap (acc_gfx_integrated_supported (&gx), "Integrated (iGPU only)",
           gx.has_dgpu_disable ? "dgpu_disable present, not verified on this model"
                               : "no firmware dGPU switch (dgpu_disable)");
    r_cap (gx.pm == ACC_DGPU_PM_SUSPENDED, "dGPU runtime power",
           gx.pm == ACC_DGPU_PM_SUSPENDED ? "suspended (D3)"
           : gx.pm == ACC_DGPU_PM_ACTIVE ? (gx.holders[0] ? gx.holders : "active")
           : "unknown");
    if (gx.supergfxd_running)
      r_cap (FALSE, "supergfxd", "running (can conflict with asusd)");
    if (gx.supergfx_leftover)
      r_cap (FALSE, "supergfxd leftover",
             "/etc/modprobe.d/supergfxd.conf blacklists nvidia");
  }
  {
    gchar *kbd = acc_dev_kbd_led_file ();
    gchar *v = kbd ? acc_read_trim (kbd) : NULL;
    r_cap (kbd != NULL, "Keyboard backlight",
           kbd ? "levels 0–3" : "not exposed");
    g_free (v);
    g_free (kbd);
  }
  {
    HwInfo h;
    hwmon_read (&h);
    r_cap (h.fans_ok, "Fan sensors",
           h.fans_ok ? "RPM monitoring only (no manual control)" : "not exposed");
    gchar *t = h.t_cpu >= 0 ? g_strdup_printf ("CPU %.1f °C, board %.1f °C",
                                               h.t_cpu, h.t_board) : NULL;
    r_cap (t != NULL, "Temperature sensors", t ? t : "not exposed");
    g_free (t);
  }
  {
    gdouble bl = acc_backlight_get ();
    gchar *d2 = bl >= 0
      ? g_strdup_printf ("current %.0f%%, set through logind", bl)
      : g_strdup ("no /sys/class/backlight device");
    r_cap (bl >= 0, "Backlight", d2);
    g_free (d2);
  }
  {
    AccSoftDim sd = acc_softdim_status ();
    gboolean ok = acc_brightness_available () && sd == ACC_SD_ON;
    gchar *d2 = ok
      ? g_strdup_printf ("current %.0f%%, min 10%%", acc_brightness_get ())
      : sd == ACC_SD_DISABLED
      ? g_strdup ("Soft Brightness Plus installed but not enabled")
      : g_strdup (acc_softdim_bundled ()
                  ? "not installed (bundled copy ready: Display page)"
                  : "Soft Brightness Plus extension not installed");
    r_cap (ok, "Software dimming", d2);
    g_free (d2);
  }
  {
    gboolean nl = acc_nightlight_available ();
    r_cap (nl, "Night light / Night color",
           nl ? "backend available" : "no supported backend on this DE");
  }
  {
    /* the helper lives on the host: a sandbox reaches it through the
     * agent, and says so instead of claiming it is missing */
    gboolean here = g_file_test ("/usr/libexec/asus-control-center/acc-helper",
                                  G_FILE_TEST_IS_EXECUTABLE);
    gboolean via_agent = !here && acc_host_agent_ready ();
    r_cap (here || via_agent, "Polkit helper (writes)",
           here ? "/usr/libexec/asus-control-center/acc-helper installed"
                : via_agent ? "on the host, through the host agent"
                            : "run ./install.sh with sudo");
  }

  r_cap (acc_user_selftest (), "Sign-in password hashing",
         acc_user_selftest () ? "PBKDF2-HMAC-SHA256 test vector OK"
                              : "PBKDF2 test vector FAILED");

  g_print ("\nNotes\n");
  g_print ("  • Values marked — could not be read on this machine.\n");
  g_print ("  • Writes go through asusd or the polkit helper (no root here).\n");
  g_print ("  • Nothing in this report writes to the hardware.\n");
}

/* ---------------------------------------------------------------- main */
static void
on_activate (GtkApplication *app, gpointer user)
{
  (void) user;
  gtk_widget_set_default_direction (acc_i18n_dir ());

  /* user-level GSettings bridge for the OLED flicker-free dim slider */
  acc_brightness_init (NULL, NULL);

  /* the local account decides between "create account", "sign in" and
   * straight-to-dashboard when the previous session is still signed in */
  acc_user_load ();

  if (g_getenv ("ACC_DEBUG"))
    g_printerr ("account: exists=%d signed_in=%d\n",
                acc_user_exists (), acc_user_signed_in ());

  if (acc_user_signed_in ())
    acc_ui_boot (app);          /* no login gate on later launches */
  else
    acc_login_show (app);       /* it calls acc_ui_boot() on success */

  /* dashboard refresh loop: cheap read-only sysfs/GSettings probes.
   * It no-ops until the dashboard window exists. */
  if (!refresh_src)
    refresh_src = g_timeout_add_seconds (2, refresh_tick, NULL);
}

static void
on_shutdown (GtkApplication *app, gpointer user)
{
  (void) app;
  (void) user;
  if (refresh_src)
    {
      g_source_remove (refresh_src);
      refresh_src = 0;
    }
  acc_brightness_shutdown ();
}

/* `--check`: assertion tests for the pure logic behind hardware decisions.
 * No hardware is touched; returns the number of failures. */
static int s_fail = 0;

static void
expect (gboolean ok, const gchar *what)
{
  g_print ("  %s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok)
    s_fail++;
}

/* Concurrent probe readers: the diagnostics worker and the UI refresh
 * read the same cached probes from different threads. Hammer the cache
 * copy paths from several threads and check nothing tears. */
typedef struct { gint bad; } ProbeRaceOut;

static gpointer
probe_race_worker (gpointer data)
{
  ProbeRaceOut *o = (ProbeRaceOut *) data;
  for (int i = 0; i < 40; i++)
    {
      BatInfo b;
      memset (&b, 0, sizeof b);
      battery_read (&b);
      if (b.ok && (b.capacity < -1 || b.capacity > 100))
        o->bad++;
      if (b.has_threshold && (b.threshold < -1 || b.threshold > 100))
        o->bad++;
      HwInfo hw;
      memset (&hw, 0, sizeof hw);
      hwmon_read (&hw);
      if (hw.t_cpu != hw.t_cpu || hw.t_nvme != hw.t_nvme) /* NaN */
        o->bad++;
      CpuInfo c;
      memset (&c, 0, sizeof c);
      cpuinfo_read (&c);
      if (c.logical < 0 || c.cores < 0)
        o->bad++;
      GpuInfo g;
      if (gpu_peek (&g) && g.util_pct < -1)
        o->bad++;
    }
  return NULL;
}

static int
unit_checks (void)
{
  const gchar *b1 = "11111111-2222-3333-4444-555555555555";
  const gchar *b2 = "aaaaaaaa-2222-3333-4444-555555555555";

  g_print ("MUX request lifecycle\n");
  expect (acc_muxreq_classify (0, b1, b1, 1) == ACC_MUXREQ_PENDING,
          "same boot is pending, even though the live value differs");
  expect (acc_muxreq_classify (0, b1, b2, 0) == ACC_MUXREQ_VERIFIED,
          "later boot running the requested mode is verified");
  expect (acc_muxreq_classify (0, b1, b2, 1) == ACC_MUXREQ_FAILED,
          "later boot still in the old mode is failed");
  expect (acc_muxreq_classify (1, b1, b2, -1) == ACC_MUXREQ_NONE,
          "unknown live value claims nothing");
  expect (acc_muxreq_classify (2, b1, b2, 1) == ACC_MUXREQ_NONE,
          "out-of-range request is ignored");
  expect (acc_muxreq_classify (1, NULL, b2, 1) == ACC_MUXREQ_NONE,
          "record without a boot id is ignored");

  g_print ("MUX failure reason from the journal\n");
  const gchar *log =
    "[INFO  asus_shutdown] Applying deferred GPU attribute gpu_mux_mode = 0\n"
    "asus_armoury: Failed to set current_value: (result): 0x0\n"
    "[ERROR asusd::asus_armoury] Could not apply queued GPU attribute "
    "gpu_mux_mode = 0: Io(Os { code: 5 })\n";
  gchar *r = acc_muxreq_reason_from_log (log);
  expect (r && g_str_has_prefix (r, "[ERROR asusd::asus_armoury] Could not"),
          "asusd's line wins over the kernel line");
  g_free (r);
  r = acc_muxreq_reason_from_log ("asus_armoury: Failed to set current_value: (result): 0x0\n");
  expect (r && strstr (r, "Failed to set current_value"),
          "kernel line is used when asusd said nothing");
  g_free (r);
  r = acc_muxreq_reason_from_log ("gpu_mux_mode changed\n");
  expect (r == NULL, "no failure line gives no reason");
  g_free (r);
  expect (acc_muxreq_reason_from_log (NULL) == NULL, "NULL log is safe");

  g_print ("supergfxd leftover detection\n");
  expect (acc_gfx_text_blacklists_nvidia ("# Automatically generated by supergfxd\n"
                                          "blacklist nouveau\nblacklist nvidia_drm\n"
                                          "blacklist nvidia\n"),
          "supergfxd's Integrated file blacklists nvidia");
  expect (!acc_gfx_text_blacklists_nvidia ("blacklist nouveau\noptions nvidia-drm modeset=1\n"),
          "nouveau-only blacklist is not an nvidia blacklist");
  expect (!acc_gfx_text_blacklists_nvidia ("blacklist nvidia_drm\n"),
          "nvidia_drm alone does not count");
  expect (acc_gfx_text_blacklists_nvidia ("  blacklist\tnvidia  \n"),
          "whitespace variants are recognised");
  expect (!acc_gfx_text_blacklists_nvidia (NULL), "NULL text is safe");

  g_print ("Integrated mode is never offered unverified\n");
  AccGfxState st;
  memset (&st, 0, sizeof st);
  st.has_dgpu_disable = TRUE;
  expect (!acc_gfx_integrated_supported (&st),
          "an unverified dgpu_disable attribute is not used");

  g_print ("the host command table\n");
  expect (acc_command_from_id ("service-active") == ACC_CMD_SERVICE_ACTIVE,
          "a command id maps back to its command");
  expect (acc_command_from_id ("no-such-command") == -1,
          "an unknown command id is refused");
  expect (acc_command_from_id (NULL) == -1, "a NULL command id is refused");
  {
    gboolean distinct = TRUE;
    for (gint i = 0; i < ACC_CMD_COUNT && distinct; i++)
      for (gint j = i + 1; j < ACC_CMD_COUNT; j++)
        if (g_strcmp0 (acc_command_id ((AccCommand) i),
                       acc_command_id ((AccCommand) j)) == 0)
          distinct = FALSE;
    expect (distinct, "every command has its own id");
  }
  expect (acc_command_arg_ok (ACC_CMD_SERVICE_ACTIVE, "asusd"),
          "asusd is an allowed service");
  expect (!acc_command_arg_ok (ACC_CMD_SERVICE_ACTIVE, "sshd"),
          "another service is refused");
  expect (!acc_command_arg_ok (ACC_CMD_SERVICE_ACTIVE, "-rfkill"),
          "an argument that looks like a flag is refused");
  expect (!acc_command_arg_ok (ACC_CMD_SMART_HEALTH, "/dev/sdb"),
          "an unknown block device is refused");

  g_print ("the helper whitelist\n");
  expect (acc_command_helper_action_ok ("set-perf"),
          "set-perf is one of the helper's verbs");
  expect (!acc_command_helper_action_ok ("set-anything"),
          "an unknown verb is refused");
  expect (acc_command_helper_value_ok ("set-charge", "80"),
          "80 is an allowed charge limit");
  expect (!acc_command_helper_value_ok ("set-charge", "55"),
          "55 is not an allowed charge limit");
  expect (!acc_command_helper_value_ok ("set-kbd", "9"),
          "9 is not an allowed keyboard level");

  g_print ("sysfs write capability\n");
  {
    gchar *dir = g_dir_make_tmp ("acc-check-XXXXXX", NULL);
    expect (dir != NULL, "a temporary directory can be created");
    if (dir)
      {
        gchar *w = g_build_filename (dir, "writable", NULL);
        gchar *r = g_build_filename (dir, "readonly", NULL);
        expect (g_file_set_contents (w, "80\n", -1, NULL),
                "a writable test file can be written");
        expect (g_file_set_contents (r, "0\n", -1, NULL),
                "a read-only test file can be written once");
        expect (g_chmod (w, 0644) == 0, "the writable file is 0644");
        expect (g_chmod (r, 0444) == 0, "the read-only file is 0444");
        expect (acc_dev_file_root_writable (w),
                "a 0644 attribute is writable by root");
        expect (!acc_dev_file_root_writable (r),
                "a 0444 attribute is not writable by root");
        expect (!acc_dev_file_root_writable (NULL),
                "a NULL path is not writable");
        expect (!acc_dev_file_root_writable ("/no/such/attribute"),
                "a missing path is not writable");
        g_unlink (w);
        g_unlink (r);
        g_free (w);
        g_free (r);
        g_rmdir (dir);
        g_free (dir);
      }
  }

  g_print ("helper failure reasons\n");
  expect (acc_ctl_exit_reason (0) == NULL,
          "success has no failure reason");
  expect (g_strcmp0 (acc_ctl_exit_reason (4),
                     "the firmware refused the value") == 0,
          "exit 4 names a firmware refusal");
  expect (g_strcmp0 (acc_ctl_exit_reason (126),
                     "authorization was dismissed") == 0,
          "exit 126 names a dismissed polkit prompt");
  expect (g_strcmp0 (acc_ctl_exit_reason (127),
                     "authorization was not completed") == 0,
          "exit 127 names an uncompleted authorization");
  expect (g_strcmp0 (acc_ctl_exit_reason (1),
                     "the helper is not installed or the setting is read-only") == 0,
          "exit 1 names a missing or read-only interface");
  {
    /* Regression guard for the battery controls: an authorization failure
     * (pkexec 126/127) must never be reported as a firmware refusal or a
     * read-only interface, and each outcome needs its own reason so the
     * user is told what really happened. */
    const int codes[] = { 1, 4, 126, 127 };
    gboolean distinct = TRUE, all_named = TRUE;
    for (guint i = 0; i < G_N_ELEMENTS (codes); i++)
      {
        const gchar *ri = acc_ctl_exit_reason (codes[i]);
        if (!ri || !*ri)
          all_named = FALSE;
        for (guint k = i + 1; k < G_N_ELEMENTS (codes); k++)
          if (g_strcmp0 (ri, acc_ctl_exit_reason (codes[k])) == 0)
            distinct = FALSE;
      }
    expect (all_named, "every battery outcome (1, 4, 126, 127) has a reason");
    expect (distinct,
            "read-only, firmware, dismissed and uncompleted stay distinct");
    expect (strstr (acc_ctl_exit_reason (127), "authorization") != NULL,
            "exit 127 is an authorization outcome");
    expect (strstr (acc_ctl_exit_reason (126), "dismissed") != NULL,
            "exit 126 says the prompt was dismissed");
    expect (strstr (acc_ctl_exit_reason (4), "firmware") != NULL,
            "exit 4 is blamed on the firmware");
    expect (strstr (acc_ctl_exit_reason (1), "read-only") != NULL,
            "exit 1 mentions the read-only interface");
    expect (acc_ctl_exit_reason (199) != NULL
            && g_strcmp0 (acc_ctl_exit_reason (199),
                          acc_ctl_exit_reason (127)) != 0,
            "an unknown code keeps its own generic reason");
  }

  expect (acc_ctl_last_error ()[0] == '\0',
          "no error is reported before the first write");

  g_print ("concurrent probe readers\n");
  {
    enum { NTHREADS = 4 };
    ProbeRaceOut outs[NTHREADS];
    GThread *ths[NTHREADS];
    gboolean spawned = TRUE;
    for (int i = 0; i < NTHREADS; i++)
      {
        outs[i].bad = 0;
        ths[i] = g_thread_new ("probe-race", probe_race_worker, &outs[i]);
        if (!ths[i])
          spawned = FALSE;
      }
    int bad = 0;
    for (int i = 0; i < NTHREADS; i++)
      {
        if (ths[i])
          g_thread_join (ths[i]);
        bad += outs[i].bad;
      }
    expect (spawned, "probe race threads spawned");
    expect (bad == 0, "concurrent probe reads stay consistent");
  }

  g_print ("the touchpad backend\n");
  expect (acc_touchpad_available ()
          || acc_touchpad_backend ()[0] == '\0',
          "the touchpad reports a backend or reports none");

  g_print ("the helper whitelist, verb by verb\n");
  {
    const gchar *const *acts = acc_command_helper_actions ();
    expect (acts && acts[0] && acts[1] && acts[2] && acts[3] && acts[4]
            && acts[5] == NULL, "exactly the five helper verbs are listed");
    expect (acc_command_helper_value_ok ("set-perf", "quiet")
            && acc_command_helper_value_ok ("set-perf", "balanced")
            && acc_command_helper_value_ok ("set-perf", "performance"),
            "the three profiles are allowed");
    expect (!acc_command_helper_value_ok ("set-perf", "turbo"),
            "an unknown profile is refused");
    expect (acc_command_helper_value_ok ("set-charge-mode", "0")
            && acc_command_helper_value_ok ("set-charge-mode", "2"),
            "the three charging policies are allowed");
    expect (!acc_command_helper_value_ok ("set-charge-mode", "3"),
            "an unknown charging policy is refused");
    expect (acc_command_helper_value_ok ("set-gpu-mux", "0")
            && acc_command_helper_value_ok ("set-gpu-mux", "1"),
            "both MUX values are allowed");
    expect (!acc_command_helper_value_ok ("set-gpu-mux", "2"),
            "an unknown MUX value is refused");
    expect (acc_command_helper_value_ok ("set-kbd", "3")
            && !acc_command_helper_value_ok ("set-kbd", "4"),
            "keyboard levels stop at 3");
    expect (!acc_command_helper_value_ok (NULL, "0")
            && !acc_command_helper_value_ok ("set-charge", NULL),
            "a NULL action or value is refused");
  }

  g_print ("the battery charge-limit presets\n");
  expect (battery_limit_preset (60) == 60, "60 % maps to the lifespan preset");
  expect (battery_limit_preset (80) == 80, "80 % maps to the balanced preset");
  expect (battery_limit_preset (100) == 100, "100 % maps to full");
  expect (battery_limit_preset (0) == 100, "0 (no limit) means a full charge");
  expect (battery_limit_preset (-1) == -1,
          "an unreadable limit matches no preset");
  expect (battery_limit_preset (55) == -1,
          "an unknown limit matches no preset");

  g_print ("the charge-limit interface choice\n");
  {
    const gboolean ex[] = { TRUE, TRUE };
    const gboolean wr[] = { FALSE, TRUE };
    expect (acc_dev_pick_charge_limit (ex, wr, 2) == 1,
            "the writable file wins over an earlier read-only one");
    const gboolean wr2[] = { TRUE, FALSE };
    expect (acc_dev_pick_charge_limit (ex, wr2, 2) == 0,
            "a writable first file is kept");
    const gboolean none[] = { FALSE, FALSE };
    expect (acc_dev_pick_charge_limit (none, none, 2) == -1,
            "no file is reported as no interface");
    const gboolean ro[] = { FALSE, TRUE };
    const gboolean nowr[] = { FALSE, FALSE };
    expect (acc_dev_pick_charge_limit (ro, nowr, 2) == 1,
            "a lone read-only file is still returned for the explanation");
    expect (acc_dev_pick_charge_limit (NULL, NULL, 2) == -1,
            "a NULL candidate list is safe");
  }

  g_print ("the GPU management helpers\n");
  expect (acc_gpu_mode_token_ok ("Hybrid")
          && acc_gpu_mode_token_ok ("AsusMuxDgpu"),
          "supergfxctl mode names are accepted");
  expect (!acc_gpu_mode_token_ok ("-m") && !acc_gpu_mode_token_ok ("bad mode")
          && !acc_gpu_mode_token_ok ("") && !acc_gpu_mode_token_ok (NULL),
          "options, spaces and empty names are refused");
  {
    gchar **l = acc_gpu_mode_list ("[Integrated, Hybrid, AsusMuxDgpu]");
    expect (g_strv_length (l) == 3 && g_strcmp0 (l[0], "Integrated") == 0
            && g_strcmp0 (l[2], "AsusMuxDgpu") == 0,
            "the supergfxctl supported list is parsed");
    expect (acc_gpu_mode_supported ("[Integrated, Hybrid]", "hybrid"),
            "the supported-mode check is case-insensitive");
    expect (!acc_gpu_mode_supported ("[Integrated, Hybrid]", "Vfio"),
            "a mode the daemon did not list is refused");
    g_strfreev (l);
  }

  g_print ("the host agent protocol handshake\n");
  expect (acc_agent_proto_ok ("1.0"), "the current agent version is accepted");
  expect (acc_agent_proto_ok (" 1.2 "), "a newer minor version is accepted");
  expect (!acc_agent_proto_ok ("2.0"), "another major version is refused");
  expect (!acc_agent_proto_ok ("0.9"), "an older major version is refused");
  expect (!acc_agent_proto_ok ("1"), "a version without a minor is refused");
  expect (!acc_agent_proto_ok ("1.0junk"), "trailing junk is refused");
  expect (!acc_agent_proto_ok (NULL) && !acc_agent_proto_ok (""),
          "a missing version is refused");
  expect (acc_agent_caps_have ("hardware,commands", "commands"),
          "a capability in the middle of the list is found");
  expect (!acc_agent_caps_have ("hardware,commands", "nightlight"),
          "a capability that is not advertised is refused");
  expect (!acc_agent_caps_have (NULL, "hardware")
          && !acc_agent_caps_have ("hardware", NULL),
          "a NULL list or name is refused");

  g_print ("the argument rules, kind by kind\n");
  expect (!acc_command_arg_ok (ACC_CMD_SERVICE_ACTIVE, NULL),
          "a command with a slot refuses a NULL argument");
  expect (!acc_command_arg_ok (ACC_CMD_SERVICE_ACTIVE, ""),
          "a command with a slot refuses an empty argument");
  expect (acc_command_arg_ok
            (ACC_CMD_JOURNAL_MUX, "e396355b-164b-47ac-bbfe-64007bfaf33c"),
          "a boot id is allowed");
  expect (!acc_command_arg_ok (ACC_CMD_JOURNAL_MUX, "not a boot id"),
          "a boot id with spaces and words is refused");
  expect (acc_command_arg_ok (ACC_CMD_NL_KDE_SET, "true")
          && acc_command_arg_ok (ACC_CMD_NL_KDE_SET, "false"),
          "the night-light bool accepts true and false");
  expect (!acc_command_arg_ok (ACC_CMD_NL_KDE_SET, "1"),
          "the night-light bool refuses 1");
  expect (!acc_command_arg_ok (ACC_CMD_PACKAGE_UPDATES, "x"),
          "a command without a slot refuses an argument");

  g_print ("the argv builder, for the kept commands\n");
  {
    gchar *err = NULL;
    gchar **argv = acc_command_argv
      (ACC_CMD_JOURNAL_MUX, "e396355b-164b-47ac-bbfe-64007bfaf33c", &err);
    if (argv)
      {
        gboolean stripped = FALSE;
        for (int i = 0; argv[i]; i++)
          if (g_strcmp0 (argv[i], "e396355b164b47acbbfe64007bfaf33c") == 0)
            stripped = TRUE;
        expect (stripped, "the journal gets the boot id without dashes");
      }
    else
      expect (g_strcmp0 (err, "journalctl is not installed") == 0,
              "a missing program is reported, not guessed");
    g_strfreev (argv);
    g_free (err);
  }
  {
    gchar *err = NULL;
    gchar **argv = acc_command_argv (ACC_CMD_SERVICE_ACTIVE, "sshd", &err);
    expect (argv == NULL, "an invalid service builds no argv at all");
    g_strfreev (argv);
    g_free (err);
  }
  expect (acc_command_id ((AccCommand) ACC_CMD_COUNT) == NULL,
          "one past the last command has no id");
  expect (acc_command_id ((AccCommand) 9999) == NULL,
          "an out-of-range command has no id");

  g_print ("the diagnostics classifiers\n");
  expect (acc_diag_classify_temp (-1, 85, 100) == ACC_DIAG_NOT_TESTED,
          "an unknown temperature is not tested");
  expect (acc_diag_classify_temp (60, 85, 100) == ACC_DIAG_HEALTHY,
          "a cool temperature is healthy");
  expect (acc_diag_classify_temp (90, 85, 100) == ACC_DIAG_ATTENTION,
          "a warm temperature needs attention");
  expect (acc_diag_classify_temp (101, 85, 100) == ACC_DIAG_PROBLEM,
          "a temperature over the critical threshold is a problem");
  expect (acc_diag_classify_storage_used (-1) == ACC_DIAG_NOT_TESTED,
          "unknown storage use is not tested");
  expect (acc_diag_classify_storage_used (50) == ACC_DIAG_HEALTHY
          && acc_diag_classify_storage_used (85) == ACC_DIAG_ATTENTION
          && acc_diag_classify_storage_used (96) == ACC_DIAG_PROBLEM,
          "storage use maps to three measured states");
  expect (acc_diag_classify_battery_health (-1) == ACC_DIAG_NOT_TESTED
          && acc_diag_classify_battery_health (90) == ACC_DIAG_HEALTHY
          && acc_diag_classify_battery_health (70) == ACC_DIAG_ATTENTION
          && acc_diag_classify_battery_health (50) == ACC_DIAG_PROBLEM,
          "battery health maps to four states honestly");

  g_print ("the diagnostics registry and the remaining classifiers\n");
  {
    GHashTable *ids = g_hash_table_new (g_str_hash, g_str_equal);
    gboolean unique = TRUE, named = TRUE, valid = TRUE;
    guint checks = 0;
    for (guint i = 0; i < acc_diag_def_count (); i++)
      {
        const AccDiagDef *d = acc_diag_def_at (i);
        if (!d->id || !*d->id || g_hash_table_contains (ids, d->id))
          unique = FALSE;
        else
          g_hash_table_add (ids, (gpointer) d->id);
        if (!d->title || !*d->title)
          named = FALSE;
        if (d->kind == ACC_DIAG_CHECK)
          {
            checks++;
            if (d->scope == 0)
              named = FALSE;
          }
        if (d->category < 0 || d->category >= ACC_DIAG_CAT_COUNT
            || acc_diag_def_find (d->id) != d)
          valid = FALSE;
      }
    expect (acc_diag_def_count () > 0 && unique,
            "every registered test has a unique id");
    expect (named, "every check has a title and can be selected by scope");
    expect (valid, "every test has a valid category and is found by its id");
    expect (acc_diag_scope_check_count (ACC_DIAG_ALL) == checks,
            "the all-scope count is the number of registered checks");
    expect (acc_diag_scope_total_count (ACC_DIAG_ALL) >= checks,
            "the total also counts the readings the registry reports");
    expect (acc_diag_def_find ("does.not.exist") == NULL,
            "an unknown test id is not found");
    g_hash_table_destroy (ids);

    guint with_scope = 0;
    for (int c = 0; c < ACC_DIAG_CAT_COUNT; c++)
      if (acc_diag_scope_for_category ((AccDiagCategory) c) != 0)
        with_scope++;
    expect (with_scope == ACC_DIAG_CAT_COUNT,
            "every category has its own scope bit");
    expect (acc_diag_scope_for_category ((AccDiagCategory) 99) == 0,
            "an invalid category has no scope");

    expect (acc_diag_status_id (ACC_DIAG_NOT_TESTED) != NULL
            && g_strcmp0 (acc_diag_status_id (ACC_DIAG_PROBLEM), "problem") == 0
            && g_strcmp0 (acc_diag_kind_id (ACC_DIAG_FACT), "fact") == 0
            && acc_diag_category_label (ACC_DIAG_CAT_COOLING) != NULL,
            "status, kind and category names are all defined");
  }

  expect (acc_diag_classify_memory_used (-1) == ACC_DIAG_NOT_TESTED
          && acc_diag_classify_memory_used (50) == ACC_DIAG_HEALTHY
          && acc_diag_classify_memory_used (90) == ACC_DIAG_ATTENTION
          && acc_diag_classify_memory_used (99) == ACC_DIAG_PROBLEM,
          "memory use maps to all four states");
  expect (acc_diag_classify_cycles (-1) == ACC_DIAG_NOT_TESTED
          && acc_diag_classify_cycles (100) == ACC_DIAG_HEALTHY
          && acc_diag_classify_cycles (600) == ACC_DIAG_ATTENTION
          && acc_diag_classify_cycles (900) == ACC_DIAG_ATTENTION,
          "battery cycles are wear, and are never reported as a fault");
  expect (acc_diag_classify_fan (FALSE, 0, 90) == ACC_DIAG_NOT_TESTED,
          "an unreadable fan is not tested, not healthy");
  expect (acc_diag_classify_fan (TRUE, 0, 40) == ACC_DIAG_HEALTHY,
          "0 RPM at idle is normal and needs nothing");
  expect (acc_diag_classify_fan (TRUE, 0, 90) == ACC_DIAG_ATTENTION,
          "0 RPM while the CPU is hot needs attention");

  {
    const guint8 on[5]  = { 6, 0, 0, 0, 1 };
    const guint8 off[5] = { 6, 0, 0, 0, 0 };
    const guint8 cut[3] = { 6, 0, 0 };
    expect (acc_diag_decode_secure_boot (on, 5) == 1
            && acc_diag_decode_secure_boot (off, 5) == 0,
            "Secure Boot decodes enabled and disabled");
    expect (acc_diag_decode_secure_boot (cut, 3) == -1
            && acc_diag_decode_secure_boot (NULL, 0) == -1,
            "a short or missing EFI variable is unreadable, not disabled");

    gchar *t = NULL;
    expect (acc_diag_classify_taint (-1, TRUE, &t) == ACC_DIAG_NOT_TESTED
            && t && *t, "an unreadable taint state is not tested");
    g_free (t); t = NULL;
    expect (acc_diag_classify_taint (0, TRUE, &t) == ACC_DIAG_HEALTHY,
            "a clean kernel is healthy");
    g_free (t); t = NULL;
    expect (acc_diag_classify_taint (1 << 0, TRUE, &t) == ACC_DIAG_HEALTHY,
            "a proprietary driver alone is expected, not a problem");
    g_free (t); t = NULL;
    expect (acc_diag_classify_taint ((1 << 13) | (1 << 0), TRUE, &t)
            == ACC_DIAG_PROBLEM,
            "an unsigned module with Secure Boot on is a problem");
    g_free (t); t = NULL;
    expect (acc_diag_classify_taint (1 << 13, FALSE, &t)
            == ACC_DIAG_ATTENTION,
            "an unsigned module without Secure Boot needs attention");
    g_free (t); t = NULL;
    expect (acc_diag_classify_taint (1 << 7, FALSE, &t)
            == ACC_DIAG_ATTENTION,
            "a kernel oops is never reported as healthy");
    g_free (t);
  }

  {
    AccSmartInfo si;
    const gchar *garbage = "this is not smartctl output";
    const gchar *denied =
      "{\"smart_status\":{\"passed\":true},"
       "\"messages\":[{\"string\":\"Permission denied\"}]}";
    const gchar *nvme =
      "{\"smart_status\":{\"passed\":true},"
       "\"nvme_smart_health_information_log\":{"
       "\"critical_warning\":0,\"temperature\":310,"
       "\"available_spare\":100,\"percentage_used\":4,"
       "\"media_errors\":0}}";
    expect (!acc_diag_smart_parse (garbage, &si),
            "text that is not smartctl output is not a drive verdict");
    expect (!acc_diag_smart_parse (denied, &si),
            "a permission failure is not a failing drive");
    expect (!acc_diag_smart_parse ("", &si)
            && !acc_diag_smart_parse (NULL, &si),
            "empty SMART output is not tested");
    expect (acc_diag_smart_parse (nvme, &si) && si.passed
            && si.temperature_c > 36.0 && si.temperature_c < 38.0
            && si.percentage_used == 4,
            "a healthy NVMe log is parsed, with Kelvin converted");

    gchar *obs = NULL, *why = NULL;
    expect (acc_diag_classify_smart (&si, &obs, &why) == ACC_DIAG_HEALTHY
            && obs && strstr (obs, "SMART passed")
            && why && *why,
            "a passed drive is healthy and says what was measured");
    g_free (obs); g_free (why);

    si.passed = FALSE;
    obs = why = NULL;
    expect (acc_diag_classify_smart (&si, &obs, &why) == ACC_DIAG_PROBLEM
            && why && strstr (why, "self-assessment"),
            "a drive that fails its own test is a problem, with the reason");
    g_free (obs); g_free (why);

    obs = why = NULL;
    expect (acc_diag_classify_smart (NULL, &obs, &why) == ACC_DIAG_NOT_TESTED
            && why && *why,
            "no SMART data yields a reason, never a verdict");
    g_free (obs); g_free (why);

    si.percentage_used = 97;
    obs = why = NULL;
    expect (acc_diag_classify_smart (&si, &obs, &why) == ACC_DIAG_PROBLEM,
            "used-up flash endurance is a problem");
    g_free (obs); g_free (why);
  }

  g_print ("the diagnostics report, PDF and history\n");
  {
    gchar *dir = g_dir_make_tmp ("acc-diag-XXXXXX", NULL);
    expect (dir != NULL, "a temporary history directory is created");
    gchar *hpath = g_build_filename (dir, "20990101-000000.diag", NULL);
    const gchar *sample =
      "asuscraft-diag\t1\n"
      "H\tstamp\t2099-01-01 00:00:00\n"
      "H\tscope\t63\n"
      "H\tsummary\t1 healthy, 0 attention, 0 problem, 1 not tested\n"
      "H\thost_model\tTest Laptop\n"
      "H\thost_vendor\tTest Vendor\n"
      "H\thost_bios\t1.0\n"
      "H\tos\tTest OS\n"
      "H\tkernel\t6.0\n"
      "H\tcpu\tTest CPU\n"
      "H\tcores\t4\n"
      "H\tthreads\t8\n"
      "H\tram_gb\t16.00\n"
      "R\ttest.one\t0\t0\tFirst check\tdetected A\tdetail A\t\n"
      "R\ttest.two\t1\t3\tSecond check\tdetected B\tdetail B\tdo something\n";
    expect (g_file_set_contents (hpath, sample, -1, NULL),
            "a sample history file is written");
    acc_diag_history_set_dir (dir);

    GPtrArray *list = acc_diag_history_list ();
    expect (list->len == 1, "the history lists the saved scan");
    if (list->len == 1)
      {
        AccDiagEntry *e = (AccDiagEntry *) g_ptr_array_index (list, 0);
        expect (g_strcmp0 (e->stamp, "2099-01-01 00:00:00") == 0,
                "the history keeps the scan date");
      }
    acc_diag_history_free_list (list);

    AccDiagReport *rep = acc_diag_history_load ("20990101-000000");
    expect (rep != NULL && rep->results->len == 2,
            "the history report loads with both checks");
    gchar *txt = acc_diag_text (rep);
    expect (txt && strstr (txt, "ASUSCraft PC Health report")
            && strstr (txt, "First check") && strstr (txt, "Not Tested"),
            "the text report carries the measured results");
    g_free (txt);

    gchar *pdf = g_build_filename (dir, "report.pdf", NULL);
    gchar *err = NULL;
    expect (acc_diag_pdf_save (rep, pdf, &err), "the PDF report is generated");
    gchar *pdfdata = NULL;
    gsize pdflen = 0;
    expect (g_file_get_contents (pdf, &pdfdata, &pdflen, NULL)
            && pdflen > 800 && strncmp (pdfdata, "%PDF", 4) == 0,
            "the PDF has a real header and content");
    g_free (pdfdata);
    g_free (err);

    gchar *saved = NULL;
    expect (acc_diag_history_save (rep, &saved, &err),
            "the loaded report is saved again");
    if (saved)
      {
        gchar *sp = g_build_filename (dir, "20990101-000000-2.diag", NULL);
        GStatBuf st;
        expect (g_stat (sp, &st) == 0 && (st.st_mode & 0777) == 0600,
                "history files are private (0600)");
        g_free (sp);
      }
    GPtrArray *list2 = acc_diag_history_list ();
    expect (list2->len == 2, "the second save appears in the history");
    acc_diag_history_free_list (list2);

    AccDiagReport *again = saved ? acc_diag_history_load (saved) : NULL;
    gchar *cmp = acc_diag_compare (rep, again);
    expect (cmp && strstr (cmp, "2 unchanged") && strstr (cmp, "0 changed"),
            "comparing two identical scans finds no change");
    g_free (cmp);
    acc_diag_report_free (again);

    expect (saved && acc_diag_history_delete (saved, &err),
            "one history entry is deleted");
    GPtrArray *list3 = acc_diag_history_list ();
    expect (list3->len == 1, "the deleted entry is gone");
    acc_diag_history_free_list (list3);

    expect (acc_diag_count_kind (rep, ACC_DIAG_NOT_TESTED, ACC_DIAG_CHECK) == 1,
            "a 1.2.9 history row without a kind loads as a check");

    {
      /* A reading must stay a reading after a reload: the saved file
       * carries the kind, so it never comes back as a passing check. */
      AccDiagReport *rr = g_new0 (AccDiagReport, 1);
      rr->results = g_ptr_array_new_with_free_func (
        (GDestroyNotify) acc_diag_result_free);
      rr->stamp = g_strdup ("2099-01-02 00:00:00");
      rr->id = g_strdup ("20990102-000000");

      AccDiagResult *chk = g_new0 (AccDiagResult, 1);
      chk->id = g_strdup ("test.check");
      chk->title = g_strdup ("A judged check");
      chk->kind = ACC_DIAG_CHECK;
      chk->status = ACC_DIAG_HEALTHY;
      chk->observed = g_strdup ("measured");
      chk->why = g_strdup ("within range");
      chk->detail = g_strdup ("/proc/test");
      chk->action = g_strdup ("");
      g_ptr_array_add (rr->results, chk);

      AccDiagResult *fact = g_new0 (AccDiagResult, 1);
      fact->id = g_strdup ("test.reading");
      fact->title = g_strdup ("A reading");
      fact->kind = ACC_DIAG_FACT;
      fact->status = ACC_DIAG_HEALTHY;
      fact->observed = g_strdup ("detected");
      fact->why = g_strdup ("");
      fact->detail = g_strdup ("/proc/test");
      fact->action = g_strdup ("");
      g_ptr_array_add (rr->results, fact);

      gchar *rid = NULL;
      expect (acc_diag_history_save (rr, &rid, &err),
              "a report with a reading is saved");
      AccDiagReport *back = rid ? acc_diag_history_load (rid) : NULL;
      expect (back && acc_diag_count (back, ACC_DIAG_HEALTHY) == 1,
              "the reloaded report counts only the judged check");
      expect (back
              && acc_diag_count_kind (back, ACC_DIAG_HEALTHY, ACC_DIAG_FACT) == 1,
              "the reading comes back as a reading, not as a pass");
      expect (back && acc_diag_count_all (back, ACC_DIAG_HEALTHY) == 2,
              "the all-kind count still sees both results");
      acc_diag_report_free (back);
      g_free (rid);
      acc_diag_report_free (rr);
    }

    acc_diag_report_free (rep);
    acc_diag_history_set_dir (NULL);
    g_free (saved);
    g_free (err);
    g_free (pdf);
    g_remove (hpath);
    g_rmdir (dir);
    g_free (hpath);
    g_free (dir);
  }

  g_print ("the graphics-mode verdict from mocked hardware\n");
  {
    AccGpuProbe p;
    AccGpuVerdict v;

    v = acc_gpu_classify (NULL);
    expect (v.mode == ACC_GPU_MODE_UNKNOWN && !v.confident,
            "no probe data is Unknown");

    memset (&p, 0, sizeof p);
    p.mux = p.edp = -1;
    v = acc_gpu_classify (&p);
    expect (v.mode == ACC_GPU_MODE_UNKNOWN && !v.confident
            && strstr (v.evidence, "No display controller"),
            "a machine with no display controller is Unknown, with the reason");

    /* the panel cannot be anywhere else when there is one GPU */
    memset (&p, 0, sizeof p);
    p.mux = p.edp = -1;
    p.intel_present = p.intel_bound = TRUE;
    g_strlcpy (p.intel_name, "Mock Intel Graphics", sizeof p.intel_name);
    v = acc_gpu_classify (&p);
    expect (v.mode == ACC_GPU_MODE_IGPU && v.confident && !v.conflict,
            "an integrated-only machine is Integrated");

    memset (&p, 0, sizeof p);
    p.mux = p.edp = -1;
    p.nvidia_present = p.nvidia_bound = TRUE;
    g_strlcpy (p.nvidia_name, "Mock NVIDIA GPU", sizeof p.nvidia_name);
    v = acc_gpu_classify (&p);
    expect (v.mode == ACC_GPU_MODE_DGPU && v.confident && !v.conflict,
            "a discrete-only machine is Dedicated");

    /* NVIDIA hardware with no driver, no MUX, no daemon and no connector
     * answer proves nothing about the wiring: this must stay Unknown. */
    memset (&p, 0, sizeof p);
    p.mux = p.edp = -1;
    p.intel_present = p.intel_bound = TRUE;
    p.nvidia_present = TRUE;
    v = acc_gpu_classify (&p);
    expect (v.mode == ACC_GPU_MODE_UNKNOWN && !v.confident,
            "an idle NVIDIA GPU never makes the mode Dedicated");
    expect (strstr (v.evidence, "neither the firmware MUX") != NULL,
            "the Unknown verdict says which sources were silent");
    expect (strstr (v.note, "supergfxd is not running") != NULL,
            "a stopped daemon is named as a reason, not hidden");

    /* the normal hybrid laptop: all three sources agree */
    memset (&p, 0, sizeof p);
    p.intel_present = p.intel_bound = TRUE;
    p.nvidia_present = p.nvidia_bound = TRUE;
    p.mux = 1;
    p.edp = 0;
    p.supergfxd_running = TRUE;
    g_strlcpy (p.sgfx_mode, "Hybrid", sizeof p.sgfx_mode);
    v = acc_gpu_classify (&p);
    expect (v.mode == ACC_GPU_MODE_HYBRID && v.confident && !v.conflict,
            "a hybrid machine is Hybrid and confident");
    expect (strstr (v.evidence, "firmware MUX")
            && strstr (v.evidence, "confirmed by supergfxctl")
            && strstr (v.evidence, "confirmed by the DRM connector"),
            "the evidence names every source that agreed");

    /* the firmware moved the panel to the discrete GPU */
    memset (&p, 0, sizeof p);
    p.intel_present = p.intel_bound = TRUE;
    p.nvidia_present = p.nvidia_bound = TRUE;
    p.mux = 0;
    p.edp = 1;
    p.supergfxd_running = TRUE;
    g_strlcpy (p.sgfx_mode, "AsusMuxDgpu", sizeof p.sgfx_mode);
    v = acc_gpu_classify (&p);
    expect (v.mode == ACC_GPU_MODE_DGPU && v.confident && !v.conflict,
            "the MUX on the discrete GPU is Dedicated, confirmed");

    /* the daemon alone is cached state: it is reported with a caveat */
    memset (&p, 0, sizeof p);
    p.mux = p.edp = -1;
    p.intel_present = p.intel_bound = TRUE;
    p.nvidia_present = p.nvidia_bound = TRUE;
    p.supergfxd_running = TRUE;
    g_strlcpy (p.sgfx_mode, "Hybrid", sizeof p.sgfx_mode);
    v = acc_gpu_classify (&p);
    expect (v.mode == ACC_GPU_MODE_HYBRID && !v.confident,
            "one source alone is reported without confidence");
    expect (strstr (v.note, "Only one source answered") != NULL,
            "the lone-source caveat is stated, not silent");

    /* the sources disagree: the firmware is primary, the conflict is kept */
    memset (&p, 0, sizeof p);
    p.intel_present = p.intel_bound = TRUE;
    p.nvidia_present = p.nvidia_bound = TRUE;
    p.mux = 1;
    p.edp = -1;
    p.supergfxd_running = TRUE;
    g_strlcpy (p.sgfx_mode, "Integrated", sizeof p.sgfx_mode);
    v = acc_gpu_classify (&p);
    expect (v.mode == ACC_GPU_MODE_HYBRID && v.conflict && !v.confident,
            "a disagreement between sources is flagged, not smoothed over");
    expect (strstr (v.note, "supergfxctl reports Integrated") != NULL,
            "the disagreeing source and its value are both named");

    /* a daemon that claims Hybrid on an Intel-only machine is degraded */
    memset (&p, 0, sizeof p);
    p.mux = p.edp = -1;
    p.intel_present = p.intel_bound = TRUE;
    p.supergfxd_running = TRUE;
    g_strlcpy (p.sgfx_mode, "Hybrid", sizeof p.sgfx_mode);
    v = acc_gpu_classify (&p);
    expect (v.mode == ACC_GPU_MODE_IGPU,
            "a Hybrid claim with no NVIDIA GPU degrades to Integrated");

    g_strlcpy (p.sgfx_mode, "AsusMuxDgpu", sizeof p.sgfx_mode);
    v = acc_gpu_classify (&p);
    expect (v.mode == ACC_GPU_MODE_IGPU
            && strstr (v.evidence, "Only an integrated"),
            "a Dedicated claim with no NVIDIA GPU is not trusted");

    expect (g_strcmp0 (acc_gpu_mode_id (ACC_GPU_MODE_HYBRID), "hybrid") == 0
            && g_strcmp0 (acc_gpu_mode_id ((AccGpuMode) 99), "unknown") == 0
            && strstr (acc_gpu_mode_label (ACC_GPU_MODE_IGPU), "Integrated")
            && strstr (acc_gpu_mode_label (ACC_GPU_MODE_DGPU), "Dedicated"),
            "each graphics mode has a stable id and a plain-language label");
  }

  g_print ("the display output summary\n");
  {
    DisplayOut o;
    memset (&o, 0, sizeof o);
    g_strlcpy (o.connector, "card0-eDP-1", sizeof o.connector);
    g_strlcpy (o.status, "connected", sizeof o.status);
    o.enabled = TRUE;
    o.mode_count = 2;
    o.modes = g_strdup ("2880x1620\n1920x1080");
    gchar *sum = display_out_summary (&o);
    expect (sum && strstr (sum, "connected") && strstr (sum, "enabled")
            && strstr (sum, "2 modes") && strstr (sum, "2880x1620"),
            "status, enabled, count and preferred mode are all present");
    g_free (sum);
    g_free (o.modes);
  }

  g_print ("\n%d failure(s)\n", s_fail);
  return s_fail;
}

int
main (int argc, char **argv)
{
  /* The environment's locale decides how the console output is encoded.
   * GTK does this when the interface starts; the read-only reports have
   * to do it themselves, or their dashes come out as question marks. */
  setlocale (LC_ALL, "");

  if (argc > 1 && (strcmp (argv[1], "--version") == 0
                   || strcmp (argv[1], "-v") == 0))
    {
      g_print ("asuscraft %s\n", ACC_VERSION);
      return 0;
    }

  if (argc > 1 && strcmp (argv[1], "--check") == 0)
    return unit_checks () ? 1 : 0;

  if (argc > 1 && (strcmp (argv[1], "--self-test") == 0
                   || strcmp (argv[1], "--specs") == 0))
    {
      self_test ();
      acc_brightness_shutdown ();
      /* non-zero so `make test` fails when the sign-in crypto self-test is broken */
      return acc_user_selftest () ? 0 : 1;
    }

  /* headless diagnostics: the same engine the PC Health page uses, with no
   * GUI. `--diag` prints the report, `--diag-pdf FILE` also writes the PDF. */
  if (argc > 1 && (strcmp (argv[1], "--diag") == 0
                   || strcmp (argv[1], "--diag-pdf") == 0))
    {
      AccDiagReport *rep = acc_diag_run (ACC_DIAG_ALL);
      gchar *txt = acc_diag_text (rep);
      g_print ("%s\n", txt ? txt : "");
      g_free (txt);
      gint rc = 0;
      if (strcmp (argv[1], "--diag-pdf") == 0 && argc > 2)
        {
          gchar *err = NULL;
          if (!acc_diag_pdf_save (rep, argv[2], &err))
            {
              g_printerr ("PDF not written: %s\n", err ? err : "?");
              rc = 1;
            }
          else
            g_print ("PDF written to %s\n", argv[2]);
          g_free (err);
        }
      acc_diag_report_free (rep);
      acc_brightness_shutdown ();
      return rc;
    }

  /* --page <name> and --screenshot <dir> are developer conveniences for
   * scripts and the documentation images. Consumed here so GtkApplication
   * never sees them as unknown options or files to open. */
  {
    int keep = 1;
    for (int i = 1; i < argc; i++)
      {
        if (strcmp (argv[i], "--page") == 0 && i + 1 < argc)
          {
            acc_ui_set_start_page (argv[++i]);
            continue;
          }
        if (g_str_has_prefix (argv[i], "--page="))
          {
            acc_ui_set_start_page (argv[i] + 7);
            continue;
          }
        if (strcmp (argv[i], "--screenshot") == 0 && i + 1 < argc)
          {
            acc_ui_set_screenshot_dir (argv[++i]);
            continue;
          }
        if (g_str_has_prefix (argv[i], "--screenshot="))
          {
            acc_ui_set_screenshot_dir (argv[i] + 13);
            continue;
          }
        argv[keep++] = argv[i];
      }
    argv[keep] = NULL;
    argc = keep;
  }

  /* arabic is the default language of the project */
#ifdef ACC_LANG_AR
  acc_i18n_set (ACC_LANG_AR);
#endif
  /* ...unless the user picked EN/ع in an earlier session */
  acc_i18n_load_pref ();

  AdwApplication *app = ADW_APPLICATION
    (g_object_new (ADW_TYPE_APPLICATION,
                   "application-id", APP_ID,
                   "flags", G_APPLICATION_NON_UNIQUE,
                   NULL));

  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (app, "shutdown", G_CALLBACK (on_shutdown), NULL);

  int status = g_application_run (G_APPLICATION (app), argc, argv);
  if (acc_ui_screenshot_failed ())
    status = 1;
  g_object_unref (app);
  return status;
}
