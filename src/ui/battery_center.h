/* ui/battery_center.h - battery health report + app-owned history
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_BATTERY_CENTER_H
#define ACC_BATTERY_CENTER_H
#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *acc_battery_center_card (void);
void       acc_battery_center_refresh (void);
void       acc_battery_center_teardown (void);

G_END_DECLS
#endif
