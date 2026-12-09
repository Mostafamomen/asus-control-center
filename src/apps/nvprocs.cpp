/* apps/nvprocs.cpp - processes using the NVIDIA GPU + NVIDIA tools
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "nvprocs.h"
#include "../control/commands.h"
#include "../control/hostcmd.h"
#include "../control/ctl.h"
#include "../probe/gpu.h"
#include "../probe/probe.h"

#include <string.h>

/* ------------------------------------------------------------ process list */

static gint
proc_cmp (gconstpointer a, gconstpointer b)
{
  const NvProc *x = *(NvProc * const *) a;
  const NvProc *y = *(NvProc * const *) b;
  if (x->compute != y->compute)
    return x->compute ? -1 : 1;
  if (x->mem_mb != y->mem_mb)
    return x->mem_mb > y->mem_mb ? -1 : 1;
  return x->pid - y->pid;
}

static void
proc_add (GPtrArray *out, GHashTable *seen, gint pid, const gchar *hint,
          gdouble mem_mb, gboolean compute)
{
  if (pid <= 0 || g_hash_table_contains (seen, GINT_TO_POINTER (pid)))
    return;

  NvProc *p = g_new0 (NvProc, 1);
  p->pid = pid;
  p->mem_mb = mem_mb;
  p->compute = compute;

  gchar *exe_path = g_strdup_printf ("/proc/%d/exe", pid);
  p->exe = g_file_read_link (exe_path, NULL);
  g_free (exe_path);

  gchar *comm_path = g_strdup_printf ("/proc/%d/comm", pid);
  gchar *comm = acc_read_trim (comm_path);
  g_free (comm_path);

  gchar *base = hint ? g_path_get_basename (hint) : NULL;
  p->name = g_strdup (comm && *comm ? comm : base ? base : "?");
  g_free (base);
  g_free (comm);

  g_hash_table_add (seen, GINT_TO_POINTER (pid));
  g_ptr_array_add (out, p);
}

/* Does this process hold one of the NVIDIA device nodes open? */
static gboolean
holds_nvidia_fd (gint pid)
{
  gchar *dir = g_strdup_printf ("/proc/%d/fd", pid);
  GDir *d = g_dir_open (dir, 0, NULL);
  if (!d)
    {
      g_free (dir);
      return FALSE;
    }
  gboolean holds = FALSE;
  const gchar *n;
  while (!holds && (n = g_dir_read_name (d)))
    {
      gchar *p = g_build_filename (dir, n, NULL);
      gchar *target = g_file_read_link (p, NULL);
      if (target && strstr (target, "/dev/nvidia"))
        holds = TRUE;
      g_free (target);
      g_free (p);
    }
  g_dir_close (d);
  g_free (dir);
  return holds;
}

static GPtrArray *
build_procs (void)
{
  GPtrArray *out = g_ptr_array_new ();
  GHashTable *seen = g_hash_table_new (g_direct_hash, g_direct_equal);

  /* compute processes, with the driver's own memory figure */
  gchar *o = NULL, *e = NULL;
  gint code = -1;
  AccHostHow how = ACC_HOST_UNAVAILABLE;
  if (acc_host_run (ACC_CMD_NVIDIA_APPS, NULL, &o, &code, &how, &e) && o)
    {
      gchar **lines = g_strsplit (o, "\n", -1);
      for (guint i = 0; lines[i]; i++)
        {
          if (!*lines[i])
            continue;
          gchar **cols = g_strsplit (lines[i], ",", 3);
          if (cols[0] && cols[1])
            {
              gint pid = (gint) g_ascii_strtoll (g_strstrip (cols[0]), NULL, 10);
              gdouble mb = cols[2] ? g_ascii_strtod (g_strstrip (cols[2]), NULL)
                                   : -1;
              proc_add (out, seen, pid, g_strstrip (cols[1]), mb, TRUE);
            }
          g_strfreev (cols);
        }
      g_strfreev (lines);
    }
  g_free (o);
  g_free (e);

  /* every other process holding the NVIDIA device open (graphics...) */
  GDir *pd = g_dir_open ("/proc", 0, NULL);
  if (pd)
    {
      const gchar *n;
      while ((n = g_dir_read_name (pd)))
        {
          if (!g_ascii_isdigit (n[0]))
            continue;
          gint pid = (gint) g_ascii_strtoll (n, NULL, 10);
          if (g_hash_table_contains (seen, GINT_TO_POINTER (pid)))
            continue;
          if (holds_nvidia_fd (pid))
            proc_add (out, seen, pid, NULL, -1, FALSE);
        }
      g_dir_close (pd);
    }

  g_hash_table_destroy (seen);
  g_ptr_array_sort (out, proc_cmp);
  return out;
}

static NvProc *
proc_copy (const NvProc *src)
{
  NvProc *p = g_new0 (NvProc, 1);
  p->pid = src->pid;
  p->name = g_strdup (src->name);
  p->exe = g_strdup (src->exe);
  p->mem_mb = src->mem_mb;
  p->compute = src->compute;
  return p;
}

