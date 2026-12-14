/* diag/diag.cpp - collectors for the headless diagnostics engine
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every value is read from the kernel, from a fixed-argv tool through the
 * shared command table, or from an existing read-only probe. A check that
 * cannot read anything is NOT_TESTED with the reason; it is never healthy.
 *
 * Two kinds of result:
 *   CHECK  a judgement, counted in the four-state tally
 *   FACT   a reading, labelled "Detected", never counted as a pass
 *
 * A run is a table walk. Each entry is one result, which is what lets the
 * Testing page run one test, one category or everything without a second
 * implementation. Expensive probes are loaded once per run into Ctx.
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

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>

/* ------------------------------------------------------------- model ---- */

static AccDiagResult *
res_new (const gchar *id, AccDiagCategory cat, AccDiagKind kind,
         const gchar *title, AccDiagStatus st, const gchar *observed,
         const gchar *why, const gchar *detail, const gchar *action)
{
  AccDiagResult *r = g_new0 (AccDiagResult, 1);
  r->id = g_strdup (id);
  r->category = cat;
  r->kind = kind;
  r->title = g_strdup (title);
  r->status = st;
  r->observed = g_strdup (observed ? observed : "");
  r->why = g_strdup (why ? why : "");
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
  g_free (r->why);
  g_free (r->detail);
  g_free (r->action);
  g_free (r);
}

AccDiagResult *
acc_diag_result_copy (const AccDiagResult *r)
{
  if (!r)
    return NULL;
  return res_new (r->id, r->category, r->kind, r->title, r->status,
                  r->observed, r->why, r->detail, r->action);
}

void
acc_diag_result_free (AccDiagResult *r)
{
  res_free (r);
}

/* A check that measured something is judged by the caller's status; a
 * check that could not read is NOT_TESTED with the reason it could not. */
static void
add (AccDiagReport *rep, const gchar *id, AccDiagCategory cat,     AccDiagKind kind, const gchar *title, AccDiagStatus st,
     const gchar *observed, const gchar *why, const gchar *detail,
     const gchar *action)
{
  g_ptr_array_add (rep->results,
                   res_new (id, cat, kind, title, st, observed, why, detail,
                            action));
}

/* The readable-value variant of a FACT: detected, or not tested. */
static void
add_fact (AccDiagReport *rep, const gchar *id, AccDiagCategory cat,
          const gchar *title, const gchar *value, const gchar *source,
          const gchar *missing)
{
  AccDiagStatus st = value && *value ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED;
  add (rep, id, cat, ACC_DIAG_FACT, title, st,
       value && *value ? value : (missing ? missing : "not reported"),
       st == ACC_DIAG_HEALTHY
       ? "The value was read from the system."
       : "The source did not report a value, so nothing is claimed.",
       source, "");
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
      gchar *dev = NULL, *mnt = NULL, *type = NULL;
      guint idx = 0;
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
      g_strfreev (f);
    }
  g_strfreev (lines);
  g_free (txt);
  return found;
}

/* The raw Secure Boot variable; the decoder below is unit-tested. */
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
      if (g_file_get_contents (p, &data, &len, NULL))
        state = acc_diag_decode_secure_boot ((const guint8 *) data, len);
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

AccDiagStatus
acc_diag_classify_memory_used (gdouble pct)
{
  if (pct < 0)
    return ACC_DIAG_NOT_TESTED;
  if (pct >= 95)
    return ACC_DIAG_PROBLEM;
  if (pct >= 85)
    return ACC_DIAG_ATTENTION;
  return ACC_DIAG_HEALTHY;
}

AccDiagStatus
acc_diag_classify_cycles (gint cycles)
{
  if (cycles < 0)
    return ACC_DIAG_NOT_TESTED;
  if (cycles >= 800)
    return ACC_DIAG_ATTENTION;
  if (cycles >= 500)
    return ACC_DIAG_ATTENTION;
  return ACC_DIAG_HEALTHY;
}

AccDiagStatus
acc_diag_classify_fan (gboolean readable, gint rpm, gdouble cpu_c)
{
  if (!readable || rpm < 0)
    return ACC_DIAG_NOT_TESTED;
  /* 0 RPM at idle is normal (fanless or zero-RPM mode). 0 RPM while the
   * CPU is already hot is the only reading that means anything. */
  if (rpm == 0 && cpu_c >= 75.0)
    return ACC_DIAG_ATTENTION;
  return ACC_DIAG_HEALTHY;
}

gint
acc_diag_decode_secure_boot (const guint8 *data, gsize len)
{
  /* EFI variable layout: 4 attribute bytes, then the data byte. A shorter
   * buffer is not a "disabled" Secure Boot, it is an unreadable one. */
  if (!data || len < 5)
    return -1;
  return data[4] ? 1 : 0;
}

AccDiagStatus
acc_diag_classify_taint (gint taint, gboolean secure_boot, gchar **text)
{
  if (text)
    *text = NULL;
  if (taint < 0)
    {
      if (text)
        *text = g_strdup ("the taint state could not be read");
      return ACC_DIAG_NOT_TESTED;
    }

  /* kernel/panic.c TAINT_* bit positions. */
  const struct { guint bit; const gchar *name; } flags[] = {
    {  0, "proprietary module" },
    {  1, "forced module load" },
    {  2, "CPU out of specification" },
    {  3, "forced module unload" },
    {  4, "machine check" },
    {  5, "bad page" },
    {  6, "user-forced taint" },
    {  7, "kernel oops or BUG" },
    {  8, "overridden ACPI table" },
    {  9, "warning" },
    { 10, "staging driver" },
    { 11, "firmware workaround" },
    { 12, "out-of-tree module" },
    { 13, "unsigned module" },
    { 14, "soft lockup" },
    { 15, "live patch" },
    { 16, "auxiliary taint" },
    { 17, "structure layout randomisation" },
    { 18, "test module" },
  };

  GString *s = g_string_new (NULL);
  for (guint i = 0; i < G_N_ELEMENTS (flags); i++)
    if (taint & (1 << flags[i].bit))
      {
        if (s->len)
          g_string_append (s, ", ");
        g_string_append (s, flags[i].name);
      }

  gboolean unsigned_mod = (taint & (1 << 13)) != 0;
  gboolean serious = (taint & ((1 << 1) | (1 << 4) | (1 << 5) | (1 << 7)
                               | (1 << 9) | (1 << 14))) != 0;
  gboolean expected = taint != 0 && !serious && !unsigned_mod;

  AccDiagStatus st;
  if (taint == 0)
    st = ACC_DIAG_HEALTHY;
  else if (unsigned_mod)
    st = secure_boot ? ACC_DIAG_PROBLEM : ACC_DIAG_ATTENTION;
  else if (serious)
    st = ACC_DIAG_ATTENTION;
  else if (expected)
    st = ACC_DIAG_HEALTHY;
  else
    st = ACC_DIAG_ATTENTION;

  if (text)
    *text = s->len ? g_string_free (s, FALSE)
                   : g_strdup ("the kernel is tainted");
  else
    g_string_free (s, TRUE);
  return st;
}

gboolean
acc_diag_smart_parse (const gchar *json, AccSmartInfo *out)
{
  if (!out)
    return FALSE;
  memset (out, 0, sizeof *out);
  out->critical_warning = -1;
  out->percentage_used = -1;
  out->temperature_c = -1;
  out->media_errors = -1;
  out->available_spare = -1;

  if (!json || !*json)
    return FALSE;
  /* smartctl's own failures come out as JSON too; they are not a drive
   * verdict and must never be read as "passed == false". */
  if (strstr (json, "\"smart_status\"") == NULL)
    return FALSE;
  if (strstr (json, "Permission denied") || strstr (json, "device open failed")
      || (strstr (json, "\"messages\"") != NULL
          && strstr (json, "\"string\"") != NULL
          && strstr (json, "nvme_smart_health_information_log") == NULL))
    return FALSE;

  out->passed = json_true (json, "passed");
  out->critical_warning = json_number (json, "critical_warning");
  out->percentage_used  = json_number (json, "percentage_used");
  out->media_errors     = json_number (json, "media_errors");
  out->available_spare  = json_number (json, "available_spare");

  /* NVMe reports the drive temperature in Kelvin; an ATA drive reports it
   * in Celsius under "temperature": {"current": N}. Read both, and reject
   * a value outside a plausible range instead of printing "310 °C". */
  gboolean nvme = strstr (json, "nvme_smart_health_information_log") != NULL;
  gdouble t = json_number (json, "temperature");
  if (nvme)
    {
      if (t >= 250 && t <= 400)
        out->temperature_c = t - 273.15;
    }
  else
    {
      const gchar *p = strstr (json, "\"temperature\"");
      if (p && (p = strchr (p, ':')) && (p = strstr (p, "\"current\"")))
        t = json_number (p, "current");
      if (t >= -20 && t <= 150)
        out->temperature_c = t;
    }
  return TRUE;
}

AccDiagStatus
acc_diag_classify_smart (const AccSmartInfo *s, gchar **observed,
                         gchar **why)
{
  if (observed)
    *observed = NULL;
  if (why)
    *why = NULL;
  if (!s)
    {
      if (why)
        *why = g_strdup ("No SMART data was read.");
      return ACC_DIAG_NOT_TESTED;
    }

  GString *o = g_string_new (s->passed ? "SMART passed" : "SMART did not pass");
  if (s->percentage_used >= 0)
    g_string_append_printf (o, ", %.0f%% endurance used", s->percentage_used);
  if (s->temperature_c >= 0)
    g_string_append_printf (o, ", %.0f °C", s->temperature_c);
  if (s->available_spare >= 0)
    g_string_append_printf (o, ", %.0f%% spare", s->available_spare);
  if (s->critical_warning > 0)
    g_string_append_printf (o, ", critical warning %.0f", s->critical_warning);
  if (s->media_errors > 0)
    g_string_append_printf (o, ", %.0f media error(s)", s->media_errors);

  AccDiagStatus st = ACC_DIAG_HEALTHY;
  GString *w = g_string_new (NULL);
  if (!s->passed)
    {
      st = ACC_DIAG_PROBLEM;
      g_string_append (w, "The drive's own SMART self-assessment did not pass.");
    }
  if (s->critical_warning > 0)
    {
      st = ACC_DIAG_PROBLEM;
      if (w->len) g_string_append (w, " ");
      g_string_append (w, "The drive reports a critical warning.");
    }
  if (s->media_errors > 0)
    {
      st = ACC_DIAG_PROBLEM;
      if (w->len) g_string_append (w, " ");
      g_string_append_printf (w,
        "The drive has recorded %.0f media error(s).", s->media_errors);
    }
  if (s->percentage_used >= 95)
    {
      st = ACC_DIAG_PROBLEM;
      if (w->len) g_string_append (w, " ");
      g_string_append (w, "The flash endurance is almost used up.");
    }
  else if (s->percentage_used >= 80 && st == ACC_DIAG_HEALTHY)
    {
      st = ACC_DIAG_ATTENTION;
      g_string_append (w, "The drive reports noticeable wear.");
    }
  if (s->temperature_c >= 80)
    {
      st = ACC_DIAG_PROBLEM;
      if (w->len) g_string_append (w, " ");
      g_string_append (w, "The drive is at or above 80 °C.");
    }
  else if (s->temperature_c >= 70 && st == ACC_DIAG_HEALTHY)
    {
      st = ACC_DIAG_ATTENTION;
      g_string_append (w, "The drive is running warm.");
    }
  if (s->available_spare >= 0 && s->available_spare < 10
      && st == ACC_DIAG_HEALTHY)
    {
      st = ACC_DIAG_ATTENTION;
      g_string_append (w, "The spare blocks are nearly used up.");
    }

  if (st == ACC_DIAG_HEALTHY && w->len == 0)
    g_string_append (w, "The drive's own SMART self-assessment passed and it "
                        "reported no critical warning, media error or wear "
                        "threshold.");
  if (observed)
    *observed = g_string_free (o, FALSE);
  else
    g_string_free (o, TRUE);
  if (why)
    *why = g_string_free (w, FALSE);
  else
    g_string_free (w, TRUE);
  return st;
}

