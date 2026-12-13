/* ui/gpu_manage.h - the GPU management card under Graphics
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_GPU_MANAGE_H
#define ACC_GPU_MANAGE_H
#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *acc_gpu_manage_card    (void);
void       acc_gpu_manage_refresh (void);
void       acc_gpu_manage_teardown (void);

G_END_DECLS
#endif
