/* ui/monitor.cpp - the compact system monitor card
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Reads the same probes the rest of the app uses; the values are refreshed
 * by the existing 2-second tick, so this adds no extra polling timer.
 */
#include "monitor.h"
#include "window.h"
#include "mcui.h"
#include "../i18n/i18n.h"
#include "../probe/cpuinfo.h"
#include "../probe/load.h"
#include "../probe/gpu.h"
#include "../probe/battery.h"
#include "../control/asusd.h"
#include <stdarg.h>
#include <string.h>

static GtkWidget *m_cores, *m_freq, *m_load, *m_temp, *m_mem;
static GtkWidget *m_gpu, *m_disk, *m_bat, *m_power, *m_profile;

static void
set (GtkWidget *w, const gchar *fmt, ...)
{
  if (!w)
    return;
  va_list ap;
  va_start (ap, fmt);
  gchar *s = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  gtk_label_set_text (GTK_LABEL (w), s);
  g_free (s);
}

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

GtkWidget *
acc_monitor_card (void)
{
  GtkWidget *c = mc_panel (acc_tr (ACC_T_UI_MONITOR));

  GtkWidget *grid = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_append (GTK_BOX (grid), mc_row (acc_tr (ACC_T_UI_CORES), &m_cores));
  gtk_box_append (GTK_BOX (grid), mc_row (acc_tr (ACC_T_UI_FREQ), &m_freq));
  gtk_box_append (GTK_BOX (grid), mc_row (acc_tr (ACC_T_HW_LOAD), &m_load));
  gtk_box_append (GTK_BOX (grid), mc_row (acc_tr (ACC_T_TEMP), &m_temp));
  gtk_box_append (GTK_BOX (grid), mc_row (acc_tr (ACC_T_SYS_RAM), &m_mem));
  gtk_box_append (GTK_BOX (grid), mc_row (acc_tr (ACC_T_CARD_GPU), &m_gpu));
  gtk_box_append (GTK_BOX (grid), mc_row (acc_tr (ACC_T_TILE_DISK), &m_disk));
  gtk_box_append (GTK_BOX (grid), mc_row (acc_tr (ACC_T_CARD_BATTERY), &m_bat));
  gtk_box_append (GTK_BOX (grid), mc_row (acc_tr (ACC_T_POWER_SRC), &m_power));
  gtk_box_append (GTK_BOX (grid), mc_row (acc_tr (ACC_T_PERF), &m_profile));
  gtk_box_append (GTK_BOX (c), grid);
  return c;
}

void
acc_monitor_refresh (void)
{
  if (!m_cores)
    return;

  CpuInfo c;
  cpuinfo_read (&c);
  LoadInfo ld;
  acc_load_read (&ld);
  GpuInfo g;
  gpu_read (&g);
  BatInfo b;
  battery_read (&b);

  set (m_cores, "%d / %d", c.cores, c.logical);
  if (c.freq_cur_mhz > 0)
    set (m_freq, "%.0f / %.0f MHz", c.freq_cur_mhz, c.freq_max_mhz);
  else
    set (m_freq, "—");
  set (m_load, ld.cpu_pct >= 0 ? "%.0f%%" : "—", ld.cpu_pct);
  set (m_temp, c.temp_c > 0 ? "%.0f °C" : "—", c.temp_c);
  if (ld.mem_total_gb > 0 && ld.mem_pct >= 0)
    set (m_mem, "%.1f / %.1f GB (%.0f%%)",
         ld.mem_total_gb * ld.mem_pct / 100.0, ld.mem_total_gb, ld.mem_pct);
  else
    set (m_mem, "—");
  if (g.ok && g.util_pct >= 0)
    set (m_gpu, "%d%% · %.0f °C", g.util_pct, g.temp_c);
  else if (g.ok && g.temp_c > 0)
    set (m_gpu, "%.0f °C", g.temp_c);
  else
    set (m_gpu, "—");
  set (m_disk, ld.disk_total_gb > 0 ? "%.0f / %.0f GB (%.0f%%)"
            : "—", ld.disk_used_gb, ld.disk_total_gb, ld.disk_pct);
  set (m_bat, b.ok ? "%d%% · %s" : "—", b.capacity,
       acc_status_tr (b.status));
  set (m_power, "%s", b.ac_online ? "AC" : acc_tr (ACC_T_CARD_BATTERY));

  AsusdProfileState ps;
  if (acc_asusd_profiles (&ps))
    set (m_profile, "%s · asusd", prof_label (ps.active));
  else
    {
      gchar *cur = NULL;
      gchar *p = g_strdup ("/sys/firmware/acpi/platform_profile");
      gchar *s = NULL;
      if (g_file_get_contents (p, &s, NULL, NULL))
        {
          g_strstrip (s);
          cur = s;
        }
      g_free (p);
      AccProfile pf = ACC_PROF_UNKNOWN;
      if (g_strcmp0 (cur, "quiet") == 0)
        pf = ACC_PROF_QUIET;
      else if (g_strcmp0 (cur, "balanced") == 0)
        pf = ACC_PROF_BALANCED;
      else if (g_strcmp0 (cur, "performance") == 0)
        pf = ACC_PROF_PERFORMANCE;
      set (m_profile, "%s · sysfs", prof_label (pf));
      g_free (cur);
    }
}

void
acc_monitor_teardown (void)
{
  m_cores = m_freq = m_load = m_temp = m_mem = NULL;
  m_gpu = m_disk = m_bat = m_power = m_profile = NULL;
}
