/* ui/controls.cpp - the Controls section
 *
 * One primary section that hosts every supported hardware control. The
 * groups are the pages built by ui/pages.cpp; the navigation for them is
 * the nested list in the main sidebar (ui/window.cpp), not a tab bar.
 * This file only owns the content stack, so the control logic stays in
 * one place.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "controls.h"
#include "pages.h"
#include "apps_page.h"
#include "device_page.h"
#include "theme.h"
#include "mcui.h"
#include "../i18n/i18n.h"
#include <adwaita.h>

/* the eight groups, in the order the product presents them */
#define CONTROLS_COUNT 8

static GtkStack *s_stack = NULL;
static AccUI    *s_ui = NULL;
/* a group is built the first time it is opened and then kept, so
 * switching back is free and a group's state survives navigation */
static GtkWidget *s_built[CONTROLS_COUNT] = { NULL };

static const gchar *const s_pages[CONTROLS_COUNT] = {
  "battery", "performance", "gpu", "display", "keyboard", "touchpad",
  "apps", "device"
};

static GtkWidget *
build_page (guint i)
{
  switch (i)
    {
    case 0: return acc_page_bat (s_ui);
    case 1: return acc_page_perf (s_ui);
    case 2: return acc_page_gpu (s_ui);
    case 3: return acc_page_disp (s_ui);
    case 4: return acc_page_kbd (s_ui);
    case 5: return acc_page_touchpad (s_ui);
    case 6: return acc_apps_page ();
    case 7: return acc_device_page ();
    default: return NULL;
    }
}

/* Build a group on first use. Nothing else is built: a page that was never
 * opened costs no memory and runs no probe. */
static gboolean
ensure_page (guint i)
{
  if (i >= CONTROLS_COUNT || !s_stack)
    return FALSE;
  if (s_built[i])
    return TRUE;
  GtkWidget *w = build_page (i);
  if (!w)
    return FALSE;
  s_built[i] = w;
  gtk_stack_add_named (s_stack, w, s_pages[i]);
  return TRUE;
}

GtkWidget *
acc_controls_page (AccUI *u)
{
  GtkWidget *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (root, "accpage");

  gtk_box_append (GTK_BOX (root),
                  mc_page_head (acc_tr (ACC_T_NAV_CONTROLS),
                                acc_tr (ACC_T_CONTROLS_SUB)));

  GtkWidget *stack = gtk_stack_new ();
  s_stack = GTK_STACK (stack);
  gtk_stack_set_transition_type (GTK_STACK (stack),
                                 GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_transition_duration (GTK_STACK (stack), 160);
  gtk_widget_set_vexpand (stack, TRUE);
  gtk_widget_set_hexpand (stack, TRUE);
  gtk_box_append (GTK_BOX (root), stack);

  s_ui = u;
  /* only the group that is shown first is built here; the others are
   * built the first time the user opens them (ensure_page) */
  ensure_page (0);
  gtk_stack_set_visible_child_name (GTK_STACK (stack), s_pages[0]);

  return root;
}

gboolean
acc_controls_select (const gchar *page)
{
  if (!page || !s_stack)
    return FALSE;

  /* old stack ids and dashboard shortcuts keep working */
  const gchar *name = page;
  if (g_strcmp0 (page, "customization") == 0)
    name = "performance";
  else if (g_strcmp0 (page, "home") == 0)
    name = "battery";

  for (guint i = 0; i < CONTROLS_COUNT; i++)
    {
      if (g_strcmp0 (name, s_pages[i]) != 0)
        continue;
      if (!ensure_page (i))
        return FALSE;
      gtk_stack_set_visible_child_name (s_stack, s_pages[i]);
      /* the hidden pages are not refreshed; make the shown one current */
      if (acc_ui_root ())
        acc_ui_refresh ();
      return TRUE;
    }
  return FALSE;
}

const gchar *
acc_controls_tab (void)
{
  return s_stack ? gtk_stack_get_visible_child_name (s_stack) : NULL;
}

void
acc_controls_teardown (void)
{
  for (guint i = 0; i < CONTROLS_COUNT; i++)
    s_built[i] = NULL;
  s_ui = NULL;
  acc_apps_page_teardown ();
  acc_device_teardown ();
  s_stack = NULL;
}
