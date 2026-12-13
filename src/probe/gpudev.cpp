/* probe/gpudev.cpp - GPU devices and display outputs
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "gpudev.h"
#include "probe.h"
#include "gpu.h"

#include <string.h>

static const gchar *
vendor_name (const gchar *pci_id)
{
  if (!pci_id)
    return "Unknown";
  if (g_ascii_strncasecmp (pci_id, "8086", 4) == 0)
    return "Intel";
  if (g_ascii_strncasecmp (pci_id, "10DE", 4) == 0)
    return "NVIDIA";
  if (g_ascii_strncasecmp (pci_id, "1002", 4) == 0)
    return "AMD";
  return "Unknown";
}

static gchar *
uevent_value (const gchar *dir, const gchar *key)
{
  gchar *p = g_build_filename (dir, "uevent", NULL);
  gchar *txt = NULL;
  gchar *found = NULL;
  if (g_file_get_contents (p, &txt, NULL, NULL))
    {
      gchar **lines = g_strsplit (txt, "\n", -1);
      gsize klen = strlen (key);
      for (guint i = 0; lines[i] && !found; i++)
        if (strncmp (lines[i], key, klen) == 0 && lines[i][klen] == '=')
          found = g_strdup (lines[i] + klen + 1);
      g_strfreev (lines);
    }
  g_free (txt);
  g_free (p);
  return found;
}

static gboolean
slot_present (GpuDev *out, gint n, const gchar *slot)
{
  for (gint i = 0; i < n; i++)
    if (g_strcmp0 (out[i].slot, slot) == 0)
      return TRUE;
  return FALSE;
}

/* "0x10de" + "0x28a1" -> "10DE:28A1" */
static gchar *
pci_id_text (const gchar *vendor, const gchar *device)
{
  guint v = vendor ? (guint) g_ascii_strtoull (vendor, NULL, 0) : 0;
  guint d = device ? (guint) g_ascii_strtoull (device, NULL, 0) : 0;
  return g_strdup_printf ("%04X:%04X", v, d);
}

gint
gpudev_read (GpuDev *out, gint max)
{
  GDir *d = g_dir_open ("/sys/class/drm", 0, NULL);
  if (!d)
    return 0;

  GpuInfo g;
  gpu_read (&g);

  gint n = 0;
  const gchar *name;
  while (n < max && (name = g_dir_read_name (d)))
    {
      /* only cardN, not cardN-CONNECTOR and not renderD */
      if (strncmp (name, "card", 4) != 0 || !g_ascii_isdigit (name[4]))
        continue;
      gboolean digits = TRUE;
      for (const gchar *c = name + 4; *c; c++)
        if (!g_ascii_isdigit (*c))
          digits = FALSE;
      if (!digits)
        continue;

      gchar *dev = g_build_filename ("/sys/class/drm", name, "device", NULL);
      gchar *driver = uevent_value (dev, "DRIVER");
      gchar *pci = uevent_value (dev, "PCI_ID");
      gchar *slot = uevent_value (dev, "PCI_SLOT_NAME");

      GpuDev *o = &out[n];
      memset (o, 0, sizeof *o);
      g_strlcpy (o->vendor, vendor_name (pci), sizeof o->vendor);
      g_strlcpy (o->driver, driver ? driver : "", sizeof o->driver);
      g_strlcpy (o->slot, slot ? slot : "", sizeof o->slot);
      g_strlcpy (o->pci_id, pci ? pci : "", sizeof o->pci_id);
      o->is_nvidia = g_ascii_strncasecmp (o->vendor, "NVIDIA", 6) == 0;
      o->is_intel = g_ascii_strncasecmp (o->vendor, "Intel", 5) == 0;

      /* NVIDIA's name comes from nvidia-smi; Intel/AMD only expose ids */
      if (o->is_nvidia && g.ok && g.short_name[0])
        g_strlcpy (o->name, g.short_name, sizeof o->name);
      else
        g_strlcpy (o->name, o->vendor, sizeof o->name);

      g_free (driver);
      g_free (pci);
      g_free (slot);
      g_free (dev);
      n++;
    }
  g_dir_close (d);

  /* A GPU without a loaded DRM driver has no cardN node (for example the
   * NVIDIA dGPU under nouveau-less runtime power management). The PCI bus
   * still lists it, so add every display controller that the DRM scan did
   * not already cover. This keeps "no GPU found" for machines that really
   * have none. */
  GDir *pd = g_dir_open ("/sys/bus/pci/devices", 0, NULL);
  if (pd)
    {
      const gchar *pname;
      while (n < max && (pname = g_dir_read_name (pd)))
        {
          gchar *dir = g_build_filename ("/sys/bus/pci/devices", pname, NULL);
          gchar *cp = g_build_filename (dir, "class", NULL);
          gchar *cls = acc_read_trim (cp);
          g_free (cp);
          if (!cls || !g_str_has_prefix (cls, "0x03")
              || slot_present (out, n, pname))
            {
              g_free (cls);
              g_free (dir);
              continue;
            }

          gchar *vp = g_build_filename (dir, "vendor", NULL);
          gchar *dp = g_build_filename (dir, "device", NULL);
          gchar *vendor = acc_read_trim (vp);
          gchar *device = acc_read_trim (dp);
          g_free (vp);
          g_free (dp);

          gchar *pci = pci_id_text (vendor, device);
          gchar *drvlink = g_build_filename (dir, "driver", NULL);
          gchar *drvpath = g_file_read_link (drvlink, NULL);
          gchar *drv = drvpath ? g_path_get_basename (drvpath) : g_strdup ("");

          GpuDev *o = &out[n];
          memset (o, 0, sizeof *o);
          g_strlcpy (o->vendor, vendor_name (pci), sizeof o->vendor);
          g_strlcpy (o->driver, drv, sizeof o->driver);
          g_strlcpy (o->slot, pname, sizeof o->slot);
          g_strlcpy (o->pci_id, pci, sizeof o->pci_id);
          o->is_nvidia = g_ascii_strncasecmp (o->vendor, "NVIDIA", 6) == 0;
          o->is_intel = g_ascii_strncasecmp (o->vendor, "Intel", 5) == 0;
          if (o->is_nvidia && g.ok && g.short_name[0])
            g_strlcpy (o->name, g.short_name, sizeof o->name);
          else
            g_strlcpy (o->name, o->vendor, sizeof o->name);
          n++;

          g_free (drv);
          g_free (drvpath);
          g_free (drvlink);
          g_free (pci);
          g_free (vendor);
          g_free (device);
          g_free (cls);
          g_free (dir);
        }
      g_dir_close (pd);
    }
  return n;
}

