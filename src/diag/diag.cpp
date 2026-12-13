/* diag/diag.cpp - collectors for the headless diagnostics engine
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every value is read from the kernel, from a fixed-argv tool through the
 * shared command table, or from an existing read-only probe. A check that
 * cannot read anything is NOT_TESTED with the reason; it is never healthy.
 */
#include "diag.h"

#include "../probe/probe.h"
#include "../probe/sysinfo.h"
#include "../probe/cpuinfo.h"
#include "../probe/hwmon.h"
#include "../probe/gpu.h"
#include "../probe/gpudev.h"
#include "../probe/display.h"
#include "../probe/battery.h"
#include "../probe/dmi.h"
#include "../probe/load.h"
#include "../probe/devs.h"
#include "../control/asusd.h"
#include "../control/gfx.h"
#include "../control/backlight.h"
#include "../control/commands.h"
#include "../control/ctl.h"
#include "../control/hostcmd.h"

#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>

/* ------------------------------------------------------------- model ---- */

static AccDiagResult *
res_new (const gchar *id, AccDiagCategory cat, const gchar *title,
         AccDiagStatus st, const gchar *observed, const gchar *detail,
         const gchar *action)
{
  AccDiagResult *r = g_new0 (AccDiagResult, 1);
  r->id = g_strdup (id);
  r->category = cat;
  r->title = g_strdup (title);
  r->status = st;
  r->observed = g_strdup (observed ? observed : "");
  r->detail = g_strdup (detail ? detail : "");
  r->action = g_strdup (action ? action : "");
  return r;
}

static void
res_free (gpointer p)
{
  AccDiagResult *r = (AccDiagResult *) p;
  if (!r)
    return;
  g_free (r->id);
  g_free (r->title);
  g_free (r->observed);
  g_free (r->detail);
  g_free (r->action);
  g_free (r);
}

static void
add (AccDiagReport *rep, const gchar *id, AccDiagCategory cat,
     const gchar *title, AccDiagStatus st, const gchar *observed,
     const gchar *detail, const gchar *action)
{
  g_ptr_array_add (rep->results,
                   res_new (id, cat, title, st, observed, detail, action));
}

/* A readable value is informational-healthy; an absent one is not tested. */
static AccDiagStatus
read_status (const gchar *value)
{
  return value && *value ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED;
}

/* -------------------------------------------------------- small readers - */

static gchar *
kernel_release (void)
{
  struct utsname u;
  if (uname (&u) != 0)
    return NULL;
  return g_strdup (u.release);
}

static gchar *
uptime_text (void)
{
  gchar *s = acc_read_trim ("/proc/uptime");
  if (!s)
    return NULL;
  gdouble secs = g_ascii_strtod (s, NULL);
  g_free (s);
  guint64 t = (guint64) secs;
  guint64 d = t / 86400, h = (t % 86400) / 3600, m = (t % 3600) / 60;
  if (d)
    return g_strdup_printf ("%" G_GUINT64_FORMAT "d %" G_GUINT64_FORMAT "h %"
                            G_GUINT64_FORMAT "m", d, h, m);
  return g_strdup_printf ("%" G_GUINT64_FORMAT "h %" G_GUINT64_FORMAT "m",
                          h, m);
}

/* the filesystem mounted on / */
static gchar *
root_fs_type (void)
{
  gchar *txt = NULL;
  if (!g_file_get_contents ("/proc/mounts", &txt, NULL, NULL) || !txt)
    return NULL;
  gchar *found = NULL;
  gchar **lines = g_strsplit (txt, "\n", -1);
  for (guint i = 0; lines[i] && !found; i++)
    {
      gchar **f = g_strsplit_set (lines[i], " \t", -1);
      /* device mountpoint fstype options dump pass */
      guint n = 0;
      for (guint k = 0; f[k]; k++)
        if (*f[k])
          n++;
      if (n >= 3)
        {
          guint idx = 0;
          gchar *dev = NULL, *mnt = NULL, *type = NULL;
          for (guint k = 0; f[k]; k++)
            {
              if (!*f[k])
                continue;
              if (idx == 0) dev = f[k];
              else if (idx == 1) mnt = f[k];
              else if (idx == 2) { type = f[k]; break; }
              idx++;
            }
          (void) dev;
          if (mnt && g_strcmp0 (mnt, "/") == 0 && type)
            found = g_strdup (type);
        }
      g_strfreev (f);
    }
  g_strfreev (lines);
  g_free (txt);
  return found;
}

/* Secure Boot: the EFI variable is 4 attribute bytes followed by one
 * value byte (1 = enabled). -1 when there is no EFI variable. */
static gint
secure_boot_state (void)
{
  GDir *d = g_dir_open ("/sys/firmware/efi/efivars", 0, NULL);
  if (!d)
    return -1;
  gint state = -1;
  const gchar *n;
  while ((n = g_dir_read_name (d)))
    {
      if (!g_str_has_prefix (n, "SecureBoot-"))
        continue;
      gchar *p = g_build_filename ("/sys/firmware/efi/efivars", n, NULL);
      gchar *data = NULL;
      gsize len = 0;
      if (g_file_get_contents (p, &data, &len, NULL) && len >= 5)
        state = (guchar) data[4] ? 1 : 0;
      g_free (data);
      g_free (p);
      break;
    }
    g_dir_close (d);
  return state;
}

static gint
taint_flags (void)
{
  return acc_read_int ("/proc/sys/kernel/tainted", -1);
}

/* the highest kernel-provided critical temperature, -1 when none */
static gdouble
hwmon_crit_max (void)
{
  GDir *d = g_dir_open ("/sys/class/hwmon", 0, NULL);
  if (!d)
    return -1;
  gdouble best = -1;
  const gchar *n;
  while ((n = g_dir_read_name (d)))
    {
      for (int i = 1; i <= 16; i++)
        {
          gchar *p = g_strdup_printf ("/sys/class/hwmon/%s/temp%d_crit", n, i);
          gint v = acc_read_int (p, -1);
          g_free (p);
          if (v > 0 && v / 1000.0 > best)
            best = v / 1000.0;
        }
    }
  g_dir_close (d);
  return best;
}