/* ---------------------------------------------------------------- Ctx --- */

typedef struct {
  gboolean hw_done, load_done, bat_done, gfx_done, gpuinfo_done;
  gboolean disp_done, manage_done, probe_done, mux_done, asusd_done;
  HwInfo       hw;
  LoadInfo     ld;
  BatInfo      bat;
  AccGfxState  gfxst;
  GpuInfo      gpu;
  DispInfo     disp;
  AccGpuManage man;
  AccGpuProbe  probe;
  AccGpuVerdict verdict;
  AsusdProfileState prof;
  gboolean     prof_ok;
  gboolean     mux_ok;
  gint         mux;
} Ctx;

static const HwInfo *
ctx_hw (Ctx *c)
{
  if (!c->hw_done)
    {
      memset (&c->hw, 0, sizeof c->hw);
      c->hw.fan_cpu = c->hw.fan_gpu = -1;
      c->hw.t_cpu = c->hw.t_nvme = c->hw.t_board = -1;
      hwmon_read (&c->hw);
      c->hw_done = TRUE;
    }
  return &c->hw;
}

static const LoadInfo *
ctx_load (Ctx *c)
{
  if (!c->load_done)
    {
      memset (&c->ld, 0, sizeof c->ld);
      acc_load_read (&c->ld);
      c->load_done = TRUE;
    }
  return &c->ld;
}

static const BatInfo *
ctx_bat (Ctx *c)
{
  if (!c->bat_done)
    {
      memset (&c->bat, 0, sizeof c->bat);
      battery_read (&c->bat);
      c->bat_done = TRUE;
    }
  return &c->bat;
}

static const AccGfxState *
ctx_gfx (Ctx *c)
{
  if (!c->gfx_done)
    {
      memset (&c->gfxst, 0, sizeof c->gfxst);
      c->gfxst.pm = ACC_DGPU_PM_UNKNOWN;
      acc_gfx_state (&c->gfxst);
      c->gfx_done = TRUE;
    }
  return &c->gfxst;
}

static const GpuInfo *
ctx_gpuinfo (Ctx *c)
{
  if (!c->gpuinfo_done)
    {
      memset (&c->gpu, 0, sizeof c->gpu);
      gpu_read (&c->gpu);
      c->gpuinfo_done = TRUE;
    }
  return &c->gpu;
}

static const DispInfo *
ctx_disp (Ctx *c)
{
  if (!c->disp_done)
    {
      memset (&c->disp, 0, sizeof c->disp);
      display_read (&c->disp);
      c->disp_done = TRUE;
    }
  return &c->disp;
}

static const AccGpuManage *
ctx_manage (Ctx *c)
{
  if (!c->manage_done)
    {
      memset (&c->man, 0, sizeof c->man);
      acc_gpu_manage_read (&c->man);
      c->manage_done = TRUE;
    }
  return &c->man;
}

static const AccGpuProbe *
ctx_probe (Ctx *c)
{
  if (!c->probe_done)
    {
      memset (&c->probe, 0, sizeof c->probe);
      acc_gpu_probe (&c->probe);
      c->verdict = acc_gpu_classify (&c->probe);
      c->probe_done = TRUE;
    }
  return &c->probe;
}

static const AccGpuVerdict *
ctx_verdict (Ctx *c)
{
  ctx_probe (c);
  return &c->verdict;
}

static gboolean
ctx_asusd (Ctx *c)
{
  if (!c->asusd_done)
    {
      memset (&c->prof, 0, sizeof c->prof);
      c->prof_ok = acc_asusd_profiles (&c->prof);
      c->asusd_done = TRUE;
    }
  return c->prof_ok;
}

/* ------------------------------------------------------------ System ---- */

static void
chk_system_os (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *os = sysinfo_os ();
  add_fact (rep, "system.os", ACC_DIAG_CAT_SYSTEM, "Operating system", os,
            "/etc/os-release", "the distribution did not identify itself");
  g_free (os);
}

static void
chk_system_kernel (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *k = kernel_release ();
  add_fact (rep, "system.kernel", ACC_DIAG_CAT_SYSTEM, "Kernel", k,
            "uname(2)", "the kernel release could not be read");
  g_free (k);
}

static void
chk_system_firmware (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *bios = dmi_bios_version ();
  gchar *model = dmi_product_name ();
  gchar *v = (bios && *bios)
    ? (model && *model ? g_strdup_printf ("%s on %s", bios, model)
                       : g_strdup (bios))
    : NULL;
  add_fact (rep, "system.firmware", ACC_DIAG_CAT_SYSTEM, "BIOS and model", v,
            "/sys/class/dmi/id", "the firmware version was not reported");
  g_free (v);
  g_free (bios);
  g_free (model);
}

static void
chk_system_uptime (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *up = uptime_text ();
  add_fact (rep, "system.uptime", ACC_DIAG_CAT_SYSTEM, "System uptime", up,
            "/proc/uptime", "the uptime could not be read");
  g_free (up);
}

static void
chk_system_memory (Ctx *c, AccDiagReport *rep)
{
  const LoadInfo *ld = ctx_load (c);
  AccDiagStatus st = acc_diag_classify_memory_used (ld->mem_pct);
  if (st == ACC_DIAG_NOT_TESTED)
    {
      add (rep, "system.memory", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_CHECK,
           "Memory availability", ACC_DIAG_NOT_TESTED, "unreadable",
           "/proc/meminfo did not report MemTotal and MemAvailable, so there "
           "is nothing to judge.", "/proc/meminfo",
           "Memory information could not be read.");
      return;
    }
  gchar *obs = g_strdup_printf ("%.0f%% of %.1f GB in use", ld->mem_pct,
                                ld->mem_total_gb);
  gchar *why = st == ACC_DIAG_HEALTHY
    ? g_strdup_printf ("%.0f%% is below the 85%% mark where a machine starts "
                       "to swap; no action is needed.", ld->mem_pct)
    : st == ACC_DIAG_ATTENTION
      ? g_strdup_printf ("%.0f%% is above 85%%: the system may start swapping "
                         "and slow down.", ld->mem_pct)
      : g_strdup_printf ("%.0f%% is above 95%%: almost no memory is free.",
                         ld->mem_pct);
  add (rep, "system.memory", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_CHECK,
       "Memory availability", st, obs, why,
       "/proc/meminfo (MemTotal, MemAvailable)",
       st == ACC_DIAG_HEALTHY ? "" : "Close memory-hungry applications.");
  g_free (obs);
  g_free (why);
}

static void
chk_system_disk (Ctx *c, AccDiagReport *rep)
{
  const LoadInfo *ld = ctx_load (c);
  AccDiagStatus st = acc_diag_classify_storage_used (ld->disk_pct);
  if (st == ACC_DIAG_NOT_TESTED)
    {
      add (rep, "system.disk", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_CHECK,
           "Disk capacity", ACC_DIAG_NOT_TESTED, "unreadable",
           "statvfs(\"/\") did not answer, so the free space is unknown.",
           "statvfs(\"/\")", "The root filesystem could not be measured.");
      return;
    }
  gchar *obs = g_strdup_printf ("%.0f%% used (%.0f of %.0f GB)", ld->disk_pct,
                                ld->disk_used_gb, ld->disk_total_gb);
  gchar *why = st == ACC_DIAG_HEALTHY
    ? g_strdup_printf ("%.0f%% used is below the 80%% mark.",
                       ld->disk_pct)
    : st == ACC_DIAG_ATTENTION
      ? g_strdup_printf ("%.0f%% used: updates and logs need room.",
                         ld->disk_pct)
      : g_strdup_printf ("%.0f%% used: the filesystem is nearly full.",
                         ld->disk_pct);
  add (rep, "system.disk", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_CHECK,
       "Disk capacity", st, obs, why, "statvfs(\"/\")",
       st == ACC_DIAG_HEALTHY ? "" : "Free disk space; updates and logs need room.");
  g_free (obs);
  g_free (why);
}

static void
chk_system_filesystem (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *fs = root_fs_type ();
  gchar *v = fs ? g_strdup_printf ("%s on /", fs)
                : g_strdup ("not readable");
  add_fact (rep, "system.filesystem", ACC_DIAG_CAT_SYSTEM, "Root filesystem",
            v, "/proc/mounts", "the root filesystem type was not readable");
  g_free (v);
  g_free (fs);
}

static void
chk_system_asusd (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *out = NULL, *err = NULL;
  gint code = -1;
  AccHostHow how = ACC_HOST_UNAVAILABLE;
  gboolean ran = acc_host_run (ACC_CMD_SERVICE_ACTIVE, "asusd", &out, &code,
                               &how, &err);
  if (!ran)
    {
      add (rep, "system.asusd", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_CHECK,
           "ASUS service (asusd)", ACC_DIAG_NOT_TESTED, "state unavailable",
           "systemctl is-active could not be run here, so the service state is "
           "unknown.", "systemctl is-active asusd",
           "Install the ASUSCraft host agent or the native package to read "
           "service state.");
      g_free (out);
      g_free (err);
      return;
    }
  gchar *state = g_strdup (out ? g_strstrip (out) : "");
  gboolean active = g_strcmp0 (state, "active") == 0;
  gboolean failed = g_strcmp0 (state, "failed") == 0;
  AccDiagStatus st = active ? ACC_DIAG_HEALTHY
                     : failed ? ACC_DIAG_PROBLEM : ACC_DIAG_ATTENTION;
  gchar *why = active
    ? g_strdup ("asusd is active: performance profiles, the charge limit and "
                "MUX switching are available through it.")
    : failed
      ? g_strdup ("asusd reports the failed state, so its controls do not "
                  "work.")
      : g_strdup_printf ("asusd reports \"%s\": ASUSCraft falls back to "
                         "writing the ACPI interfaces directly where it can.",
                         state[0] ? state : "inactive");
  add (rep, "system.asusd", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_CHECK,
       "ASUS service (asusd)", st, state[0] ? state : "unknown", why,
       "systemctl is-active asusd",
       active ? "" : failed
       ? "Read the service log: journalctl -u asusd"
       : "Optional: enable it with systemctl enable --now asusd.");
  g_free (state);
  g_free (why);
  g_free (out);
  g_free (err);
}

/* Two readings the old Testing page used to fake as checks: what the USB
 * bus has and whether a touchpad is present. Both are facts, not health
 * judgements. */
