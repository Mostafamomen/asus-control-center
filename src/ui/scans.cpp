/* ui/scans.cpp - the Scans section
 *
 * Two surfaces, one primary section:
 *   1. a structured, read-only scan of the hardware, the ASUS Linux
 *      integration and the interfaces this kernel exposes; and
 *   2. the detailed diagnostic checks retained from 1.2.5 (ui/sysdiag.cpp).
 *
 * Every scan result is explicit about what was actually proven:
 *   SUPPORTED  provider exists AND a read (or the integration) was verified
 *   DETECTED   hardware or an interface was found, nothing was exercised
 *   VERIFY     an interface exists but there is no safe proof of support
 *   WARNING    something is present but conflicting or degraded
 *   FAILED     a check ran and failed
 *   NA         nothing is exposed by this kernel/desktop
 *
 * A scan never writes to the hardware. Write capability is reported as
 * "not tested" unless the provider itself verifies writes (asusd re-reads
 * its properties; the polkit helper verifies every value).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "scans.h"
#include "sysdiag.h"
#include "health.h"
#include "specs.h"
#include "theme.h"
#include "mcui.h"
#include "window.h"
#include "../i18n/i18n.h"
#include "../probe/battery.h"
#include "../probe/desktop.h"
#include "../probe/devs.h"
#include "../probe/display.h"
#include "../probe/dmi.h"
#include "../probe/gpu.h"
#include "../probe/hwmon.h"
#include "../probe/load.h"
#include "../probe/probe.h"
#include "../probe/sysinfo.h"
#include "../probe/gpudev.h"
#include "../control/agent.h"
#include "../control/asusd.h"
#include "../control/backlight.h"
#include "../control/brightness.h"
#include "../control/ctl.h"
#include "../control/nightlight.h"
#include "../control/touchpadctl.h"
#include "../apps/nvprocs.h"
#include <adwaita.h>
#include <string.h>
#include <sys/utsname.h>

#ifndef ACC_VERSION
#define ACC_VERSION "1.3.0"
#endif

#define POLKIT_ACTION \
  "/usr/share/polkit-1/actions/io.github.asuscontrolcenter.AsusControlCenter.policy"
#define HELPER_PATH "/usr/libexec/asus-control-center/acc-helper"

/* ------------------------------------------------------------------ model */
typedef enum
{
  SS_SUPPORTED = 0,
  SS_DETECTED,
  SS_VERIFY,
  SS_WARN,
  SS_FAILED,
  SS_NA
} ScanStatus;

typedef struct
{
  AccStr      group;
  AccStr      title;
  ScanStatus  status;
  gchar      *summary;
  gchar      *detail;
} ScanResult;

/* ------------------------------------------------------------------ state */
static GtkWidget *s_results = NULL;
static GtkWidget *s_status = NULL;
static GtkWidget *s_spin = NULL;
static GtkWidget *s_run = NULL;
static GtkWidget *s_export = NULL;
static GtkStack   *s_stack = NULL;
static GtkWidget  *s_tabs[2];
static gboolean    s_diag_built = FALSE;
static guint       s_scan_src = 0;
static GPtrArray  *s_data = NULL;
static GString    *s_report = NULL;

static GtkWidget *s_overview_scroll = NULL;

static const gchar *const s_tab_pages[2] = { "overview", "diagnostics" };

static void
results_free (gpointer p)
{
  ScanResult *r = (ScanResult *) p;
  g_free (r->summary);
  g_free (r->detail);
  g_free (r);
}

/* ------------------------------------------------------------------ text */
static const gchar *
status_text (ScanStatus st)
{
  switch (st)
    {
    case SS_SUPPORTED: return acc_tr (ACC_T_SUP_OK);
    case SS_DETECTED:  return acc_tr (ACC_T_SCAN_ST_DETECTED);
    case SS_VERIFY:    return acc_tr (ACC_T_SCAN_ST_VERIFY);
    case SS_WARN:      return acc_tr (ACC_T_SCAN_ST_WARN);
    case SS_FAILED:    return acc_tr (ACC_T_SCAN_ST_FAILED);
    default:           return acc_tr (ACC_T_SUP_NO);
    }
}

static void
status_classes (GtkWidget *w, ScanStatus st)
{
  gtk_widget_add_css_class (w, "pill");
  switch (st)
    {
    case SS_SUPPORTED:
    case SS_DETECTED: gtk_widget_add_css_class (w, "on"); break;
    case SS_VERIFY:
    case SS_WARN:     gtk_widget_add_css_class (w, "soon"); break;
    case SS_FAILED:   gtk_widget_add_css_class (w, "bad"); break;
    default:          gtk_widget_add_css_class (w, "off"); break;
    }
}

static const gchar *
status_icon (ScanStatus st)
{
  switch (st)
    {
    case SS_SUPPORTED: return "emblem-ok-symbolic";
    case SS_DETECTED:  return "dialog-information-symbolic";
    case SS_VERIFY:
    case SS_WARN:      return "dialog-warning-symbolic";
    case SS_FAILED:    return "dialog-error-symbolic";
    default:           return "action-unavailable-symbolic";
    }
}

static const gchar *
profile_label (AccProfile p)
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

/* ------------------------------------------------------------------ data */
static gchar *
dash (void)
{
  return g_strdup ("—");
}

static void
report_add (const ScanResult *r)
{
  if (!s_report)
    return;
  g_string_append_printf (s_report, "[%s] %s\n", status_text (r->status),
                          acc_tr (r->title));
  g_string_append_printf (s_report, "    %s\n",
                          r->summary && *r->summary ? r->summary : "—");
  if (r->detail)
    {
      gchar **lines = g_strsplit (r->detail, "\n", -1);
      for (guint i = 0; lines[i]; i++)
        g_string_append_printf (s_report, "      %s\n", lines[i]);
      g_strfreev (lines);
    }
}

static void
add (AccStr group, AccStr title, ScanStatus st, gchar *summary, gchar *detail)
{
  ScanResult *r = g_new0 (ScanResult, 1);
  r->group = group;
  r->title = title;
  r->status = st;
  r->summary = summary ? summary : dash ();
  r->detail = detail;
  g_ptr_array_add (s_data, r);
  report_add (r);
}

/* ------------------------------------------------------------------ scan */
static void
scan_identity (void)
{
  gchar *model  = dmi_product_full ();
  gchar *vendor = dmi_vendor ();
  gchar *bios   = dmi_bios_version ();
  gchar *board  = acc_read_trim ("/sys/class/dmi/id/board_name");
  gchar *serial = acc_read_trim ("/sys/class/dmi/id/product_serial");

  gchar *detail = g_strdup_printf ("product: %s\nvendor: %s\nboard: %s\n"
                                   "bios: %s\nserial: %s",
                                   model ? model : "-", vendor ? vendor : "-",
                                   board ? board : "-", bios ? bios : "-",
                                   serial ? serial : "-");
  add (ACC_T_SCAN_GRP_DEV, ACC_T_SCAN_MODEL,
       model && *model ? SS_DETECTED : SS_NA,
       g_strdup (model && *model ? model : "—"), detail);

  g_free (model);
  g_free (vendor);
  g_free (bios);
  g_free (board);
  g_free (serial);
}