/* sum of the Intel thermal-throttle counters; -1 when not exposed */
static gint64
throttle_count (void)
{
  GDir *d = g_dir_open ("/sys/devices/system/cpu", 0, NULL);
  if (!d)
    return -1;
  gint64 total = 0;
  gboolean any = FALSE;
  const gchar *n;
  while ((n = g_dir_read_name (d)))
    {
      if (!g_str_has_prefix (n, "cpu") || !g_ascii_isdigit (n[3]))
        continue;
      gchar *pkg = g_strdup_printf
        ("/sys/devices/system/cpu/%s/thermal_throttle/package_throttle_count", n);
      gchar *core = g_strdup_printf
        ("/sys/devices/system/cpu/%s/thermal_throttle/core_throttle_count", n);
      gint a = acc_read_int (pkg, -1);
      gint b = acc_read_int (core, -1);
      if (a >= 0) { total += a; any = TRUE; }
      if (b >= 0) { total += b; any = TRUE; }
      g_free (pkg);
      g_free (core);
    }
  g_dir_close (d);
  return any ? total : -1;
}

/* is any hwmon pwm attribute writable by root? (fan control) */
static gboolean
fan_control_exposed (void)
{
  GDir *d = g_dir_open ("/sys/class/hwmon", 0, NULL);
  if (!d)
    return FALSE;
  gboolean found = FALSE;
  const gchar *n;
  while (!found && (n = g_dir_read_name (d)))
    {
      for (int i = 1; i <= 8 && !found; i++)
        {
          gchar *p = g_strdup_printf ("/sys/class/hwmon/%s/pwm%d", n, i);
          found = acc_dev_file_root_writable (p);
          g_free (p);
        }
    }
  g_dir_close (d);
  return found;
}

/* the device node SMART is asked about: the first one that exists */
static const gchar *
smart_device (void)
{
  static const gchar *devs[] = {
    "/dev/nvme0", "/dev/nvme0n1", "/dev/sda", "/dev/vda", NULL
  };
  for (const gchar **d = devs; *d; d++)
    if (g_file_test (*d, G_FILE_TEST_EXISTS))
      return *d;
  return NULL;
}

/* Extract a number from smartctl's JSON text. Deliberately tiny: the keys
 * we read are unique in the NVMe log and a full JSON parser would be a new
 * dependency. Returns -1 when the key is absent. */
static gdouble
json_number (const gchar *json, const gchar *key)
{
  if (!json || !key)
    return -1;
  gchar *pat = g_strdup_printf ("\"%s\"", key);
  const gchar *p = strstr (json, pat);
  g_free (pat);
  if (!p)
    return -1;
  p = strchr (p, ':');
  if (!p)
    return -1;
  p++;
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
    p++;
  if (!g_ascii_isdigit (*p) && *p != '-')
    return -1;
  return g_ascii_strtod (p, NULL);
}

static gboolean
json_true (const gchar *json, const gchar *key)
{
  if (!json || !key)
    return FALSE;
  gchar *pat = g_strdup_printf ("\"%s\"", key);
  const gchar *p = strstr (json, pat);
  g_free (pat);
  if (!p)
    return FALSE;
  p = strchr (p, ':');
  if (!p)
    return FALSE;
  p++;
  while (g_ascii_isspace (*p))
    p++;
  return g_str_has_prefix (p, "true");
}

/* ----------------------------------------------------- pure classifiers - */

AccDiagStatus
acc_diag_classify_temp (gdouble temp_c, gdouble warn_c, gdouble crit_c)
{
  if (temp_c < 0)
    return ACC_DIAG_NOT_TESTED;
  if (crit_c > 0 && temp_c >= crit_c)
    return ACC_DIAG_PROBLEM;
  if (warn_c > 0 && temp_c >= warn_c)
    return ACC_DIAG_ATTENTION;
  return ACC_DIAG_HEALTHY;
}

AccDiagStatus
acc_diag_classify_storage_used (gdouble pct)
{
  if (pct < 0)
    return ACC_DIAG_NOT_TESTED;
  if (pct >= 95)
    return ACC_DIAG_PROBLEM;
  if (pct >= 80)
    return ACC_DIAG_ATTENTION;
  return ACC_DIAG_HEALTHY;
}

AccDiagStatus
acc_diag_classify_battery_health (gdouble pct)
{
  if (pct < 0)
    return ACC_DIAG_NOT_TESTED;
  if (pct < 60)
    return ACC_DIAG_PROBLEM;
  if (pct < 80)
    return ACC_DIAG_ATTENTION;
  return ACC_DIAG_HEALTHY;
}

/* -------------------------------------------------------- collectors ---- */

static void
collect_system (AccDiagReport *rep)
{
  gchar *os = sysinfo_os ();
  add (rep, "system.os", ACC_DIAG_CAT_SYSTEM, "Operating system",
       read_status (os), os && *os ? os : "not reported",
       "/etc/os-release", os && *os ? "" : "The distribution could not be identified.");
  g_free (os);

  gchar *k = kernel_release ();
  add (rep, "system.kernel", ACC_DIAG_CAT_SYSTEM, "Kernel",
       read_status (k), k ? k : "unreadable", "uname(2)",
       k ? "" : "The kernel release could not be read.");
  g_free (k);

  gchar *up = uptime_text ();
  add (rep, "system.uptime", ACC_DIAG_CAT_SYSTEM, "System uptime",
       read_status (up), up ? up : "unreadable", "/proc/uptime", "");
  g_free (up);

  LoadInfo ld;
  acc_load_read (&ld);
  if (ld.mem_pct >= 0)
    {
      AccDiagStatus st = ld.mem_pct >= 95 ? ACC_DIAG_PROBLEM
                        : ld.mem_pct >= 85 ? ACC_DIAG_ATTENTION
                                           : ACC_DIAG_HEALTHY;
      gchar *obs = g_strdup_printf ("%.0f%% of %.1f GB in use",
                                    ld.mem_pct, ld.mem_total_gb);
      add (rep, "system.memory", ACC_DIAG_CAT_SYSTEM, "Memory availability",
           st, obs, "/proc/meminfo (MemTotal, MemAvailable)",
           st == ACC_DIAG_HEALTHY ? "" : "Close memory-hungry applications.");
      g_free (obs);
    }
  else
    add (rep, "system.memory", ACC_DIAG_CAT_SYSTEM, "Memory availability",
         ACC_DIAG_NOT_TESTED, "unreadable", "/proc/meminfo",
         "Memory information could not be read.");

  if (ld.disk_pct >= 0)
    {
      AccDiagStatus st = acc_diag_classify_storage_used (ld.disk_pct);
      gchar *obs = g_strdup_printf ("%.0f%% used (%.0f of %.0f GB)",
                                    ld.disk_pct, ld.disk_used_gb,
                                    ld.disk_total_gb);
      add (rep, "system.disk", ACC_DIAG_CAT_SYSTEM, "Disk capacity", st, obs,
           "statvfs(\"/\")",
           st == ACC_DIAG_HEALTHY ? "" : "Free disk space; updates and logs need room.");
      g_free (obs);
    }
  else
    add (rep, "system.disk", ACC_DIAG_CAT_SYSTEM, "Disk capacity",
         ACC_DIAG_NOT_TESTED, "unreadable", "statvfs(\"/\")",
         "The root filesystem could not be measured.");

  gchar *fs = root_fs_type ();
  gchar *obs = fs ? g_strdup_printf ("%s on /", fs)
                  : g_strdup ("mount type unreadable");
  add (rep, "system.filesystem", ACC_DIAG_CAT_SYSTEM, "Root filesystem",
       fs ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED, obs, "/proc/mounts", "");
  g_free (obs);
  g_free (fs);
}