static void
chk_system_usb (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  GDir *d = g_dir_open ("/sys/bus/usb/devices", 0, NULL);
  if (!d)
    {
      add_fact (rep, "system.usb", ACC_DIAG_CAT_SYSTEM, "USB devices", NULL,
                "/sys/bus/usb/devices", "the USB bus is not exposed to this "
                "container or kernel");
      return;
    }

  GString *s = g_string_new (NULL);
  gint n = 0;
  const gchar *e;
  while ((e = g_dir_read_name (d)))
    {
      gchar *p = g_build_filename ("/sys/bus/usb/devices", e, "product", NULL);
      gchar *prod = acc_read_trim (p);
      g_free (p);
      if (!prod || !*prod || strstr (prod, "root hub") || strstr (prod, "Root Hub")
          || strstr (prod, "xHCI"))
        {
          g_free (prod);
          continue;
        }
      if (s->len)
        g_string_append (s, ", ");
      g_string_append (s, prod);
      n++;
      g_free (prod);
    }
  g_dir_close (d);

  if (n)
    {
      gchar *v = g_strdup_printf ("%d: %s", n, s->str);
      add_fact (rep, "system.usb", ACC_DIAG_CAT_SYSTEM, "USB devices", v,
                "/sys/bus/usb/devices", "no USB device was reported");
      g_free (v);
    }
  else
    add_fact (rep, "system.usb", ACC_DIAG_CAT_SYSTEM, "USB devices", NULL,
              "/sys/bus/usb/devices", "no USB device is currently connected");
  g_string_free (s, TRUE);
}

static void
chk_system_touchpad (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *txt = NULL;
  gchar *name = NULL;
  if (g_file_get_contents ("/proc/bus/input/devices", &txt, NULL, NULL))
    {
      /* the Name= line that follows a touchpad or I2C-HID block */
      gchar **lines = g_strsplit (txt, "\n", -1);
      for (guint i = 0; lines[i] && !name; i++)
        if (g_str_has_prefix (lines[i], "N: Name=")
            && (strstr (lines[i], "Touchpad") || strstr (lines[i], "touchpad")
                || strstr (lines[i], "TouchPad")))
          name = g_strdup (lines[i] + 8);
      g_strfreev (lines);
    }
  g_free (txt);

  if (name)
    {
      gchar *v = g_strdelimit (g_strdup (name), "\"", ' ');
      add_fact (rep, "system.touchpad", ACC_DIAG_CAT_SYSTEM, "Touchpad", v,
                "/proc/bus/input/devices", "no touchpad is reported");
      g_free (v);
    }
  else
    add_fact (rep, "system.touchpad", ACC_DIAG_CAT_SYSTEM, "Touchpad", NULL,
              "/proc/bus/input/devices",
              "no touchpad is reported by the input subsystem: either this "
              "machine has none, or the kernel driver is not loaded");
  g_free (name);
}

static void
chk_system_asus_interfaces (Ctx *c, AccDiagReport *rep)
{
  GString *s = g_string_new (NULL);
  gchar *p = acc_dev_charge_limit_file ();
  if (p)
    g_string_append (s, "charge limit");
  g_free (p);
  p = acc_dev_wmi_file ("gpu_mux_mode");
  if (p)
    g_string_append_printf (s, "%sdisplay MUX", s->len ? ", " : "");
  g_free (p);
  p = acc_dev_wmi_file ("dgpu_disable");
  if (p)
    g_string_append_printf (s, "%sdGPU power switch", s->len ? ", " : "");
  g_free (p);
  p = acc_dev_wmi_file ("charge_mode");
  if (p)
    g_string_append_printf (s, "%scharging policy", s->len ? ", " : "");
  if (ctx_asusd (c) && c->prof.available)
    g_string_append_printf (s, "%sasusd platform profiles", s->len ? ", " : "");

  if (s->len == 0)
    add (rep, "system.asus-interfaces", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_FACT,
         "ASUS firmware interfaces", ACC_DIAG_NOT_TESTED, "none exposed",
         "This kernel and firmware expose no ASUS control interface, so "
         "ASUSCraft's ASUS-specific controls are unavailable on this machine.",
         "asus-armoury / asus-nb-wmi sysfs", "");
  else
    add (rep, "system.asus-interfaces", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_FACT,
         "ASUS firmware interfaces", ACC_DIAG_HEALTHY, s->str,
         "These interfaces were found through sysfs; finding one does not "
         "prove that a write to it succeeds.",
         "asus-armoury / asus-nb-wmi sysfs + asusd", "");
  g_string_free (s, TRUE);
}

/* --------------------------------------------------------------- CPU ---- */

static void
chk_cpu_identity (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  CpuInfo ci;
  cpuinfo_read (&ci);
  gchar *v = ci.model[0]
    ? g_strdup_printf ("%s, %d cores / %d threads", ci.model, ci.cores,
                       ci.logical)
    : NULL;
  add_fact (rep, "cpu.identity", ACC_DIAG_CAT_CPU, "Processor", v,
            "/proc/cpuinfo + topology", "the CPU model was not reported");
  g_free (v);
}

static void
chk_cpu_frequency (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  CpuInfo ci;
  cpuinfo_read (&ci);
  gchar *v = ci.freq_cur_mhz >= 0
    ? (ci.freq_max_mhz > 0
       ? g_strdup_printf ("%.0f MHz now, %.0f MHz maximum", ci.freq_cur_mhz,
                          ci.freq_max_mhz)
       : g_strdup_printf ("%.0f MHz now", ci.freq_cur_mhz))
    : NULL;
  gchar *src = ci.governor[0]
    ? g_strdup_printf ("cpufreq (governor: %s)", ci.governor)
    : g_strdup ("cpufreq sysfs");
  add_fact (rep, "cpu.frequency", ACC_DIAG_CAT_CPU, "Current frequency", v,
            src, "this kernel exposes no CPU frequency");
  g_free (v);
  g_free (src);
}

static void
chk_cpu_governor (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  CpuInfo ci;
  cpuinfo_read (&ci);
  add_fact (rep, "cpu.governor", ACC_DIAG_CAT_CPU, "Scaling governor",
            ci.governor[0] ? ci.governor : NULL,
            "scaling_governor", "the scaling governor is not exposed");
}

static void
chk_cpu_temperature (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  CpuInfo ci;
  cpuinfo_read (&ci);
  gdouble crit = hwmon_crit_max ();
  gboolean have_crit = crit > 0;
  AccDiagStatus st = acc_diag_classify_temp (ci.temp_c, 85.0,
                                            have_crit ? crit : 0);
  gchar *obs = ci.temp_c >= 0 ? g_strdup_printf ("%.1f °C", ci.temp_c)
                             : g_strdup ("unreadable");
  gchar *why;
  if (st == ACC_DIAG_NOT_TESTED)
    why = g_strdup ("No CPU temperature sensor is exposed to Linux, so the "
                    "temperature cannot be judged.");
  else if (st == ACC_DIAG_PROBLEM)
    why = g_strdup_printf ("%.1f °C is at or above the kernel's own critical "
                           "threshold of %.0f °C.", ci.temp_c, crit);
  else if (st == ACC_DIAG_ATTENTION)
    why = have_crit
      ? g_strdup_printf ("%.1f °C is above the 85 °C working mark (the kernel "
                         "critical threshold is %.0f °C).", ci.temp_c, crit)
      : g_strdup_printf ("%.1f °C is above the 85 °C working mark; this "
                         "kernel reported no critical threshold.", ci.temp_c);
  else
    why = have_crit
      ? g_strdup_printf ("%.1f °C is below the 85 °C working mark and the "
                         "kernel's critical threshold of %.0f °C.",
                         ci.temp_c, crit)
      : g_strdup_printf ("%.1f °C is below the 85 °C working mark; this "
                         "kernel reported no critical threshold.", ci.temp_c);
  add (rep, "cpu.temperature", ACC_DIAG_CAT_CPU, ACC_DIAG_CHECK,
       "CPU temperature", st, obs, why, "coretemp / acpitz hwmon",
       st == ACC_DIAG_HEALTHY ? ""
       : st == ACC_DIAG_NOT_TESTED ? "No CPU temperature sensor is exposed."
       : "Make sure the vents are clear and reduce heavy work.");
  g_free (obs);
  g_free (why);
}

static void
chk_cpu_throttling (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gint64 before = throttle_count ();
  if (before < 0)
    {
      add (rep, "cpu.throttling", ACC_DIAG_CAT_CPU, ACC_DIAG_CHECK,
           "Thermal throttling", ACC_DIAG_NOT_TESTED,
           "counters not exposed",
           "This CPU does not expose thermal-throttle counters, so live "
           "throttling cannot be observed.", "thermal_throttle sysfs",
           "The firmware may still throttle; the counters are simply not "
           "exposed.");
      return;
    }
  /* The counter is cumulative since boot: a large number alone does not
   * mean the CPU is throttling now. Sample it. */
  g_usleep (300 * 1000);
  gint64 after = throttle_count ();
  gint64 delta = after >= before ? after - before : -1;
  gchar *obs = delta > 0
    ? g_strdup_printf ("throttling now (%" G_GINT64_FORMAT
                       " new event(s) in 300 ms)", delta)
    : g_strdup_printf ("%" G_GINT64_FORMAT
                       " event(s) since boot, none in a 300 ms sample", before);
  gchar *why = delta > 0
    ? g_strdup ("The throttle counters moved during a 300 ms sample, so the "
                "firmware is reducing the CPU speed now.")
    : g_strdup ("The counters did not move during a 300 ms sample. The "
                "since-boot total is reported for context, not as a fault.");
  add (rep, "cpu.throttling", ACC_DIAG_CAT_CPU, ACC_DIAG_CHECK,
       "Thermal throttling", delta > 0 ? ACC_DIAG_ATTENTION : ACC_DIAG_HEALTHY,
       obs, why, "Intel thermal_throttle counters (sampled)",
       delta > 0 ? "Close heavy applications and check the cooling." : "");
  g_free (obs);
  g_free (why);
}

/* ---------------------------------------------------------- Graphics ---- */

static void
chk_gpu_mode (Ctx *c, AccDiagReport *rep)
{
  const AccGpuVerdict *v = ctx_verdict (c);

  AccDiagStatus st = v->mode == ACC_GPU_MODE_UNKNOWN ? ACC_DIAG_NOT_TESTED
                     : v->conflict ? ACC_DIAG_ATTENTION
                                   : ACC_DIAG_HEALTHY;

  gchar *why = g_strdup_printf ("%s%s%s",
                                v->evidence[0] ? v->evidence : "No source could "
                                "answer.",
                                v->confident ? "" : " ",
                                v->confident ? "" : "The mode is reported with "
                                "that caveat.");
  if (v->confident && why[0] && why[strlen (why) - 1] != '.'
      && !g_str_has_suffix (why, "caveat."))
    g_strlcat (why, ".", strlen (why) + 2);

  gchar *obs = g_strdup_printf ("%s%s", acc_gpu_mode_label (v->mode),
                                v->confident ? "" : " (unconfirmed)");
  add (rep, "gpu.mode", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, "Graphics mode", st,
       obs, why, "firmware MUX + supergfxctl + DRM eDP owner "
       "(PCI ids for the GPUs themselves)", v->note[0] ? v->note
       : st == ACC_DIAG_HEALTHY ? ""
       : "Open Graphics -> GPU management to see the wiring and the "
         "available modes.");

  g_free (rep->gpu_mode);
  rep->gpu_mode = g_strdup (acc_gpu_mode_label (v->mode));
  g_free (rep->gpu_evidence);
  rep->gpu_evidence = v->note[0] ? g_strdup_printf ("%s %s", v->evidence, v->note)
                                 : g_strdup (v->evidence);
  g_free (obs);
  g_free (why);
}

