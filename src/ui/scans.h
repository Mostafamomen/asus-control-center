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

/* Show one Scans tab ("overview" or "diagnostics") programmatically,
 * building the diagnostics page lazily on first use. Used by the Home
 * dashboard's diagnosis shortcut. Returns FALSE for an unknown tab. */
gboolean acc_scans_select (const gchar *page);

/* Render the last scan as "txt", "json" or "html". Returns NULL when no
 * scan has run yet. Caller frees. */
gchar *acc_scans_export_data (const gchar *format);

/* Clear static widget refs and stop a pending scan. */
void acc_scans_teardown (void);

G_END_DECLS
#endif
