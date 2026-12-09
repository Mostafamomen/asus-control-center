/* probe/gpudev.h - GPU devices and display outputs (read-only)
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Everything here is read from /sys/class/drm and the PCI devices behind it.
 * A GPU is classified by its PCI vendor and driver, never by a model list
 * and never by boot_vga (on real hybrid laptops the boot GPU can be either
 * one). Connectors are listed under the card that owns them.
 */
#ifndef ACC_GPUDEV_H
#define ACC_GPUDEV_H
#include <glib.h>

G_BEGIN_DECLS

typedef struct
{
  gchar    vendor[32];   /* "Intel" / "NVIDIA" / "AMD" / "Unknown"     */
  gchar    driver[32];
  gchar    slot[32];     /* PCI slot, e.g. "0000:01:00.0"              */
  gchar    pci_id[16];   /* "10DE:28A1"                               */
  gchar    name[96];     /* real name when a provider exposes one     */
  gboolean is_nvidia;
  gboolean is_intel;
} GpuDev;

/* Fill up to max entries. Returns the number found (0 when no DRM GPU). */
gint gpudev_read (GpuDev *out, gint max);

typedef struct
{
  gchar    connector[40];  /* "card2-eDP-1"                          */
  gchar    status[16];     /* connected / disconnected / unknown     */
  gboolean enabled;
  gint     mode_count;
  gchar   *modes;          /* newline-separated supported modes      */
} DisplayOut;

/* Fill up to max connector entries (connected and disconnected).
 * Returns the number found; free each modes with g_free(). */
gint display_outputs_read (DisplayOut *out, gint max);
void display_outputs_clear (DisplayOut *out, gint n);

/* One readable line for a connector: status, enabled, mode count and the
 * preferred mode. Caller frees. */
gchar *display_out_summary (const DisplayOut *o);

G_END_DECLS
#endif