/* One GPU of a kind: is it usable? A GPU without a driver is not a fault
 * when it is not driving the panel; it is simply unusable in this session,
 * so nothing about it is claimed. */
static void
gpu_one (AccDiagReport *rep, const gchar *id, const gchar *title,
         gboolean present, gboolean bound, const gchar *name,
         const gchar *driver, const gchar *pci, gboolean display_owner,
         const gchar *vendor_label, gboolean is_nvidia)
{
  if (!present)
    {
      gchar *obs = g_strdup_printf ("no %s GPU detected", vendor_label);
      gchar *why = is_nvidia
        ? g_strdup ("The PCI bus and /sys/class/drm report no NVIDIA display "
                    "controller, so there is no discrete GPU to test.")
        : g_strdup ("The PCI bus and /sys/class/drm report no integrated "
                    "display controller.");
      add (rep, id, ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, title,
           ACC_DIAG_NOT_TESTED, obs, why, "PCI vendor id + /sys/class/drm",
           "");
      g_free (obs);
      g_free (why);
      return;
    }

  /* Name the device by what the kernel actually reports: the model name
   * when a driver provides one, plus the PCI id, which is unambiguous even
   * when the vendor name is all that is known. */
  GString *o = g_string_new (NULL);
  if (name && *name)
    g_string_append (o, name);
  else
    g_string_append (o, vendor_label);
  if (pci && *pci)
    g_string_append_printf (o, " (%s)", pci);
  if (bound && driver && *driver)
    g_string_append_printf (o, ", driver %s", driver);
  else if (bound)
    g_string_append (o, ", driver bound");
  else
    g_string_append (o, ", no driver bound");
  gchar *obs = g_string_free (o, FALSE);
  if (bound)
    {
      gchar *why = g_strdup_printf ("The device is present and the kernel has "
                                    "a driver bound to it%s.", display_owner
                                    ? ", and it drives a connected display"
                                    : "");
      add (rep, id, ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, title,
           ACC_DIAG_HEALTHY, obs, why, "/sys/bus/pci/devices/*/driver", "");
      g_free (why);
    }
  else
    {
      AccDiagStatus st = display_owner ? ACC_DIAG_PROBLEM : ACC_DIAG_NOT_TESTED;
      gchar *why = display_owner
        ? g_strdup ("The device is present and owns a connected display, but "
                    "no kernel driver is bound, so nothing is driving it.")
        : g_strdup ("The device is present but no kernel driver is bound, so "
                    "it cannot render in this session and there is nothing to "
                    "measure.");
      add (rep, id, ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, title, st, obs, why,
           "/sys/bus/pci/devices/*/driver",
           display_owner
           ? "Install or load the driver for this GPU; without it the display "
             "runs on a framebuffer only."
           : "This is expected when the vendor driver is not installed or the "
             "GPU is not needed in the current mode.");
      g_free (why);
    }
  g_free (obs);
}

static void
chk_gpu_integrated (Ctx *c, AccDiagReport *rep)
{
  const AccGpuProbe *p = ctx_probe (c);
  gpu_one (rep, "gpu.integrated", "Integrated GPU", p->intel_present,
           p->intel_bound, p->intel_name, p->intel_driver, p->intel_pci,
           p->edp == 0, "integrated", FALSE);
}

static void
chk_gpu_dedicated (Ctx *c, AccDiagReport *rep)
{
  const AccGpuProbe *p = ctx_probe (c);
  gpu_one (rep, "gpu.dedicated", "Dedicated GPU", p->nvidia_present,
           p->nvidia_bound, p->nvidia_name, p->nvidia_driver, p->nvidia_pci,
           p->edp == 1, "NVIDIA", TRUE);
}

static void
chk_gpu_display_driver (Ctx *c, AccDiagReport *rep)
{
  const AccGpuProbe *p = ctx_probe (c);
  if (p->edp == 0 && p->intel_present)
    {
      AccDiagStatus st = p->intel_bound ? ACC_DIAG_HEALTHY : ACC_DIAG_PROBLEM;
      gchar *why = p->intel_bound
        ? g_strdup ("The internal panel is owned by the integrated GPU and a "
                    "driver is bound to it.")
        : g_strdup ("The internal panel is owned by the integrated GPU, which "
                    "has no driver bound.");
      add (rep, "gpu.display-driver", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
           "Display driver", st,
           p->intel_bound ? "integrated GPU driven" : "panel GPU undriven",
           why, "/sys/bus/pci/devices/*/driver + DRM eDP owner",
           p->intel_bound ? "" : "Install the kernel driver for the "
                                 "integrated GPU.");
      g_free (why);
      return;
    }
  if (p->edp == 1 && p->nvidia_present)
    {
      AccDiagStatus st = p->nvidia_bound ? ACC_DIAG_HEALTHY : ACC_DIAG_PROBLEM;
      gchar *why = p->nvidia_bound
        ? g_strdup ("The internal panel is wired to the NVIDIA GPU and a "
                    "driver is bound to it.")
        : g_strdup ("The internal panel is wired to the NVIDIA GPU, which has "
                    "no driver bound; the display can only run on a "
                    "framebuffer.");
      add (rep, "gpu.display-driver", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
           "Display driver", st,
           p->nvidia_bound ? "NVIDIA GPU driven" : "panel GPU undriven",
           why, "/sys/bus/pci/devices/*/driver + DRM eDP owner",
           p->nvidia_bound ? "" : "Install the NVIDIA driver, or switch to "
                                  "Hybrid in Graphics -> GPU management.");
      g_free (why);
      return;
    }

  /* No connected internal panel could be tied to a GPU. Judge what is
   * known: at least one bound display controller is what a working desktop
   * needs. */
  gboolean any_bound = p->intel_bound || p->nvidia_bound;
  add (rep, "gpu.display-driver", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
       "Display driver", any_bound ? ACC_DIAG_HEALTHY : ACC_DIAG_NOT_TESTED,
       any_bound ? "a display controller has a driver bound"
                 : "no display controller bound",
       any_bound
       ? g_strdup ("No connected internal panel was reported, so the owner "
                   "cannot be named; at least one display controller has a "
                   "driver, which is what a working session needs.")
       : g_strdup ("No connected internal panel was reported and no display "
                   "controller has a driver bound; the owner cannot be "
                   "determined."),
       "/sys/bus/pci/devices/*/driver + DRM connectors", "");
}

static void
chk_gpu_nvidia_driver (Ctx *c, AccDiagReport *rep)
{
  const AccGpuProbe *p = ctx_probe (c);
  if (!p->nvidia_present)
    {
      add (rep, "gpu.nvidia-driver", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
           "NVIDIA driver", ACC_DIAG_NOT_TESTED,
           "not applicable (no NVIDIA GPU)",
           "There is no NVIDIA display controller, so there is no NVIDIA "
           "driver to test.", "PCI vendor id", "");
      return;
    }

  gchar *ver = acc_read_trim ("/sys/module/nvidia/version");
  if (p->nvidia_module)
    {
      gchar *obs = g_strdup_printf ("loaded%s%s", ver && *ver ? " " : "",
                                    ver && *ver ? ver : "");
      add (rep, "gpu.nvidia-driver", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
           "NVIDIA driver", ACC_DIAG_HEALTHY, obs,
           "The proprietary nvidia module is loaded, so live NVIDIA telemetry "
           "and CUDA are available.", "/sys/module/nvidia + /proc/modules",
           "");
      g_free (obs);
      g_free (ver);
      return;
    }

  gboolean nouveau = acc_path_exists ("/sys/module/nouveau");
  if (nouveau && p->nvidia_bound)
    {
      add (rep, "gpu.nvidia-driver", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
           "NVIDIA driver", ACC_DIAG_ATTENTION, "nouveau (open-source)",
           "The GPU is driven by the open-source nouveau driver, not the "
           "proprietary one: games and CUDA cannot use it as expected.",
           "/sys/module/nouveau", "Install the NVIDIA driver if you need CUDA "
                                  "or gaming performance.");
      g_free (ver);
      return;
    }

  add (rep, "gpu.nvidia-driver", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
       "NVIDIA driver", ACC_DIAG_NOT_TESTED, "not loaded",
       "No NVIDIA kernel driver is loaded in this session, so the driver "
       "cannot be tested. The GPU stays powered down, which is normal when "
       "nothing needs it.", "/sys/module/nvidia + /proc/modules",
       "Install the NVIDIA driver if you need CUDA or gaming performance; "
       "otherwise nothing is needed.");
  g_free (ver);
}

static void
chk_gpu_telemetry (Ctx *c, AccDiagReport *rep)
{
  const GpuInfo *g = ctx_gpuinfo (c);
  if (!g->ok || (g->util_pct < 0 && g->mem_total_gb <= 0))
    {
      add (rep, "gpu.telemetry", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
           "GPU telemetry", ACC_DIAG_NOT_TESTED, "no usable telemetry",
           "Neither nvidia-smi nor an amdgpu sensor answered, so no live GPU "
           "numbers were read.", "nvidia-smi / amdgpu sysfs",
           "This needs a working NVIDIA or AMD driver; in Hybrid mode the GPU "
           "is not in use.");
      return;
    }
  GString *s = g_string_new (NULL);
  if (g->util_pct >= 0)
    g_string_append_printf (s, "utilisation %d%%", g->util_pct);
  if (g->mem_total_gb > 0)
    g_string_append_printf (s, "%s%.1f / %.1f GB VRAM", s->len ? ", " : "",
                            g->mem_used_gb, g->mem_total_gb);
  if (g->temp_c >= 0)
    g_string_append_printf (s, "%s%.1f °C", s->len ? ", " : "", g->temp_c);
  add (rep, "gpu.telemetry", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
       "GPU telemetry", ACC_DIAG_HEALTHY, s->str,
       "The GPU driver answered a live query; these are measured values, not "
       "a health judgement.", "nvidia-smi / amdgpu sysfs", "");
  g_string_free (s, TRUE);
}

static void
chk_gpu_power (Ctx *c, AccDiagReport *rep)
{
  const AccGfxState *gs = ctx_gfx (c);
  if (!gs->dgpu_present)
    {
      add (rep, "gpu.power", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
           "Discrete GPU power state", ACC_DIAG_NOT_TESTED,
           "no discrete GPU detected", "There is no discrete GPU, so there is "
           "no power state to read.", "PCI runtime_status", "");
      return;
    }
  gboolean ac = acc_dev_on_ac ();
  AccDiagStatus st;
  const gchar *obs;
  gchar *why;
  if (gs->pm == ACC_DGPU_PM_SUSPENDED)
    {
      st = ACC_DIAG_HEALTHY;
      obs = "runtime suspended (D3)";
      why = g_strdup ("The kernel has put the discrete GPU into runtime "
                      "suspend, so it draws almost no power.");
    }
  else if (gs->pm == ACC_DGPU_PM_ACTIVE && ac)
    {
      st = ACC_DIAG_HEALTHY;
      obs = "awake (on AC)";
      why = g_strdup ("The GPU is awake while the power adapter is connected, "
                      "which is expected and costs no battery time.");
    }
  else if (gs->pm == ACC_DGPU_PM_ACTIVE)
    {
      st = ACC_DIAG_ATTENTION;
      obs = "awake (on battery)";
      why = g_strdup ("The GPU is awake while the laptop runs on battery, so "
                      "it is drawing power.");
    }
  else
    {
      st = ACC_DIAG_NOT_TESTED;
      obs = "unknown";
      why = g_strdup ("The PCI runtime status could not be read, so the power "
                      "state is unknown.");
    }
  gchar *detail = gs->holders[0]
    ? g_strdup_printf ("PCI runtime_status; held by: %s", gs->holders)
    : g_strdup ("PCI runtime_status");
  add (rep, "gpu.power", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
       "Discrete GPU power state", st, obs, why, detail,
       st == ACC_DIAG_ATTENTION
       ? "Close the applications using the NVIDIA GPU to let it suspend."
       : "");
  g_free (why);
  g_free (detail);
}