static void
collect_cpu (AccDiagReport *rep)
{
  CpuInfo c;
  cpuinfo_read (&c);

  gchar *obs = g_strdup_printf ("%s, %d cores / %d threads",
                                c.model[0] ? c.model : "unknown",
                                c.cores, c.logical);
  add (rep, "cpu.identity", ACC_DIAG_CAT_CPU, "Processor",
       c.model[0] ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED,
       obs, "/proc/cpuinfo + topology", "");
  g_free (obs);

  if (c.freq_cur_mhz >= 0)
    {
      gchar *o = c.freq_max_mhz > 0
        ? g_strdup_printf ("%.0f MHz now, %.0f MHz max",
                           c.freq_cur_mhz, c.freq_max_mhz)
        : g_strdup_printf ("%.0f MHz now", c.freq_cur_mhz);
      gchar *d = c.governor[0] ? g_strdup_printf ("scaling governor: %s",
                                                  c.governor) : g_strdup ("cpufreq");
      add (rep, "cpu.frequency", ACC_DIAG_CAT_CPU, "Current frequency",
           ACC_DIAG_HEALTHY, o, d, "");
      g_free (o);
      g_free (d);
    }
  else
    add (rep, "cpu.frequency", ACC_DIAG_CAT_CPU, "Current frequency",
         ACC_DIAG_NOT_TESTED, "not exposed", "cpufreq sysfs",
         "This kernel exposes no CPU frequency for the app to read.");

  gdouble crit = hwmon_crit_max ();
  if (crit < 0)
    crit = 100.0;
  AccDiagStatus tst = acc_diag_classify_temp (c.temp_c, 85.0, crit);
  gchar *to = c.temp_c >= 0 ? g_strdup_printf ("%.1f °C", c.temp_c)
                           : g_strdup ("unreadable");
  add (rep, "cpu.temperature", ACC_DIAG_CAT_CPU, "CPU temperature", tst, to,
       "coretemp / acpitz hwmon",
       tst == ACC_DIAG_PROBLEM ? "The CPU is at or above its critical temperature: stop heavy work and check the fans."
       : tst == ACC_DIAG_ATTENTION ? "The CPU is hot: make sure the vents are clear."
       : tst == ACC_DIAG_NOT_TESTED ? "No CPU temperature sensor is exposed." : "");
  g_free (to);

  gint64 thr = throttle_count ();
  if (thr >= 0)
    {
      /* The counter is cumulative since boot: a large number alone does
       * not mean the CPU is throttling now. Sample it for 300 ms. */
      g_usleep (300 * 1000);
      gint64 after = throttle_count ();
      gint64 delta = after >= thr ? after - thr : -1;
      gchar *o = delta > 0
        ? g_strdup_printf ("throttling now (%" G_GINT64_FORMAT
                           " new event(s) in 300 ms)", delta)
        : g_strdup_printf ("%" G_GINT64_FORMAT
                           " event(s) since boot, none in a 300 ms sample", thr);
      add (rep, "cpu.throttling", ACC_DIAG_CAT_CPU, "Thermal throttling",
           delta > 0 ? ACC_DIAG_ATTENTION : ACC_DIAG_HEALTHY, o,
           "Intel thermal_throttle counters (sampled)",
           delta > 0
           ? "The firmware is reducing the CPU speed now: close heavy applications and check the cooling."
           : "");
      g_free (o);
    }
  else
    add (rep, "cpu.throttling", ACC_DIAG_CAT_CPU, "Thermal throttling",
         ACC_DIAG_NOT_TESTED, "counters not exposed",
         "thermal_throttle sysfs",
         "This CPU does not expose throttle counters.");
}

