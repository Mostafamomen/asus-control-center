/* probe/hwmon.c - fans + temperatures (read-only)
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "hwmon.h"
#include "probe.h"

static gdouble
hwmon_max_temp_dir (const gchar *dir)
{
  if (!dir)
    return -1;
  GDir *d = g_dir_open (dir, 0, NULL);
  if (!d)
    return -1;
  gdouble best = -1;
  const gchar *n;
  while ((n = g_dir_read_name (d)) != NULL)
    {
      if (!g_str_has_prefix (n, "temp") || !g_str_has_suffix (n, "_input"))
        continue;
      gchar *p = g_build_filename (dir, n, NULL);
      gint mv = acc_read_int (p, -1);
      g_free (p);
      gdouble c = mv / 1000.0;
      if (c > best)
        best = c;
    }
  g_dir_close (d);
  return best;
}

static gint
fan_rpm (const gchar *hw, const gchar *key)
{
  if (!hw)
    return -1;
  gchar *p = g_build_filename (hw, g_strdup_printf ("%s_input", key), NULL);
  gint v = acc_read_int (p, -1);
  g_free (p);
  return v;
}

/* generic ACPI zone temperature: pick first thermal zone with type acpitz */
static gdouble
board_temp (void)
{
  GDir *d = g_dir_open ("/sys/class/thermal", 0, NULL);
  if (!d)
    return -1;
  gdouble ret = -1;
  const gchar *n;
  while ((n = g_dir_read_name (d)) != NULL)
    {
      if (!g_str_has_prefix (n, "thermal_zone"))
        continue;
      gchar *tp = g_build_filename ("/sys/class/thermal", n, "type", NULL);
      gchar *t = acc_read_trim (tp);
      g_free (tp);
      if (!t || strcmp (t, "acpitz") != 0)
        {
          g_free (t);
          continue;
        }
      g_free (t);
      gchar *vp = g_build_filename ("/sys/class/thermal", n, "temp", NULL);
      gdouble c = acc_read_int (vp, -1) / 1000.0;
      g_free (vp);
      if (c > 0)
        ret = c;
      break;
    }
  g_dir_close (d);
  return ret;
}

static void
hwmon_read_uncached (HwInfo *o)
{
  memset (o, 0, sizeof *o);
  o->fan_cpu = o->fan_gpu = -1;
  o->t_cpu = o->t_nvme = o->t_board = -1;

  /* one pass over /sys/class/hwmon for every device we need */
  gchar *asus = NULL, *ct = NULL, *nv = NULL;
  GDir *d = g_dir_open ("/sys/class/hwmon", 0, NULL);
  if (d)
    {
      const gchar *n;
      while ((n = g_dir_read_name (d)))
        {
          gchar *np = g_build_filename ("/sys/class/hwmon", n, "name", NULL);
          gchar *nm = acc_read_trim (np);
          g_free (np);
          if (!nm)
            continue;
          if (!asus && strcmp (nm, "asus") == 0)
            asus = g_build_filename ("/sys/class/hwmon", n, NULL);
          else if (!ct && strcmp (nm, "coretemp") == 0)
            ct = g_build_filename ("/sys/class/hwmon", n, NULL);
          else if (!nv && strcmp (nm, "nvme") == 0)
            nv = g_build_filename ("/sys/class/hwmon", n, NULL);
          g_free (nm);
        }
      g_dir_close (d);
    }

  if (asus)
    o->fans_ok = TRUE;
  o->fan_cpu = fan_rpm (asus, "fan1");
  o->fan_gpu = fan_rpm (asus, "fan2");
  g_free (asus);

  /* Temperatures are the expensive part (dozens of coretemp inputs). They
   * move slowly, so they are re-read every 3 s while the fans stay live. */
  static gdouble s_tcpu = -1, s_tnvme = -1, s_tboard = -1;
  static gint64  s_temp_at = 0;
  gint64 now = g_get_monotonic_time ();
  if (s_temp_at == 0 || now - s_temp_at >= 3 * G_USEC_PER_SEC)
    {
      s_tcpu = hwmon_max_temp_dir (ct);
      s_tnvme = hwmon_max_temp_dir (nv);
      s_tboard = board_temp ();
      s_temp_at = now;
    }
  o->t_cpu = s_tcpu;
  o->t_nvme = s_tnvme;
  o->t_board = s_tboard;
  g_free (ct);
  g_free (nv);
}

/* The sensor walk is the most expensive read in a refresh (~26 ms on this
 * machine: dozens of sysfs files across every hwmon device). A 500 ms
 * cache is shorter than the 2 s refresh, so every tick still reads fresh
 * values, while the several callers inside one tick share one walk. */
static HwInfo  s_cache;
static gint64  s_cache_at = 0;
static GMutex  s_lock;
#define HWMON_TTL_US (500 * 1000)

void
hwmon_invalidate (void)
{
  g_mutex_lock (&s_lock);
  s_cache_at = 0;
  g_mutex_unlock (&s_lock);
}

void
hwmon_read (HwInfo *o)
{
  /* mutex-guarded like battery_read: the diagnostics worker reads
   * hwmon from its own thread while the UI refresh reads it too */
  g_mutex_lock (&s_lock);
  gint64 now = g_get_monotonic_time ();
  if (s_cache_at && now - s_cache_at < HWMON_TTL_US)
    {
      *o = s_cache;
      g_mutex_unlock (&s_lock);
      return;
    }
  hwmon_read_uncached (&s_cache);
  s_cache_at = g_get_monotonic_time ();
  *o = s_cache;
  g_mutex_unlock (&s_lock);
}