static void
chk_gpu_mux (Ctx *c, AccDiagReport *rep)
{
  const AccGpuProbe *p = ctx_probe (c);
  gchar *obs;
  if (p->mux < 0)
    obs = g_strdup ("not exposed");
  else
    obs = g_strdup_printf ("%d (%s)", p->mux,
                           p->mux == 0 ? "internal panel wired to the dGPU"
                                       : "internal panel wired to the iGPU");
  add_fact (rep, "gpu.mux", ACC_DIAG_CAT_GPU, "Display MUX", obs,
            "asus-armoury gpu_mux_mode + asusd", "no readable display MUX");
  g_free (obs);
}

static void
chk_gpu_switching (Ctx *c, AccDiagReport *rep)
{
  const AccGpuProbe *p = ctx_probe (c);
  gboolean has_disable = acc_dev_wmi_file ("dgpu_disable") != NULL;
  const AccGpuManage *m = ctx_manage (c);
  gchar **modes = acc_gpu_mode_list (m->supported);

  GString *s = g_string_new (NULL);
  if (m->supergfxctl_installed && modes[0])
    g_string_append_printf (s, "supergfxctl modes: %s", m->supported);
  if (has_disable)
    g_string_append_printf (s, "%sfirmware dGPU power switch present",
                            s->len ? " · " : "");
  if (p->mux >= 0)
    g_string_append_printf (s, "%sdisplay MUX present", s->len ? " · " : "");
  if (!s->len)
    g_string_append (s, "no switching interface");

  add_fact (rep, "gpu.switching", ACC_DIAG_CAT_GPU, "Graphics switching",
            s->str,
            "supergfxctl + dgpu_disable + gpu_mux_mode (read-only)",
            "no graphics switching interface");
  g_string_free (s, TRUE);
  g_strfreev (modes);
}

static void
chk_gpu_power_advice (Ctx *c, AccDiagReport *rep)
{
  const AccGpuProbe *p = ctx_probe (c);
  const AccGfxState *gs = ctx_gfx (c);
  if (!p->nvidia_present)
    {
      add (rep, "gpu.power-advice", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
           "Battery / AC graphics advice", ACC_DIAG_NOT_TESTED,
           "no discrete GPU",
           "There is no discrete GPU, so there is no graphics power choice to "
           "make.", "power_supply online + GPU state", "");
      return;
    }

  gboolean ac = acc_dev_on_ac ();
  AccDiagStatus st = ACC_DIAG_HEALTHY;
  gchar *obs = NULL, *why = NULL, *act = NULL;
  if (!ac && p->mux == 0)
    {
      st = ACC_DIAG_ATTENTION;
      obs = g_strdup ("on battery with the panel wired to the NVIDIA GPU");
      why = g_strdup ("In Dedicated wiring the NVIDIA GPU cannot sleep, so "
                      "battery life is shorter.");
      act = g_strdup ("Hybrid is the battery-friendly mode. Switching needs "
                      "your confirmation and a restart; ASUSCraft never "
                      "switches automatically.");
    }
  else if (!ac && gs->pm == ACC_DGPU_PM_ACTIVE)
    {
      st = ACC_DIAG_ATTENTION;
      obs = g_strdup ("on battery and the NVIDIA GPU is awake");
      why = g_strdup ("Something is keeping the discrete GPU out of runtime "
                      "suspend while the laptop runs on battery.");
      act = g_strdup ("Close the applications using the NVIDIA GPU, or switch "
                      "to Hybrid after confirming.");
    }
  else if (!ac)
    {
      obs = g_strdup ("on battery; the discrete GPU is not in use");
      why = g_strdup ("The graphics wiring and power state are the "
                      "battery-friendly combination.");
    }
  else
    {
      obs = g_strdup_printf ("AC connected; %s wiring",
                             p->mux == 1 ? "Hybrid" : p->mux == 0
                             ? "Dedicated" : "no MUX");
      why = g_strdup ("On AC power the graphics mode has no battery cost, so "
                      "there is nothing to change.");
    }
  add (rep, "gpu.power-advice", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK,
       "Battery / AC graphics advice", st, obs, why,
       "power_supply online + gpu_mux_mode + PCI runtime_status", act);
  g_free (obs);
  g_free (why);
  g_free (act);
}

static void
chk_gpu_outputs (Ctx *c, AccDiagReport *rep)
{
  const AccGpuProbe *p = ctx_probe (c);
  DisplayOut outs[8];
  gint n = display_outputs_read (outs, 8);
  GString *s = g_string_new (NULL);
  gint connected = 0;
  for (gint i = 0; i < n; i++)
    if (g_strcmp0 (outs[i].status, "connected") == 0)
      {
        connected++;
        if (s->len)
          g_string_append (s, ", ");
        g_string_append (s, outs[i].connector);
      }
  gchar *obs;
  if (connected)
    obs = g_strdup_printf ("%d connected: %s%s", connected, s->str,
                           p->edp == 0 ? " · internal panel owned by the "
                           "integrated GPU" : p->edp == 1
                           ? " · internal panel owned by the NVIDIA GPU" : "");
  else
    obs = g_strdup_printf ("%d connector(s), none connected", n);
  add_fact (rep, "gpu.outputs", ACC_DIAG_CAT_GPU, "Connected displays", obs,
            "DRM connectors + PCI vendor of the owning card",
            "no DRM connector reported");
  g_free (obs);
  g_string_free (s, TRUE);
  display_outputs_clear (outs, n);
}

/* ----------------------------------------------------------- Storage ---- */

static void
chk_storage_device (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *model = sysinfo_nvme_model ();
  add_fact (rep, "storage.device", ACC_DIAG_CAT_STORAGE, "NVMe device", model,
            "/sys/class/nvme", "no NVMe drive was found");
  g_free (model);
}

static void
chk_storage_temperature (Ctx *c, AccDiagReport *rep)
{
  const HwInfo *h = ctx_hw (c);
  AccDiagStatus st = acc_diag_classify_temp (h->t_nvme, 70, 80);
  gchar *obs = h->t_nvme >= 0 ? g_strdup_printf ("%.1f °C", h->t_nvme)
                             : g_strdup ("not exposed");
  gchar *why;
  if (st == ACC_DIAG_NOT_TESTED)
    why = g_strdup ("This drive exposes no temperature sensor, so the "
                    "temperature cannot be judged.");
  else if (st == ACC_DIAG_PROBLEM)
    why = g_strdup_printf ("%.1f °C is at or above 80 °C, where NVMe drives "
                           "usually throttle.", h->t_nvme);
  else if (st == ACC_DIAG_ATTENTION)
    why = g_strdup_printf ("%.1f °C is above the 70 °C working mark.",
                           h->t_nvme);
  else
    why = g_strdup_printf ("%.1f °C is below the 70 °C working mark.",
                           h->t_nvme);
  add (rep, "storage.temperature", ACC_DIAG_CAT_STORAGE, ACC_DIAG_CHECK,
       "NVMe temperature", st, obs, why, "hwmon nvme",
       st == ACC_DIAG_HEALTHY ? ""
       : st == ACC_DIAG_NOT_TESTED ? "This drive exposes no temperature sensor."
       : "Make sure the airflow to the drive is not blocked.");
  g_free (obs);
  g_free (why);
}

static void
chk_storage_space (Ctx *c, AccDiagReport *rep)
{
  const LoadInfo *ld = ctx_load (c);
  AccDiagStatus st = acc_diag_classify_storage_used (ld->disk_pct);
  if (st == ACC_DIAG_NOT_TESTED)
    {
      add (rep, "storage.space", ACC_DIAG_CAT_STORAGE, ACC_DIAG_CHECK,
           "Available storage", ACC_DIAG_NOT_TESTED, "unreadable",
           "statvfs(\"/\") did not answer, so the free space is unknown.",
           "statvfs(\"/\")", "");
      return;
    }
  gchar *obs = g_strdup_printf ("%.0f GB free of %.0f GB",
                                ld->disk_total_gb - ld->disk_used_gb,
                                ld->disk_total_gb);
  gchar *why = st == ACC_DIAG_HEALTHY
    ? g_strdup_printf ("%.0f%% of the root filesystem is in use, below the "
                       "80%% mark.", ld->disk_pct)
    : g_strdup_printf ("%.0f%% of the root filesystem is in use.", ld->disk_pct);
  add (rep, "storage.space", ACC_DIAG_CAT_STORAGE, ACC_DIAG_CHECK,
       "Available storage", st, obs, why, "statvfs(\"/\")",
       ld->disk_pct >= 90 ? "Free space before updating or logging more." : "");
  g_free (obs);
  g_free (why);
}

static void
chk_storage_smart (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  const gchar *dev = smart_device ();
  if (!dev)
    {
      add (rep, "storage.smart", ACC_DIAG_CAT_STORAGE, ACC_DIAG_CHECK,
           "SMART health", ACC_DIAG_NOT_TESTED, "no supported device node",
           "None of the block devices ASUSCraft may query exists, so the "
           "drive's own health could not be read.",
           "/dev/nvme0, /dev/sda, /dev/vda",
           "SMART needs a block device; none of the known nodes exists.");
      return;
    }

  gchar *out = NULL, *err = NULL;
  gint code = -1;
  AccHostHow how = ACC_HOST_UNAVAILABLE;
  gboolean ran = acc_host_run (ACC_CMD_SMART_DATA, dev, &out, &code, &how, &err);
  AccSmartInfo info;
  gboolean parsed = ran && acc_diag_smart_parse (out, &info);
  if (!parsed)
    {
      gchar *d;
      if (out && strstr (out, "Permission denied"))
        d = g_strdup_printf ("smartctl could not open %s: permission denied",
                             dev);
      else if (err && *err)
        d = g_strdup_printf ("smartctl could not be run on %s: %s", dev, err);
      else
        d = g_strdup_printf ("smartctl returned no SMART log for %s (exit %d)",
                             dev, code);
      add (rep, "storage.smart", ACC_DIAG_CAT_STORAGE, ACC_DIAG_CHECK,
           "SMART health", ACC_DIAG_NOT_TESTED, "unavailable",
           "The drive's own health was not read, so no verdict is given. This "
           "is not a failing drive.", d,
           "SMART needs read access to the raw device. Run smartctl as root "
           "in a terminal, or grant the user access, to check the drive.");
      g_free (d);
      g_free (out);
      g_free (err);
      return;
    }

  gchar *obs = NULL, *why = NULL;
  AccDiagStatus st = acc_diag_classify_smart (&info, &obs, &why);
  add (rep, "storage.smart", ACC_DIAG_CAT_STORAGE, ACC_DIAG_CHECK,
       "SMART health", st, obs, why, "smartctl -A -H -j (read-only)",
       st == ACC_DIAG_PROBLEM ? "Back up your data now and run smartctl -a for details."
       : st == ACC_DIAG_ATTENTION ? "The drive reports wear or heat; keep backups current."
       : "");
  g_free (obs);
  g_free (why);
  g_free (out);
  g_free (err);
}

