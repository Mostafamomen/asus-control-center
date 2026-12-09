/* ui/monitor.h - the compact system monitor card inside Controls
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_MONITOR_H
#define ACC_MONITOR_H
#include <gtk/gtk.h>

G_BEGIN_DECLS

/* A compact live monitor: CPU, frequency, load, memory, GPU, storage,
 * battery/AC and the active power profile. Read-only. */
GtkWidget *acc_monitor_card (void);
void       acc_monitor_refresh (void);
void       acc_monitor_teardown (void);

G_END_DECLS
#endif
