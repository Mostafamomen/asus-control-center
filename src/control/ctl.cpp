/* control/ctl.c - privileged write layer via polkit (M2)
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "ctl.h"
#include "commands.h"
#include "hostcmd.h"
#include "agent.h"
#include "../probe/probe.h"
#include <gio/gio.h>
#include <string.h>

#define PKEXEC "/usr/bin/pkexec"
#define HELPER "/usr/libexec/asus-control-center/acc-helper"

static int s_last_exit = 0;   /* exit status of the last helper run */
static gchar *s_last_err = NULL; /* why the last run failed (may be NULL) */

/* The agent advertises what it can do in GetInfo. A connected agent that
 * does not advertise "hardware" cannot reach the helper, so it must not be
 * reported as an available write path. */
static gboolean
agent_has_hardware (void)
{
  const gchar *caps = acc_agent_capabilities ();
  if (!caps || !*caps)
    return FALSE;
  gchar **parts = g_strsplit (caps, ",", -1);
  gboolean has = FALSE;
  for (guint i = 0; parts[i] && !has; i++)
    has = g_strcmp0 (g_strstrip (parts[i]), "hardware") == 0;
  g_strfreev (parts);
  return has;
}

gboolean
acc_ctl_available (void)
{
  /* the helper itself, here ... */
  if (g_file_test (PKEXEC, G_FILE_TEST_IS_EXECUTABLE)
      && g_file_test (HELPER, G_FILE_TEST_IS_EXECUTABLE))
    return TRUE;
  /* ... or on the host, through an agent that says it can run it (a
   * sandbox cannot see /usr/libexec) */
  return acc_host_agent_ready () && agent_has_hardware ();
}

gboolean
acc_ctl_helper_stale (void)
{
  gchar *txt = NULL;
  if (!g_file_get_contents (HELPER, &txt, NULL, NULL) || !txt)
    return FALSE;
  /* helper v2 introduced the asus-armoury path + read-back verification;
   * v3 confirms MUX writes by pending_reboot (exit 5 = unconfirmed) */
  gboolean stale = strstr (txt, "armoury_file") == NULL
                   || strstr (txt, "pending_reboot") == NULL;
  g_free (txt);
  return stale;
}

const gchar *
acc_ctl_exit_reason (int code)
{
  switch (code)
    {
    case 0:    return NULL;
    case 1:    return "the helper is not installed or the setting is read-only";
    case 2:    return "the value is not allowed";
    case 3:    return "the kernel module is in use";
    case 4:    return "the firmware refused the value";
    case 5:    return "the write was not confirmed";
    case 126:  return "authorization was dismissed";
    case 127:  return "authorization was not completed";
    default:   return "the helper failed";
    }
}

static void
set_last_error (const gchar *msg)
{
  g_free (s_last_err);
  s_last_err = g_strdup (msg ? msg : "the helper failed");
}

gboolean
acc_ctl_run (const gchar *action, const gchar *arg, gchar **err)
{
  if (err)
    *err = NULL;
  g_free (s_last_err);
  s_last_err = NULL;
  s_last_exit = -1;

  /* Validate action and value against the helper's whitelist before
   * touching anything privileged. The same list lives in
   * src/control/commands.cpp, so the app, the agent and the helper all
   * agree on what is allowed. */
  if (!acc_command_helper_action_ok (action)
      || !arg || !*arg
      || !acc_command_helper_value_ok (action, arg))
    {
      s_last_exit = 2;
      set_last_error ("invalid action or argument");
      if (err)
        *err = g_strdup (s_last_err);
      return FALSE;
    }

  /* The helper has to be reachable: either on this machine, or on the host
   * the agent serves (a Flatpak cannot see /usr/libexec itself). */
  if (!acc_ctl_available () && !acc_host_agent_ready ())
    {
      set_last_error ("helper not installed");
      if (err)
        *err = g_strdup (s_last_err);
      return FALSE;
    }

  gint code = -1;
  AccHostHow how = ACC_HOST_UNAVAILABLE;
  gchar *e = NULL;
  gboolean ok = acc_host_set_hardware (action, arg, &code, &how, &e);
  /* remember how it ended: helper exit codes carry the reason
   * (3 = modules in use); pkexec uses 126 for a dismissed dialog and
   * 127 when authorization was not obtained */
  s_last_exit = code;
  if (!ok)
    set_last_error (e && *e ? e : acc_ctl_exit_reason (code));
  if (err)
    *err = g_strdup (s_last_err);
  g_free (e);
  return ok;
}

int
acc_ctl_last_exit (void)
{
  return s_last_exit;
}

const gchar *
acc_ctl_last_error (void)
{
  return s_last_err ? s_last_err : "";
}

gboolean
acc_ctl_set_perf (const gchar *profile)
{
  if (!profile || !*profile)
    return FALSE;
  g_auto (GStrv) allowed = g_strsplit ("quiet,balanced,performance", ",", 0);
  for (int i = 0; allowed[i]; i++)
    if (g_strcmp0 (allowed[i], profile) == 0)
      return acc_ctl_run ("set-perf", profile, NULL);
  return FALSE;   /* not a whitelisted value */
}

gboolean
acc_ctl_set_charge (int pct)
{
  gchar v[8];
  if (pct != 60 && pct != 80 && pct != 100)
    return FALSE;
  g_snprintf (v, sizeof v, "%d", pct);
  return acc_ctl_run ("set-charge", v, NULL);
}

gboolean
acc_ctl_set_charge_mode (int mode)
{
  gchar v[8];
  if (mode < 0 || mode > 2)
    return FALSE;
  g_snprintf (v, sizeof v, "%d", mode);
  return acc_ctl_run ("set-charge-mode", v, NULL);
}

gboolean
acc_ctl_set_gpu_mux (int mode)
{
  gchar v[8];
  if (mode != 0 && mode != 1)
    return FALSE;
  g_snprintf (v, sizeof v, "%d", mode);
  return acc_ctl_run ("set-gpu-mux", v, NULL);
}

gboolean
acc_ctl_set_kbd (int level)
{
  gchar v[8];
  if (level < 0 || level > 3)
    return FALSE;
  g_snprintf (v, sizeof v, "%d", level);
  return acc_ctl_run ("set-kbd", v, NULL);
}

gboolean
acc_ctl_nvidia_loaded (void)
{
  /* /proc/modules is world-readable; look for the " nvidia " driver line */
  gchar *c = NULL;
  if (!g_file_get_contents ("/proc/modules", &c, NULL, NULL))
    return FALSE;
  gchar **lines = g_strsplit (c, "\n", -1);
  g_free (c);
  gboolean found = FALSE;
  for (gint i = 0; lines && lines[i]; i++)
    if (g_str_has_prefix (lines[i], "nvidia "))
      {
        found = TRUE;
        break;
      }
  g_strfreev (lines);
  return found;
}