static void
scan_platform (void)
{
  gchar *cpu = sysinfo_cpu ();
  add (ACC_T_SCAN_GRP_DEV, ACC_T_CPU,
       cpu && *cpu ? SS_DETECTED : SS_NA,
       g_strdup (cpu && *cpu ? cpu : "—"), NULL);
  g_free (cpu);

  GpuInfo g;
  gpu_read (&g);
  GString *gd = g_string_new (NULL);
  if (g.ok)
    {
      g_string_append_printf (gd, "driver: %s\n",
                              g.driver[0] ? g.driver : "-");
      if (g.mem_total_gb > 0)
        g_string_append_printf (gd, "VRAM: %.1f / %.1f GB\n",
                                g.mem_used_gb, g.mem_total_gb);
      if (g.temp_c > 0)
        g_string_append_printf (gd, "temperature: %.0f °C\n", g.temp_c);
      if (g.power_w >= 0)
        g_string_append_printf (gd, "power: %.0f W\n", g.power_w);
      g_string_append_printf (gd, "display output: %d", g.display_active);
    }
  else
    g_string_append (gd, "nvidia-smi or the vendor sysfs interface is not "
                        "readable here");
  add (ACC_T_SCAN_GRP_DEV, ACC_T_CARD_GPU, g.ok ? SS_DETECTED : SS_NA,
       g_strdup (g.ok && g.short_name[0] ? g.short_name : "—"),
       g_string_free (gd, FALSE));

  LoadInfo ld;
  acc_load_read (&ld);
  gchar *ssd = sysinfo_nvme_model ();
  gchar *mdetail = g_strdup_printf ("RAM: %.1f GB (%.0f%% used)\n"
                                    "disk: %.0f / %.0f GB\nNVMe: %s",
                                    ld.mem_total_gb, ld.mem_pct,
                                    ld.disk_used_gb, ld.disk_total_gb,
                                    ssd ? ssd : "-");
  gchar *msummary = g_strdup_printf ("%.1f GB RAM%s%s", ld.mem_total_gb,
                                     ssd && *ssd ? " · " : "",
                                     ssd && *ssd ? ssd : "");
  add (ACC_T_SCAN_GRP_DEV, ACC_T_HW_MEM, ld.mem_total_gb > 0 ? SS_DETECTED : SS_NA,
       msummary, mdetail);
  g_free (ssd);

  BatInfo b;
  battery_read (&b);
  GString *bd = g_string_new (NULL);
  if (b.ok)
    {
      g_string_append_printf (bd, "now: %.1f Wh\nfull: %.1f Wh\n"
                                 "design: %.1f Wh\n",
                              b.wh_now, b.wh_full, b.wh_design);
      if (b.wh_full > 0 && b.wh_design > 0)
        g_string_append_printf (bd, "health: %.0f%%\n",
                                b.wh_full / b.wh_design * 100.0);
      else
        g_string_append (bd, "health: —\n");
      if (b.cycle_count >= 0)
        g_string_append_printf (bd, "cycles: %d\n", b.cycle_count);
      else
        g_string_append (bd, "cycles: —\n");
      g_string_append_printf (bd, "charge limit: %d%%", b.threshold);
    }
  else
    g_string_append (bd, "no battery node was readable");
  add (ACC_T_SCAN_GRP_DEV, ACC_T_CARD_BATTERY, b.ok ? SS_DETECTED : SS_NA,
       b.ok ? g_strdup_printf ("%d%% · %s", b.capacity, b.status) : dash (),
       g_string_free (bd, FALSE));

  if (b.ok && b.wh_full > 0 && b.wh_design > 0)
    {
      gdouble hp = b.wh_full / b.wh_design * 100.0;
      add (ACC_T_SCAN_GRP_DEV, ACC_T_BAT_HEALTH,
           hp >= 80.0 ? SS_SUPPORTED : SS_WARN,
           g_strdup_printf ("%.0f%%", hp),
           g_strdup_printf ("full-charge capacity: %.1f Wh (measured)\n"
                            "design capacity: %.1f Wh (measured)\n"
                            "health: %.0f%% (calculated: full / design)\n"
                            "wear: %.0f%% (calculated)\ncycles: %d\n"
                            "AC adapter: %s",
                            b.wh_full, b.wh_design, hp, 100.0 - hp,
                            b.cycle_count,
                            b.ac_online ? "connected" : "not connected"));
    }
  else
    add (ACC_T_SCAN_GRP_DEV, ACC_T_BAT_HEALTH, SS_NA, dash (),
         g_strdup ("Capacity data is not available, so health cannot be "
                   "calculated."));

  DispInfo d;
  display_read (&d);
  gchar *ddetail = d.ok
    ? g_strdup_printf ("panel: %d × %d\nrefresh: %.0f Hz\n"
                       "backlight: %d / %d",
                       d.width, d.height, d.refresh_hz,
                       d.backlight_now, d.backlight_max)
    : g_strdup ("EDID or backlight node is not readable");
  add (ACC_T_SCAN_GRP_DEV, ACC_T_HW_DISPLAY, d.ok ? SS_DETECTED : SS_NA,
       d.ok ? g_strdup_printf ("%d × %d @ %.0f Hz", d.width, d.height,
                               d.refresh_hz)
            : dash (),
       ddetail);

  HwInfo h;
  hwmon_read (&h);
  GString *hd = g_string_new (NULL);
  if (h.t_cpu >= 0)
    g_string_append_printf (hd, "CPU: %.0f °C\n", h.t_cpu);
  if (h.t_board >= 0)
    g_string_append_printf (hd, "board: %.0f °C\n", h.t_board);
  if (h.t_nvme >= 0)
    g_string_append_printf (hd, "NVMe: %.0f °C\n", h.t_nvme);
  if (h.fans_ok)
    g_string_append_printf (hd, "CPU fan: %d RPM\nGPU fan: %d RPM",
                            h.fan_cpu, h.fan_gpu);
  else
    g_string_append (hd, "no fan sensor is exposed");
  add (ACC_T_SCAN_GRP_DEV, ACC_T_HW_COOLING,
       (h.t_cpu >= 0 || h.fans_ok) ? SS_DETECTED : SS_NA,
       h.t_cpu >= 0
         ? g_strdup_printf ("%.0f °C", h.t_cpu) : dash (),
       g_string_free (hd, FALSE));
}

