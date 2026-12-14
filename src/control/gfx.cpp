/* control/gfx.cpp - read-only dGPU power probe (see gfx.h)
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "gfx.h"
#include "hostcmd.h"
#include "../probe/probe.h"
#include "../probe/devs.h"
#include "../probe/gpudev.h"
#include "asusd.h"

#include <gio/gio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SUPERGFX_NAME     "org.supergfxctl.Daemon"
#define SUPERGFX_CLI      "/usr/bin/supergfxctl"
#define SUPERGFX_MODPROBE "/etc/modprobe.d/supergfxd.conf"
#define HOLDERS_US        (10 * G_USEC_PER_SEC)

/* sysfs directory of the first NVIDIA display controller, or NULL */
static gchar *
nvidia_pci_dir (void)
{
  GDir *d = g_dir_open ("/sys/bus/pci/devices", 0, NULL);
  if (!d)
    return NULL;
  gchar *found = NULL;
  const gchar *n;
  while (!found && (n = g_dir_read_name (d)))
    {
      gchar *base = g_build_filename ("/sys/bus/pci/devices", n, NULL);
      gchar *vp = g_build_filename (base, "vendor", NULL);
      gchar *cp = g_build_filename (base, "class", NULL);
      gchar *v = acc_read_trim (vp);
      gchar *c = acc_read_trim (cp);
      /* class 0x03xxxx = display controller */
      if (g_strcmp0 (v, "0x10de") == 0 && c && g_str_has_prefix (c, "0x03"))
        found = g_strdup (base);
      g_free (v);
      g_free (c);
      g_free (vp);
      g_free (cp);
      g_free (base);
    }
  g_dir_close (d);
  return found;
}

static gboolean
supergfxd_owned (void)
{
  /* A sandbox must not be given the supergfxctl bus name: the agent
   * answers the same question with systemctl. */
  if (acc_host_agent_ready ())
    {
      gchar *out = NULL, *err = NULL;
      gint code = -1;
      AccHostHow how = ACC_HOST_UNAVAILABLE;
      if (acc_host_run (ACC_CMD_SERVICE_ACTIVE, "supergfxd", &out, &code,
                        &how, &err))
        {
          gboolean active = g_strcmp0 (g_strstrip (out), "active") == 0;
          g_free (out);
          g_free (err);
          return active;
        }
      g_free (out);
      g_free (err);
      return FALSE;
    }

  GDBusConnection *bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (!bus)
    return FALSE;
  GVariant *r = g_dbus_connection_call_sync
    (bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
     "org.freedesktop.DBus", "NameHasOwner",
     g_variant_new ("(s)", SUPERGFX_NAME), G_VARIANT_TYPE ("(b)"),
     G_DBUS_CALL_FLAGS_NONE, 800, NULL, NULL);
  gboolean owned = FALSE;
  if (r)
    {
      g_variant_get (r, "(b)", &owned);
      g_variant_unref (r);
    }
  g_object_unref (bus);
  return owned;
}

gboolean
acc_gfx_text_blacklists_nvidia (const gchar *text)
{
  if (!text)
    return FALSE;
  gboolean hit = FALSE;
  gchar **lines = g_strsplit (text, "\n", -1);
  for (gint i = 0; lines[i] && !hit; i++)
    {
      gchar **w = g_strsplit_set (g_strstrip (lines[i]), " \t", -1);
      gint n = 0;
      gchar *word[2] = { NULL, NULL };
      for (gint k = 0; w[k] && n < 2; k++)
        if (*w[k])
          word[n++] = w[k];
      hit = n == 2 && g_strcmp0 (word[0], "blacklist") == 0
            && g_strcmp0 (word[1], "nvidia") == 0;
      g_strfreev (w);
    }
  g_strfreev (lines);
  return hit;
}

/* Comma list of this user's processes holding /dev/nvidia<N> open (the
 * nodes that keep the dGPU out of runtime D3). Other users' fds are not
 * readable, which is fine: the list is a hint, never a decision input. */
