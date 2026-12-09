/* apps/nvprocs.h - processes using the NVIDIA GPU + NVIDIA tool detection
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Sources, all real:
 *   - nvidia-smi --query-compute-apps (fixed argv through the command table)
 *     for CUDA/compute processes and their GPU memory;
 *   - /dev/nvidia* file descriptors for processes holding the GPU open
 *     (graphics or compute) when the same user may inspect them.
 *
 * The driver does not expose per-process GPU utilisation, so that column is
 * always reported as unknown rather than guessed.
 */
#ifndef ACC_NVPROCS_H
#define ACC_NVPROCS_H
#include <glib.h>

G_BEGIN_DECLS

typedef struct
{
  gint     pid;
  gchar   *name;      /* process name (basename)                     */
  gchar   *exe;       /* executable path when readable, else NULL    */
  gdouble  mem_mb;    /* -1 when the driver does not report it        */
  gboolean compute;  /* listed by nvidia-smi as a compute process   */
} NvProc;

GPtrArray *nvprocs_read (void);       /* NvProc*, 5 s cache in the probe */
void       nvprocs_free (GPtrArray *p);

typedef struct
{
  gchar    name[48];
  gchar    path[256];
  gchar    purpose[128];
  gchar    note[160];
  gchar    version[48];   /* "" when unknown */
  gboolean installed;
  gboolean compatible;    /* usable in this environment */
} GpuTool;

/* Fill up to max tools. Returns how many entries were written. */
gint gputools_read (GpuTool *out, gint max);

/* The env prefix that applies a per-application NVIDIA offload choice.
 * Returns NULL when PRIME offload is not available on this machine. */
gchar *gpu_offload_command (const gchar *exec, const gchar *pref);

/* TRUE when PRIME render offload is usable (NVIDIA module + render node). */
gboolean gpu_offload_available (void);

G_END_DECLS
#endif