static void
collect_gpu (AccDiagReport *rep)
{
  GpuDev devs[8];
  gint n = gpudev_read (devs, 8);

  gboolean has_nv = FALSE, has_intel = FALSE, has_other = FALSE;
  for (gint i = 0; i < n; i++)
    {
      if (devs[i].is_nvidia) has_nv = TRUE;
      else if (devs[i].is_intel) has_intel = TRUE;
      else has_other = TRUE;
    }

  add (rep, "gpu.integrated", ACC_DIAG_CAT_GPU, "Integrated graphics",
       (has_intel || has_other) ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED,
       (has_intel || has_other) ? "detected through DRM/PCI"
                                : "no integrated GPU reported",
       "PCI vendor id + /sys/class/drm",
       (has_intel || has_other) ? "" : "No integrated GPU is exposed on this machine.");

  if (has_nv)
    {
      gchar *o = NULL;
      for (gint i = 0; i < n; i++)
        if (devs[i].is_nvidia)
          {
            o = g_strdup_printf ("%s (%s, driver %s)",
                                 devs[i].name[0] ? devs[i].name : "NVIDIA GPU",
                                 devs[i].pci_id,
                                 devs[i].driver[0] ? devs[i].driver : "none");
            break;
          }
      add (rep, "gpu.nvidia", ACC_DIAG_CAT_GPU, "NVIDIA GPU",
           ACC_DIAG_HEALTHY, o, "PCI + DRM sysfs", "");
      g_free (o);
    }
  else
    add (rep, "gpu.nvidia", ACC_DIAG_CAT_GPU, "NVIDIA GPU",
         ACC_DIAG_NOT_TESTED, "no NVIDIA display controller found",
         "PCI vendor id", "");

  GpuInfo g;
  gpu_read (&g);
  if (g.ok && (g.util_pct >= 0 || g.mem_total_gb > 0))
    {
      GString *s = g_string_new (NULL);
      if (g.util_pct >= 0)
        g_string_append_printf (s, "utilisation %d%%", g.util_pct);
      if (g.mem_total_gb > 0)
        g_string_append_printf (s, "%s%.1f / %.1f GB VRAM",
                                s->len ? ", " : "",
                                g.mem_used_gb, g.mem_total_gb);
      if (g.temp_c >= 0)
        g_string_append_printf (s, "%s%.1f °C", s->len ? ", " : "", g.temp_c);
      add (rep, "gpu.telemetry", ACC_DIAG_CAT_GPU, "GPU telemetry",
           ACC_DIAG_HEALTHY, s->str, "nvidia-smi / amdgpu sysfs", "");
      g_string_free (s, TRUE);
    }
  else
    add (rep, "gpu.telemetry", ACC_DIAG_CAT_GPU, "GPU telemetry",
         ACC_DIAG_NOT_TESTED, "no usable telemetry",
         "nvidia-smi / amdgpu sysfs",
         "The proprietary NVIDIA driver (nvidia-smi) or an AMD sensor is needed for live GPU numbers.");

  /* driver binding */
  guint bound = 0;
  for (gint i = 0; i < n; i++)
    if (devs[i].driver[0])
      bound++;
  gchar *dobs = g_strdup_printf ("%u of %d GPU device(s) have a driver bound",
                              bound, n);
  add (rep, "gpu.driver", ACC_DIAG_CAT_GPU, "Graphics driver",
       n == 0 ? ACC_DIAG_NOT_TESTED
              : bound == (guint) n ? ACC_DIAG_HEALTHY : ACC_DIAG_ATTENTION,
       n == 0 ? "no GPU device" : dobs, "/sys/bus/pci/devices/*/driver",
       bound == (guint) n ? "" : "A GPU has no kernel driver bound.");
  g_free (dobs);

  /* NVIDIA module */
  gboolean nv_loaded = acc_ctl_nvidia_loaded ();
  gchar *ver = acc_read_trim ("/sys/module/nvidia/version");
  add (rep, "gpu.nvidia-driver", ACC_DIAG_CAT_GPU, "NVIDIA driver",
       !has_nv ? ACC_DIAG_NOT_TESTED
               : nv_loaded ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED,
       !has_nv ? "not applicable (no NVIDIA GPU)"
               : nv_loaded ? (ver && *ver ? ver : "loaded")
                           : "not loaded",
       "/proc/modules + /sys/module/nvidia/version",
       has_nv && !nv_loaded
       ? "The NVIDIA proprietary driver is not in use; live NVIDIA telemetry and CUDA stay unavailable until it is installed."
       : "");
  g_free (ver);

  /* MUX / hybrid state */
  AsusdGpuState mux;
  gboolean mux_ok = acc_asusd_gpu (&mux);
  gint mux_val = mux_ok && mux.current >= 0 ? mux.current : -1;
  if (mux_val < 0)
    {
      gchar *p = acc_dev_wmi_file ("gpu_mux_mode");
      if (p)
        mux_val = acc_read_int (p, -1);
      g_free (p);
    }
  add (rep, "gpu.hybrid", ACC_DIAG_CAT_GPU, "Hybrid graphics",
       mux_val >= 0 ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED,
       mux_val == 1 ? "Hybrid mode (MUX to iGPU)"
       : mux_val == 0 ? "Ultimate mode (MUX to NVIDIA)"
       : "no MUX state reported",
       "asus-armoury gpu_mux_mode + asusd",
       mux_val < 0 ? "This machine exposes no readable GPU MUX." : "");

  /* dGPU runtime power */
  AccGfxState gs;
  gboolean dg = acc_gfx_state (&gs);
  if (dg)
    {
      gchar *detail = gs.holders[0]
        ? g_strdup_printf ("PCI runtime_status; held by: %s", gs.holders)
        : g_strdup ("PCI runtime_status");
      add (rep, "gpu.power", ACC_DIAG_CAT_GPU, "Discrete GPU power state",
           gs.pm == ACC_DGPU_PM_SUSPENDED ? ACC_DIAG_HEALTHY
           : gs.pm == ACC_DGPU_PM_ACTIVE ? ACC_DIAG_ATTENTION
                                        : ACC_DIAG_NOT_TESTED,
           gs.pm == ACC_DGPU_PM_SUSPENDED ? "runtime suspended (D3)"
           : gs.pm == ACC_DGPU_PM_ACTIVE ? "awake"
           : "unknown",
           detail,
           gs.pm == ACC_DGPU_PM_ACTIVE
           ? "An application is keeping the NVIDIA GPU awake; close it to save battery."
           : "");
      g_free (detail);
    }
  else
    add (rep, "gpu.power", ACC_DIAG_CAT_GPU, "Discrete GPU power state",
         ACC_DIAG_NOT_TESTED, "no discrete GPU detected", "PCI runtime_status",
         "");

  /* Power-source advice. It only recommends: ASUSCraft never changes the
   * graphics mode on its own, on AC or on battery. */
  gboolean ac = acc_dev_on_ac ();
  AccDiagStatus ast = ACC_DIAG_NOT_TESTED;
  gchar *ao = NULL, *aa = NULL;
  if (!dg)
    ao = g_strdup ("no discrete GPU");
  else if (!ac && mux_val == 0)
    {
      ast = ACC_DIAG_ATTENTION;
      ao = g_strdup ("on battery with the display MUX in Ultimate mode");
      aa = g_strdup ("Ultimate keeps the NVIDIA GPU driving the screen. "
                     "Switching to Hybrid needs your confirmation and a "
                     "reboot; ASUSCraft never switches automatically.");
    }
  else if (!ac && gs.pm == ACC_DGPU_PM_ACTIVE)
    {
      ast = ACC_DIAG_ATTENTION;
      ao = g_strdup ("on battery and the NVIDIA GPU is awake");
      aa = g_strdup ("Close the applications using the NVIDIA GPU to let it "
                     "suspend, or switch to Hybrid after confirming.");
    }
  else if (!ac)
    {
      ast = ACC_DIAG_HEALTHY;
      ao = g_strdup ("on battery; the discrete GPU is not in use");
      aa = g_strdup ("Hybrid mode is the battery-friendly choice; the app "
                     "will not switch without your confirmation.");
    }
  else
    {
      ast = ACC_DIAG_HEALTHY;
      ao = g_strdup_printf ("AC connected; %s mode",
                            mux_val == 1 ? "Hybrid"
                            : mux_val == 0 ? "Ultimate" : "no MUX");
    }
  add (rep, "gpu.power-advice", ACC_DIAG_CAT_GPU,
       "Battery / AC graphics advice", ast, ao,
       "power_supply online + gpu_mux_mode + PCI runtime_status", aa);
  g_free (ao);
  g_free (aa);

  /* switching capability, read-only */
  gchar *dd = acc_dev_wmi_file ("dgpu_disable");
  gboolean integrated = acc_gfx_integrated_supported (&gs);
  add (rep, "gpu.switching", ACC_DIAG_CAT_GPU, "Graphics switching",
       (dd || mux_val >= 0) ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED,
       integrated ? "firmware dGPU power switch available"
       : dd ? "dGPU switch present but unverified"
       : mux_val >= 0 ? "display MUX only (no dGPU power switch)"
       : "no switching interface",
       "dgpu_disable + gpu_mux_mode",
       integrated ? "" : "iGPU-only mode is not offered on this firmware.");
  g_free (dd);
}

