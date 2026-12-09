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

/* the six groups, in the order the product presents them */
#define CONTROLS_COUNT 8

static GtkStack *s_stack = NULL;

static const gchar *const s_pages[CONTROLS_COUNT] = {
  "battery", "performance", "gpu", "display", "keyboard", "touchpad",
  "apps", "device"
};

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

  gtk_stack_add_named (GTK_STACK (stack), acc_page_bat (u), "battery");
  gtk_stack_add_named (GTK_STACK (stack), acc_page_perf (u), "performance");
  gtk_stack_add_named (GTK_STACK (stack), acc_page_gpu (u), "gpu");
  gtk_stack_add_named (GTK_STACK (stack), acc_page_disp (u), "display");
  gtk_stack_add_named (GTK_STACK (stack), acc_page_kbd (u), "keyboard");
  gtk_stack_add_named (GTK_STACK (stack), acc_page_touchpad (u), "touchpad");
  gtk_stack_add_named (GTK_STACK (stack), acc_apps_page (), "apps");
  gtk_stack_add_named (GTK_STACK (stack), acc_device_page (), "device");
  gtk_stack_set_visible_child_name (GTK_STACK (stack), "battery");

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
  acc_apps_page_teardown ();
  acc_device_teardown ();
  s_stack = NULL;
}