static void
scan_asus (void)
{
  gchar *vendor = dmi_vendor ();
  gchar *model  = dmi_product_full ();
  gchar *vlow = vendor ? g_ascii_strdown (vendor, -1) : NULL;
  gboolean is_asus = vlow &&
    (strstr (vlow, "asus") != NULL || strstr (vlow, "asustek") != NULL);
  g_free (vlow);

  add (ACC_T_SCAN_GRP_ASUS, ACC_T_SCAN_ASUS_LAPTOP,
       is_asus ? SS_DETECTED : SS_NA,
       g_strdup (vendor && *vendor ? vendor : "—"),
       g_strdup_printf ("product: %s\nvendor string: %s\n"
                        "ASUS hardware is detected from DMI, never from a "
                        "model-name list.",
                        model ? model : "-", vendor ? vendor : "-"));
  g_free (vendor);
  g_free (model);

  gchar *mux  = acc_dev_wmi_file ("gpu_mux_mode");
  gchar *lim  = acc_dev_charge_limit_file ();
  gchar *kbd  = acc_dev_kbd_led_file ();
  gchar *arm  = acc_dev_armoury_file ("charge_mode");
  const gchar *wmi = acc_dev_wmi_dir ();
  gboolean asusd = acc_asusd_available ();

  GString *sum = g_string_new (NULL);
  GString *det = g_string_new (NULL);
#define SCAN_NOTE(cond, name, path)                                      \
  G_STMT_START {                                                        \
    if (cond) {                                                         \
      if (sum->len) g_string_append (sum, " · ");                        \
      g_string_append (sum, name);                                       \
      g_string_append_printf (det, "%s: %s\n", name, path ? path : "-"); \
    }                                                                   \
  } G_STMT_END
  SCAN_NOTE (wmi != NULL, "asus-wmi", wmi);
  SCAN_NOTE (arm != NULL, "asus-armoury", arm);
  SCAN_NOTE (mux != NULL, "gpu_mux_mode", mux);
  SCAN_NOTE (lim != NULL, "charge-limit", lim);
  SCAN_NOTE (kbd != NULL, "kbd-backlight", kbd);
  SCAN_NOTE (asusd, "asusd", "system bus");
#undef SCAN_NOTE

  gboolean any = sum->len > 0;
  if (!any)
    g_string_append (sum, "—");
  gchar *rel = acc_read_trim ("/proc/sys/kernel/osrelease");
  g_string_append_printf (det, "kernel: %s\n", rel ? rel : "unknown");
  g_free (rel);

  add (ACC_T_SCAN_GRP_ASUS, ACC_T_SCAN_ASUS_IF,
       any ? SS_DETECTED : SS_NA,
       g_string_free (sum, FALSE), g_string_free (det, FALSE));
  g_free (mux);
  g_free (lim);
  g_free (kbd);
  g_free (arm);
}

static void
scan_integration (void)
{
  /* asusd */
  gboolean asusd = acc_asusd_available ();
  AsusdProfileState ps;
  gboolean prof = acc_asusd_profiles (&ps);
  gchar *adetail = g_strdup_printf (
    "bus: system\nname: xyz.ljones.Asusd\n"
    "platform profile interface: %s\nprofile source: %s",
    prof ? "readable" : "not readable",
    prof ? profile_label (ps.active) : "—");
  add (ACC_T_SCAN_GRP_LINUX, ACC_T_SERVICE_ASUSD,
       asusd ? (prof ? SS_SUPPORTED : SS_DETECTED) : SS_NA,
       g_strdup (acc_tr (asusd ? ACC_T_RUNNING : ACC_T_STOPPED)), adetail);

  /* host agent */
  AccAgentState ast = acc_agent_state ();
  AccStr atxt = ast == ACC_AGENT_CONNECTED ? ACC_T_AGENT_OK
              : ast == ACC_AGENT_READY     ? ACC_T_AGENT_READY
                                           : ACC_T_AGENT_NO;
  const gchar *av = acc_agent_version ();
  gchar *adet = g_strdup_printf ("bus: session\nname: io.github.asuscontrolcenter.Agent\n"
                                 "version: %s\nsandboxed app: %s",
                                 av && *av ? av : "—",
                                 acc_agent_sandboxed () ? "yes" : "no");
  add (ACC_T_SCAN_GRP_LINUX, ACC_T_AGENT,
       ast == ACC_AGENT_CONNECTED ? SS_SUPPORTED
       : ast == ACC_AGENT_READY ? SS_DETECTED : SS_NA,
       g_strdup (acc_tr (atxt)), adet);

  /* privileged helper */
  gboolean helper = acc_ctl_available ();
  gchar *hdet = g_strdup_printf ("path: %s\nexecutable: %s\n"
                                 "helper out of date: %s\n"
                                 "verbs: set-charge, set-charge-mode, set-perf, "
                                 "set-gpu-mux, set-kbd",
                                 HELPER_PATH,
                                 helper ? "yes" : "no",
                                 acc_ctl_helper_stale () ? "yes" : "no");
  add (ACC_T_SCAN_GRP_LINUX, ACC_T_CAP_HELPER,
       helper ? SS_SUPPORTED : SS_NA,
       g_strdup (acc_tr (helper ? ACC_T_INSTALLED : ACC_T_MISSING)), hdet);

  /* polkit policy: host-side, so a sandbox may simply not see it */
  gboolean pol = g_file_test (POLKIT_ACTION, G_FILE_TEST_IS_REGULAR);
  gboolean sandboxed = acc_agent_sandboxed ();
  ScanStatus pst = pol ? SS_SUPPORTED : sandboxed ? SS_VERIFY : SS_NA;
  add (ACC_T_SCAN_GRP_LINUX, ACC_T_SCAN_POLKIT, pst,
       g_strdup (acc_tr (pol ? ACC_T_INSTALLED : ACC_T_MISSING)),
       g_strdup_printf ("path: %s\nvisible here: %s\n"
                        "action: io.github.asuscontrolcenter.AsusControlCenter",
                        POLKIT_ACTION, pol ? "yes" : "no"));
}

static void
scan_gpus (void)
{
  GpuDev devs[8];
  gint n = gpudev_read (devs, 8);
  gboolean intel = FALSE, nvidia = FALSE;
  const gchar *intel_drv = "", *nv_drv = "";
  GString *det = g_string_new (NULL);
  for (gint i = 0; i < n; i++)
    {
      if (devs[i].is_intel)
        {
          intel = TRUE;
          intel_drv = devs[i].driver;
        }
      if (devs[i].is_nvidia)
        {
          nvidia = TRUE;
          nv_drv = devs[i].driver;
        }
      g_string_append_printf (det, "%s: %s %s [%s] %s\n", devs[i].name,
                              devs[i].vendor, devs[i].pci_id, devs[i].driver,
                              devs[i].slot);
    }
  if (n == 0)
    g_string_append (det, "No DRM GPU was detected.\n");

  GpuInfo g;
  gpu_read (&g);
  gboolean nvmod = acc_ctl_nvidia_loaded ();

  add (ACC_T_SCAN_GRP_LINUX, ACC_T_GPU_IGPU, intel ? SS_DETECTED : SS_NA,
       g_strdup (intel ? intel_drv : "—"), g_strdup (det->str));

  add (ACC_T_SCAN_GRP_LINUX, ACC_T_GPU_DRV,
       nvidia ? (nvmod ? SS_SUPPORTED : SS_FAILED) : SS_NA,
       g_strdup (nvidia
                 ? (nvmod ? (g.driver[0] ? g.driver : nv_drv) : "not loaded")
                 : "no NVIDIA GPU"),
       g_strdup_printf ("kernel module: %s\nnvidia-smi: %s\nGPU: %s",
                        nvmod ? "loaded" : "not loaded",
                        g.ok ? "readable" : "not readable",
                        g.ok ? g.short_name : "not detected"));

  gboolean off = gpu_offload_available ();
  add (ACC_T_SCAN_GRP_LINUX, ACC_T_GPU_OFFLOAD, off ? SS_SUPPORTED : SS_NA,
       g_strdup (off ? "PRIME render offload" : "not available"),
       g_strdup ("__NV_PRIME_RENDER_OFFLOAD=1\n"
                 "__GLX_VENDOR_LIBRARY_NAME=nvidia\n"
                 "__VK_LAYER_NV_optimus=NVIDIA_only\n"
                 "Applied per launch; the global GPU mode is never changed."));

  g_string_free (det, TRUE);
}