static void
scan_holders (gchar *out, gsize len)
{
  out[0] = '\0';
  GDir *proc = g_dir_open ("/proc", 0, NULL);
  if (!proc)
    return;
  GString *s = g_string_new (NULL);
  const gchar *pid;
  while ((pid = g_dir_read_name (proc)))
    {
      /* skip non-pids and ASUSCraft itself (its NVML probe opens nvidia0) */
      if (!g_ascii_isdigit (pid[0]) || atoi (pid) == (int) getpid ())
        continue;
      gchar *fdp = g_build_filename ("/proc", pid, "fd", NULL);
      GDir *fds = g_dir_open (fdp, 0, NULL);
      gboolean holds = FALSE;
      const gchar *fd;
      while (fds && !holds && (fd = g_dir_read_name (fds)))
        {
          gchar *lp = g_build_filename (fdp, fd, NULL);
          gchar *t = g_file_read_link (lp, NULL);
          /* /dev/nvidia0, /dev/nvidia1 … (not nvidiactl / nvidia-uvm) */
          holds = t && g_str_has_prefix (t, "/dev/nvidia")
                  && g_ascii_isdigit (t[strlen ("/dev/nvidia")]);
          g_free (t);
          g_free (lp);
        }
      if (fds)
        g_dir_close (fds);
      g_free (fdp);
      if (!holds)
        continue;

      gchar *cp = g_build_filename ("/proc", pid, "comm", NULL);
      gchar *comm = acc_read_trim (cp);
      g_free (cp);
      if (comm && *comm && !strstr (s->str, comm))
        {
          if (s->len)
            g_string_append (s, ", ");
          g_string_append (s, comm);
        }
      g_free (comm);
    }
  g_dir_close (proc);
  g_strlcpy (out, s->str, len);
  g_string_free (s, TRUE);
}

gboolean
acc_gfx_state (AccGfxState *out)
{
  static gchar  s_holders[160];
  static gint64 s_holders_at = 0;

  if (!out)
    return FALSE;
  memset (out, 0, sizeof *out);
  out->pm = ACC_DGPU_PM_UNKNOWN;

  gchar *dd = acc_dev_wmi_file ("dgpu_disable");
  out->has_dgpu_disable = dd != NULL;
  g_free (dd);

  out->supergfxd_running = supergfxd_owned ();
  if (!acc_path_exists (SUPERGFX_CLI))
    {
      gchar *txt = NULL;
      if (g_file_get_contents (SUPERGFX_MODPROBE, &txt, NULL, NULL))
        out->supergfx_leftover = acc_gfx_text_blacklists_nvidia (txt);
      g_free (txt);
    }

  gchar *pci = nvidia_pci_dir ();
  out->dgpu_present = pci != NULL;
  if (pci)
    {
      gchar *rp = g_build_filename (pci, "power", "runtime_status", NULL);
      gchar *rs = acc_read_trim (rp);
      if (g_strcmp0 (rs, "suspended") == 0)
        out->pm = ACC_DGPU_PM_SUSPENDED;
      else if (g_strcmp0 (rs, "active") == 0)
        out->pm = ACC_DGPU_PM_ACTIVE;
      g_free (rs);
      g_free (rp);
      g_free (pci);
    }

  if (out->pm == ACC_DGPU_PM_ACTIVE)
    {
      /* holders cache is shared with the diagnostics worker thread */
      static GMutex holders_lock;
      g_mutex_lock (&holders_lock);
      gint64 now = g_get_monotonic_time ();
      if (!s_holders_at || now - s_holders_at >= HOLDERS_US)
        {
          scan_holders (s_holders, sizeof s_holders);
          s_holders_at = now;
        }
      g_strlcpy (out->holders, s_holders, sizeof out->holders);
      g_mutex_unlock (&holders_lock);
    }
  return out->dgpu_present;
}

gboolean
acc_gfx_integrated_supported (const AccGfxState *st)
{
  /* No model has been verified yet; see docs/gpu-mux.md, "Integrated". */
  (void) st;
  return FALSE;
}

/* ------------------------------------------------- advanced management -- */

#define GPU_MANAGE_TTL_US (10 * G_USEC_PER_SEC)

