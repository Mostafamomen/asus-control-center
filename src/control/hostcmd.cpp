/* control/hostcmd.cpp - one way to reach the host, with or without an agent
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "hostcmd.h"
#include "agent.h"

#include <gio/gio.h>
#include <string.h>
#include <sys/wait.h>

#define PKEXEC  "/usr/bin/pkexec"
#define HELPER  "/usr/libexec/asus-control-center/acc-helper"
#define TRUECMD "/usr/bin/true"

gboolean
acc_host_agent_ready (void)
{
  return acc_agent_state () == ACC_AGENT_CONNECTED;
}

/* --------------------------------------------------------- the read path */

gboolean
acc_host_run (AccCommand id, const gchar *arg,
              gchar **out, gint *exit_code, AccHostHow *how, gchar **err)
{
  if (out)
    *out = NULL;
  if (exit_code)
    *exit_code = -1;
  if (err)
    *err = NULL;
  if (how)
    *how = ACC_HOST_UNAVAILABLE;

  /* 1. through the agent, when there is one */
  if (acc_host_agent_ready ())
    {
      gchar *aout = NULL, *aerr = NULL;
      gint acode = -1;
      if (acc_agent_run (id, arg, &aout, &acode, &aerr))
        {
          /* A negative exit code means the agent could not run the
           * command at all (an argument it refuses, a program that is
           * not installed, an agent that is too old for this command).
           * A command that ran and failed has its own exit code (0-255)
           * and its own output, and that answer is passed through. */
          if (acode >= 0)
            {
              if (out)
                *out = aout;
              else
                g_free (aout);
              if (exit_code)
                *exit_code = acode;
              if (err)
                *err = aerr;
              else
                g_free (aerr);
              if (how)
                *how = ACC_HOST_AGENT;
              return TRUE;
            }
          g_free (aout);
          g_free (aerr);
        }
      /* fall through and run it here instead */
    }

  /* 2. locally */
  gchar *lout = NULL, *lerr = NULL;
  gint lcode = -1;
  gboolean ok = acc_command_run_local (id, arg, &lout, &lcode, &lerr);
  if (out)
    *out = lout;
  else
    g_free (lout);
  if (exit_code)
    *exit_code = lcode;
  if (err)
    *err = lerr;
  else
    g_free (lerr);
  if (how)
    *how = ok ? ACC_HOST_LOCAL : ACC_HOST_UNAVAILABLE;
  return ok;
}

/* ------------------------------------------------------ the privileged path */

/* The local privileged call: exactly what the app has always done. */
static gboolean
helper_local (const gchar *action, const gchar *value,
              gint *exit_code, gchar **err)
{
  if (!g_file_test (PKEXEC, G_FILE_TEST_IS_EXECUTABLE)
      || !g_file_test (HELPER, G_FILE_TEST_IS_EXECUTABLE))
    {
      if (err)
        *err = g_strdup ("helper not installed");
      if (exit_code)
        *exit_code = -1;
      return FALSE;
    }

  const gchar *argv[] = { PKEXEC, HELPER, action, value, NULL };
  GError *e = NULL;
  GSubprocess *p = g_subprocess_newv
    (argv,
     (GSubprocessFlags) (G_SUBPROCESS_FLAGS_STDOUT_PIPE
                         | G_SUBPROCESS_FLAGS_STDERR_PIPE),
     &e);

  if (!p)
    {
      if (exit_code)
        *exit_code = -1;
      if (err)
        *err = g_strdup (e ? e->message : "spawn failed");
      g_clear_error (&e);
      return FALSE;
    }

  /* Capture the helper's own stderr: it names a read-only attribute or a
   * firmware refusal, which the app otherwise loses. pkexec's "Not
   * authorized" message arrives here too (exit 127). */
  gchar *out = NULL, *er = NULL;
  gboolean communicated = g_subprocess_communicate_utf8
    (p, NULL, NULL, &out, &er, &e);

  gint code = -1;
  if (g_subprocess_get_if_exited (p))
    code = g_subprocess_get_exit_status (p) & 0xff;
  else if (g_subprocess_get_if_signaled (p))
    code = 128 + g_subprocess_get_term_sig (p);
  if (exit_code)
    *exit_code = code;

  gboolean ok = communicated && code == 0;
  if (!ok && err)
    {
      if (er && *er)
        *err = g_strdup (g_strstrip (er));
      else if (!communicated)
        *err = g_strdup (e ? e->message : "could not run the helper");
      /* otherwise leave NULL: acc_ctl_run() names the exit code */
    }

  g_free (out);
  g_free (er);
  g_clear_error (&e);
  g_object_unref (p);
  return ok;
}

