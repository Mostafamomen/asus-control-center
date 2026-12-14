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

/* The first time the page is opened, run the quick scope once so the
 * dashboard is not a page of zeros. It does nothing if a report (a saved
 * scan) is already shown or a scan is running. */
void       acc_health_on_show  (void);

G_END_DECLS
#endif