gboolean
acc_gpu_mode_token_ok (const gchar *mode)
{
  if (!mode || !*mode || strlen (mode) > 24 || !g_ascii_isalpha (mode[0]))
    return FALSE;
  for (const gchar *c = mode; *c; c++)
    if (!g_ascii_isalnum (*c))
      return FALSE;
  return TRUE;
}

gchar **
acc_gpu_mode_list (const gchar *supported)
{
  GPtrArray *v = g_ptr_array_new ();
  if (supported && *supported)
    {
      gchar *s = g_strdup (supported);
      /* "[Integrated, Hybrid]" -> "Integrated, Hybrid" */
      g_strdelimit (s, "[]", ' ');
      gchar **parts = g_strsplit_set (s, ",", -1);
      for (guint i = 0; parts[i]; i++)
        {
          gchar *t = g_strstrip (parts[i]);
          if (*t && acc_gpu_mode_token_ok (t))
            g_ptr_array_add (v, g_strdup (t));
        }
      g_strfreev (parts);
      g_free (s);
    }
  g_ptr_array_add (v, NULL);
  return (gchar **) g_ptr_array_free (v, FALSE);
}

gboolean
acc_gpu_mode_supported (const gchar *supported, const gchar *mode)
{
  if (!mode || !*mode)
    return FALSE;
  gchar **list = acc_gpu_mode_list (supported);
  gboolean ok = FALSE;
  for (int i = 0; list[i] && !ok; i++)
    ok = g_ascii_strcasecmp (list[i], mode) == 0;
  g_strfreev (list);
  return ok;
}

/* Run one of the fixed supergfxctl queries and copy its first line. */
static void
sg_query (AccCommand id, gchar *out, gsize len)
{
  out[0] = '\0';
  gchar *o = NULL, *e = NULL;
  gint code = -1;
  AccHostHow how = ACC_HOST_UNAVAILABLE;
  if (acc_host_run (id, NULL, &o, &code, &how, &e) && o)
    {
      gchar *s = g_strstrip (o);
      gchar *nl = strchr (s, '\n');
      if (nl)
        *nl = '\0';
      g_strlcpy (out, s, len);
    }
  g_free (o);
  g_free (e);
}

static gboolean
module_loaded (const gchar *name)
{
  gchar *txt = NULL;
  if (!g_file_get_contents ("/proc/modules", &txt, NULL, NULL) || !txt)
    return FALSE;
  gchar *needle = g_strdup_printf ("%s ", name);
  gboolean found = FALSE;
  gchar **lines = g_strsplit (txt, "\n", -1);
  for (guint i = 0; lines[i] && !found; i++)
    found = g_str_has_prefix (lines[i], needle);
  g_strfreev (lines);
  g_free (needle);
  g_free (txt);
  return found;
}

/* switcheroo-control is the D-Bus service that tells applications which
 * GPU to use; read-only here. */
static void
switcheroo_probe (AccGpuManage *o)
{
  o->switcheroo = FALSE;
  o->switcheroo_gpus = -1;
  GDBusConnection *bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (!bus)
    return;
  const gchar *name = "net.hadess.SwitcherooControl";
  GVariant *r = g_dbus_connection_call_sync
    (bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
     "org.freedesktop.DBus", "NameHasOwner", g_variant_new ("(s)", name),
     G_VARIANT_TYPE ("(b)"), G_DBUS_CALL_FLAGS_NONE, 800, NULL, NULL);
  gboolean owned = FALSE;
  if (r)
    {
      g_variant_get (r, "(b)", &owned);
      g_variant_unref (r);
    }
  o->switcheroo = owned;
  if (owned)
    {
      r = g_dbus_connection_call_sync
        (bus, name, "/net/hadess/SwitcherooControl",
         "org.freedesktop.DBus.Properties", "Get",
         g_variant_new ("(ss)", name, "GPUs"), G_VARIANT_TYPE ("(v)"),
         G_DBUS_CALL_FLAGS_NONE, 800, NULL, NULL);
      if (r)
        {
          GVariant *v = NULL;
          g_variant_get (r, "(v)", &v);
          if (v && g_variant_is_of_type (v, G_VARIANT_TYPE ("aa{sv}")))
            o->switcheroo_gpus = (gint) g_variant_n_children (v);
          if (v)
            g_variant_unref (v);
          g_variant_unref (r);
        }
    }
  g_object_unref (bus);
}