static void
collect_storage (AccDiagReport *rep)
{
  gchar *model = sysinfo_nvme_model ();
  add (rep, "storage.device", ACC_DIAG_CAT_STORAGE, "NVMe device",
       read_status (model), model && *model ? model : "not detected",
       "/sys/class/nvme", model && *model ? "" : "No NVMe drive was found.");
  g_free (model);

  /* These two come from interfaces every user can read, so they are
   * reported even when SMART needs root. */
  HwInfo h;
  hwmon_read (&h);
  AccDiagStatus ts = acc_diag_classify_temp (h.t_nvme, 70, 80);
  gchar *to = h.t_nvme >= 0 ? g_strdup_printf ("%.1f °C", h.t_nvme)
                           : g_strdup ("not exposed");
  add (rep, "storage.temperature", ACC_DIAG_CAT_STORAGE, "NVMe temperature",
       ts, to, "hwmon nvme",
       ts == ACC_DIAG_PROBLEM ? "The drive is very hot: make sure the airflow is not blocked."
       : ts == ACC_DIAG_ATTENTION ? "The drive is warm; heavy I/O may slow it down."
       : ts == ACC_DIAG_NOT_TESTED ? "This drive exposes no temperature sensor." : "");
  g_free (to);

  LoadInfo ld;
  acc_load_read (&ld);
  if (ld.disk_pct >= 0)
    {
      gchar *o = g_strdup_printf ("%.0f GB free of %.0f GB",
                                  ld.disk_total_gb - ld.disk_used_gb,
                                  ld.disk_total_gb);
      add (rep, "storage.space", ACC_DIAG_CAT_STORAGE, "Available storage",
           acc_diag_classify_storage_used (ld.disk_pct), o, "statvfs(\"/\")",
           ld.disk_pct >= 90 ? "Free space before updating or logging more."
           : "");
      g_free (o);
    }
  else
    add (rep, "storage.space", ACC_DIAG_CAT_STORAGE, "Available storage",
         ACC_DIAG_NOT_TESTED, "unreadable", "statvfs(\"/\")", "");

  const gchar *dev = smart_device ();
  if (!dev)
    {
      add (rep, "storage.smart", ACC_DIAG_CAT_STORAGE, "SMART health",
           ACC_DIAG_NOT_TESTED, "no supported device node",
           "/dev/nvme0, /dev/sda, /dev/vda",
           "SMART needs a block device; none of the known nodes exists.");
      return;
    }

  gchar *out = NULL, *err = NULL;
  gint code = -1;
  AccHostHow how = ACC_HOST_UNAVAILABLE;
  gboolean ran = acc_host_run (ACC_CMD_SMART_DATA, dev, &out, &code, &how, &err);
  /* smartctl needs raw-device access: as an ordinary user it exits with the
   * "device open failed" bit and prints an error, not a SMART log. That is
   * an unavailable test, never a failing drive. */
  gboolean have_status = out && strstr (out, "\"smart_status\"") != NULL;
  if (!ran || !have_status)
    {
      gchar *d = NULL;
      if (out && strstr (out, "Permission denied"))
        d = g_strdup_printf ("smartctl could not open %s: permission denied",
                             dev);
      else if (err && *err)
        d = g_strdup_printf ("smartctl could not be run on %s: %s", dev, err);
      else
        d = g_strdup_printf ("smartctl returned no SMART log for %s (exit %d)",
                             dev, code);
      add (rep, "storage.smart", ACC_DIAG_CAT_STORAGE, "SMART health",
           ACC_DIAG_NOT_TESTED, "unavailable", d,
           "SMART needs read access to the raw device. Run smartctl as root in a terminal, or grant the user access, to check the drive's health.");
      g_free (d);
      g_free (out);
      g_free (err);
      return;
    }

  gdouble crit = json_number (out, "critical_warning");
  gdouble pct  = json_number (out, "percentage_used");
  gdouble temp = json_number (out, "temperature");
  gdouble media = json_number (out, "media_errors");
  gdouble spare = json_number (out, "available_spare");
  gboolean passed = json_true (out, "passed");

  AccDiagStatus st = ACC_DIAG_HEALTHY;
  if (!passed || crit > 0 || media > 0)
    st = ACC_DIAG_PROBLEM;
  else
    {
      AccDiagStatus u = acc_diag_classify_storage_used (pct);
      if (u == ACC_DIAG_PROBLEM) st = ACC_DIAG_PROBLEM;
      else if (u == ACC_DIAG_ATTENTION) st = ACC_DIAG_ATTENTION;
      if (temp >= 80) st = ACC_DIAG_PROBLEM;
      else if (temp >= 70 && st == ACC_DIAG_HEALTHY) st = ACC_DIAG_ATTENTION;
    }

  GString *o = g_string_new (passed ? "SMART passed" : "SMART did not pass");
  if (pct >= 0) g_string_append_printf (o, ", %.0f%% endurance used", pct);
  if (temp >= 0) g_string_append_printf (o, ", %.0f °C", temp);
  if (spare >= 0) g_string_append_printf (o, ", %.0f%% spare", spare);
  if (crit > 0) g_string_append_printf (o, ", critical warning %.0f", crit);
  if (media > 0) g_string_append_printf (o, ", %.0f media error(s)", media);
  add (rep, "storage.smart", ACC_DIAG_CAT_STORAGE, "SMART health", st, o->str,
       "smartctl -A -H -j (read-only)",
       st == ACC_DIAG_PROBLEM ? "Back up your data now and run smartctl -a for details."
       : st == ACC_DIAG_ATTENTION ? "The drive reports wear or heat; keep backups current."
       : "");
  g_string_free (o, TRUE);
  g_free (out);
  g_free (err);
}

