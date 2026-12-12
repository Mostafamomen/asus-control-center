/* ui/sysdiag.h - System Diagnosis page
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_SYSDIAG_H
#define ACC_SYSDIAG_H
#include "window.h"
G_BEGIN_DECLS

GtkWidget *acc_sysdiag_page    (AccUI *u);
void       acc_sysdiag_teardown (void);

/* Home-dashboard summary of the PC health check above. The state is
 * derived from the existing engine: never run, running, or the last
 * completed result (attention if any check warned/needs attention). */
typedef enum {
  ACC_DIAG_NONE = 0,
  ACC_DIAG_RUNNING,
  ACC_DIAG_OK,
  ACC_DIAG_ATTN
} AccDiagState;

/* Start the existing PC health check (no-op while one is running). */
void acc_sysdiag_run (void);

AccDiagState acc_sysdiag_state (void);
/* Last completed summary/stamp ("YYYY-MM-DD HH:MM"); "" when none. */
const gchar *acc_sysdiag_last_summary (void);
const gchar *acc_sysdiag_last_stamp (void);

G_END_DECLS
#endif