gint
display_outputs_read (DisplayOut *out, gint max)
{
  GDir *d = g_dir_open ("/sys/class/drm", 0, NULL);
  if (!d)
    return 0;

  gint n = 0;
  const gchar *name;
  while (n < max && (name = g_dir_read_name (d)))
    {
      /* cardN-CONNECTOR: a connector node has a status file */
      if (strncmp (name, "card", 4) != 0 || !g_ascii_isdigit (name[4])
          || strchr (name, '-') == NULL)
        continue;

      gchar *base = g_build_filename ("/sys/class/drm", name, NULL);
      gchar *stp = g_build_filename (base, "status", NULL);
      gchar *status = acc_read_trim (stp);
      g_free (stp);
      if (!status)
        {
          g_free (base);
          continue;
        }

      DisplayOut *o = &out[n];
      memset (o, 0, sizeof *o);
      g_strlcpy (o->connector, name, sizeof o->connector);
      g_strlcpy (o->status, status, sizeof o->status);
      g_free (status);

      gchar *enp = g_build_filename (base, "enabled", NULL);
      gchar *en = acc_read_trim (enp);
      o->enabled = g_strcmp0 (en, "enabled") == 0;
      g_free (en);
      g_free (enp);

      gchar *mp = g_build_filename (base, "modes", NULL);
      o->modes = NULL;
      if (g_file_get_contents (mp, &o->modes, NULL, NULL))
        {
          g_strstrip (o->modes);
          for (const gchar *c = o->modes; *c; c++)
            if (*c == '\n')
              o->mode_count++;
          if (*o->modes)
            o->mode_count++;
        }
      g_free (mp);
      g_free (base);
      n++;
    }
  g_dir_close (d);
  return n;
}

void
display_outputs_clear (DisplayOut *out, gint n)
{
  for (gint i = 0; i < n; i++)
    g_clear_pointer (&out[i].modes, g_free);
}

gchar *
display_out_summary (const DisplayOut *o)
{
  gchar *first = NULL;
  if (o->modes && *o->modes)
    {
      first = g_strdup (o->modes);
      gchar *nl = strchr (first, '\n');
      if (nl)
        *nl = '\0';
    }
  gchar *s = g_strdup_printf ("%s%s · %d modes%s%s", o->status,
                              o->enabled ? " · enabled" : "",
                              o->mode_count,
                              first ? " · " : "", first ? first : "");
  g_free (first);
  return s;
}
