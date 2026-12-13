/* control/gfx.h - read-only dGPU power and Integrated-mode capability probe
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * "Integrated (Intel Arc) only" needs a firmware switch that cuts the NVIDIA
 * GPU's power (asus-armoury / asus-nb-wmi `dgpu_disable`). The N6506CU does
 * not expose one: its firmware only offers the display MUX. ASUSCraft
 * therefore never offers Integrated mode on such machines, and it does not
 * drive supergfxd or unbind/unload the NVIDIA driver itself.
 *
 * This module only reads: it reports whether the firmware switch exists,
 * whether supergfxd is running (it manages the same GPU as asusd), whether
 * supergfxd left its NVIDIA blacklist behind after being removed, and the
 * dGPU's runtime power state plus which of the user's own processes keep it
 * awake. Nothing here writes to the system.
 */
#ifndef ACC_GFX_H
#define ACC_GFX_H
#include <glib.h>

G_BEGIN_DECLS

typedef enum
{
  ACC_DGPU_PM_UNKNOWN = -1,
  ACC_DGPU_PM_SUSPENDED = 0,     /* runtime D3: almost no power          */
  ACC_DGPU_PM_ACTIVE = 1
} AccDgpuPm;

typedef struct
{
  gboolean  dgpu_present;        /* an NVIDIA display controller exists   */
  gboolean  has_dgpu_disable;    /* firmware exposes dgpu_disable         */
  gboolean  supergfxd_running;   /* org.supergfxctl.Daemon on system bus  */
  gboolean  supergfx_leftover;   /* its modprobe blacklist outlived it    */
  AccDgpuPm pm;                  /* dGPU runtime power state              */
  gchar     holders[160];        /* own processes with /dev/nvidia* open  */
} AccGfxState;

/* Fill *out. Cheap: the process scan behind `holders` is cached for 10 s.
 * Returns out->dgpu_present. */
gboolean acc_gfx_state (AccGfxState *out);

/* TRUE when Integrated mode could be offered at all. Always FALSE today:
 * a dgpu_disable attribute that ASUSCraft has not verified on the model
 * is reported, never used. */
gboolean acc_gfx_integrated_supported (const AccGfxState *st);

/* Pure helper for tests: TRUE when a modprobe.d text blacklists `nvidia`. */
gboolean acc_gfx_text_blacklists_nvidia (const gchar *text);

/* ---- advanced GPU management (read-mostly) -----------------------------
 * The supported switching backend is supergfxctl, which talks to
 * supergfxd. Every field is discovered: the tools may not be installed,
 * the daemon may be stopped, and the supported modes differ per machine.
 * Nothing here switches automatically: acc_gpu_set_mode() is only called
 * after the user confirms in the UI. */
typedef struct
{
  gboolean supergfxctl_installed;  /* /usr/bin/supergfxctl or $PATH        */
  gboolean supergfxd_running;      /* org.supergfxctl.Daemon on system bus */
  gchar    mode[48];              /* current mode, "" unknown             */
  gchar    supported[160];        /* raw supported list, "" unknown       */
  gchar    vendor[48];            /* dGPU vendor, "" unknown              */
  gchar    status[48];            /* power status, "" unknown             */
  gchar    pending_action[64];    /* "No action required" or a real one    */
  gchar    pending_mode[48];      /* requested mode, "" unknown           */
  gboolean switcheroo;            /* net.hadess.SwitcherooControl present  */
  gint     switcheroo_gpus;       /* GPUs it lists, -1 unknown            */
  gboolean nvidia_loaded;         /* the nvidia module is loaded          */
  gchar    nvidia_version[32];
  gboolean nouveau_loaded;
} AccGpuManage;

/* Read-only snapshot. The supergfxctl queries are cached for 10 seconds
 * so the 2-second UI refresh never spawns them repeatedly. */
void     acc_gpu_manage_read (AccGpuManage *out);

/* Parse "[Integrated, Hybrid, AsusMuxDgpu]" (or a plain comma list) into
 * a NULL-terminated strv. Caller frees with g_strfreev(). */
gchar  **acc_gpu_mode_list (const gchar *supported);

/* Pure helpers, unit-tested. */
gboolean acc_gpu_mode_token_ok (const gchar *mode);
gboolean acc_gpu_mode_supported (const gchar *supported, const gchar *mode);

/* Switch through supergfxctl after the caller's explicit confirmation.
 * Returns FALSE and sets *err when the tool refuses or is missing. */
gboolean acc_gpu_set_mode (const gchar *mode, gchar **err);

G_END_DECLS
#endif
