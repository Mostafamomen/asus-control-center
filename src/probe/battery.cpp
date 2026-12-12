/* probe/battery.cpp - read-only battery telemetry
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "battery.h"
#include "probe.h"
#include "devs.h"

#include <string.h>

static gdouble
f (gchar *dir, const gchar *name)
{
  gchar *p = g_build_filename (dir, name, NULL);
  gchar *s = acc_read_trim (p);
  g_free (p);
  if (!s)
    return -1.0;
  gdouble v = g_ascii_strtod (s, NULL);
  g_free (s);
  return v;
}

static gchar *
leaf (const gchar *dir, const gchar *name)
{
  gchar *p = g_build_filename (dir, name, NULL);
  gchar *v = acc_read_trim (p);
  g_free (p);
  return v;
}

static void
copy_str (gchar *dst, gsize n, const gchar *src)
{
  if (!src)
    {
      dst[0] = '\0';
      return;
    }
  g_strlcpy (dst, src, n);
}

/* A Mains adapter is its own power_supply node (AC, AC0, ADP1...). */
gboolean
battery_ac_online (void)
{
  GDir *d = g_dir_open ("/sys/class/power_supply", 0, NULL);
  if (!d)
    return FALSE;
  gboolean online = FALSE;
  const gchar *n;
  while (!online && (n = g_dir_read_name (d)))
    {
      gchar *tp = g_build_filename ("/sys/class/power_supply", n, "type", NULL);
      gchar *type = acc_read_trim (tp);
      g_free (tp);
      if (g_strcmp0 (type, "Mains") == 0 || g_strcmp0 (type, "USB") == 0)
        {
          gchar *op = g_build_filename ("/sys/class/power_supply", n,
                                        "online", NULL);
          online = acc_read_int (op, 0) == 1;
          g_free (op);
        }
      g_free (type);
    }
  g_dir_close (d);
  return online;
}

static void
battery_read_uncached (BatInfo *o)
{
  memset (o, 0, sizeof *o);
  o->ok = FALSE;
  o->cycle_count = o->capacity = -1;
  o->wh_now = o->wh_full = o->wh_design = -1.0;
  o->power_watts_x10 = -1;
  o->voltage_v = o->current_a = o->power_w = -1.0;

  gchar *d = g_strdup (acc_dev_battery_dir ());
  if (!d)
    return;
  o->ok = TRUE;
  o->ac_online = battery_ac_online ();

  o->capacity = (gint) f (d, "capacity");
  o->wh_now = f (d, "energy_now") / 1e6;
  o->wh_full = f (d, "energy_full") / 1e6;
  o->wh_design = f (d, "energy_full_design") / 1e6;

  /* Some ECs expose charge (µAh) + voltage instead of energy (µWh).
   * Convert with the live voltage: Wh = µAh * µV / 1e12. */
  if (o->wh_now < 0)
    {
      gdouble charge = f (d, "charge_now");
      gdouble volt = f (d, "voltage_now");
      if (charge >= 0 && volt > 0)
        o->wh_now = charge * volt / 1e12;
    }
  if (o->wh_full < 0)
    {
      gdouble charge = f (d, "charge_full");
      gdouble volt = f (d, "voltage_now");
      if (charge >= 0 && volt > 0)
        o->wh_full = charge * volt / 1e12;
    }
  if (o->wh_design < 0)
    {
      gdouble charge = f (d, "charge_full_design");
      gdouble volt = f (d, "voltage_min_design");
      if (charge >= 0 && volt > 0)
        o->wh_design = charge * volt / 1e12;
    }

  o->cycle_count = (gint) f (d, "cycle_count");
  gdouble pw = f (d, "power_now");
  if (pw > 0)
    o->power_watts_x10 = (gint) (pw / 1e8);

  /* live electrical values, in the kernel's micro units */
  gdouble uv = f (d, "voltage_now");
  gdouble ua = f (d, "current_now");
  if (uv > 0)
    o->voltage_v = uv / 1e6;
  if (ua != 0)
    o->current_a = ua / 1e6;
  if (pw > 0)
    o->power_w = pw / 1e6;
  else if (o->voltage_v > 0 && o->current_a != -1.0)
    o->power_w = o->voltage_v * o->current_a;

  gchar *s;
  s = leaf (d, "manufacturer");
  copy_str (o->manufacturer, sizeof o->manufacturer, s);
  g_free (s);
  s = leaf (d, "model_name");
  copy_str (o->model, sizeof o->model, s);
  g_free (s);
  s = leaf (d, "technology");
  copy_str (o->technology, sizeof o->technology, s);
  g_free (s);

  /* the file name differs between kernel generations: both are accepted */
  gchar *tp = acc_dev_charge_limit_file ();
  o->has_threshold = tp != NULL;
  o->threshold = -1;
  if (tp)
    {
      /* -1 when unreadable: 0 is a real value (no limit), never a
       * fallback that would fabricate a 100% limit */
      o->threshold = acc_read_int (tp, -1);
      g_free (tp);
    }

  gchar *sp = g_build_filename (d, "status", NULL);
  gchar *st = acc_read_trim (sp);
  if (st)
    {
      strncpy (o->status, st, sizeof o->status - 1);
      o->status[sizeof o->status - 1] = '\0';
    }
  g_free (st);
  g_free (sp);
  g_free (d);
}

/* Several pages ask for the battery in one refresh; a 500 ms cache keeps
 * that to one sysfs walk. acc_page_refresh() invalidates it per tick.
 * The diagnostics worker reads from its own thread, so the cache is
 * mutex-guarded: check, fill and copy are one critical section. */
static BatInfo s_cache;
static gint64  s_cache_at = 0;
static GMutex  s_lock;
#define BATTERY_TTL_US (500 * 1000)

void
battery_invalidate (void)
{
  g_mutex_lock (&s_lock);
  s_cache_at = 0;
  g_mutex_unlock (&s_lock);
}

void
battery_read (BatInfo *o)
{
  g_mutex_lock (&s_lock);
  gint64 now = g_get_monotonic_time ();
  if (s_cache_at && now - s_cache_at < BATTERY_TTL_US)
    {
      *o = s_cache;
      g_mutex_unlock (&s_lock);
      return;
    }
  battery_read_uncached (&s_cache);
  s_cache_at = g_get_monotonic_time ();
  *o = s_cache;
  g_mutex_unlock (&s_lock);
}