void
acc_gpu_manage_read (AccGpuManage *out)
{
  static AccGpuManage s_cache;
  static gint64 s_at = 0;
  static GMutex lock;

  if (!out)
    return;

  g_mutex_lock (&lock);
  gint64 now = g_get_monotonic_time ();
  if (!s_at || now - s_at > GPU_MANAGE_TTL_US)
    {
      memset (&s_cache, 0, sizeof s_cache);
      s_cache.supergfxctl_installed =
        g_find_program_in_path ("supergfxctl") != NULL;
      gchar *cli = g_find_program_in_path ("supergfxctl");
      g_free (cli);
      s_cache.supergfxd_running = supergfxd_owned ();

      if (s_cache.supergfxctl_installed && s_cache.supergfxd_running)
        {
          sg_query (ACC_CMD_SUPERGFX_GET, s_cache.mode, sizeof s_cache.mode);
          sg_query (ACC_CMD_SUPERGFX_SUPPORTED, s_cache.supported,
                    sizeof s_cache.supported);
          sg_query (ACC_CMD_SUPERGFX_STATUS, s_cache.status,
                    sizeof s_cache.status);
          sg_query (ACC_CMD_SUPERGFX_VENDOR, s_cache.vendor,
                    sizeof s_cache.vendor);
          sg_query (ACC_CMD_SUPERGFX_PENDING_ACTION, s_cache.pending_action,
                    sizeof s_cache.pending_action);
          sg_query (ACC_CMD_SUPERGFX_PENDING_MODE, s_cache.pending_mode,
                    sizeof s_cache.pending_mode);
        }

      s_cache.nvidia_loaded = module_loaded ("nvidia");
      s_cache.nouveau_loaded = module_loaded ("nouveau");
      gchar *ver = acc_read_trim ("/sys/module/nvidia/version");
      g_strlcpy (s_cache.nvidia_version, ver ? ver : "",
                 sizeof s_cache.nvidia_version);
      g_free (ver);

      switcheroo_probe (&s_cache);
      s_at = now;
    }
  *out = s_cache;
  g_mutex_unlock (&lock);
}

gboolean
acc_gpu_set_mode (const gchar *mode, gchar **err)
{
  if (err)
    *err = NULL;
  if (!acc_gpu_mode_token_ok (mode))
    {
      if (err)
        *err = g_strdup ("invalid graphics mode");
      return FALSE;
    }

  gchar *out = NULL, *e = NULL;
  gint code = -1;
  AccHostHow how = ACC_HOST_UNAVAILABLE;
  gboolean ran = acc_host_run (ACC_CMD_SUPERGFX_SET, mode, &out, &code, &how,
                               &e);
  gboolean ok = ran && code == 0;
  if (!ok && err)
    *err = g_strdup (e && *e ? e
                    : out && *out ? out
                    : "supergfxctl refused the mode change");
  g_free (out);
  g_free (e);
  return ok;
}

/* --------------------------------------------------- graphics verdict -- */

const gchar *
acc_gpu_mode_id (AccGpuMode m)
{
  switch (m)
    {
    case ACC_GPU_MODE_IGPU:   return "igpu";
    case ACC_GPU_MODE_DGPU:   return "dgpu";
    case ACC_GPU_MODE_HYBRID: return "hybrid";
    default:                  return "unknown";
    }
}

const gchar *
acc_gpu_mode_label (AccGpuMode m)
{
  switch (m)
    {
    case ACC_GPU_MODE_IGPU:   return "Integrated (iGPU)";
    case ACC_GPU_MODE_DGPU:   return "Dedicated (dGPU)";
    case ACC_GPU_MODE_HYBRID: return "Hybrid";
    default:                  return "Unknown";
    }
}

/* Which GPU owns the connected internal panel connector. This is the
 * wiring, not the renderer: a hybrid laptop wires eDP to the integrated
 * GPU even while an application renders on the discrete one.
 * Returns 0 Intel, 1 NVIDIA, 2 another vendor, -1 unknown. */
