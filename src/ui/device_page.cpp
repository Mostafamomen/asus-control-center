/* ui/device_page.cpp - organized view of the detected laptop hardware
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Read-only: identity, driver, status and the capabilities each device
 * actually exposes. A device that is only detected never gets a control.
 */
#include "device_page.h"
#include "window.h"
#include "mcui.h"
#include "../i18n/i18n.h"
#include "../probe/probe.h"
#include "../probe/cpuinfo.h"
#include "../probe/gpudev.h"
#include "../probe/load.h"
#include "../probe/battery.h"
#include "../probe/display.h"
#include "../probe/hwmon.h"
#include "../probe/devs.h"
#include "../control/touchpadctl.h"
#include <stdarg.h>
#include <string.h>

static GtkWidget *d_cores, *d_freq, *d_gov, *d_cputemp, *d_load;
static GtkWidget *d_ram, *d_disk, *d_bat, *d_batid, *d_ac, *d_volt;
static GtkWidget *d_panel, *d_backlight;
static GtkWidget *d_gpus, *d_outputs, *d_net, *d_audio, *d_input;
static gint64 s_slow_at = 0;

static void
set (GtkWidget *w, const gchar *fmt, ...)
{
  if (!w)
    return;
  va_list ap;
  va_start (ap, fmt);
  gchar *s = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  gtk_label_set_text (GTK_LABEL (w), s);
  g_free (s);
}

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
kv (const gchar *k, const gchar *v)
{
  GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_append (GTK_BOX (h), mc_label (k, "dim", 0));
  GtkWidget *val = mc_label (v, "val", 1);
  gtk_label_set_ellipsize (GTK_LABEL (val), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (val, TRUE);
  gtk_box_append (GTK_BOX (h), val);
  return h;
}

/* the slow-changing lists: rebuilt at most every 30 s */
static void
fill_gpus (void)
{
  clear_box (d_gpus);
  GpuDev g[8];
  gint n = gpudev_read (g, 8);
  if (n == 0)
    {
      gtk_box_append (GTK_BOX (d_gpus), mc_label (acc_tr (ACC_T_NO_GPU), "foot", 0));
      return;
    }
  for (gint i = 0; i < n; i++)
    {
      gtk_box_append (GTK_BOX (d_gpus), kv (g[i].name, g[i].vendor));
      gtk_box_append (GTK_BOX (d_gpus),
                      kv ("Driver", g[i].driver[0] ? g[i].driver : "—"));
      gtk_box_append (GTK_BOX (d_gpus), kv ("PCI", g[i].pci_id));
    }
}

static void
fill_outputs (void)
{
  clear_box (d_outputs);
  DisplayOut o[16];
  gint n = display_outputs_read (o, 16);
  if (n == 0)
    {
      gtk_box_append (GTK_BOX (d_outputs),
                      mc_label (acc_tr (ACC_T_NO_CONNECTOR), "foot", 0));
      return;
    }
  for (gint i = 0; i < n; i++)
    {
      gchar *v = display_out_summary (&o[i]);
      gtk_box_append (GTK_BOX (d_outputs), kv (o[i].connector, v));
      g_free (v);
    }
  display_outputs_clear (o, n);
}

static void
fill_net (void)
{
  clear_box (d_net);
  GDir *d = g_dir_open ("/sys/class/net", 0, NULL);
  if (!d)
    return;
  const gchar *n;
  while ((n = g_dir_read_name (d)))
    {
      gchar *base = g_build_filename ("/sys/class/net", n, NULL);
      gchar *wl = g_build_filename (base, "wireless", NULL);
      gboolean wireless = g_file_test (wl, G_FILE_TEST_IS_DIR);
      gchar *op = g_build_filename (base, "operstate", NULL);
      gchar *oper = acc_read_trim (op);
      gchar *drvlink = g_build_filename (base, "device", "driver", NULL);
      gchar *drvpath = g_file_read_link (drvlink, NULL);
      gchar *drv = drvpath ? g_path_get_basename (drvpath) : NULL;
      gchar *v = g_strdup_printf ("%s · %s · %s",
                                 wireless ? acc_tr (ACC_T_WIFI)
                                 : strcmp (n, "lo") == 0
                                   ? acc_tr (ACC_T_LOOPBACK)
                                   : acc_tr (ACC_T_ETHERNET),
                                 drv ? drv : acc_tr (ACC_T_NO_DRIVER),
                                 oper ? oper : acc_tr (ACC_T_UNKNOWN));
      gtk_box_append (GTK_BOX (d_net), kv (n, v));
      g_free (v);
      g_free (drv);
      g_free (drvpath);
      g_free (drvlink);
      g_free (oper);
      g_free (op);
      g_free (wl);
      g_free (base);
    }
  g_dir_close (d);
}

static void
fill_audio (void)
{
  clear_box (d_audio);
  gchar *txt = NULL;
  if (!g_file_get_contents ("/proc/asound/cards", &txt, NULL, NULL))
    {
      gtk_box_append (GTK_BOX (d_audio),
                      mc_label (acc_tr (ACC_T_NO_ALSA), "foot", 0));
      return;
    }
  gchar **lines = g_strsplit (txt, "\n", -1);
  gboolean any = FALSE;
  for (guint i = 0; lines[i]; i++)
    {
      /* card lines look like: 0 [NVidia_1 ]: HDA-Intel - HDA NVidia */
      if (strchr (lines[i], '[') && strchr (lines[i], ']'))
        {
          gtk_box_append (GTK_BOX (d_audio), mc_label (g_strstrip (lines[i]),
                                                       "val", 0));
          any = TRUE;
        }
    }
  if (!any)
    gtk_box_append (GTK_BOX (d_audio),
                    mc_label (acc_tr (ACC_T_NO_SOUND), "foot", 0));
  g_strfreev (lines);
  g_free (txt);
}

static void
fill_input (void)
{
  clear_box (d_input);
  gchar *kf = acc_dev_kbd_led_file ();
  gint lvl = kf ? acc_read_int (kf, -1) : -1;
  gchar *kv_txt = lvl >= 0 ? g_strdup_printf ("%d / 3", lvl)
                          : g_strdup (acc_tr (ACC_T_NOT_EXPOSED));
  gtk_box_append (GTK_BOX (d_input), kv (acc_tr (ACC_T_KBD), kv_txt));
  g_free (kv_txt);
  g_free (kf);
  gtk_box_append (GTK_BOX (d_input),
                  kv (acc_tr (ACC_T_TOUCHPAD),
                      acc_touchpad_available ()
                      ? (acc_touchpad_backend ()[0]
                         ? acc_touchpad_backend () : acc_tr (ACC_T_AVAILABLE))
                      : acc_tr (ACC_T_TOUCHPAD_UNSUPPORTED)));
}

GtkWidget *
acc_device_page (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);

  GtkWidget *cpu = mc_panel (acc_tr (ACC_T_CPU));
  gtk_box_append (GTK_BOX (cpu), mc_row (acc_tr (ACC_T_UI_CORES), &d_cores));
  gtk_box_append (GTK_BOX (cpu), mc_row (acc_tr (ACC_T_UI_FREQ), &d_freq));
  gtk_box_append (GTK_BOX (cpu), mc_row ("Governor", &d_gov));
  gtk_box_append (GTK_BOX (cpu), mc_row (acc_tr (ACC_T_TEMP), &d_cputemp));
  gtk_box_append (GTK_BOX (cpu), mc_row (acc_tr (ACC_T_HW_LOAD), &d_load));
  gtk_box_append (GTK_BOX (box), cpu);

  GtkWidget *gpu = mc_panel (acc_tr (ACC_T_GPU_DEVICES));
  d_gpus = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_append (GTK_BOX (gpu), d_gpus);
  gtk_box_append (GTK_BOX (box), gpu);

  GtkWidget *mem = mc_panel (acc_tr (ACC_T_HW_MEM));
  gtk_box_append (GTK_BOX (mem), mc_row (acc_tr (ACC_T_SYS_RAM), &d_ram));
  gtk_box_append (GTK_BOX (mem), mc_row (acc_tr (ACC_T_TILE_DISK), &d_disk));
  gtk_box_append (GTK_BOX (box), mem);

  GtkWidget *bat = mc_panel (acc_tr (ACC_T_CARD_BATTERY));
  gtk_box_append (GTK_BOX (bat), mc_row (acc_tr (ACC_T_IDENTITY), &d_batid));
  gtk_box_append (GTK_BOX (bat), mc_row (acc_tr (ACC_T_CARD_BATTERY), &d_bat));
  gtk_box_append (GTK_BOX (bat), mc_row (acc_tr (ACC_T_POWER_SRC), &d_ac));
  gtk_box_append (GTK_BOX (bat), mc_row (acc_tr (ACC_T_VOLTAGE), &d_volt));
  gtk_box_append (GTK_BOX (box), bat);

  GtkWidget *disp = mc_panel (acc_tr (ACC_T_HW_DISPLAY));
  gtk_box_append (GTK_BOX (disp), mc_row (acc_tr (ACC_T_SPECS_RES), &d_panel));
  gtk_box_append (GTK_BOX (disp), mc_row (acc_tr (ACC_T_HWRO), &d_backlight));
  d_outputs = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_append (GTK_BOX (disp), d_outputs);
  gtk_box_append (GTK_BOX (box), disp);

  GtkWidget *inp = mc_panel (acc_tr (ACC_T_GRP_GEN));
  d_input = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_append (GTK_BOX (inp), d_input);
  gtk_box_append (GTK_BOX (box), inp);

  GtkWidget *net = mc_panel (acc_tr (ACC_T_CONN));
  d_net = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_append (GTK_BOX (net), d_net);
  gtk_box_append (GTK_BOX (box), net);

  GtkWidget *aud = mc_panel (acc_tr (ACC_T_AUDIO));
  d_audio = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_append (GTK_BOX (aud), d_audio);
  gtk_box_append (GTK_BOX (box), aud);

  acc_device_refresh ();
  return mc_page (box);
}

