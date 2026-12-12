/* probe/cpuinfo.cpp - CPU identity, topology and live frequency
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Everything comes from /proc/cpuinfo and /sys/devices/system/cpu. No
 * external tool is executed. Values the kernel does not expose stay -1.
 */
#include "cpuinfo.h"
#include "probe.h"
#include "sysinfo.h"
#include "hwmon.h"

#include <string.h>

static gdouble
khz_to_mhz (const gchar *path)
{
  gchar *s = acc_read_trim (path);
  if (!s)
    return -1.0;
  gdouble v = g_ascii_strtod (s, NULL) / 1000.0;
  g_free (s);
  return v;
}

static void
cpuinfo_read_uncached (CpuInfo *o)
{
  memset (o, 0, sizeof *o);
  o->freq_cur_mhz = o->freq_max_mhz = o->temp_c = -1.0;

  gchar *model = sysinfo_cpu ();
  if (model)
    g_strlcpy (o->model, model, sizeof o->model);
  g_free (model);

  /* topology never changes during a session: read it once */
  static gint s_logical = 0, s_cores = 0;
  if (s_logical == 0)
    {
      /* logical processors: one "processor" line each */
      gchar *txt = NULL;
      if (g_file_get_contents ("/proc/cpuinfo", &txt, NULL, NULL))
        {
          for (const gchar *p = txt; (p = strstr (p, "processor")); p += 9)
            s_logical++;
          g_free (txt);
        }
      /* physical cores: unique topology/core_id */
      GHashTable *ids = g_hash_table_new (g_direct_hash, g_direct_equal);
      for (int i = 0; i < s_logical; i++)
        {
          gchar *p = g_strdup_printf
            ("/sys/devices/system/cpu/cpu%d/topology/core_id", i);
          gint id = acc_read_int (p, -1);
          g_free (p);
          if (id >= 0)
            g_hash_table_add (ids, GINT_TO_POINTER (id + 1));
        }
      s_cores = (gint) g_hash_table_size (ids);
      g_hash_table_destroy (ids);
      if (s_cores <= 0)
        s_cores = s_logical;
    }
  o->logical = s_logical;
  o->cores = s_cores;

  /* live frequency: average over every CPU that exposes cpufreq */
  {
    gdouble sum = 0;
    int n = 0;
    for (int i = 0; i < o->logical; i++)
      {
        gchar *base = g_strdup_printf ("/sys/devices/system/cpu/cpu%d/cpufreq",
                                       i);
        gchar *cur = g_build_filename (base, "scaling_cur_freq", NULL);
        gdouble c = khz_to_mhz (cur);
        if (c >= 0)
          {
            sum += c;
            n++;
          }
        if (i == 0)
          {
            /* the hardware maximum is a per-package constant */
            gchar *max = g_build_filename (base, "cpuinfo_max_freq", NULL);
            o->freq_max_mhz = khz_to_mhz (max);
            g_free (max);
          }
        if (i == 0)
          {
            gchar *gov = g_build_filename (base, "scaling_governor", NULL);
            gchar *g = acc_read_trim (gov);
            if (g)
              g_strlcpy (o->governor, g, sizeof o->governor);
            g_free (g);
            g_free (gov);
          }
        g_free (cur);
        g_free (base);
      }
    if (n)
      o->freq_cur_mhz = sum / n;
  }

  HwInfo h;
  hwmon_read (&h);
  o->temp_c = h.t_cpu;
}

/* Same idea as hwmon: the per-CPU cpufreq walk is expensive and two pages
 * ask for it in one tick. 500 ms keeps every 2 s refresh fresh. */
static CpuInfo s_cache;
static gint64  s_cache_at = 0;
static GMutex  s_lock;

void
cpuinfo_invalidate (void)
{
  g_mutex_lock (&s_lock);
  s_cache_at = 0;
  g_mutex_unlock (&s_lock);
}

void
cpuinfo_read (CpuInfo *o)
{
  /* mutex-guarded: protects the cache and the topology statics in
   * cpuinfo_read_uncached against concurrent readers */
  g_mutex_lock (&s_lock);
  gint64 now = g_get_monotonic_time ();
  if (s_cache_at && now - s_cache_at < 500 * 1000)
    {
      *o = s_cache;
      g_mutex_unlock (&s_lock);
      return;
    }
  cpuinfo_read_uncached (&s_cache);
  s_cache_at = g_get_monotonic_time ();
  *o = s_cache;
  g_mutex_unlock (&s_lock);
}
