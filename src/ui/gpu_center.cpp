/* ui/gpu_center.cpp - expanded GPU center
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Adds to the Graphics group:
 *   - one card per detected GPU (integrated and discrete, independently)
 *   - the processes really using the NVIDIA GPU
 *   - installed NVIDIA tools
 *   - installed applications that are relevant to graphics
 *
 * Installed applications and running processes are separate lists and are
 * never conflated. Per-process GPU utilisation is not exposed by the
 * driver, so it is shown as unknown, never guessed.
 */
#include "gpu_center.h"
#include "window.h"
#include "theme.h"
#include "mcui.h"
#include "../i18n/i18n.h"
#include "../probe/gpudev.h"
#include "../probe/gpu.h"
#include "../probe/battery.h"
#include "../apps/apps.h"
#include "../apps/nvprocs.h"
#include <string.h>

static GtkWidget *s_devbox, *s_procbox, *s_procnote, *s_toolbox, *s_appbox;
static gint64 s_dev_at, s_proc_at, s_tool_at, s_app_at;

static void
clear_box (GtkWidget *box)
{
  if (!box)
    return;
  GtkWidget *ch = gtk_widget_get_first_child (box);
  while (ch)
    {
      GtkWidget *next = gtk_widget_get_next_sibling (ch);
      gtk_box_remove (GTK_BOX (box), ch);
      ch = next;
    }
}

static GtkWidget *
kv_line (const gchar *key, const gchar *value)
{
  GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_append (GTK_BOX (h), mc_label (key, "dim", 0));
  GtkWidget *v = mc_label (value, "val", 1);
  gtk_label_set_ellipsize (GTK_LABEL (v), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (v, TRUE);
  gtk_box_append (GTK_BOX (h), v);
  return h;
}

/* ------------------------------------------------------------- devices */
static void
refresh_devices (void)
{
  if (!s_devbox)
    return;
  /* rebuilding every card every 2 s throws away hover/focus state for no
   * gain: GPU hotplug is rare, so the list is refreshed at most every 30 s */
  gint64 now = g_get_monotonic_time () / G_USEC_PER_SEC;
  if (now - s_dev_at < 30)
    return;
  s_dev_at = now;
  clear_box (s_devbox);

  GpuDev devs[8];
  gint n = gpudev_read (devs, 8);
  if (n == 0)
    {
      gtk_box_append (GTK_BOX (s_devbox),
                      mc_label (acc_tr (ACC_T_NO_GPU), "foot", 0));
      return;
    }

  GpuInfo g;
  gpu_read (&g);

  for (gint i = 0; i < n; i++)
    {
      GtkWidget *card = mc_card ();
      gchar *title = g_strdup_printf
        ("%s%s", devs[i].name,
         devs[i].is_intel ? " · integrated" : devs[i].is_nvidia ? " · dedicated" : "");
      gtk_box_append (GTK_BOX (card), mc_title (title));
      g_free (title);
      gtk_box_append (GTK_BOX (card), kv_line ("Vendor", devs[i].vendor));
      gtk_box_append (GTK_BOX (card),
                      kv_line ("Driver", devs[i].driver[0] ? devs[i].driver : "—"));
      gtk_box_append (GTK_BOX (card),
                      kv_line ("PCI", devs[i].pci_id[0] ? devs[i].pci_id : "—"));
      gtk_box_append (GTK_BOX (card), kv_line ("Slot", devs[i].slot));
      if (devs[i].is_nvidia && g.ok)
        {
          gchar *m = g_strdup_printf ("%d%% · %.0f °C · %.0f / %.0f GB",
                                      g.util_pct, g.temp_c, g.mem_used_gb,
                                      g.mem_total_gb);
          gtk_box_append (GTK_BOX (card), kv_line ("Live", m));
          g_free (m);
        }
      gtk_box_append (GTK_BOX (s_devbox), card);
    }
}

/* ---------------------------------------------------------- processes */
static void
refresh_procs (void)
{
  if (!s_procbox)
    return;
  gint64 now = g_get_monotonic_time () / G_USEC_PER_SEC;
  if (now - s_proc_at < 5)
    return;
  s_proc_at = now;
  clear_box (s_procbox);

  GPtrArray *p = nvprocs_read ();
  if (p->len == 0)
    {
      gtk_box_append (GTK_BOX (s_procbox),
                      mc_label (acc_tr (ACC_T_NO_PROCESS_GPU), "foot", 0));
      nvprocs_free (p);
      return;
    }

  GtkWidget *grid = gtk_grid_new ();
  gtk_grid_set_row_spacing (GTK_GRID (grid), 4);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 14);
  const gchar *heads[] = { acc_tr (ACC_T_APPLICATION), "PID",
                             acc_tr (ACC_T_GPU_MEMORY), acc_tr (ACC_T_TYPE) };
  for (int i = 0; i < 4; i++)
    {
      GtkWidget *l = mc_label (heads[i], "dim", 0);
      gtk_widget_set_hexpand (l, i == 0);
      gtk_grid_attach (GTK_GRID (grid), l, i, 0, 1, 1);
    }
  for (guint i = 0; i < p->len; i++)
    {
      NvProc *n = (NvProc *) g_ptr_array_index (p, i);
      gint row = (gint) i + 1;
      GtkWidget *name = mc_label (n->name, "val", 0);
      gtk_label_set_ellipsize (GTK_LABEL (name), PANGO_ELLIPSIZE_END);
      gtk_widget_set_hexpand (name, TRUE);
      if (n->exe)
        gtk_widget_set_tooltip_text (name, n->exe);
      gtk_grid_attach (GTK_GRID (grid), name, 0, row, 1, 1);
      gchar *pid = g_strdup_printf ("%d", n->pid);
      gtk_grid_attach (GTK_GRID (grid), mc_label (pid, "val", 0), 1, row, 1, 1);
      g_free (pid);
      gchar *mem = n->mem_mb >= 0 ? g_strdup_printf ("%.0f MB", n->mem_mb)
                                 : g_strdup ("—");
      gtk_grid_attach (GTK_GRID (grid), mc_label (mem, "val", 0), 2, row, 1, 1);
      g_free (mem);
      gtk_grid_attach (GTK_GRID (grid),
                       mc_label (acc_tr (n->compute ? ACC_T_COMPUTE : ACC_T_DEVICE_OPEN),
                                 "val", 0), 3, row, 1, 1);
    }
  gtk_box_append (GTK_BOX (s_procbox), grid);
  nvprocs_free (p);

  if (s_procnote)
    gtk_label_set_text (GTK_LABEL (s_procnote),
                        acc_tr (ACC_T_NVIDIA_PROC_NOTE));
}