/* ----------------------------------------------------------- Battery ---- */

static void
chk_battery_present (Ctx *c, AccDiagReport *rep)
{
  const BatInfo *b = ctx_bat (c);
  gchar *v = b->ok
    ? g_strdup_printf ("%s%s%s", b->manufacturer[0] ? b->manufacturer : "battery",
                       b->model[0] ? " " : "",
                       b->model[0] ? b->model : "")
    : NULL;
  add_fact (rep, "battery.present", ACC_DIAG_CAT_BATTERY, "Battery", v,
            "/sys/class/power_supply", "no battery is reported");
  g_free (v);
}

static void
chk_battery_health (Ctx *c, AccDiagReport *rep)
{
  const BatInfo *b = ctx_bat (c);
  if (!b->ok)
    {
      add (rep, "battery.health", ACC_DIAG_CAT_BATTERY, ACC_DIAG_CHECK,
           "Battery health", ACC_DIAG_NOT_TESTED, "no battery reported",
           "There is no battery to measure on this machine.",
           "/sys/class/power_supply", "");
      return;
    }
  gdouble health = (b->wh_full > 0 && b->wh_design > 0)
    ? b->wh_full / b->wh_design * 100.0 : -1.0;
  AccDiagStatus st = acc_diag_classify_battery_health (health);
  if (st == ACC_DIAG_NOT_TESTED)
    {
      add (rep, "battery.health", ACC_DIAG_CAT_BATTERY, ACC_DIAG_CHECK,
           "Battery health", ACC_DIAG_NOT_TESTED, "capacity not reported",
           "This battery does not report both its full-charge and design "
           "capacity, so health cannot be computed.",
           "energy_full / energy_full_design",
           "The battery may still be fine; there is simply no measurement.");
      return;
    }
  gchar *obs = g_strdup_printf ("%.0f%% (%.1f of %.1f Wh)", health,
                                b->wh_full, b->wh_design);
  gchar *why = st == ACC_DIAG_HEALTHY
    ? g_strdup_printf ("The full-charge capacity is %.0f%% of the design "
                       "capacity, at or above the 80%% mark.", health)
    : st == ACC_DIAG_ATTENTION
      ? g_strdup_printf ("The full-charge capacity is %.0f%% of the design "
                         "capacity: noticeable wear.", health)
      : g_strdup_printf ("The full-charge capacity is %.0f%% of the design "
                         "capacity: most of it is gone.", health);
  add (rep, "battery.health", ACC_DIAG_CAT_BATTERY, ACC_DIAG_CHECK,
       "Battery health", st, obs, why, "energy_full / energy_full_design",
       st == ACC_DIAG_PROBLEM ? "Consider a battery replacement."
       : st == ACC_DIAG_ATTENTION ? "Keep it cool and avoid deep discharges."
       : "");
  g_free (obs);
  g_free (why);
}

static void
chk_battery_cycles (Ctx *c, AccDiagReport *rep)
{
  const BatInfo *b = ctx_bat (c);
  AccDiagStatus st = b->ok ? acc_diag_classify_cycles (b->cycle_count)
                           : ACC_DIAG_NOT_TESTED;
  if (st == ACC_DIAG_NOT_TESTED)
    {
      add (rep, "battery.cycles", ACC_DIAG_CAT_BATTERY, ACC_DIAG_CHECK,
           "Charge cycles", ACC_DIAG_NOT_TESTED, "not reported",
           b->ok ? "This battery does not report a cycle count."
                 : "There is no battery to read.",
           "cycle_count", "");
      return;
    }
  gchar *obs = g_strdup_printf ("%d", b->cycle_count);
  gchar *why = st == ACC_DIAG_HEALTHY
    ? g_strdup_printf ("%d cycles is below the 500-cycle mark at which wear "
                       "usually becomes visible.", b->cycle_count)
    : g_strdup_printf ("%d cycles is at or above 500: capacity loss is "
                       "expected, not a fault.", b->cycle_count);
  add (rep, "battery.cycles", ACC_DIAG_CAT_BATTERY, ACC_DIAG_CHECK,
       "Charge cycles", st, obs, why, "cycle_count",
       st == ACC_DIAG_HEALTHY ? "" : "A charge limit slows further wear.");
  g_free (obs);
  g_free (why);
}

static void
chk_battery_status (Ctx *c, AccDiagReport *rep)
{
  const BatInfo *b = ctx_bat (c);
  gchar *v = b->ok && b->status[0]
    ? g_strdup_printf ("%s, %d%% charge, AC %s", b->status, b->capacity,
                       b->ac_online ? "connected" : "not connected")
    : NULL;
  add_fact (rep, "battery.status", ACC_DIAG_CAT_BATTERY, "Charging status", v,
            "status / capacity / online", "the charging status was not reported");
  g_free (v);
}

static void
chk_battery_limit (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *lim = acc_dev_charge_limit_file ();
  gint thr = lim ? acc_read_int (lim, -1) : -1;
  if (lim && thr >= 0)
    {
      gint preset = battery_limit_preset (thr);
      gchar *o = g_strdup_printf ("%d%%%s", thr == 0 ? 100 : thr,
                                  preset < 0 ? " (not one of the app's presets)"
                                             : "");
      add_fact (rep, "battery.limit", ACC_DIAG_CAT_BATTERY, "Charge limit", o,
                lim, "the charge limit was not readable");
      g_free (o);
    }
  else
    add_fact (rep, "battery.limit", ACC_DIAG_CAT_BATTERY, "Charge limit", NULL,
              lim ? lim : "charge_control_end_threshold", "this firmware "
              "exposes no charge limit");
  g_free (lim);
}

static void
chk_battery_mode (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *mode = acc_dev_wmi_file ("charge_mode");
  gint mv = mode ? acc_read_int (mode, -1) : -1;
  const gchar *v = mv == 0 ? "Standard" : mv == 1 ? "Balanced care"
                    : mv == 2 ? "Maximum lifespan" : NULL;
  add_fact (rep, "battery.mode", ACC_DIAG_CAT_BATTERY, "Charging policy", v,
            mode ? mode : "charge_mode",
            "this firmware exposes no charging policy");
  g_free (mode);
}

/* ----------------------------------------------------------- Cooling ---- */

static void
chk_cooling_board (Ctx *c, AccDiagReport *rep)
{
  const HwInfo *h = ctx_hw (c);
  gchar *v = h->t_board >= 0 ? g_strdup_printf ("%.1f °C", h->t_board) : NULL;
  add_fact (rep, "cooling.board", ACC_DIAG_CAT_COOLING, "Board temperature", v,
            "hwmon acpitz", "no board temperature sensor was found");
  g_free (v);
}

static void
chk_cooling_fans (Ctx *c, AccDiagReport *rep)
{
  const HwInfo *h = ctx_hw (c);
  gint fan = h->fan_cpu >= 0 ? h->fan_cpu : h->fan_gpu;
  gboolean readable = h->fans_ok && fan >= 0;
  AccDiagStatus st = acc_diag_classify_fan (readable, fan, h->t_cpu);
  gchar *obs = readable
    ? g_strdup_printf ("CPU %d RPM · GPU %d RPM", MAX (h->fan_cpu, 0),
                       MAX (h->fan_gpu, 0))
    : g_strdup ("not exposed");
  gchar *why;
  if (!readable)
    why = g_strdup ("This machine exposes no fan speed to Linux, so the fans "
                    "cannot be checked. The firmware may still control them.");
  else if (st == ACC_DIAG_ATTENTION)
    why = g_strdup_printf ("The fan reads 0 RPM while the CPU is at %.0f °C, "
                           "which is too hot for a stopped fan.", h->t_cpu);
  else
    why = g_strdup ("A fan speed can be read. 0 RPM at low temperature is "
                    "normal: the firmware stops the fans when they are not "
                    "needed.");
  add (rep, "cooling.fans", ACC_DIAG_CAT_COOLING, ACC_DIAG_CHECK, "Fan sensors",
       st, obs, why, "hwmon fan*_input",
       st == ACC_DIAG_ATTENTION ? "The fan may be blocked or failing: have it "
                                  "checked." : "");
  g_free (obs);
  g_free (why);
}

static void
chk_cooling_fan_control (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gboolean pwm = fan_control_exposed ();
  add_fact (rep, "cooling.fan-control", ACC_DIAG_CAT_COOLING, "Fan control",
            pwm ? "PWM interface present" : "no PWM interface",
            "/sys/class/hwmon/*/pwm*",
            "the firmware controls the fans; ASUSCraft only monitors them");
}

/* ----------------------------------------------------------- Display ---- */

static void
chk_display_panel (Ctx *c, AccDiagReport *rep)
{
  const DispInfo *d = ctx_disp (c);
  gchar *v = NULL;
  if (d->ok)
    v = g_strdup_printf ("%dx%d preferred%s%s%s%s", d->width, d->height,
                         d->refresh_hz > 0 ? g_strdup_printf (" at %.0f Hz",
                                                             d->refresh_hz)
                                           : "",
                         d->model[0] ? ", " : "",
                         d->model[0] ? d->model : "",
                         "");
  add_fact (rep, "display.panel", ACC_DIAG_CAT_DISPLAY,
            "Panel identification", v, "EDID",
            "no internal panel EDID could be read");
  g_free (v);
}

static void
chk_display_brightness (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gdouble bl = acc_backlight_get ();
  gchar *v = bl >= 0 ? g_strdup_printf ("%.0f%%", bl) : NULL;
  add_fact (rep, "display.brightness", ACC_DIAG_CAT_DISPLAY, "Brightness", v,
            "/sys/class/backlight + logind",
            "no backlight interface is exposed");
  g_free (v);
}

static void
chk_display_outputs (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  DisplayOut outs[8];
  gint n = display_outputs_read (outs, 8);
  gint connected = 0, enabled = 0;
  for (gint i = 0; i < n; i++)
    {
      if (g_strcmp0 (outs[i].status, "connected") == 0)
        connected++;
      if (outs[i].enabled)
        enabled++;
    }
  gchar *v = n > 0
    ? g_strdup_printf ("%d connector(s), %d connected, %d enabled", n,
                       connected, enabled)
    : NULL;
  char *first_pref = NULL;
  if (n > 0)
    first_pref = display_out_summary (&outs[0]);
  gchar *obs = first_pref ? g_strdup_printf ("%s · %s", v, first_pref)
                          : g_strdup (v ? v : "");
  add_fact (rep, "display.outputs", ACC_DIAG_CAT_DISPLAY, "Display outputs",
            obs, "DRM connectors", "no DRM connector was reported");
  g_free (obs);
  g_free (v);
  g_free (first_pref);
  display_outputs_clear (outs, n);
}

static void
chk_display_oled (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  add (rep, "display.oled", ACC_DIAG_CAT_DISPLAY, ACC_DIAG_CHECK,
       "OLED identification", ACC_DIAG_NOT_TESTED,
       "panel technology not reported",
       "Linux does not expose whether the panel is OLED or LCD, and EDID "
       "does not say. ASUSCraft makes no claim either way, so this is not a "
       "passing test.", "EDID + DRM",
       "Use the display's own label or the ASUS specification if the panel "
       "type matters.");
}

