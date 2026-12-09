/* probe/history.h - app-owned battery history (collected, never invented)
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One plain-text sample per hour at most, in
 * ~/.local/share/asus-control-center/battery-history.tsv.
 * Retention: the newest 720 samples (about 30 days of hourly use); older
 * lines are dropped when a new one is written. The file is app data only.
 */
#ifndef ACC_HISTORY_H
#define ACC_HISTORY_H
#include <glib.h>
#include "battery.h"

G_BEGIN_DECLS

typedef struct
{
  gint64  ts;         /* unix seconds   */
  gint    capacity;   /* %              */
  gdouble wh_full;
  gdouble wh_design;
} HistSample;

/* Append one sample when the last stored one is at least an hour old.
 * Silent no-op when there is no battery or the data is unreadable. */
void       acc_hist_record (const BatInfo *b);

/* Oldest first. Free with acc_hist_free(). */
GPtrArray *acc_hist_read (void);
void       acc_hist_free (GPtrArray *samples);

gchar     *acc_hist_path (void);

G_END_DECLS
#endif