static gint
edp_owner (void)
{
  GDir *d = g_dir_open ("/sys/class/drm", 0, NULL);
  if (!d)
    return -1;

  gint found = -1;
  const gchar *n;
  while (found < 0 && (n = g_dir_read_name (d)))
    {
      /* cardN-eDP-1 (the internal panel; also Lunchbox/eDP-2 on some) */
      if (strncmp (n, "card", 4) != 0 || !strstr (n, "-eDP"))
        continue;
      gchar *base = g_build_filename ("/sys/class/drm", n, NULL);
      gchar *stp = g_build_filename (base, "status", NULL);
      gchar *status = acc_read_trim (stp);
      g_free (stp);
      g_free (base);
      if (g_strcmp0 (status, "connected") != 0)
        {
          g_free (status);
          continue;
        }
      g_free (status);

      /* card1-eDP-1 -> card1 -> its PCI device -> vendor */
      gchar *card = g_strndup (n, (gsize) (strchr (n, '-') - n));
      gchar *link = g_build_filename ("/sys/class/drm", card, "device", NULL);
      gchar *real = g_file_read_link (link, NULL);
      gchar *slot = real ? g_path_get_basename (real) : NULL;
      g_free (link);
      g_free (real);
      g_free (card);
      if (!slot)
        continue;

      gchar *vp = g_build_filename ("/sys/bus/pci/devices", slot, "vendor",
                                    NULL);
      gchar *v = acc_read_trim (vp);
      g_free (vp);
      g_free (slot);
      if (!v)
        continue;
      if (g_ascii_strcasecmp (v, "0x8086") == 0)
        found = 0;
      else if (g_ascii_strcasecmp (v, "0x10de") == 0)
        found = 1;
      else
        found = 2;
      g_free (v);
    }
  g_dir_close (d);
  return found;
}

/* The firmware MUX: 0 = internal panel on the discrete GPU, 1 = on the
 * integrated GPU. asusd is asked first because it also reads the armoury
 * interface; the sysfs file is the direct fallback. -1 when unknown. */
static gint
mux_mode (void)
{
  AsusdGpuState st;
  if (acc_asusd_gpu (&st) && st.current >= 0 && st.current <= 1)
    return st.current;

  gchar *p = acc_dev_wmi_file ("gpu_mux_mode");
  gint v = p ? acc_read_int (p, -1) : -1;
  g_free (p);
  return (v == 0 || v == 1) ? v : -1;
}

void
acc_gpu_probe (AccGpuProbe *out)
{
  if (!out)
    return;
  memset (out, 0, sizeof *out);
  out->mux = -1;
  out->edp = -1;

  GpuDev devs[8];
  gint n = gpudev_read (devs, 8);
  for (gint i = 0; i < n; i++)
    {
      if (devs[i].is_intel)
        {
          out->intel_present = TRUE;
          out->intel_bound |= devs[i].driver[0] != '\0';
          if (!out->intel_name[0])
            g_strlcpy (out->intel_name, devs[i].name[0] ? devs[i].name : "Intel",
                       sizeof out->intel_name);
          if (!out->intel_driver[0])
            g_strlcpy (out->intel_driver, devs[i].driver,
                       sizeof out->intel_driver);
          if (!out->intel_pci[0])
            g_strlcpy (out->intel_pci, devs[i].pci_id,
                       sizeof out->intel_pci);
        }
      else if (devs[i].is_nvidia)
        {
          out->nvidia_present = TRUE;
          out->nvidia_bound |= devs[i].driver[0] != '\0';
          if (!out->nvidia_name[0])
            g_strlcpy (out->nvidia_name,
                       devs[i].name[0] ? devs[i].name : "NVIDIA",
                       sizeof out->nvidia_name);
          if (!out->nvidia_driver[0])
            g_strlcpy (out->nvidia_driver, devs[i].driver,
                       sizeof out->nvidia_driver);
          if (!out->nvidia_pci[0])
            g_strlcpy (out->nvidia_pci, devs[i].pci_id,
                       sizeof out->nvidia_pci);
        }
    }

  out->nvidia_module = acc_path_exists ("/sys/module/nvidia");
  out->supergfxd_running = supergfxd_owned ();
  out->mux = mux_mode ();
  out->edp = edp_owner ();

  /* The daemon's answer is only trusted while the daemon owns its name:
   * a stopped daemon's cached "mode" file is not a statement about now. */
  if (out->supergfxd_running)
    sg_query (ACC_CMD_SUPERGFX_GET, out->sgfx_mode, sizeof out->sgfx_mode);
}