static void
collect_battery (AccDiagReport *rep)
{
  BatInfo b;
  battery_read (&b);
  if (!b.ok)
    {
      add (rep, "battery.present", ACC_DIAG_CAT_BATTERY, "Battery",
           ACC_DIAG_NOT_TESTED, "no battery reported",
           "/sys/class/power_supply", "This machine reports no battery.");
      return;
    }

  gdouble health = (b.wh_full > 0 && b.wh_design > 0)
    ? b.wh_full / b.wh_design * 100.0 : -1.0;
  AccDiagStatus hs = acc_diag_classify_battery_health (health);
  if (health >= 0)
    {
      gchar *o = g_strdup_printf ("%.0f%% (%.1f of %.1f Wh)",
                                  health, b.wh_full, b.wh_design);
      add (rep, "battery.health", ACC_DIAG_CAT_BATTERY, "Battery health", hs, o,
           "energy_full / energy_full_design",
           hs == ACC_DIAG_PROBLEM ? "The battery has lost most of its capacity: consider a replacement."
           : hs == ACC_DIAG_ATTENTION ? "Capacity is declining; keep it cool and avoid deep discharges."
           : "");
      g_free (o);
    }
  else
    add (rep, "battery.health", ACC_DIAG_CAT_BATTERY, "Battery health",
         ACC_DIAG_NOT_TESTED, "capacity not reported",
         "energy_full / energy_full_design",
         "This battery does not expose its full-charge and design capacity.");

  if (b.cycle_count >= 0)
    {
      gchar *o = g_strdup_printf ("%d", b.cycle_count);
      add (rep, "battery.cycles", ACC_DIAG_CAT_BATTERY, "Charge cycles",
           b.cycle_count > 800 ? ACC_DIAG_ATTENTION : ACC_DIAG_HEALTHY, o,
           "cycle_count",
           b.cycle_count > 800 ? "High cycle count: capacity loss is expected." : "");
      g_free (o);
    }
  else
    add (rep, "battery.cycles", ACC_DIAG_CAT_BATTERY, "Charge cycles",
         ACC_DIAG_NOT_TESTED, "not reported", "cycle_count", "");

  gchar *so = b.capacity >= 0
    ? g_strdup_printf ("%d%% charge, AC %s", b.capacity,
                       b.ac_online ? "connected" : "not connected")
    : NULL;
  add (rep, "battery.status", ACC_DIAG_CAT_BATTERY, "Charging status",
       b.status[0] ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED,
       b.status[0] ? b.status : "unknown", "status", so ? so : "");
  g_free (so);

  gchar *lim = acc_dev_charge_limit_file ();
  gint thr = lim ? acc_read_int (lim, -1) : -1;
  if (lim && thr >= 0)
    {
      gint preset = battery_limit_preset (thr);
      gchar *o = g_strdup_printf ("%d%%%s", thr == 0 ? 100 : thr,
                                  preset < 0 ? " (not one of the app's presets)" : "");
      add (rep, "battery.limit", ACC_DIAG_CAT_BATTERY, "Charge limit",
           ACC_DIAG_HEALTHY, o, lim,
           (thr == 0 || thr == 100)
           ? "A limit below 100 % slows wear if the laptop is often plugged in."
           : "");
      g_free (o);
    }
  else
    add (rep, "battery.limit", ACC_DIAG_CAT_BATTERY, "Charge limit",
         ACC_DIAG_NOT_TESTED,
         lim ? "not readable" : "no charge-limit interface",
         lim ? lim : "charge_control_end_threshold / charge_stop_threshold",
         "This firmware does not expose a charge limit.");
  g_free (lim);

  gchar *mode = acc_dev_wmi_file ("charge_mode");
  gint mv = mode ? acc_read_int (mode, -1) : -1;
  add (rep, "battery.mode", ACC_DIAG_CAT_BATTERY, "Charging policy",
       mv >= 0 ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED,
       mv == 0 ? "Standard" : mv == 1 ? "Balanced care"
       : mv == 2 ? "Maximum lifespan" : "not exposed",
       mode ? mode : "charge_mode",
       mv < 0 ? "The firmware exposes no charging-policy setting." : "");
  g_free (mode);
}

static void
collect_cooling (AccDiagReport *rep)
{
  HwInfo h;
  hwmon_read (&h);
  gdouble crit = hwmon_crit_max ();

  AccDiagStatus cs = acc_diag_classify_temp (h.t_cpu, 85.0,
                                            crit > 0 ? crit : 100.0);
  gchar *o = h.t_cpu >= 0 ? g_strdup_printf ("%.1f °C", h.t_cpu)
                         : g_strdup ("unreadable");
  add (rep, "cooling.cpu", ACC_DIAG_CAT_COOLING, "CPU temperature", cs, o,
       "hwmon", cs == ACC_DIAG_PROBLEM ? "Stop heavy work and clean the fans."
       : cs == ACC_DIAG_ATTENTION ? "Check that the vents are not blocked." : "");
  g_free (o);

  gchar *bo = h.t_board >= 0 ? g_strdup_printf ("%.1f °C", h.t_board)
                            : g_strdup ("unreadable");
  add (rep, "cooling.board", ACC_DIAG_CAT_COOLING, "Board temperature",
       h.t_board >= 0 ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED, bo,
       "hwmon acpitz", "");
  g_free (bo);

  gint fan = h.fan_cpu >= 0 ? h.fan_cpu : h.fan_gpu;
  gchar *fo = fan >= 0 ? g_strdup_printf ("%d RPM", fan)
                       : g_strdup ("not exposed");
  add (rep, "cooling.fans", ACC_DIAG_CAT_COOLING, "Fan sensors",
       fan >= 0 ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED, fo,
       "hwmon fan*_input", fan >= 0 ? "" : "This machine exposes no fan speed.");
  g_free (fo);

  gboolean pwm = fan_control_exposed ();
  add (rep, "cooling.fan-control", ACC_DIAG_CAT_COOLING, "Fan control",
       pwm ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED,
       pwm ? "PWM interface present" : "no PWM interface",
       "/sys/class/hwmon/*/pwm*",
       pwm ? "" : "The firmware controls the fans; ASUSCraft only monitors them.");
}