void
nvprocs_free (GPtrArray *p)
{
  if (!p)
    return;
  for (guint i = 0; i < p->len; i++)
    {
      NvProc *n = (NvProc *) g_ptr_array_index (p, i);
      g_free (n->name);
      g_free (n->exe);
      g_free (n);
    }
  g_ptr_array_free (p, TRUE);
}

GPtrArray *
nvprocs_read (void)
{
  /* the /proc walk and nvidia-smi are not free: cache the snapshot for ten seconds */
  static GPtrArray *cache = NULL;
  static gint64 at = 0;
  gint64 now = g_get_monotonic_time ();
  if (!cache || now - at > 10 * G_USEC_PER_SEC)
    {
      nvprocs_free (cache);
      cache = build_procs ();
      at = now;
    }
  GPtrArray *out = g_ptr_array_new ();
  for (guint i = 0; i < cache->len; i++)
    g_ptr_array_add (out, proc_copy ((const NvProc *) g_ptr_array_index (cache, i)));
  return out;
}

/* ----------------------------------------------------------------- tools */

static gboolean
offload_available (void)
{
  if (!acc_ctl_nvidia_loaded ())
    return FALSE;
  return g_file_test ("/dev/dri", G_FILE_TEST_IS_DIR);
}

gboolean
gpu_offload_available (void)
{
  return offload_available ();
}

gchar *
gpu_offload_command (const gchar *exec, const gchar *pref)
{  if (!exec || !*exec)
    return NULL;
  if (!pref || g_strcmp0 (pref, "auto") == 0)
    return g_strdup (exec);
  if (!offload_available ())
    return NULL;
  if (g_strcmp0 (pref, "nvidia") == 0)
    return g_strdup_printf ("env __NV_PRIME_RENDER_OFFLOAD=1 "
                            "__GLX_VENDOR_LIBRARY_NAME=nvidia "
                            "__VK_LAYER_NV_optimus=NVIDIA_only %s", exec);
  if (g_strcmp0 (pref, "integrated") == 0)
    return g_strdup_printf ("env __NV_PRIME_RENDER_OFFLOAD=0 %s", exec);
  return g_strdup (exec);
}

typedef struct
{
  const gchar *bin;
  const gchar *purpose;
  const gchar *note;
} ToolDef;

gint
gputools_read (GpuTool *out, gint max)
{
  const ToolDef defs[] = {
    { "nvidia-smi",        "Driver telemetry, GPU and process list", "" },
    { "nvidia-settings",   "Driver settings and display configuration",
                           "Most controls are read-only on Wayland" },
    { "nvidia-modprobe",   "Loads the NVIDIA kernel modules on demand", "" },
    { "prime-run",         "Launches one application on the NVIDIA GPU",
                           "Needs PRIME offload support" },
    { "switcheroo-control","Lets the desktop pick a GPU per application",
                           "The service must be running" },
    { "vulkaninfo",        "Lists Vulkan devices and extensions", "" },
    { "glxinfo",           "Lists the OpenGL renderer", "X11 / GLX only" },
    { "nvtop",             "Live GPU monitoring in a terminal", "" },
  };

  GpuInfo g;
  gpu_read (&g);
  gboolean wayland = g_getenv ("WAYLAND_DISPLAY") != NULL;
  gboolean offload = offload_available ();
  gchar *smiver = g.ok && g.driver[0] ? g_strdup (g.driver) : NULL;

  gint n = 0;
  for (guint i = 0; i < G_N_ELEMENTS (defs) && n < max; i++)
    {
      gchar *path = g_find_program_in_path (defs[i].bin);
      if (!path)
        continue;
      GpuTool *t = &out[n];
      memset (t, 0, sizeof *t);
      g_strlcpy (t->name, defs[i].bin, sizeof t->name);
      g_strlcpy (t->path, path, sizeof t->path);
      g_strlcpy (t->purpose, defs[i].purpose, sizeof t->purpose);
      g_strlcpy (t->note, defs[i].note, sizeof t->note);
      t->installed = TRUE;
      t->compatible = TRUE;

      if (strcmp (defs[i].bin, "nvidia-smi") == 0 && smiver)
        g_strlcpy (t->version, smiver, sizeof t->version);
      if (strcmp (defs[i].bin, "nvidia-settings") == 0 && wayland)
        t->compatible = TRUE;   /* runs, but cannot change most settings */
      if (strcmp (defs[i].bin, "prime-run") == 0 && !offload)
        {
          t->compatible = FALSE;
          g_strlcpy (t->note, "No NVIDIA render device was found",
                     sizeof t->note);
        }
      if (strcmp (defs[i].bin, "glxinfo") == 0 && wayland)
        {
          t->compatible = FALSE;
          g_strlcpy (t->note, "GLX is not available on a Wayland session",
                     sizeof t->note);
        }
      g_free (path);
      n++;
    }
  g_free (smiver);
  return n;
}