static void
scan_interfaces (void)
{
  const gchar *read_ok = acc_tr (ACC_T_SCAN_READ_OK);
  const gchar *wr = acc_tr (ACC_T_SCAN_WRITE_UNTESTED);

  /* platform profile */
  {
    gchar *cur = acc_read_trim ("/sys/firmware/acpi/platform_profile");
    gchar *choices = acc_read_trim ("/sys/firmware/acpi/platform_profile_choices");
    AsusdProfileState ps;
    gboolean has = acc_asusd_profiles (&ps);
    AccProfile act = ACC_PROF_UNKNOWN;
    if (has)
      act = ps.active;
    else if (g_strcmp0 (cur, "quiet") == 0)
      act = ACC_PROF_QUIET;
    else if (g_strcmp0 (cur, "balanced") == 0)
      act = ACC_PROF_BALANCED;
    else if (g_strcmp0 (cur, "performance") == 0)
      act = ACC_PROF_PERFORMANCE;

    gboolean readable = has || (cur && *cur);
    add (ACC_T_SCAN_GRP_IF, ACC_T_PERF,
         readable ? SS_SUPPORTED : SS_NA,
         g_strdup_printf ("%s · %s", profile_label (act),
                          has ? "asusd" : "sysfs"),
         g_strdup_printf ("sysfs: %s\nchoices: %s\nasusd: %s\nread: %s\nwrite: %s\n"
                          "provider: asusd (read-back verified) or the polkit helper",
                          cur ? cur : "unreadable",
                          choices ? choices : "unreadable",
                          has ? "available" : "not available",
                          readable ? read_ok : acc_tr (ACC_T_SUP_NO), wr));
    g_free (cur);
    g_free (choices);
  }

  /* charge limit */
  {
    gchar *f = acc_dev_charge_limit_file ();
    gint v = f ? acc_read_int (f, -1) : -1;
    add (ACC_T_SCAN_GRP_IF, ACC_T_LIMIT_SET,
         v >= 0 ? SS_SUPPORTED : f ? SS_VERIFY : SS_NA,
         v >= 0 ? g_strdup_printf ("%d%%", v) : dash (),
         g_strdup_printf ("file: %s\nvalue: %d\nread: %s\nwrite: %s\n"
                          "allowed values: 60 / 80 / 100",
                          f ? f : "-", v,
                          v >= 0 ? read_ok : acc_tr (ACC_T_SUP_NO), wr));
    g_free (f);
  }

  /* charging policy */
  {
    gchar *f = acc_dev_wmi_file ("charge_mode");
    gint v = f ? acc_read_int (f, -1) : -1;
    const gchar *pol = v == 0 ? acc_tr (ACC_T_POL_STD)
                     : v == 1 ? acc_tr (ACC_T_POL_BAL)
                     : v == 2 ? acc_tr (ACC_T_POL_MAX) : "—";
    add (ACC_T_SCAN_GRP_IF, ACC_T_CHG_POL,
         v >= 0 ? SS_SUPPORTED : f ? SS_VERIFY : SS_NA,
         g_strdup (pol),
         g_strdup_printf ("file: %s\nvalue: %d\nread: %s\nwrite: %s",
                          f ? f : "-", v,
                          v >= 0 ? read_ok : acc_tr (ACC_T_SUP_NO), wr));
    g_free (f);
  }

  /* GPU MUX */
  {
    gchar *f = acc_dev_wmi_file ("gpu_mux_mode");
    gint v = f ? acc_read_int (f, -1) : -1;
    AsusdGpuState gs;
    gboolean has = acc_asusd_gpu (&gs);
    const gchar *mux = v == 0 ? acc_tr (ACC_T_GPU_ULT)
                    : v == 1 ? acc_tr (ACC_T_GPU_HYBRID) : "—";
    add (ACC_T_SCAN_GRP_IF, ACC_T_GPU_MODE,
         (v >= 0 || has) ? SS_SUPPORTED : f ? SS_VERIFY : SS_NA,
         g_strdup (mux),
         g_strdup_printf ("live: %d\nasusd queued: %d\n"
                          "asus-shutdown hook: %s\nread: %s\n"
                          "write: queued through asusd and applied at shutdown;\n"
                          "       the result is verified after the restart",
                          v, has ? gs.queued : -1,
                          has ? (gs.shutdown_known
                                 ? (gs.shutdown_ready ? "enabled" : "disabled")
                                 : "unknown") : "unknown",
                          v >= 0 ? read_ok : acc_tr (ACC_T_SUP_NO)));
    g_free (f);
  }

  /* dGPU power switch: a file is not proof */
  {
    gchar *f = acc_dev_wmi_file ("dgpu_disable");
    add (ACC_T_SCAN_GRP_IF, ACC_T_DGPU,
         f ? SS_VERIFY : SS_NA,
         g_strdup (f ? "dgpu_disable" : "—"),
         g_strdup_printf ("file: %s\n"
                          "Never used from a file's existence alone: the "
                          "attribute must be verified on the model first.",
                          f ? f : "-"));
    g_free (f);
  }

  /* keyboard backlight */
  {
    gchar *f = acc_dev_kbd_led_file ();
    gint v = f ? acc_read_int (f, -1) : -1;
    add (ACC_T_SCAN_GRP_IF, ACC_T_KBD,
         v >= 0 ? SS_SUPPORTED : f ? SS_VERIFY : SS_NA,
         v >= 0 ? g_strdup_printf ("%d / 3", v) : dash (),
         g_strdup_printf ("file: %s\nvalue: %d\nread: %s\nwrite: %s",
                          f ? f : "-", v,
                          v >= 0 ? read_ok : acc_tr (ACC_T_SUP_NO), wr));
    g_free (f);
  }

  /* panel backlight */
  {
    gdouble bl = acc_backlight_get ();
    add (ACC_T_SCAN_GRP_IF, ACC_T_HWRO,
         bl >= 0 ? SS_SUPPORTED : SS_NA,
         bl >= 0 ? g_strdup_printf ("%.0f%%", bl) : dash (),
         g_strdup_printf ("interface: /sys/class/backlight\nread: %s\n"
                          "write: systemd-logind Session.SetBrightness "
                          "(user session, no polkit)",
                          bl >= 0 ? read_ok : acc_tr (ACC_T_SUP_NO)));
  }

  /* OLED software dimming */
  {
    gboolean av = acc_brightness_available ();
    gdouble v = av ? acc_brightness_get () : -1;
    add (ACC_T_SCAN_GRP_IF, ACC_T_SOFTDIM,
         av ? SS_SUPPORTED : SS_NA,
         v >= 0 ? g_strdup_printf ("%.0f%%", v) : dash (),
         g_strdup_printf ("GSettings: org.gnome.shell.extensions."
                          "soft-brightness-plus\nrange: 10–100%%\n"
                          "provider: bundled GNOME Shell extension\n"
                          "read: %s\nwrite: %s",
                          av ? read_ok : acc_tr (ACC_T_SUP_NO), wr));
  }

  /* night light */
  {
    AccNightLight nl = acc_nightlight_read ();
    gchar *temp = nl.has_temperature
      ? g_strdup_printf ("%u K", nl.temperature) : g_strdup ("—");
    gchar *nd = g_strdup_printf ("desktop: %s\ntemperature: %s\n"
                                 "read: %s\nwrite: %s",
                                 acc_desktop_is_gnome () ? "GNOME"
                                 : acc_desktop_is_kde () ? "KDE Plasma" : "other",
                                 temp,
                                 nl.available ? read_ok
                                              : acc_tr (ACC_T_SUP_NO), wr);
    g_free (temp);
    add (ACC_T_SCAN_GRP_IF, ACC_T_NIGHT,
         nl.available ? SS_SUPPORTED : SS_NA,
         g_strdup (nl.available ? acc_tr (nl.enabled ? ACC_T_ON : ACC_T_OFF)
                                : "—"),
         nd);
  }

  /* touchpad */
  {
    gboolean av = acc_touchpad_available ();
    add (ACC_T_SCAN_GRP_IF, ACC_T_TOUCHPAD,
         av ? SS_SUPPORTED : SS_NA,
         g_strdup (av ? acc_touchpad_backend () : "—"),
         g_strdup_printf ("backend: %s\n"
                          "This is the desktop's own setting, not a hardware "
                          "register; where the desktop has none the control "
                          "reports it as unsupported.",
                          av ? acc_touchpad_backend () : "-"));
  }

  add (ACC_T_SCAN_GRP_LINUX, ACC_T_CHECK_STORAGE, SS_VERIFY,
       g_strdup (acc_tr (ACC_T_NAV_DIAG)),
       g_strdup ("SMART needs smartctl and is run explicitly in the "
                 "Diagnostics tab; a scan does not run a storage test."));

  /* fans: monitoring is real, control is not */
  {
    HwInfo h;
    hwmon_read (&h);
    add (ACC_T_SCAN_GRP_IF, ACC_T_CARD_FANS,
         h.fans_ok ? SS_DETECTED : SS_NA,
         h.fans_ok ? g_strdup_printf ("%d / %d RPM", h.fan_cpu, h.fan_gpu)
                   : dash (),
         g_strdup ("Monitoring only: this laptop's firmware exposes fan "
                   "sensors but no manual speed control."));
  }
}