static void
collect_display (AccDiagReport *rep)
{
  DispInfo d;
  display_read (&d);

  if (d.ok)
    {
      gchar *o = g_strdup_printf ("%dx%d @ %.0f Hz%s%s", d.width, d.height,
                                  d.refresh_hz,
                                  d.model[0] ? ", " : "",
                                  d.model[0] ? d.model : "");
      add (rep, "display.panel", ACC_DIAG_CAT_DISPLAY, "Panel", ACC_DIAG_HEALTHY,
           o, "EDID", "");
      g_free (o);
    }
  else
    add (rep, "display.panel", ACC_DIAG_CAT_DISPLAY, "Panel",
         ACC_DIAG_NOT_TESTED, "EDID unreadable", "/sys/class/drm/*/edid",
         "No internal panel EDID could be read.");

  gdouble bl = acc_backlight_get ();
  gchar *bo = bl >= 0 ? g_strdup_printf ("%.0f%%", bl)
                      : g_strdup ("not exposed");
  add (rep, "display.brightness", ACC_DIAG_CAT_DISPLAY, "Brightness",
       bl >= 0 ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED, bo,
       "/sys/class/backlight + logind", bl >= 0 ? "" : "No backlight interface.");
  g_free (bo);

  DisplayOut outs[8];
  gint n = display_outputs_read (outs, 8);
  gint connected = 0;
  for (gint i = 0; i < n; i++)
    if (g_strcmp0 (outs[i].status, "connected") == 0)
      connected++;
  gchar *o = g_strdup_printf ("%d connector(s), %d connected", n, connected);
  add (rep, "display.outputs", ACC_DIAG_CAT_DISPLAY, "Display configuration",
       n > 0 ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED, o, "DRM connectors", "");
  g_free (o);
  display_outputs_clear (outs, n);

  /* The kernel does not report the panel technology (OLED vs LCD). Say so
   * rather than inferring it from the product name. */
  add (rep, "display.oled", ACC_DIAG_CAT_DISPLAY, "OLED identification",
       ACC_DIAG_NOT_TESTED, "panel technology not reported",
       "EDID + DRM",
       "Linux does not expose whether the panel is OLED; ASUSCraft makes no claim.");
}

static void
collect_security (AccDiagReport *rep)
{
  gint sb = secure_boot_state ();
  if (sb < 0)
    add (rep, "security.secureboot", ACC_DIAG_CAT_SECURITY, "Secure Boot",
         ACC_DIAG_NOT_TESTED, "not available (no UEFI variable)",
         "/sys/firmware/efi/efivars/SecureBoot", "");
  else
    add (rep, "security.secureboot", ACC_DIAG_CAT_SECURITY, "Secure Boot",
         sb ? ACC_DIAG_HEALTHY : ACC_DIAG_ATTENTION,
         sb ? "enabled" : "disabled", "/sys/firmware/efi/efivars/SecureBoot",
         sb ? "" : "Secure Boot is off. That is a valid choice, but unsigned boot code is not verified.");

  gint tpm = acc_read_int ("/sys/class/tpm/tpm0/tpm_version_major", -1);
  gchar *to = tpm > 0 ? g_strdup_printf ("TPM %d.0 present", tpm)
                      : g_strdup ("not detected");
  add (rep, "security.tpm", ACC_DIAG_CAT_SECURITY, "TPM",
       tpm > 0 ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED, to,
       "/sys/class/tpm", tpm > 0 ? "" : "No TPM is exposed to Linux.");
  g_free (to);

  gint taint = taint_flags ();
  if (taint < 0)
    add (rep, "security.modules", ACC_DIAG_CAT_SECURITY, "Kernel modules",
         ACC_DIAG_NOT_TESTED, "taint state unreadable",
         "/proc/sys/kernel/tainted", "");
  else
    {
      gboolean unsigned_mod = (taint & (1 << 15)) != 0;
      gboolean prop = (taint & 0x1) != 0;
      gboolean oot = (taint & (1 << 14)) != 0;
      AccDiagStatus st = !unsigned_mod && !prop && !oot ? ACC_DIAG_HEALTHY
                        : (sb > 0 && unsigned_mod) ? ACC_DIAG_PROBLEM
                                                  : ACC_DIAG_ATTENTION;
      GString *o = g_string_new (taint == 0 ? "kernel not tainted" : "tainted");
      if (prop) g_string_append (o, ", proprietary module");
      if (oot) g_string_append (o, ", out-of-tree module");
      if (unsigned_mod) g_string_append (o, ", unsigned module");
      add (rep, "security.modules", ACC_DIAG_CAT_SECURITY, "Kernel modules",
           st, o->str, "/proc/sys/kernel/tainted",
           st == ACC_DIAG_HEALTHY ? ""
           : "Proprietary drivers (NVIDIA) taint the kernel by design; an unsigned module with Secure Boot on needs attention.");
      g_string_free (o, TRUE);
    }

  gboolean nv = acc_ctl_nvidia_loaded ();
  gchar *ver = acc_read_trim ("/sys/module/nvidia/version");
  gchar *no = nv
    ? g_strdup_printf ("loaded (%s)", ver && *ver ? ver : "no version")
    : g_strdup ("NVIDIA module not loaded");
  add (rep, "security.nvidia-sign", ACC_DIAG_CAT_SECURITY,
       "NVIDIA module signing",
       nv ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED, no,
       "/proc/modules + kernel taint",
       nv ? "The kernel accepted the module; with Secure Boot on, its signature was verified at load time."
          : "Not applicable while the NVIDIA driver is not in use.");
  g_free (no);
  g_free (ver);

  gchar *lock = acc_read_trim ("/sys/kernel/security/lockdown");
  if (lock)
    add (rep, "security.lockdown", ACC_DIAG_CAT_SECURITY, "Kernel lockdown",
         ACC_DIAG_HEALTHY, lock, "/sys/kernel/security/lockdown", "");
  g_free (lock);
}

/* ------------------------------------------------------------- run ----- */

