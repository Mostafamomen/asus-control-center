/* probe/battery.h - read-only battery telemetry
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_BATTERY_H
#define ACC_BATTERY_H
#include <glib.h>

G_BEGIN_DECLS

typedef struct
{
  gboolean ok;
  gint capacity;        /* % */
  gdouble wh_now;       /* energy_now / 1e6  */
  gdouble wh_full;      /* energy_full / 1e6 */
  gdouble wh_design;    /* design / 1e6      */
  gint cycle_count;     /* -1 unknown        */
  gint power_watts_x10; /* power_now uW /1e8 (1 decimal) */
  gboolean has_threshold;      /* charge_control_end_threshold exists */
  gint threshold;              /* limit %; 0 = no limit, -1 = unknown */
  gchar status[32];

  /* 2.0 additions: every field is read from sysfs or left unknown */
  gboolean ac_online;   /* a Mains adapter is online            */
  gdouble voltage_v;    /* -1 unknown                           */
  gdouble current_a;    /* -1 unknown; negative = discharging    */
  gdouble power_w;      /* -1 unknown; positive = charging      */
  gchar manufacturer[64];
  gchar model[64];
  gchar technology[32];
} BatInfo;

void battery_read (BatInfo *out);

/* Drop the short-lived cache (a new UI tick, or after a write). */
void battery_invalidate (void);

/* TRUE when any Mains adapter reports online=1. */
gboolean battery_ac_online (void);

G_END_DECLS
#endif