static void
scan_environment (void)
{
  gchar *de = acc_desktop_is_gnome () ? g_strdup ("GNOME")
            : acc_desktop_is_kde ()   ? g_strdup ("KDE Plasma")
                                      : g_strdup ("other");
  add (ACC_T_SCAN_GRP_ENV, ACC_T_SCAN_DESKTOP, SS_DETECTED, de,
       g_strdup_printf ("XDG_CURRENT_DESKTOP=%s\nXDG_SESSION_TYPE=%s",
                        g_getenv ("XDG_CURRENT_DESKTOP") ?: "-",
                        g_getenv ("XDG_SESSION_TYPE") ?: "-"));

  struct utsname un;
  memset (&un, 0, sizeof un);
  uname (&un);
  gchar *rel = acc_read_trim ("/proc/sys/kernel/osrelease");
  add (ACC_T_SCAN_GRP_ENV, ACC_T_KERNEL,
       rel && *rel ? SS_DETECTED : SS_NA,
       g_strdup (rel && *rel ? rel : "—"),
       g_strdup_printf ("release: %s\nmachine: %s\n"
                        "pending firmware change: %s",
                        rel ? rel : "-", un.machine,
                        acc_dev_pending_reboot () ? "yes" : "no"));
  g_free (rel);

  gboolean sb = acc_agent_sandboxed ();
  add (ACC_T_SCAN_GRP_ENV, ACC_T_SCAN_SANDBOX, SS_DETECTED,
       g_strdup (acc_tr (sb ? ACC_T_SANDBOX : ACC_T_SCAN_NATIVE)),
       g_strdup (sb ? "Flatpak: the sandbox permissions come from the "
                      "Flatpak manifest; the host agent bridges the hardware."
                    : "Running directly on the host; no sandbox is involved."));
}

/* ------------------------------------------------------------------ UI */
static void
clear_results (void)
{
  if (!s_results)
    return;
  GtkWidget *ch = gtk_widget_get_first_child (s_results);
  while (ch)
    {
      GtkWidget *next = gtk_widget_get_next_sibling (ch);
      gtk_box_remove (GTK_BOX (s_results), ch);
      ch = next;
    }
}

static GtkWidget *
result_card (const ScanResult *r)
{
  GtkWidget *c = mc_card ();

  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *im = gtk_image_new_from_icon_name (status_icon (r->status));
  gtk_image_set_pixel_size (GTK_IMAGE (im), 18);
  gtk_widget_add_css_class (im, "cardicon");
  gtk_widget_set_valign (im, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (head), im);
  gtk_box_append (GTK_BOX (head), mc_title (acc_tr (r->title)));
  gtk_box_append (GTK_BOX (head), mc_spacer ());
  GtkWidget *pill = gtk_label_new (status_text (r->status));
  status_classes (pill, r->status);
  gtk_widget_set_valign (pill, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (head), pill);
  gtk_box_append (GTK_BOX (c), head);

  GtkWidget *sum = mc_label (r->summary, "dim", 0);
  gtk_label_set_wrap (GTK_LABEL (sum), TRUE);
  gtk_label_set_xalign (GTK_LABEL (sum), 0.0);
  gtk_box_append (GTK_BOX (c), sum);

  if (r->detail && *r->detail)
    {
      GtkWidget *exp = gtk_expander_new (acc_tr (ACC_T_SCAN_DETAILS));
      GtkWidget *dl = gtk_label_new (r->detail);
      gtk_label_set_xalign (GTK_LABEL (dl), 0.0);
      gtk_label_set_wrap (GTK_LABEL (dl), TRUE);
      gtk_label_set_selectable (GTK_LABEL (dl), TRUE);
      gtk_widget_add_css_class (dl, "scanmono");
      gtk_expander_set_child (GTK_EXPANDER (exp), dl);
      gtk_box_append (GTK_BOX (c), exp);
    }
  return c;
}

static void
populate_results (void)
{
  clear_results ();
  const AccStr groups[] = {
    ACC_T_SCAN_GRP_DEV, ACC_T_SCAN_GRP_ASUS, ACC_T_SCAN_GRP_LINUX,
    ACC_T_SCAN_GRP_IF, ACC_T_SCAN_GRP_ENV
  };
  for (guint gi = 0; gi < G_N_ELEMENTS (groups); gi++)
    {
      gboolean head = FALSE;
      for (guint i = 0; i < s_data->len; i++)
        {
          ScanResult *r = (ScanResult *) g_ptr_array_index (s_data, i);
          if (r->group != groups[gi])
            continue;
          if (!head)
            {
              gtk_box_append (GTK_BOX (s_results), mc_group (acc_tr (groups[gi])));
              head = TRUE;
            }
          gtk_box_append (GTK_BOX (s_results), result_card (r));
        }
    }
}

