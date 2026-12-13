/* ui/health.h - PC Health dashboard
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_HEALTH_H
#define ACC_HEALTH_H
#include "window.h"
#include "../diag/diag.h"

G_BEGIN_DECLS

GtkWidget *acc_health_page     (AccUI *u);
void       acc_health_teardown (void);

/* Start a diagnostic scan for the given AccDiagScope bits (a bitmask).
 * The page shows the progress and the results; nothing is written to the
 * hardware. Used by the PC Health buttons and by the Scans shortcuts. */
void       acc_health_run_scope (guint scope);

G_END_DECLS
#endif