void
acc_device_refresh (void)
{
  if (!d_cores)
    return;
  CpuInfo c;
  cpuinfo_read (&c);
  LoadInfo ld;
  acc_load_read (&ld);

  set (d_cores, "%d / %d", c.cores, c.logical);
  set (d_freq, c.freq_cur_mhz > 0 ? "%.0f / %.0f MHz" : "—",
       c.freq_cur_mhz, c.freq_max_mhz);
  set (d_gov, "%s", c.governor[0] ? c.governor : "—");
  set (d_cputemp, c.temp_c > 0 ? "%.0f °C" : "—", c.temp_c);
  set (d_load, ld.cpu_pct >= 0 ? "%.0f%%" : "—", ld.cpu_pct);

  set (d_ram, ld.mem_total_gb > 0 ? "%.1f GB (%.0f%% used)" : "—",
       ld.mem_total_gb, ld.mem_pct);
  set (d_disk, ld.disk_total_gb > 0 ? "%.0f / %.0f GB" : "—",
       ld.disk_used_gb, ld.disk_total_gb);

  BatInfo b;
  battery_read (&b);
  if (b.ok)
    set (d_batid, "%s %s · %s", b.manufacturer, b.model, b.technology);
  else
    set (d_batid, "—");
  set (d_bat, b.ok ? "%d%% · %s" : "—", b.capacity, acc_status_tr (b.status));
  set (d_ac, "%s", b.ac_online ? acc_tr (ACC_T_AC_CONNECTED)
                                : acc_tr (ACC_T_PROF_ON_BAT));
  set (d_volt, b.voltage_v > 0 ? "%.2f V" : "—", b.voltage_v);

  DispInfo dp;
  display_read (&dp);
  set (d_panel, dp.ok ? "%d × %d @ %.0f Hz" : "—", dp.width, dp.height,
       dp.refresh_hz);
  set (d_backlight, dp.backlight_max > 0 ? "%d / %d" : "—",
       dp.backlight_now, dp.backlight_max);

  gint64 now = g_get_monotonic_time () / G_USEC_PER_SEC;
  if (now - s_slow_at > 30)
    {
      s_slow_at = now;
      fill_gpus ();
      fill_outputs ();
      fill_net ();
      fill_audio ();
      fill_input ();
    }
}

void
acc_device_teardown (void)
{
  d_cores = d_freq = d_gov = d_cputemp = d_load = NULL;
  d_ram = d_disk = d_bat = d_batid = d_ac = d_volt = NULL;
  d_panel = d_backlight = NULL;
  d_gpus = d_outputs = d_net = d_audio = d_input = NULL;
  s_slow_at = 0;
}