static void
set_scanning (gboolean on)
{
  if (s_spin)
    {
      if (on)
        gtk_spinner_start (GTK_SPINNER (s_spin));
      else
        gtk_spinner_stop (GTK_SPINNER (s_spin));
      gtk_widget_set_visible (s_spin, on);
    }
  if (s_run)
    gtk_widget_set_sensitive (s_run, !on);
  if (s_status)
    gtk_label_set_text (GTK_LABEL (s_status),
                        acc_tr (on ? ACC_T_SCAN_RUNNING : ACC_T_SCAN_DONE));
}

static gboolean
run_scan_job (gpointer data)
{
  (void) data;
  s_scan_src = 0;

  if (s_data)
    g_ptr_array_free (s_data, TRUE);
  s_data = g_ptr_array_new_with_free_func (results_free);
  if (s_report)
    g_string_free (s_report, TRUE);

  gchar *model = dmi_product_full ();
  gchar *vendor = dmi_vendor ();
  gchar *rel = acc_read_trim ("/proc/sys/kernel/osrelease");
  GDateTime *now = g_date_time_new_now_local ();
  gchar *stamp = g_date_time_format (now, "%Y-%m-%d %H:%M:%S");
  g_date_time_unref (now);
  s_report = g_string_new (NULL);
  g_string_append_printf (s_report,
                          "ASUS Control Center %s - scan report\n"
                          "generated: %s\nmodel: %s\nvendor: %s\nkernel: %s\n\n",
                          ACC_VERSION, stamp,
                          model ? model : "-", vendor ? vendor : "-",
                          rel ? rel : "-");
  g_free (model);
  g_free (vendor);
  g_free (rel);
  g_free (stamp);

  scan_identity ();
  scan_platform ();
  scan_asus ();
  scan_integration ();
  scan_gpus ();
  scan_interfaces ();
  scan_environment ();

  populate_results ();
  set_scanning (FALSE);
  if (s_export)
    gtk_widget_set_sensitive (s_export, TRUE);
  return G_SOURCE_REMOVE;
}

static void
run_scan_cb (GtkButton *b, gpointer data)
{
  (void) b;
  (void) data;
  if (s_scan_src)
    return;
  set_scanning (TRUE);
  s_scan_src = g_timeout_add (60, run_scan_job, NULL);
}

/* ------------------------------------------------------- report formats */
static gchar *
json_escape (const gchar *s)
{
  GString *o = g_string_new (NULL);
  if (!s)
    return g_string_free (o, FALSE);
  for (const guchar *c = (const guchar *) s; *c; c++)
    {
      switch (*c)
        {
        case '"':  g_string_append (o, "\\\""); break;
        case '\\': g_string_append (o, "\\\\"); break;
        case '\n': g_string_append (o, "\\n"); break;
        case '\r': g_string_append (o, "\\r"); break;
        case '\t': g_string_append (o, "\\t"); break;
        default:
          if (*c < 0x20)
            g_string_append_printf (o, "\\u%04x", *c);
          else
            g_string_append_c (o, (gchar) *c);
        }
    }
  return g_string_free (o, FALSE);
}

static gchar *
json_device_line (const gchar *key, const gchar *val, gboolean last)
{
  gchar *e = json_escape (val);
  gchar *r = g_strdup_printf ("  \"%s\": \"%s\"%s\n", key, e,
                              last ? "" : ",");
  g_free (e);
  return r;
}

static gchar *
report_json (void)
{
  GString *o = g_string_new ("{\n");
  g_string_append_printf
    (o, "  \"application\": \"ASUS Control Center\",\n"
        "  \"version\": \"%s\",\n", ACC_VERSION);
  GDateTime *dt = g_date_time_new_now_local ();
  gchar *stamp = g_date_time_format_iso8601 (dt);
  g_date_time_unref (dt);
  g_string_append_printf (o, "  \"generated\": \"%s\",\n", stamp);
  g_free (stamp);
  gchar *model = dmi_product_full ();
  gchar *vendor = dmi_vendor ();
  gchar *rel = acc_read_trim ("/proc/sys/kernel/osrelease");
  gchar *l1 = json_device_line ("model", model, FALSE);
  gchar *l2 = json_device_line ("vendor", vendor, FALSE);
  gchar *l3 = json_device_line ("kernel", rel, FALSE);
  g_string_append (o, l1);
  g_string_append (o, l2);
  g_string_append (o, l3);
  g_free (l1); g_free (l2); g_free (l3);
  g_free (model); g_free (vendor); g_free (rel);

  g_string_append (o, "  \"results\": [\n");
  for (guint i = 0; i < s_data->len; i++)
    {
      ScanResult *r = (ScanResult *) g_ptr_array_index (s_data, i);
      gchar *grp = json_escape (acc_tr (r->group));
      gchar *tit = json_escape (acc_tr (r->title));
      gchar *st  = json_escape (status_text (r->status));
      gchar *sum = json_escape (r->summary);
      gchar *det = json_escape (r->detail);
      g_string_append_printf
        (o, "    {\"group\": \"%s\", \"title\": \"%s\", "
            "\"status\": \"%s\", \"summary\": \"%s\", "
            "\"detail\": \"%s\"}%s\n",
         grp, tit, st, sum, det, i + 1 < s_data->len ? "," : "");
      g_free (grp); g_free (tit); g_free (st); g_free (sum); g_free (det);
    }
  g_string_append (o, "  ]\n}\n");
  return g_string_free (o, FALSE);
}

static const gchar *
status_css (ScanStatus st)
{
  switch (st)
    {
    case SS_SUPPORTED:
    case SS_DETECTED: return "ok";
    case SS_VERIFY:
    case SS_WARN:     return "warn";
    case SS_FAILED:   return "bad";
    default:          return "na";
    }
}