AccDiagReport *
acc_diag_run (guint scope)
{
  if (!scope)
    scope = ACC_DIAG_ALL;

  AccDiagReport *rep = g_new0 (AccDiagReport, 1);
  rep->results = g_ptr_array_new_with_free_func (res_free);
  rep->scope = scope;

  GDateTime *now = g_date_time_new_now_local ();
  rep->stamp = g_date_time_format (now, "%Y-%m-%d %H:%M:%S");
  rep->id = g_date_time_format (now, "%Y%m%d-%H%M%S");
  g_date_time_unref (now);

  rep->host_model = dmi_product_name ();
  rep->host_vendor = dmi_vendor ();
  rep->host_bios = dmi_bios_version ();
  rep->os = sysinfo_os ();
  rep->kernel = kernel_release ();
  rep->cpu = sysinfo_cpu ();
  CpuInfo c;
  cpuinfo_read (&c);
  rep->cores = c.cores;
  rep->threads = c.logical;
  rep->ram_gb = sysinfo_ram_gb ();

  if (scope & (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE))
    collect_system (rep);
  if (scope & (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE))
    collect_cpu (rep);
  if (scope & (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE | ACC_DIAG_GRAPHICS))
    collect_gpu (rep);
  if (scope & (ACC_DIAG_HARDWARE | ACC_DIAG_STORAGE))
    collect_storage (rep);
  if (scope & (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE | ACC_DIAG_BATTERY))
    collect_battery (rep);
  if (scope & (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE))
    collect_cooling (rep);
  if (scope & (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE))
    collect_display (rep);
  if (scope & (ACC_DIAG_HARDWARE | ACC_DIAG_SECURITY))
    collect_security (rep);

  return rep;
}

void
acc_diag_report_free (AccDiagReport *r)
{
  if (!r)
    return;
  g_ptr_array_free (r->results, TRUE);
  g_free (r->stamp);
  g_free (r->id);
  g_free (r->host_model);
  g_free (r->host_vendor);
  g_free (r->host_bios);
  g_free (r->os);
  g_free (r->kernel);
  g_free (r->cpu);
  g_free (r);
}

/* --------------------------------------------------------- accessors --- */

const gchar *
acc_diag_status_id (AccDiagStatus s)
{
  switch (s)
    {
    case ACC_DIAG_HEALTHY:    return "healthy";
    case ACC_DIAG_ATTENTION:  return "attention";
    case ACC_DIAG_PROBLEM:    return "problem";
    default:                 return "not-tested";
    }
}

const gchar *
acc_diag_status_label (AccDiagStatus s)
{
  switch (s)
    {
    case ACC_DIAG_HEALTHY:    return "Healthy";
    case ACC_DIAG_ATTENTION:  return "Attention";
    case ACC_DIAG_PROBLEM:    return "Problem";
    default:                 return "Not Tested";
    }
}

const gchar *
acc_diag_category_id (AccDiagCategory c)
{
  static const gchar *ids[] = {
    "system", "cpu", "gpu", "storage", "battery", "cooling", "display",
    "security"
  };
  return (guint) c < G_N_ELEMENTS (ids) ? ids[c] : "system";
}

const gchar *
acc_diag_category_label (AccDiagCategory c)
{
  static const gchar *labels[] = {
    "System", "CPU", "Graphics", "Storage", "Battery", "Cooling", "Display",
    "Security"
  };
  return (guint) c < G_N_ELEMENTS (labels) ? labels[c] : "System";
}

guint
acc_diag_count (const AccDiagReport *r, AccDiagStatus s)
{
  if (!r)
    return 0;
  guint n = 0;
  for (guint i = 0; i < r->results->len; i++)
    if (((AccDiagResult *) g_ptr_array_index (r->results, i))->status == s)
      n++;
  return n;
}

gchar *
acc_diag_summary (const AccDiagReport *r)
{
  return g_strdup_printf ("%u healthy, %u attention, %u problem, %u not tested",
                          acc_diag_count (r, ACC_DIAG_HEALTHY),
                          acc_diag_count (r, ACC_DIAG_ATTENTION),
                          acc_diag_count (r, ACC_DIAG_PROBLEM),
                          acc_diag_count (r, ACC_DIAG_NOT_TESTED));
}

/* --------------------------------------------------------- text export - */

gchar *
acc_diag_text (const AccDiagReport *r)
{
  if (!r)
    return NULL;
  GString *s = g_string_new (NULL);
  g_string_append (s, "ASUSCraft PC Health report\n");
  g_string_append_printf (s, "Generated: %s\n", r->stamp ? r->stamp : "");
  if (r->host_vendor && *r->host_vendor)
    g_string_append_printf (s, "Host: %s (%s)\n",
                            r->host_model ? r->host_model : "unknown",
                            r->host_vendor);
  else
    g_string_append_printf (s, "Host: %s\n",
                            r->host_model ? r->host_model : "unknown");
  g_string_append_printf (s, "BIOS: %s\n", r->host_bios ? r->host_bios : "unknown");
  g_string_append_printf (s, "OS: %s\n", r->os ? r->os : "unknown");
  g_string_append_printf (s, "Kernel: %s\n", r->kernel ? r->kernel : "unknown");
  g_string_append_printf (s, "CPU: %s (%d threads)\n",
                          r->cpu ? r->cpu : "unknown", r->threads);
  g_string_append_printf (s, "RAM: %.1f GB\n", r->ram_gb);
  gchar *sum = acc_diag_summary (r);
  g_string_append_printf (s, "Summary: %s\n", sum);
  g_free (sum);

  for (guint cat = 0; cat < ACC_DIAG_CAT_COUNT; cat++)
    {
      gboolean head = FALSE;
      for (guint i = 0; i < r->results->len; i++)
        {
          const AccDiagResult *x =
            (const AccDiagResult *) g_ptr_array_index (r->results, i);
          if (x->category != (AccDiagCategory) cat)
            continue;
          if (!head)
            {
              g_string_append_printf (s, "\n[%s]\n",
                                      acc_diag_category_label ((AccDiagCategory) cat));
              head = TRUE;
            }
          g_string_append_printf (s, "  [%s] %s\n",
                                  acc_diag_status_label (x->status), x->title);
          if (x->observed && *x->observed)
            g_string_append_printf (s, "      detected: %s\n", x->observed);
          if (x->detail && *x->detail)
            g_string_append_printf (s, "      checked:  %s\n", x->detail);
          if (x->action && *x->action)
            g_string_append_printf (s, "      action:   %s\n", x->action);
        }
    }
  return g_string_free (s, FALSE);
}
