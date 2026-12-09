/* ui/device_page.h - organized view of the detected laptop hardware
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_DEVICE_PAGE_H
#define ACC_DEVICE_PAGE_H
#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *acc_device_page (void);
void       acc_device_refresh (void);
void       acc_device_teardown (void);

G_END_DECLS
#endif