/* ---------------------------------------------------------- Security ---- */

static void
chk_security_secureboot (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gint sb = secure_boot_state ();
  if (sb < 0)
    {
      add (rep, "security.secureboot", ACC_DIAG_CAT_SECURITY, ACC_DIAG_CHECK,
           "Secure Boot", ACC_DIAG_NOT_TESTED, "no readable UEFI variable",
           "There is no SecureBoot EFI variable (the machine may boot in "
           "legacy mode, or the variable is not exposed), so the state is "
           "unknown.", "/sys/firmware/efi/efivars/SecureBoot", "");
      return;
    }
  add (rep, "security.secureboot", ACC_DIAG_CAT_SECURITY, ACC_DIAG_CHECK,
       "Secure Boot", sb ? ACC_DIAG_HEALTHY : ACC_DIAG_ATTENTION,
       sb ? "enabled" : "disabled",
       sb ? "Firmware verifies the signature of the bootloader and the kernel."
          : "Secure Boot is disabled, so boot code is not signature-checked. "
            "That is a valid choice; it is reported, not condemned.",
       "/sys/firmware/efi/efivars/SecureBoot",
       sb ? "" : "Enable Secure Boot in the firmware if you want boot-time "
                 "signature checks.");
}

static void
chk_security_tpm (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gint major = acc_read_int ("/sys/class/tpm/tpm0/tpm_version_major", -1);
  gchar *v = major > 0 ? g_strdup_printf ("TPM %d.0 present", major) : NULL;
  add_fact (rep, "security.tpm", ACC_DIAG_CAT_SECURITY, "TPM", v,
            "/sys/class/tpm", "no TPM is exposed to Linux");
  g_free (v);
}

static void
chk_security_modules (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gint taint = taint_flags ();
  gint sb = secure_boot_state ();
  gchar *txt = NULL;
  AccDiagStatus st = acc_diag_classify_taint (taint, sb > 0, &txt);
  gchar *obs = taint < 0 ? g_strdup ("unreadable")
                         : taint == 0 ? g_strdup ("kernel not tainted")
                                      : g_strdup_printf ("tainted: %s", txt);
  gchar *why;
  if (st == ACC_DIAG_NOT_TESTED)
    why = g_strdup ("/proc/sys/kernel/tainted could not be read.");
  else if (taint == 0)
    why = g_strdup ("The kernel reports no taint flag.");
  else if (g_strstr_len (txt, -1, "unsigned module"))
    why = g_strdup ("An unsigned module is loaded. With Secure Boot on, that "
                    "bypasses the signature check the firmware performed.");
  else if (g_strstr_len (txt, -1, "oops") || g_strstr_len (txt, -1, "warning")
           || g_strstr_len (txt, -1, "machine check")
           || g_strstr_len (txt, -1, "bad page"))
    why = g_strdup ("The kernel recorded a serious event. Check dmesg for the "
                    "detail; a single warning does not always mean a fault.");
  else
    why = g_strdup ("The taint flags are the expected ones for a laptop with a "
                    "proprietary or out-of-tree driver; a tainted kernel is "
                    "not by itself a fault.");
  add (rep, "security.modules", ACC_DIAG_CAT_SECURITY, ACC_DIAG_CHECK,
       "Kernel modules", st, obs, why, "/proc/sys/kernel/tainted",
       st == ACC_DIAG_ATTENTION || st == ACC_DIAG_PROBLEM
       ? "Read the kernel log for the matching entry: journalctl -k"
       : "");
  g_free (obs);
  g_free (why);
  g_free (txt);
}

static void
chk_security_nvidia_sign (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gboolean nv = acc_ctl_nvidia_loaded ();
  gchar *ver = acc_read_trim ("/sys/module/nvidia/version");
  if (!nv)
    {
      add (rep, "security.nvidia-sign", ACC_DIAG_CAT_SECURITY, ACC_DIAG_CHECK,
           "NVIDIA module signing", ACC_DIAG_NOT_TESTED,
           "NVIDIA module not loaded",
           "With no NVIDIA module loaded there is no signature to observe, so "
           "nothing is claimed.", "/sys/module/nvidia", "");
      g_free (ver);
      return;
    }
  gchar *obs = g_strdup_printf ("loaded (%s)", ver && *ver ? ver : "no version");
  add (rep, "security.nvidia-sign", ACC_DIAG_CAT_SECURITY, ACC_DIAG_CHECK,
       "NVIDIA module signing", ACC_DIAG_HEALTHY, obs,
       "The kernel accepted the module. With Secure Boot on, its signature was "
       "verified at load time.", "/sys/module/nvidia + kernel taint", "");
  g_free (obs);
  g_free (ver);
}

static void
chk_security_lockdown (Ctx *c, AccDiagReport *rep)
{
  (void) c;
  gchar *lock = acc_read_trim ("/sys/kernel/security/lockdown");
  if (!lock)
    add_fact (rep, "security.lockdown", ACC_DIAG_CAT_SECURITY, "Kernel lockdown",
              NULL, "/sys/kernel/security/lockdown",
              "kernel lockdown is not exposed by this kernel");
  else
    add_fact (rep, "security.lockdown", ACC_DIAG_CAT_SECURITY, "Kernel lockdown",
              lock, "/sys/kernel/security/lockdown", "not exposed");
  g_free (lock);
}

/* ------------------------------------------------------------ registry -- */

typedef struct {
  AccDiagDef def;
  void (*fn) (Ctx *, AccDiagReport *);
} Entry;

#define SYSBITS (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE | ACC_DIAG_SYS)
#define CPUBITS (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE | ACC_DIAG_CPU)
#define GPUBITS (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE | ACC_DIAG_GRAPHICS \
                 | ACC_DIAG_GPU)
#define STORBITS (ACC_DIAG_HARDWARE | ACC_DIAG_STORAGE | ACC_DIAG_STOR)
#define BATBITS (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE | ACC_DIAG_BATTERY \
                 | ACC_DIAG_BAT)
#define COOLBITS (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE | ACC_DIAG_COOL)
#define DISPBITS (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE | ACC_DIAG_DISP)
#define SECBITS (ACC_DIAG_HARDWARE | ACC_DIAG_SECURITY | ACC_DIAG_SEC)

static const Entry table[] = {
  { { "system.os", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_FACT, SYSBITS,
      "Operating system" }, chk_system_os },
  { { "system.kernel", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_FACT, SYSBITS,
      "Kernel" }, chk_system_kernel },
  { { "system.firmware", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_FACT, SYSBITS,
      "BIOS and model" }, chk_system_firmware },
  { { "system.uptime", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_FACT, SYSBITS,
      "System uptime" }, chk_system_uptime },
  { { "system.memory", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_CHECK, SYSBITS,
      "Memory availability" }, chk_system_memory },
  { { "system.disk", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_CHECK, SYSBITS,
      "Disk capacity" }, chk_system_disk },
  { { "system.filesystem", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_FACT, SYSBITS,
      "Root filesystem" }, chk_system_filesystem },
  { { "system.asusd", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_CHECK, SYSBITS,
      "ASUS service (asusd)" }, chk_system_asusd },
  { { "system.asus-interfaces", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_FACT, SYSBITS,
      "ASUS firmware interfaces" }, chk_system_asus_interfaces },
  { { "system.usb", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_FACT, SYSBITS,
      "USB devices" }, chk_system_usb },
  { { "system.touchpad", ACC_DIAG_CAT_SYSTEM, ACC_DIAG_FACT, SYSBITS,
      "Touchpad" }, chk_system_touchpad },

  { { "cpu.identity", ACC_DIAG_CAT_CPU, ACC_DIAG_FACT, CPUBITS,
      "Processor" }, chk_cpu_identity },
  { { "cpu.frequency", ACC_DIAG_CAT_CPU, ACC_DIAG_FACT, CPUBITS,
      "Current frequency" }, chk_cpu_frequency },
  { { "cpu.governor", ACC_DIAG_CAT_CPU, ACC_DIAG_FACT, CPUBITS,
      "Scaling governor" }, chk_cpu_governor },
  { { "cpu.temperature", ACC_DIAG_CAT_CPU, ACC_DIAG_CHECK, CPUBITS,
      "CPU temperature" }, chk_cpu_temperature },
  { { "cpu.throttling", ACC_DIAG_CAT_CPU, ACC_DIAG_CHECK, CPUBITS,
      "Thermal throttling" }, chk_cpu_throttling },

  { { "gpu.mode", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, GPUBITS,
      "Graphics mode" }, chk_gpu_mode },
  { { "gpu.integrated", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, GPUBITS,
      "Integrated GPU" }, chk_gpu_integrated },
  { { "gpu.dedicated", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, GPUBITS,
      "Dedicated GPU" }, chk_gpu_dedicated },
  { { "gpu.display-driver", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, GPUBITS,
      "Display driver" }, chk_gpu_display_driver },
  { { "gpu.nvidia-driver", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, GPUBITS,
      "NVIDIA driver" }, chk_gpu_nvidia_driver },
  { { "gpu.telemetry", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, GPUBITS,
      "GPU telemetry" }, chk_gpu_telemetry },
  { { "gpu.power", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, GPUBITS,
      "Discrete GPU power state" }, chk_gpu_power },
  { { "gpu.mux", ACC_DIAG_CAT_GPU, ACC_DIAG_FACT, GPUBITS,
      "Display MUX" }, chk_gpu_mux },
  { { "gpu.switching", ACC_DIAG_CAT_GPU, ACC_DIAG_FACT, GPUBITS,
      "Graphics switching" }, chk_gpu_switching },
  { { "gpu.power-advice", ACC_DIAG_CAT_GPU, ACC_DIAG_CHECK, GPUBITS,
      "Battery / AC graphics advice" }, chk_gpu_power_advice },
  { { "gpu.outputs", ACC_DIAG_CAT_GPU, ACC_DIAG_FACT, GPUBITS,
      "Connected displays" }, chk_gpu_outputs },

  { { "storage.device", ACC_DIAG_CAT_STORAGE, ACC_DIAG_FACT, STORBITS,
      "NVMe device" }, chk_storage_device },
  { { "storage.temperature", ACC_DIAG_CAT_STORAGE, ACC_DIAG_CHECK, STORBITS,
      "NVMe temperature" }, chk_storage_temperature },
  { { "storage.space", ACC_DIAG_CAT_STORAGE, ACC_DIAG_CHECK, STORBITS,
      "Available storage" }, chk_storage_space },
  { { "storage.smart", ACC_DIAG_CAT_STORAGE, ACC_DIAG_CHECK, STORBITS,
      "SMART health" }, chk_storage_smart },

  { { "battery.present", ACC_DIAG_CAT_BATTERY, ACC_DIAG_FACT, BATBITS,
      "Battery" }, chk_battery_present },
  { { "battery.health", ACC_DIAG_CAT_BATTERY, ACC_DIAG_CHECK, BATBITS,
      "Battery health" }, chk_battery_health },
  { { "battery.cycles", ACC_DIAG_CAT_BATTERY, ACC_DIAG_CHECK, BATBITS,
      "Charge cycles" }, chk_battery_cycles },
  { { "battery.status", ACC_DIAG_CAT_BATTERY, ACC_DIAG_FACT, BATBITS,
      "Charging status" }, chk_battery_status },
  { { "battery.limit", ACC_DIAG_CAT_BATTERY, ACC_DIAG_FACT, BATBITS,
      "Charge limit" }, chk_battery_limit },
  { { "battery.mode", ACC_DIAG_CAT_BATTERY, ACC_DIAG_FACT, BATBITS,
      "Charging policy" }, chk_battery_mode },

  { { "cooling.board", ACC_DIAG_CAT_COOLING, ACC_DIAG_FACT, COOLBITS,
      "Board temperature" }, chk_cooling_board },
  { { "cooling.fans", ACC_DIAG_CAT_COOLING, ACC_DIAG_CHECK, COOLBITS,
      "Fan sensors" }, chk_cooling_fans },
  { { "cooling.fan-control", ACC_DIAG_CAT_COOLING, ACC_DIAG_FACT, COOLBITS,
      "Fan control" }, chk_cooling_fan_control },

  { { "display.panel", ACC_DIAG_CAT_DISPLAY, ACC_DIAG_FACT, DISPBITS,
      "Panel identification" }, chk_display_panel },
  { { "display.brightness", ACC_DIAG_CAT_DISPLAY, ACC_DIAG_FACT, DISPBITS,
      "Brightness" }, chk_display_brightness },
  { { "display.outputs", ACC_DIAG_CAT_DISPLAY, ACC_DIAG_FACT, DISPBITS,
      "Display outputs" }, chk_display_outputs },
  { { "display.oled", ACC_DIAG_CAT_DISPLAY, ACC_DIAG_CHECK, DISPBITS,
      "OLED identification" }, chk_display_oled },

  { { "security.secureboot", ACC_DIAG_CAT_SECURITY, ACC_DIAG_CHECK, SECBITS,
      "Secure Boot" }, chk_security_secureboot },
  { { "security.tpm", ACC_DIAG_CAT_SECURITY, ACC_DIAG_FACT, SECBITS,
      "TPM" }, chk_security_tpm },
  { { "security.modules", ACC_DIAG_CAT_SECURITY, ACC_DIAG_CHECK, SECBITS,
      "Kernel modules" }, chk_security_modules },
  { { "security.nvidia-sign", ACC_DIAG_CAT_SECURITY, ACC_DIAG_CHECK, SECBITS,
      "NVIDIA module signing" }, chk_security_nvidia_sign },
  { { "security.lockdown", ACC_DIAG_CAT_SECURITY, ACC_DIAG_FACT, SECBITS,
      "Kernel lockdown" }, chk_security_lockdown },
};