/* -------------------------------------------------------------- tools */
static void
refresh_tools (void)
{
  if (!s_toolbox)
    return;
  gint64 now = g_get_monotonic_time () / G_USEC_PER_SEC;
  if (now - s_tool_at < 30)
    return;
  s_tool_at = now;
  clear_box (s_toolbox);

  GpuTool t[16];
  gint n = gputools_read (t, 16);
  if (n == 0)
    {
      gtk_box_append (GTK_BOX (s_toolbox),
                      mc_label (acc_tr (ACC_T_NO_NVIDIA_TOOL), "foot", 0));
      return;
    }
  for (gint i = 0; i < n; i++)
    {
      GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
      GtkWidget *nm = mc_label (t[i].name, "val", 0);
      gtk_widget_set_hexpand (nm, TRUE);
      gtk_box_append (GTK_BOX (row), nm);
      if (t[i].version[0])
        gtk_box_append (GTK_BOX (row), mc_label (t[i].version, "dim", 0));
      gtk_box_append (GTK_BOX (row),
                      mc_label (acc_tr (t[i].compatible ? ACC_T_AVAILABLE : ACC_T_LIMITED),
                                t[i].compatible ? "supok" : "supno", 0));
      gtk_widget_set_tooltip_text (row, t[i].purpose);
      gtk_box_append (GTK_BOX (s_toolbox), row);
      if (t[i].note[0])
        {
          GtkWidget *note = mc_label (t[i].note, "foot", 0);
          gtk_label_set_wrap (GTK_LABEL (note), TRUE);
          gtk_box_append (GTK_BOX (s_toolbox), note);
        }
    }
}

