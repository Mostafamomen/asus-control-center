/* ui/controls.h - the Controls section: every supported laptop setting
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_CONTROLS_H
#define ACC_CONTROLS_H
#include "window.h"

G_BEGIN_DECLS

/* The single Controls page. Every control group (battery, performance,
 * GPU, display, keyboard, touchpad) is a tab inside it. */
GtkWidget *acc_controls_page (AccUI *u);

/* Select the group that owns an old page id ("battery", "performance", ...).
 * Returns FALSE when the id is not a Controls page. */
gboolean acc_controls_select (const gchar *page);

/* The group currently shown, or NULL. Used to keep the sidebar selection
 * in step when a page is opened from somewhere else. */
const gchar *acc_controls_tab (void);

/* Clear the static widget refs before the window is destroyed. */
void acc_controls_teardown (void);

G_END_DECLS
#endif