#define TABLE_LEN ((guint) G_N_ELEMENTS (table))

guint
acc_diag_def_count (void)
{
  return TABLE_LEN;
}

const AccDiagDef *
acc_diag_def_at (guint i)
{
  return i < TABLE_LEN ? &table[i].def : NULL;
}

const AccDiagDef *
acc_diag_def_find (const gchar *id)
{
  if (!id)
    return NULL;
  for (guint i = 0; i < TABLE_LEN; i++)
    if (g_strcmp0 (table[i].def.id, id) == 0)
      return &table[i].def;
  return NULL;
}

guint
acc_diag_scope_for_category (AccDiagCategory c)
{
  switch (c)
    {
    case ACC_DIAG_CAT_SYSTEM:   return ACC_DIAG_SYS;
    case ACC_DIAG_CAT_CPU:      return ACC_DIAG_CPU;
    case ACC_DIAG_CAT_GPU:      return ACC_DIAG_GPU;
    case ACC_DIAG_CAT_STORAGE:  return ACC_DIAG_STOR;
    case ACC_DIAG_CAT_BATTERY:  return ACC_DIAG_BAT;
    case ACC_DIAG_CAT_COOLING:  return ACC_DIAG_COOL;
    case ACC_DIAG_CAT_DISPLAY:  return ACC_DIAG_DISP;
    case ACC_DIAG_CAT_SECURITY: return ACC_DIAG_SEC;
    default:                    return 0;
    }
}

guint
acc_diag_scope_check_count (guint scope)
{
  if (!scope)
    scope = ACC_DIAG_ALL;
  guint n = 0;
  for (guint i = 0; i < TABLE_LEN; i++)
    if ((table[i].def.scope & scope) && table[i].def.kind == ACC_DIAG_CHECK)
      n++;
  return n;
}

guint
acc_diag_scope_total_count (guint scope)
{
  if (!scope)
    scope = ACC_DIAG_ALL;
  guint n = 0;
  for (guint i = 0; i < TABLE_LEN; i++)
    if (table[i].def.scope & scope)
      n++;
  return n;
}

/* ------------------------------------------------------------- run ----- */

static void
report_identity (AccDiagReport *rep)
{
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
}

static AccDiagReport *
report_new (guint scope)
{
  AccDiagReport *rep = g_new0 (AccDiagReport, 1);
  rep->results = g_ptr_array_new_with_free_func (res_free);
  rep->scope = scope;
  report_identity (rep);
  return rep;
}

AccDiagReport *
acc_diag_run (guint scope)
{
  return acc_diag_run_with (scope, NULL, NULL);
}

AccDiagReport *
acc_diag_run_with (guint scope, AccDiagProgressFunc cb, gpointer user_data)
{
  if (!scope)
    scope = ACC_DIAG_ALL;
  AccDiagReport *rep = report_new (scope);
  Ctx ctx;
  memset (&ctx, 0, sizeof ctx);

  guint total = 0;
  for (guint i = 0; i < TABLE_LEN; i++)
    if (table[i].def.scope & scope)
      total++;

  guint done = 0;
  for (guint i = 0; i < TABLE_LEN; i++)
    {
      if (!(table[i].def.scope & scope))
        continue;
      guint before = rep->results->len;
      table[i].fn (&ctx, rep);
      done++;
      if (cb)
        {
          if (rep->results->len > before)
            cb ((const AccDiagResult *) g_ptr_array_index
                (rep->results, rep->results->len - 1), done, total, user_data);
          else
            cb (NULL, done, total, user_data);
        }
    }
  return rep;
}

AccDiagReport *
acc_diag_run_one (const gchar *id)
{
  const AccDiagDef *def = acc_diag_def_find (id);
  if (!def)
    return NULL;
  AccDiagReport *rep = report_new (def->scope);
  Ctx ctx;
  memset (&ctx, 0, sizeof ctx);
  for (guint i = 0; i < TABLE_LEN; i++)
    if (&table[i].def == def)
      {
        table[i].fn (&ctx, rep);
        break;
      }
  if (g_strcmp0 (id, "gpu.mode") != 0)
    {
      /* the single-test report still carries the graphics verdict when the
       * check that ran was a graphics one, so the header is not blank */
      if (def->category == ACC_DIAG_CAT_GPU)
        {
          const AccGpuVerdict *v = ctx_verdict (&ctx);
          g_free (rep->gpu_mode);
          rep->gpu_mode = g_strdup (acc_gpu_mode_label (v->mode));
          g_free (rep->gpu_evidence);
          rep->gpu_evidence = g_strdup (v->evidence);
        }
    }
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
  g_free (r->gpu_mode);
  g_free (r->gpu_evidence);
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
acc_diag_kind_id (AccDiagKind k)
{
  return k == ACC_DIAG_FACT ? "fact" : "check";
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
acc_diag_count_kind (const AccDiagReport *r, AccDiagStatus s, AccDiagKind k)
{
  if (!r)
    return 0;
  guint n = 0;
  for (guint i = 0; i < r->results->len; i++)
    {
      const AccDiagResult *x =
        (const AccDiagResult *) g_ptr_array_index (r->results, i);
      if (x->status == s && x->kind == k)
        n++;
    }
  return n;
}

guint
acc_diag_count (const AccDiagReport *r, AccDiagStatus s)
{
  return acc_diag_count_kind (r, s, ACC_DIAG_CHECK);
}

guint
acc_diag_count_all (const AccDiagReport *r, AccDiagStatus s)
{
  if (!r)
    return 0;
  guint n = 0;
  for (guint i = 0; i < r->results->len; i++)
    if (((const AccDiagResult *) g_ptr_array_index (r->results, i))->status == s)
      n++;
  return n;
}

static guint
fact_count (const AccDiagReport *r)
{
  if (!r)
    return 0;
  guint n = 0;
  for (guint i = 0; i < r->results->len; i++)
    if (((const AccDiagResult *) g_ptr_array_index (r->results, i))->kind
        == ACC_DIAG_FACT)
      n++;
  return n;
}

gchar *
acc_diag_summary_short (const AccDiagReport *r)
{
  return g_strdup_printf ("%u healthy, %u attention, %u problem, %u not tested",
                          acc_diag_count (r, ACC_DIAG_HEALTHY),
                          acc_diag_count (r, ACC_DIAG_ATTENTION),
                          acc_diag_count (r, ACC_DIAG_PROBLEM),
                          acc_diag_count (r, ACC_DIAG_NOT_TESTED));
}

gchar *
acc_diag_summary (const AccDiagReport *r)
{
  if (!r)
    return g_strdup ("No report");
  guint checks = 0;
  for (guint s = 0; s < 4; s++)
    checks += acc_diag_count (r, (AccDiagStatus) s);
  guint facts = fact_count (r);
  gchar *short_sum = acc_diag_summary_short (r);
  gchar *s = g_strdup_printf ("%u checks: %s · %u reading%s", checks,
                              short_sum, facts, facts == 1 ? "" : "s");
  g_free (short_sum);
  return s;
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
  if (r->gpu_mode && *r->gpu_mode)
    g_string_append_printf (s, "Graphics mode: %s\n", r->gpu_mode);
  gchar *sum = acc_diag_summary (r);
  g_string_append_printf (s, "Summary: %s\n", sum);
  g_free (sum);

  for (guint cat = 0; cat < ACC_DIAG_CAT_COUNT; cat++)
    {
      gboolean head = FALSE;
      for (int pass = 0; pass < 2; pass++)
        {
          /* checks first: the judged results lead, the readings follow */
          AccDiagKind want = pass == 0 ? ACC_DIAG_CHECK : ACC_DIAG_FACT;
          for (guint i = 0; i < r->results->len; i++)
            {
              const AccDiagResult *x =
                (const AccDiagResult *) g_ptr_array_index (r->results, i);
              if (x->category != (AccDiagCategory) cat || x->kind != want)
                continue;
              if (!head)
                {
                  g_string_append_printf (s, "\n[%s]\n",
                                          acc_diag_category_label
                                          ((AccDiagCategory) cat));
                  head = TRUE;
                }
              if (x->kind == ACC_DIAG_FACT)
                g_string_append_printf
                  (s, "  [Detected] %s: %s\n", x->title,
                   x->observed && *x->observed ? x->observed : "not reported");
              else
                g_string_append_printf (s, "  [%s] %s\n",
                                        acc_diag_status_label (x->status),
                                        x->title);
              if (x->kind == ACC_DIAG_CHECK && x->observed && *x->observed)
                g_string_append_printf (s, "      detected: %s\n", x->observed);
              if (x->why && *x->why)
                g_string_append_printf (s, "      why:      %s\n", x->why);
              if (x->detail && *x->detail)
                g_string_append_printf (s, "      source:   %s\n", x->detail);
              if (x->action && *x->action)
                g_string_append_printf (s, "      action:   %s\n", x->action);
            }
        }
    }
  return g_string_free (s, FALSE);
}