/* Map supergfxctl's vocabulary onto the four modes. Vfio and Egpu are
 * real daemon modes but they are not one of the four user-facing
 * configurations, so they stay Unknown instead of being rounded. */
static AccGpuMode
mode_from_sgfx (const gchar *s)
{
  if (!s || !*s)
    return ACC_GPU_MODE_UNKNOWN;
  if (g_ascii_strcasecmp (s, "Integrated") == 0)
    return ACC_GPU_MODE_IGPU;
  if (g_ascii_strcasecmp (s, "Hybrid") == 0)
    return ACC_GPU_MODE_HYBRID;
  if (g_ascii_strcasecmp (s, "AsusMuxDgpu") == 0)
    return ACC_GPU_MODE_DGPU;
  return ACC_GPU_MODE_UNKNOWN;
}

static void
verdict_note (AccGpuVerdict *v, const gchar *fmt, ...)
{
  va_list ap;
  va_start (ap, fmt);
  gchar *s = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  if (v->note[0])
    g_strlcat (v->note, " ", sizeof v->note);
  g_strlcat (v->note, s, sizeof v->note);
  g_free (s);
}

AccGpuVerdict
acc_gpu_classify (const AccGpuProbe *p)
{
  AccGpuVerdict v;
  memset (&v, 0, sizeof v);
  v.mode = ACC_GPU_MODE_UNKNOWN;

  if (!p)
    {
      g_strlcpy (v.evidence, "No probe data.", sizeof v.evidence);
      return v;
    }

  /* One GPU of a kind is unconditional: there is nothing to choose. */
  if (!p->intel_present && !p->nvidia_present)
    {
      g_strlcpy (v.evidence,
                 "No display controller was found in /sys/class/drm or on "
                 "the PCI bus.", sizeof v.evidence);
      return v;
    }

  /* Each source answers the same question independently. UNKNOWN means
   * "this source cannot answer here", never "no". */
  AccGpuMode by_mux = ACC_GPU_MODE_UNKNOWN;
  const gchar *mux_why = NULL;
  if (p->mux == 1 && p->intel_present)
    {
      by_mux = p->nvidia_present ? ACC_GPU_MODE_HYBRID : ACC_GPU_MODE_IGPU;
      mux_why = "the firmware MUX reports the internal panel on the integrated GPU";
    }
  else if (p->mux == 0 && p->nvidia_present)
    {
      by_mux = ACC_GPU_MODE_DGPU;
      mux_why = "the firmware MUX reports the internal panel on the NVIDIA GPU";
    }

  AccGpuMode by_sgfx = mode_from_sgfx (p->sgfx_mode);
  if (by_sgfx == ACC_GPU_MODE_IGPU && !p->intel_present)
    by_sgfx = ACC_GPU_MODE_UNKNOWN;
  if (by_sgfx == ACC_GPU_MODE_HYBRID && !p->nvidia_present)
    by_sgfx = p->intel_present ? ACC_GPU_MODE_IGPU : ACC_GPU_MODE_UNKNOWN;
  if (by_sgfx == ACC_GPU_MODE_DGPU && !p->nvidia_present)
    by_sgfx = ACC_GPU_MODE_UNKNOWN;

  AccGpuMode by_edp = ACC_GPU_MODE_UNKNOWN;
  const gchar *edp_why = NULL;
  if (p->edp == 0 && p->intel_present)
    {
      by_edp = p->nvidia_present ? ACC_GPU_MODE_HYBRID : ACC_GPU_MODE_IGPU;
      edp_why = "the connected internal panel is owned by the integrated GPU";
    }
  else if (p->edp == 1 && p->nvidia_present)
    {
      by_edp = ACC_GPU_MODE_DGPU;
      edp_why = "the connected internal panel is owned by the NVIDIA GPU";
    }

  /* Authority order: firmware wiring, then the graphics daemon, then the
   * DRM connector. A later source can only confirm or contradict. */
  AccGpuMode primary = ACC_GPU_MODE_UNKNOWN;
  const gchar *why = NULL;
  const gchar *primary_src = NULL;
  if (by_mux != ACC_GPU_MODE_UNKNOWN)
    {
      primary = by_mux;
      why = mux_why;
      primary_src = "the firmware MUX";
    }
  else if (by_sgfx != ACC_GPU_MODE_UNKNOWN)
    {
      primary = by_sgfx;
      why = "supergfxctl reports this mode";
      primary_src = "supergfxctl";
    }
  else if (by_edp != ACC_GPU_MODE_UNKNOWN)
    {
      primary = by_edp;
      why = edp_why;
      primary_src = "the DRM connector";
    }

  if (primary == ACC_GPU_MODE_UNKNOWN)
    {
      if (p->intel_present && !p->nvidia_present)
        {
          v.mode = ACC_GPU_MODE_IGPU;
          g_strlcpy (v.evidence,
                     "Only an integrated display controller is present.",
                     sizeof v.evidence);
          v.confident = TRUE;
        }
      else if (p->nvidia_present && !p->intel_present)
        {
          v.mode = ACC_GPU_MODE_DGPU;
          g_strlcpy (v.evidence,
                     "Only a dedicated display controller is present.",
                     sizeof v.evidence);
          v.confident = TRUE;
        }
      else
        {
          g_strlcpy (v.evidence,
                     "Both an integrated and a discrete GPU are present, but "
                     "neither the firmware MUX, supergfxctl nor the connected "
                     "internal panel says which one drives the display.",
                     sizeof v.evidence);
          if (!p->supergfxd_running)
            verdict_note (&v, "supergfxd is not running; the graphics mode "
                              "cannot be confirmed by the daemon.");
          verdict_note (&v, "Check Graphics -> GPU management, or run "
                            "supergfxctl -g, to see the mode.");
        }
      return v;
    }

  v.mode = primary;
  g_strlcpy (v.evidence, why ? why : "", sizeof v.evidence);

  /* Cross-check against every other source that answered. The source that
   * decided is not repeated back at itself. */
  struct { AccGpuMode m; const gchar *name; } others[] = {
    { by_sgfx, "supergfxctl" },
    { by_edp,  "the DRM connector" },
    { by_mux,  "the firmware MUX" },
  };
  guint agree = 0, answered = 0;
  for (guint i = 0; i < G_N_ELEMENTS (others); i++)
    {
      if (others[i].m == ACC_GPU_MODE_UNKNOWN)
        continue;
      answered++;
      if (g_strcmp0 (others[i].name, primary_src) == 0)
        continue;
      if (others[i].m == primary)
        {
          agree++;
          const gchar *via = g_strcmp0 (others[i].name, "supergfxctl") == 0
            ? "supergfxctl" : others[i].name;
          gchar *a = g_strdup_printf ("confirmed by %s", via);
          if (v.evidence[0])
            g_strlcat (v.evidence, "; ", sizeof v.evidence);
          g_strlcat (v.evidence, a, sizeof v.evidence);
          g_free (a);
        }
      else
        {
          v.conflict = TRUE;
          gchar *a = g_strdup_printf ("%s reports %s", others[i].name,
                                      acc_gpu_mode_label (others[i].m));
          verdict_note (&v, "%s, which disagrees with %s.", a,
                        acc_gpu_mode_label (primary));
          g_free (a);
        }
    }

  /* Two agreeing sources settle it. A lone firmware-MUX reading or a lone
   * connected-connector reading is a direct observation of the wiring, so
   * it stands on its own; a lone supergfxctl answer is cached daemon state
   * and is reported with a caveat. */
  v.confident = !v.conflict
                && (agree > 0
                    || (answered == 1
                        && g_strcmp0 (primary_src, "supergfxctl") != 0));
  if (!v.confident && !v.note[0])
    verdict_note (&v, "Only one source answered, so the mode is reported "
                      "with that caveat.");

  return v;
}
