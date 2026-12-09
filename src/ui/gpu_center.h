/* ui/gpu_center.h - expanded GPU center sections
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_GPU_CENTER_H
#define ACC_GPU_CENTER_H
#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *acc_gpu_center_card (void);
void       acc_gpu_center_refresh (void);
void       acc_gpu_center_teardown (void);

G_END_DECLS
#endif