/* ------------------------------------------------------- installed apps */
static void
refresh_apps (void)
{
  if (!s_appbox)
    return;
  gint64 now = g_get_monotonic_time () / G_USEC_PER_SEC;
  if (now - s_app_at < 60)
    return;
  s_app_at = now;
  clear_box (s_appbox);

  GPtrArray *apps = acc_apps_cached ();
  GPtrArray *nv = nvprocs_read ();
  GHashTable *names = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < nv->len; i++)
    g_hash_table_add (names, ((NvProc *) g_ptr_array_index (nv, i))->name);

  gint shown = 0;
  for (guint i = 0; i < apps->len && shown < 10; i++)
    {
      AccApp *a = (AccApp *) g_ptr_array_index (apps, i);
      if (a->cat != ACC_APP_CAT_GRAPHICS && a->cat != ACC_APP_CAT_GAME
          && a->cat != ACC_APP_CAT_AV)
        continue;
      gchar *base = acc_app_exec_basename (a);
      gboolean now_using = base && g_hash_table_contains (names, base);
      g_free (base);

      GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
      GtkWidget *nm = mc_label (a->name, "val", 0);
      gtk_widget_set_hexpand (nm, TRUE);
      gtk_box_append (GTK_BOX (row), nm);
      gtk_box_append (GTK_BOX (row), mc_label (a->source, "dim", 0));
      gtk_box_append (GTK_BOX (row),
                      mc_label (acc_tr (now_using ? ACC_T_RUNNING : ACC_T_INSTALLED),
                                now_using ? "supok" : "dim", 0));
      gtk_box_append (GTK_BOX (s_appbox), row);
      shown++;
    }
  if (shown == 0)
    gtk_box_append (GTK_BOX (s_appbox),
                    mc_label (acc_tr (ACC_T_NO_GRAPHICS_APP), "foot", 0));
  g_hash_table_destroy (names);
  nvprocs_free (nv);
}

/* ---------------------------------------------------------------- card */
GtkWidget *
acc_gpu_center_card (void)
{
  GtkWidget *outer = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);

  GtkWidget *dev = mc_panel (acc_tr (ACC_T_GPU_DEVICES));
  s_devbox = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_box_append (GTK_BOX (dev), s_devbox);
  gtk_box_append (GTK_BOX (outer), dev);

  GtkWidget *proc = mc_panel (acc_tr (ACC_T_GPU_PROCS));
  s_procbox = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  s_procnote = mc_label ("", "foot", 0);
  gtk_label_set_wrap (GTK_LABEL (s_procnote), TRUE);
  gtk_box_append (GTK_BOX (proc), s_procbox);
  gtk_box_append (GTK_BOX (proc), s_procnote);
  gtk_box_append (GTK_BOX (outer), proc);

  GtkWidget *tool = mc_panel (acc_tr (ACC_T_GPU_TOOLS));
  s_toolbox = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_append (GTK_BOX (tool), s_toolbox);
  gtk_box_append (GTK_BOX (outer), tool);

  GtkWidget *appc = mc_panel (acc_tr (ACC_T_GPU_INSTALLED));
  s_appbox = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_append (GTK_BOX (appc), s_appbox);
  GtkWidget *go = gtk_button_new_with_label (acc_tr (ACC_T_APP_LIBRARY));
  gtk_widget_add_css_class (go, "actionbtn");
  gtk_widget_set_halign (go, GTK_ALIGN_START);
  g_signal_connect_swapped (go, "clicked", G_CALLBACK (acc_ui_nav_to),
                            (gpointer) "apps");
  gtk_box_append (GTK_BOX (appc), go);
  gtk_box_append (GTK_BOX (outer), appc);

  return outer;
}

void
acc_gpu_center_refresh (void)
{
  refresh_devices ();
  refresh_procs ();
  refresh_tools ();
  refresh_apps ();
}

void
acc_gpu_center_teardown (void)
{
  s_devbox = s_procbox = s_procnote = s_toolbox = s_appbox = NULL;
  s_dev_at = s_proc_at = s_tool_at = s_app_at = 0;
}
