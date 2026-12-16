/* ui/window.h - main window state + lifecycle
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_WINDOW_H
#define ACC_WINDOW_H
#include <gtk/gtk.h>

G_BEGIN_DECLS

/* Shared state passed to the page builders. The pages own their widgets;
 * this struct only carries the refresh guard. */
typedef struct
{
  gboolean syncing;
} AccUI;

/* module-private cast (window.cpp only) */
#define ACC_UI_CAST(x) ((AccUI *) (x))

void        acc_ui_boot (GtkApplication *app);   /* creates window */
void        acc_ui_apply_theme (void);           /* load skin CSS now  */
void        acc_ui_refresh (void);
/* TRUE while the named top-level section is the one on screen */
gboolean    acc_ui_section_visible (const gchar *name);               /* read probes -> widgets */
void        acc_ui_destroy (void);               /* close window (lang swap) */
void        acc_ui_toast (const gchar *msg);     /* transient notice */
void        acc_ui_nav_to (const gchar *page);   /* change stack page */
void        acc_ui_set_start_page (const gchar *page); /* --page, applied after boot */
void        acc_ui_set_screenshot_dir (const gchar *dir); /* --screenshot */
gboolean    acc_ui_screenshot_failed (void);
/* TRUE while --screenshot is rendering: pages skip their crossfade, which
 * would otherwise need a live frame clock that a headless capture lacks. */
gboolean    acc_ui_screenshot_mode (void);
GtkWidget  *acc_ui_root (void);
const gchar *acc_status_tr (const gchar *hw_status); /* Charging->شحن … */
void        acc_ui_lang_toggle (void);               /* EN ع switch   */
void        acc_ui_theme_toggle (void);              /* light/dark swap */

G_END_DECLS
#endif
