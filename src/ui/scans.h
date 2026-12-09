/* ui/scans.h - the Scans section: read-only diagnostics and reports
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_SCANS_H
#define ACC_SCANS_H
#include "window.h"

G_BEGIN_DECLS

/* The Scans page: a structured read-only scan plus the detailed
 * diagnostic checks retained from 1.2.5. */
GtkWidget *acc_scans_page (AccUI *u);

/* Clear static widget refs and stop a pending scan. */
void acc_scans_teardown (void);

G_END_DECLS
#endif
