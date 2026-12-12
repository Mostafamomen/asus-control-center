/* ui/home.h - the Home dashboard
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A read-only overview built entirely from the probes the rest of the
 * app already uses. It shares the 2-second refresh tick, the probe
 * caches and the existing diagnostics engine; it owns no timer and no
 * hardware access of its own.
 */
#ifndef ACC_HOME_H
#define ACC_HOME_H
#include "window.h"

G_BEGIN_DECLS

/* Build the Home page (returned as a scrollable page body). */
GtkWidget *acc_home_page (AccUI *u);

/* Push the current probe values into the page. Cheap and a no-op when
 * Home is not the visible stack child. Called from acc_ui_refresh(). */
void acc_home_refresh (void);

/* Drop every static widget reference before the window is destroyed. */
void acc_home_teardown (void);

G_END_DECLS
#endif