static gchar *
report_html (void)
{
  GString *o = g_string_new (NULL);
  gchar *model = dmi_product_full ();
  gchar *vendor = dmi_vendor ();
  gchar *rel = acc_read_trim ("/proc/sys/kernel/osrelease");
  GDateTime *dt = g_date_time_new_now_local ();
  gchar *stamp = g_date_time_format_iso8601 (dt);
  g_date_time_unref (dt);

  g_string_append_printf
    (o, "<!doctype html>\n<html><head><meta charset=\"utf-8\">"
        "<title>ASUS Control Center scan</title>\n<style>\n"
        "body{font-family:system-ui,sans-serif;margin:2rem;color:#1a1a1a;"
        "background:#fff}\n"
        "h1{font-size:1.3rem;margin:0 0 .2rem}h2{font-size:1rem;margin:1.8rem 0 "
        ".4rem;color:#006CE1}\n"
        ".meta{color:#616161;font-size:.85rem;margin:.15rem 0}\n"
        "table{border-collapse:collapse;width:100%%}\n"
        "td,th{text-align:left;padding:.4rem .5rem;border-bottom:1px solid "
        "#e3e3e3;vertical-align:top;font-size:.9rem}\n"
        "th{color:#616161;font-weight:600}\n"
        ".st{white-space:nowrap;font-weight:600}\n"
        ".ok{color:#107C10}.warn{color:#9D5D00}.bad{color:#C42B1C}"
        ".na{color:#616161}\n"
        "pre{white-space:pre-wrap;background:#f6f8fa;padding:.5rem;"
        "border-radius:6px;font-size:.78rem;margin:.3rem 0 0}\n"
        "</style></head><body>\n");
  g_string_append_printf (o, "<h1>ASUS Control Center</h1>\n");
  g_string_append_printf (o, "<div class=\"meta\">Version %s</div>\n",
                          ACC_VERSION);
  g_string_append_printf (o, "<div class=\"meta\">Generated %s</div>\n",
                          stamp ? stamp : "—");
  gchar *em = g_markup_escape_text (model ? model : "—", -1);
  gchar *ev = g_markup_escape_text (vendor ? vendor : "—", -1);
  gchar *er = g_markup_escape_text (rel ? rel : "—", -1);
  g_string_append_printf (o, "<div class=\"meta\">%s · %s · kernel %s</div>\n",
                          em, ev, er);
  g_free (em); g_free (ev); g_free (er);
  g_free (model); g_free (vendor); g_free (rel); g_free (stamp);

  const AccStr groups[] = {
    ACC_T_SCAN_GRP_DEV, ACC_T_SCAN_GRP_ASUS, ACC_T_SCAN_GRP_LINUX,
    ACC_T_SCAN_GRP_IF, ACC_T_SCAN_GRP_ENV
  };
  for (guint gi = 0; gi < G_N_ELEMENTS (groups); gi++)
    {
      gboolean any = FALSE;
      for (guint i = 0; i < s_data->len; i++)
        if (((ScanResult *) g_ptr_array_index (s_data, i))->group == groups[gi])
          any = TRUE;
      if (!any)
        continue;
      gchar *gh = g_markup_escape_text (acc_tr (groups[gi]), -1);
      g_string_append_printf (o, "<h2>%s</h2>\n<table>\n"
                                "<tr><th>Check</th><th>Status</th>"
                                "<th>Summary</th></tr>\n", gh);
      g_free (gh);
      for (guint i = 0; i < s_data->len; i++)
        {
          ScanResult *r = (ScanResult *) g_ptr_array_index (s_data, i);
          if (r->group != groups[gi])
            continue;
          gchar *tit = g_markup_escape_text (acc_tr (r->title), -1);
          gchar *st  = g_markup_escape_text (status_text (r->status), -1);
          gchar *sum = g_markup_escape_text (r->summary, -1);
          g_string_append_printf (o, "<tr><td>%s</td><td class=\"st %s\">%s"
                                    "</td><td>%s", tit, status_css (r->status),
                                  st, sum);
          if (r->detail && *r->detail)
            {
              gchar *det = g_markup_escape_text (r->detail, -1);
              g_string_append_printf (o, "<details><summary>details</summary>"
                                          "<pre>%s</pre></details>", det);
              g_free (det);
            }
          g_string_append (o, "</td></tr>\n");
          g_free (tit); g_free (st); g_free (sum);
        }
      g_string_append (o, "</table>\n");
    }
  g_string_append (o, "</body></html>\n");
  return g_string_free (o, FALSE);
}

gchar *
acc_scans_export_data (const gchar *format)
{
  if (!s_data || s_data->len == 0)
    return NULL;
  if (g_strcmp0 (format, "json") == 0)
    return report_json ();
  if (g_strcmp0 (format, "html") == 0)
    return report_html ();
  return s_report ? g_strdup (s_report->str) : NULL;
}

static void
save_finish (GObject *src, GAsyncResult *res, gpointer data)
{
  (void) data;
  GError *e = NULL;
  GFile *f = gtk_file_dialog_save_finish (GTK_FILE_DIALOG (src), res, &e);
  if (!f)
    {
      g_clear_error (&e);
      return;
    }
  gchar *path = g_file_get_path (f);
  g_object_unref (f);
  if (!path)
    return;
  gchar *content;
  if (g_str_has_suffix (path, ".json"))
    content = acc_scans_export_data ("json");
  else if (g_str_has_suffix (path, ".html"))
    content = acc_scans_export_data ("html");
  else
    content = acc_scans_export_data ("txt");
  if (!content)
    {
      g_free (path);
      return;
    }
  gboolean ok = g_file_set_contents (path, content,
                                     (gssize) strlen (content), &e);
  g_free (content);
  if (ok)
    {
      gchar *msg = g_strdup_printf (acc_tr (ACC_T_SCAN_SAVED), path);
      acc_ui_toast (msg);
      g_free (msg);
    }
  else
    {
      g_printerr ("scan report not saved: %s\n", e ? e->message : "?");
      acc_ui_toast (acc_tr (ACC_T_WRERR));
      g_clear_error (&e);
    }
  g_free (path);
}

static void
export_cb (GtkButton *b, gpointer data)
{
  (void) b;
  (void) data;
  if (!s_report)
    return;

  GtkFileDialog *d = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (d, acc_tr (ACC_T_SCAN_EXPORT));
  gtk_file_dialog_set_initial_name (d, "asus-control-center-scan.txt");

  GListStore *filters = g_list_store_new (GTK_TYPE_FILE_FILTER);
  struct { const gchar *name; const gchar *pat; } fmts[] = {
    { "Text report (*.txt)", "*.txt" },
    { "JSON report (*.json)", "*.json" },
    { "HTML report (*.html)", "*.html" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (fmts); i++)
    {
      GtkFileFilter *filter = gtk_file_filter_new ();
      gtk_file_filter_set_name (filter, fmts[i].name);
      gtk_file_filter_add_pattern (filter, fmts[i].pat);
      g_list_store_append (filters, filter);
    }
  gtk_file_dialog_set_filters (d, G_LIST_MODEL (filters));
  /* the dialog's setter is transfer-none: it holds its own reference,
   * so the caller's reference is released here */
  g_object_unref (filters);

  GtkWindow *parent = GTK_IS_WINDOW (acc_ui_root ())
    ? GTK_WINDOW (acc_ui_root ()) : NULL;
  gtk_file_dialog_save (d, parent, NULL, save_finish, NULL);
}

/* ------------------------------------------------------------------ tabs */
static gboolean
select_tab (const gchar *page)
{
  if (!s_stack || !page)
    return FALSE;
  if (g_strcmp0 (page, "diagnostics") == 0 && !s_diag_built)
    {
      /* build the heavy diagnostic page only when it is first opened */
      GtkWidget *diag = acc_sysdiag_page (NULL);
      gtk_stack_add_named (s_stack, diag, "diagnostics");
      s_diag_built = TRUE;
    }
  gtk_stack_set_visible_child_name (s_stack, page);
  return TRUE;
}

gboolean
acc_scans_select (const gchar *page)
{
  if (!select_tab (page))
    return FALSE;
  for (guint i = 0; i < G_N_ELEMENTS (s_tabs); i++)
    if (s_tabs[i])
      gtk_toggle_button_set_active
        (GTK_TOGGLE_BUTTON (s_tabs[i]),
         g_strcmp0 (s_tab_pages[i], page) == 0);
  return TRUE;
}

static void
tab_cb (GtkToggleButton *b, gpointer data)
{
  if (!gtk_toggle_button_get_active (b))
    return;
  select_tab ((const gchar *) data);
}

static GtkWidget *
mk_tab (GtkWidget *bar, GtkToggleButton *group, AccStr txt,
        const gchar *page, gboolean first)
{
  GtkWidget *b = gtk_toggle_button_new_with_label (acc_tr (txt));
  gtk_widget_add_css_class (b, "hubtab");
  if (group)
    gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (b), group);
  g_signal_connect (b, "toggled", G_CALLBACK (tab_cb), (gpointer) page);
  gtk_box_append (GTK_BOX (bar), b);
  if (first)
    gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (b), TRUE);
  return b;
}