gboolean
acc_host_set_hardware (const gchar *action, const gchar *value,
                       gint *exit_code, AccHostHow *how, gchar **err)
{
  if (exit_code)
    *exit_code = -1;
  if (err)
    *err = NULL;
  if (how)
    *how = ACC_HOST_UNAVAILABLE;

  /* the whitelist is checked here, on the host side and in the helper */
  if (!acc_command_helper_action_ok (action)
      || !acc_command_helper_value_ok (action, value))
    {
      if (err)
        *err = g_strdup ("invalid action or argument");
      if (exit_code)
        *exit_code = 2;
      return FALSE;
    }

  /* 1. through the agent, when there is one */
  if (acc_host_agent_ready ())
    {
      gint code = -1;
      gchar *aerr = NULL;
      gboolean answered = acc_agent_set_hardware (action, value, &code, &aerr);
      /* An agent whose feature catalogue does not (yet) verify this
       * whitelisted request answers exit 2 without running anything.
       * The shared whitelist above has already accepted the request,
       * so a native build falls back to its own helper instead of
       * reporting the agent's refusal as the operation's result.
       * A sandbox has no local helper and keeps the agent's answer. */
      gboolean local_ok = g_file_test (PKEXEC, G_FILE_TEST_IS_EXECUTABLE)
        && g_file_test (HELPER, G_FILE_TEST_IS_EXECUTABLE);
      if (answered && !(code == 2 && local_ok))
        {
          if (exit_code)
            *exit_code = code;
          if (err)
            *err = aerr;
          else
            g_free (aerr);
          if (how)
            *how = ACC_HOST_AGENT;
          return code == 0;
        }
      if (!answered && !local_ok)
        {
          /* There is no local path to fall back to: report why the agent
           * call failed instead of pretending the helper is missing. */
          if (exit_code)
            *exit_code = code;
          if (err)
            *err = aerr;
          else
            g_free (aerr);
          if (how)
            *how = ACC_HOST_AGENT;
          return FALSE;
        }
      g_free (aerr);
    }

  /* 2. locally */
  gboolean ok = helper_local (action, value, exit_code, err);
  if (how)
    *how = ok ? ACC_HOST_LOCAL : ACC_HOST_UNAVAILABLE;
  return ok;
}

/* --------------------------------------------------------- the admin probe */

gboolean
acc_host_check_admin (gint *exit_code)
{
  if (exit_code)
    *exit_code = -1;

  if (acc_host_agent_ready ())
    {
      gint code = -1;
      if (acc_agent_check_admin (&code))
        {
          if (exit_code)
            *exit_code = code;
          return TRUE;
        }
    }

  if (!g_file_test (PKEXEC, G_FILE_TEST_IS_EXECUTABLE))
    return FALSE;

  const gchar *argv[] = { PKEXEC, TRUECMD, NULL };
  GError *e = NULL;
  GSubprocess *p = g_subprocess_newv (argv, G_SUBPROCESS_FLAGS_NONE, &e);
  if (!p)
    {
      g_clear_error (&e);
      return FALSE;
    }
  gboolean ok = g_subprocess_wait_check (p, NULL, NULL);
  if (exit_code)
    *exit_code = g_subprocess_get_exit_status (p) & 0xff;
  g_object_unref (p);
  return ok;
}