/* ------------------------------------------------------------------ page */
static void
diag_scope_cb (GtkButton *b, gpointer data)
{
  (void) b;
  acc_ui_nav_to ("health");
  acc_health_run_scope ((guint) (guintptr) data);
}

GtkWidget *
acc_scans_page (AccUI *u)
{
  GtkWidget *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (root, "accpage");
  gtk_box_append (GTK_BOX (root),
                  mc_page_head (acc_tr (ACC_T_NAV_SCANS),
                                acc_tr (ACC_T_SCANS_SUB)));

  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class (bar, "hubbar");
  gtk_widget_set_margin_start (bar, 22);
  gtk_widget_set_margin_end (bar, 22);
  gtk_widget_set_margin_bottom (bar, 10);
  gtk_box_append (GTK_BOX (root), bar);

  GtkWidget *stack = gtk_stack_new ();
  s_stack = GTK_STACK (stack);
  gtk_stack_set_transition_type (GTK_STACK (stack),
                                 acc_ui_screenshot_mode ()
                                 ? GTK_STACK_TRANSITION_TYPE_NONE
                                 : GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_transition_duration (GTK_STACK (stack), 160);
  gtk_widget_set_vexpand (stack, TRUE);
  gtk_box_append (GTK_BOX (root), stack);

  /* ------------- overview tab: the structured scan ------------- */
  GtkWidget *scroll = gtk_scrolled_window_new ();
  s_overview_scroll = scroll;
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  GtkWidget *body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_top (body, 4);
  gtk_widget_set_margin_bottom (body, 20);
  gtk_widget_set_margin_start (body, 22);
  gtk_widget_set_margin_end (body, 22);

  GtkWidget *tools = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  s_run = gtk_button_new_with_label (acc_tr (ACC_T_SCAN_RUN));
  gtk_widget_add_css_class (s_run, "primarybtn");
  g_signal_connect (s_run, "clicked", G_CALLBACK (run_scan_cb), NULL);
  gtk_box_append (GTK_BOX (tools), s_run);

  s_export = gtk_button_new_with_label (acc_tr (ACC_T_SCAN_EXPORT));
  gtk_widget_add_css_class (s_export, "actionbtn");
  gtk_widget_set_sensitive (s_export, FALSE);
  g_signal_connect (s_export, "clicked", G_CALLBACK (export_cb), NULL);
  gtk_box_append (GTK_BOX (tools), s_export);

  GtkWidget *specs = acc_specs_button (acc_tr (ACC_T_SPECS), "actionbtn");
  gtk_widget_set_valign (specs, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (tools), specs);

  gtk_box_append (GTK_BOX (tools), mc_spacer ());
  s_spin = gtk_spinner_new ();
  gtk_widget_set_valign (s_spin, GTK_ALIGN_CENTER);
  gtk_widget_set_visible (s_spin, FALSE);
  gtk_box_append (GTK_BOX (tools), s_spin);
  gtk_box_append (GTK_BOX (body), tools);

  /* the diagnostics engine, reachable from here: each button opens PC
   * Health and runs exactly that scope (read-only, no stress tests) */
  {
    GtkWidget *grp = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_append (GTK_BOX (grp), mc_group ("Diagnostic scans"));
    GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
    const struct { AccStr txt; guint scope; } ds[] = {
      { ACC_T_HEALTH_QUICK,    ACC_DIAG_QUICK    },
      { ACC_T_HEALTH_FULL,     ACC_DIAG_ALL      },
      { ACC_T_HEALTH_BATTERY,  ACC_DIAG_BATTERY  },
      { ACC_T_HEALTH_GRAPHICS, ACC_DIAG_GRAPHICS },
      { ACC_T_HEALTH_STORAGE,  ACC_DIAG_STORAGE  },
      { ACC_T_HEALTH_SECURITY, ACC_DIAG_SECURITY },
    };
    for (guint i = 0; i < G_N_ELEMENTS (ds); i++)
      {
        GtkWidget *b = gtk_button_new_with_label (acc_tr (ds[i].txt));
        gtk_widget_add_css_class (b, "actionbtn");
        g_signal_connect (b, "clicked", G_CALLBACK (diag_scope_cb),
                          (gpointer) (guintptr) ds[i].scope);
        gtk_box_append (GTK_BOX (row), b);
      }
    gtk_box_append (GTK_BOX (grp), row);
    gtk_box_append (GTK_BOX (body), grp);
  }

  s_status = mc_label (acc_tr (ACC_T_SCAN_READY), "foot", 0);
  gtk_box_append (GTK_BOX (body), s_status);

  s_results = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  gtk_box_append (GTK_BOX (body), s_results);

  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), body);
  gtk_stack_add_named (GTK_STACK (stack), scroll, "overview");

  /* The diagnostics tab is not registered here: select_tab() adds it under
   * the "diagnostics" name the first time the tab is opened. Registering a
   * placeholder too would duplicate the stack child name. */
  gtk_stack_set_visible_child_name (GTK_STACK (stack), "overview");

  GtkToggleButton *g = NULL;
  s_tabs[0] = mk_tab (bar, NULL, ACC_T_NAV_SCANS, s_tab_pages[0], TRUE);
  g = GTK_TOGGLE_BUTTON (s_tabs[0]);
  /* the second tab is the Testing section, not the old diagnostic list */
  s_tabs[1] = mk_tab (bar, g, ACC_T_TEST_TITLE, s_tab_pages[1], FALSE);

  (void) u;
  return root;
}

void
acc_scans_teardown (void)
{
  if (s_scan_src)
    {
      g_source_remove (s_scan_src);
      s_scan_src = 0;
    }
  if (s_diag_built)
    acc_sysdiag_teardown ();
  s_diag_built = FALSE;
  s_results = NULL;
  s_status = NULL;
  s_spin = NULL;
  s_run = NULL;
  s_export = NULL;
  s_stack = NULL;
  s_overview_scroll = NULL;
  s_tabs[0] = s_tabs[1] = NULL;
  if (s_data)
    {
      g_ptr_array_free (s_data, TRUE);
      s_data = NULL;
    }
  if (s_report)
    {
      g_string_free (s_report, TRUE);
      s_report = NULL;
    }
}
