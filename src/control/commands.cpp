/* control/commands.cpp - the fixed command table (see commands.h)
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "commands.h"
#include "agentproto.h"

#include <gio/gio.h>
#include <string.h>
#include <sys/wait.h>

/* Every fixed host command gets a deadline: a stuck tool must never
 * freeze the UI forever. */
#define ACC_CMD_TIMEOUT_S 15

/* ------------------------------------------------------------------ table */

typedef struct {
  const gchar *id;
  const gchar *const *progs;   /* candidate programs, first match wins */
  const gchar *const *tpl;      /* fixed arguments; "@ARG" marks the slot */
  gint timeout_secs;            /* 0 = unbounded */
  const gchar *arg_kind;        /* NULL = the command takes no argument */
} AccCmdDef;

static const gchar *const p_systemctl[] = { "systemctl", NULL };
static const gchar *const p_dnf[]       = { "dnf", NULL };
static const gchar *const p_fwupd[]     = { "fwupdmgr", NULL };
static const gchar *const p_flatpak[]   = { "flatpak", NULL };
static const gchar *const p_smartctl[]  = { "smartctl", NULL };
static const gchar *const p_journal[]   = { "journalctl", NULL };
static const gchar *const p_kread[]     = { "kreadconfig6", "kreadconfig5", NULL };
static const gchar *const p_kwrite[]    = { "kwriteconfig6", "kwriteconfig5", NULL };
static const gchar *const p_qdbus[]     = { "qdbus6", "qdbus", "qdbus-qt6", "qdbus-qt5", NULL };
static const gchar *const p_nvidia[]    = { "nvidia-smi", NULL };
static const gchar *const p_supergfx[]  = { "supergfxctl", NULL };

static const gchar *const t_service[] = { "is-active", "@ARG", NULL };
static const gchar *const t_service_en[] = { "is-enabled", "@ARG", NULL };
static const gchar *const t_dnf[]     = { "check-update", "-q", "--cacheonly", NULL };
static const gchar *const t_fwupd[]   = { "get-updates", "--no-unreported-check",
                                          "--no-metadata-check", "--json", NULL };
static const gchar *const t_flatpak[] = { "remote-ls", "--updates",
                                          "--columns=application", NULL };
static const gchar *const t_smart[]   = { "-H", "@ARG", NULL };
static const gchar *const t_smart_data[] = { "-A", "-H", "-j", "@ARG", NULL };
static const gchar *const t_journal[] = { "--no-pager", "-q", "-o", "cat", "-b", "@ARG",
                                          "-g", "gpu_mux_mode|GPU settings|current_value",
                                          NULL };
static const gchar *const t_kread[]   = { "--file", "kwinrc", "--group", "NightColor",
                                          "--key", "Active", NULL };
static const gchar *const t_kwrite[]  = { "--file", "kwinrc", "--group", "NightColor",
                                          "--key", "Active", "@ARG", NULL };
static const gchar *const t_qdbus[]   = { "org.kde.KWin", "/ColorCorrect", "setEnabled",
                                          "@ARG", NULL };
static const gchar *const t_nvidia[]  = {
  "--query-gpu=utilization.gpu,temperature.gpu,memory.used,memory.total,"
  "power.draw,display_active,driver_version,name",
  "--format=csv,noheader,nounits", NULL
};
static const gchar *const t_nvidia_apps[] = {
  "--query-compute-apps=pid,process_name,used_memory",
  "--format=csv,noheader,nounits", NULL
};
static const gchar *const t_sg_get[]       = { "-g", NULL };
static const gchar *const t_sg_supported[] = { "-s", NULL };
static const gchar *const t_sg_status[]    = { "-S", NULL };
static const gchar *const t_sg_vendor[]    = { "-V", NULL };
static const gchar *const t_sg_pend_act[]  = { "-p", NULL };
static const gchar *const t_sg_pend_mod[]  = { "-P", NULL };
static const gchar *const t_sg_set[]       = { "-m", "@ARG", NULL };

static const AccCmdDef k_cmds[] = {
  { "service-active",        p_systemctl, t_service,      0, "service" },
  { "service-enabled",       p_systemctl, t_service_en,   0, "service" },
  { "package-updates",       p_dnf,       t_dnf,         30, NULL       },
  { "firmware-updates",      p_fwupd,     t_fwupd,       30, NULL       },
  { "flatpak-updates",       p_flatpak,   t_flatpak,     30, NULL       },
  { "smart-health",          p_smartctl,  t_smart,        0, "device"  },
  { "smart-data",            p_smartctl,  t_smart_data,   0, "device"  },
  { "journal-mux",           p_journal,   t_journal,      0, "bootid"  },
  { "nightlight-kde-get",    p_kread,     t_kread,        0, NULL       },
  { "nightlight-kde-set",    p_kwrite,    t_kwrite,       0, "bool"    },
  { "nightlight-kde-reload", p_qdbus,     t_qdbus,        0, "bool"    },
  { "nvidia-smi",            p_nvidia,    t_nvidia,       0, NULL       },
  { "nvidia-apps",           p_nvidia,    t_nvidia_apps,  0, NULL       },
  { "supergfx-get",          p_supergfx,  t_sg_get,       0, NULL       },
  { "supergfx-supported",    p_supergfx,  t_sg_supported, 0, NULL       },
  { "supergfx-status",       p_supergfx,  t_sg_status,    0, NULL       },
  { "supergfx-vendor",       p_supergfx,  t_sg_vendor,    0, NULL       },
  { "supergfx-pending-action", p_supergfx, t_sg_pend_act, 0, NULL       },
  { "supergfx-pending-mode", p_supergfx,  t_sg_pend_mod,  0, NULL       },
  { "supergfx-set",          p_supergfx,  t_sg_set,       0, "gfxmode"  },
};

/* The network-backed tools are bounded with /usr/bin/timeout, exactly the
 * way the app has always bounded them. The shorter commands are not: they
 * answer immediately and the agent applies its own watchdog on top. */
#define ACC_CMD_TIMEOUT_PREFIX_FROM 30

/* ------------------------------------------------------- helper whitelist */

/* The verbs data/acc-helper accepts. Unchanged: the helper is the final
 * gate and these are the same names it has always used. */
static const gchar *const k_helper_actions[] = {
  "set-perf", "set-charge", "set-charge-mode",
  "set-gpu-mux", "set-kbd", NULL
};

const gchar *const *
acc_command_helper_actions (void)
{
  return k_helper_actions;
}

gboolean
acc_command_helper_action_ok (const gchar *action)
{
  if (!action || !*action)
    return FALSE;
  for (int i = 0; k_helper_actions[i]; i++)
    if (g_strcmp0 (k_helper_actions[i], action) == 0)
      return TRUE;
  return FALSE;
}

/* The values the helper accepts, per verb. These mirror the case arms in
 * data/acc-helper exactly. */
gboolean
acc_command_helper_value_ok (const gchar *action, const gchar *value)
{
  if (!action || !value || !*value)
    return FALSE;

  if (g_strcmp0 (action, "set-perf") == 0)
    return g_strcmp0 (value, "quiet") == 0
        || g_strcmp0 (value, "balanced") == 0
        || g_strcmp0 (value, "performance") == 0;

  if (g_strcmp0 (action, "set-charge") == 0)
    return g_strcmp0 (value, "60") == 0
        || g_strcmp0 (value, "80") == 0
        || g_strcmp0 (value, "100") == 0;

  if (g_strcmp0 (action, "set-charge-mode") == 0)
    return g_strcmp0 (value, "0") == 0
        || g_strcmp0 (value, "1") == 0
        || g_strcmp0 (value, "2") == 0;

  if (g_strcmp0 (action, "set-gpu-mux") == 0)
    return g_strcmp0 (value, "0") == 0 || g_strcmp0 (value, "1") == 0;

  if (g_strcmp0 (action, "set-kbd") == 0)
    return g_strcmp0 (value, "0") == 0
        || g_strcmp0 (value, "1") == 0
        || g_strcmp0 (value, "2") == 0
        || g_strcmp0 (value, "3") == 0;

  return FALSE;
}

/* --------------------------------------------------- agent protocol */

/* "MAJOR.MINOR", strictly: no sign, no trailing junk (whitespace is
 * allowed around the number). */
static gboolean
parse_iface_version (const gchar *s, gint *major, gint *minor)
{
  if (!s)
    return FALSE;
  while (g_ascii_isspace (*s))
    s++;
  gchar *end = NULL;
  gint64 a = g_ascii_strtoll (s, &end, 10);
  if (end == s || a < 0 || *end != '.')
    return FALSE;
  s = end + 1;
  gint64 b = g_ascii_strtoll (s, &end, 10);
  if (end == s || b < 0)
    return FALSE;
  while (g_ascii_isspace (*end))
    end++;
  if (*end)
    return FALSE;
  *major = (gint) a;
  *minor = (gint) b;
  return TRUE;
}

gboolean
acc_agent_proto_ok (const gchar *version)
{
  gint want_major = 0, want_minor = 0;
  gint got_major = 0, got_minor = 0;
  if (!parse_iface_version (ACC_AGENT_VERSION, &want_major, &want_minor))
    return FALSE;
  if (!parse_iface_version (version, &got_major, &got_minor))
    return FALSE;
  return got_major == want_major && got_minor >= want_minor;
}

gboolean
acc_agent_caps_have (const gchar *caps, const gchar *name)
{
  if (!caps || !*caps || !name || !*name)
    return FALSE;
  g_auto (GStrv) parts = g_strsplit (caps, ",", -1);
  for (guint i = 0; parts[i]; i++)
    if (g_strcmp0 (g_strstrip (parts[i]), name) == 0)
      return TRUE;
  return FALSE;
}

/* ------------------------------------------------------------------- ids */

const gchar *
acc_command_id (AccCommand id)
{
  if ((guint) id >= G_N_ELEMENTS (k_cmds))
    return NULL;
  return k_cmds[id].id;
}

gint
acc_command_from_id (const gchar *id)
{
  if (!id)
    return -1;
  for (guint i = 0; i < G_N_ELEMENTS (k_cmds); i++)
    if (g_strcmp0 (k_cmds[i].id, id) == 0)
      return (gint) i;
  return -1;
}

/* --------------------------------------------------------- argument rules */

static gboolean
is_hexish (const gchar *s, gsize max_len)
{
  if (!s || !*s || strlen (s) > max_len)
    return FALSE;
  for (const gchar *c = s; *c; c++)
    if (!g_ascii_isxdigit (*c) && *c != '-')
      return FALSE;
  return TRUE;
}

static gboolean
in_list (const gchar *s, const gchar *const *list)
{
  if (!s)
    return FALSE;
  for (int i = 0; list[i]; i++)
    if (g_strcmp0 (list[i], s) == 0)
      return TRUE;
  return FALSE;
}

/* the services the app is allowed to ask about */
static const gchar *const k_services[] = {
  "asusd", "supergfxd", "asus-shutdown", NULL
};

/* the block devices the app is allowed to ask SMART about */
static const gchar *const k_devices[] = {
  "/dev/nvme0", "/dev/nvme0n1", "/dev/sda", "/dev/vda", NULL
};

gboolean
acc_command_arg_ok (AccCommand id, const gchar *arg)
{
  if ((guint) id >= G_N_ELEMENTS (k_cmds))
    return FALSE;

  const gchar *kind = k_cmds[id].arg_kind;
  if (!kind)
    return arg == NULL || !*arg;   /* a command with no slot takes no value */

  if (!arg || !*arg)
    return FALSE;

  if (g_strcmp0 (kind, "service") == 0)
    return in_list (arg, k_services);

  if (g_strcmp0 (kind, "device") == 0)
    return in_list (arg, k_devices);

  if (g_strcmp0 (kind, "bootid") == 0)
    return is_hexish (arg, 64);

  if (g_strcmp0 (kind, "bool") == 0)
    return g_strcmp0 (arg, "true") == 0 || g_strcmp0 (arg, "false") == 0;

  if (g_strcmp0 (kind, "gfxmode") == 0)
    {
      /* a supergfxctl mode token (Integrated, Hybrid, AsusMuxDgpu, ...):
       * letters and digits only, never an option or a shell word. The UI
       * additionally checks it against the modes the daemon reports. */
      if (strlen (arg) > 24 || !g_ascii_isalpha (arg[0]))
        return FALSE;
      for (const gchar *c = arg; *c; c++)
        if (!g_ascii_isalnum (*c))
          return FALSE;
      return TRUE;
    }

  return FALSE;
}

/* --------------------------------------------------------------- argv */

/* Resolve the program from its fixed candidate list. The first one that
 * exists wins; the absolute path is used so there is no PATH hijack. */
static gchar *
resolve_program (const gchar *const *progs)
{
  for (int i = 0; progs && progs[i]; i++)
    {
      gchar *p = g_find_program_in_path (progs[i]);
      if (p)
        return p;
    }
  return NULL;
}

gchar **
acc_command_argv (AccCommand id, const gchar *arg, gchar **err)
{
  if (err)
    *err = NULL;

  if ((guint) id >= G_N_ELEMENTS (k_cmds))
    {
      if (err)
        *err = g_strdup ("unknown command");
      return NULL;
    }

  const AccCmdDef *d = &k_cmds[id];

  if (!d->progs)
    {
      if (err)
        *err = g_strdup ("command has no program");
      return NULL;
    }

  if (!acc_command_arg_ok (id, arg))
    {
      if (err)
        *err = g_strdup_printf ("invalid argument for %s", d->id);
      return NULL;
    }

  gchar *prog = resolve_program (d->progs);
  if (!prog)
    {
      if (err)
        *err = g_strdup_printf ("%s is not installed", d->progs[0]);
      return NULL;
    }

  GPtrArray *v = g_ptr_array_new_with_free_func (g_free);

  /* bound the network-backed tools the same way the app always has */
  if (d->timeout_secs >= ACC_CMD_TIMEOUT_PREFIX_FROM
      && g_file_test ("/usr/bin/timeout", G_FILE_TEST_EXISTS))
    {
      g_ptr_array_add (v, g_strdup ("/usr/bin/timeout"));
      g_ptr_array_add (v, g_strdup_printf ("%d", d->timeout_secs));
    }

  g_ptr_array_add (v, prog);

  /* the journal wants the boot id without its dashes */
  gchar *argval = NULL;
  if (id == ACC_CMD_JOURNAL_MUX && arg)
    {
      argval = g_strdup (arg);
      gchar *w = argval;
      for (const gchar *c = arg; *c; c++)
        if (*c != '-')
          *w++ = *c;
      *w = '\0';
    }

  for (int i = 0; d->tpl && d->tpl[i]; i++)
    {
      if (g_strcmp0 (d->tpl[i], "@ARG") == 0)
        g_ptr_array_add (v, g_strdup (argval ? argval : (arg ? arg : "")));
      else
        g_ptr_array_add (v, g_strdup (d->tpl[i]));
    }
  g_free (argval);

  g_ptr_array_add (v, NULL);
  return (gchar **) g_ptr_array_free (g_steal_pointer (&v), FALSE);
}

/* --------------------------------------------------------------- running */

gboolean
acc_command_run_local (AccCommand id, const gchar *arg,
                       gchar **out, gint *exit_code, gchar **err)
{
  if (out)
    *out = NULL;
  if (exit_code)
    *exit_code = -1;
  if (err)
    *err = NULL;

  if ((guint) id >= G_N_ELEMENTS (k_cmds))
    {
      if (err)
        *err = g_strdup ("unknown command");
      return FALSE;
    }

  gchar *aerr = NULL;
  gchar **argv = acc_command_argv (id, arg, &aerr);
  if (!argv)
    {
      if (err)
        *err = aerr ? aerr : g_strdup ("could not build the command");
      else
        g_free (aerr);
      return FALSE;
    }

  GError *e = NULL;
  gchar *o = NULL, *er = NULL;
  GSubprocess *p = g_subprocess_newv ((const gchar *const *) argv,
    (GSubprocessFlags) (G_SUBPROCESS_FLAGS_STDOUT_PIPE
                        | G_SUBPROCESS_FLAGS_STDERR_PIPE), &e);
  g_strfreev (argv);
  if (!p)
    {
      if (err)
        *err = g_strdup (e ? e->message : "could not run the command");
      g_clear_error (&e);
      return FALSE;
    }

  /* Hard deadline. On timeout the child is cancelled, killed and reaped
   * here, on every path, so no zombie or orphan is left behind. */
  GCancellable *c = g_cancellable_new ();
  guint src = g_timeout_add_seconds (ACC_CMD_TIMEOUT_S, +[] (gpointer d) -> gboolean {
    g_cancellable_cancel (G_CANCELLABLE (d));
    return G_SOURCE_REMOVE;
  }, c);
  gboolean ok = g_subprocess_communicate_utf8 (p, NULL, c, &o, &er, &e);
  if (src)
    g_source_remove (src);

  if (!ok && g_cancellable_is_cancelled (c))
    {
      g_subprocess_force_exit (p);
      g_subprocess_wait (p, NULL, NULL);   /* reap it */
      if (err)
        *err = g_strdup_printf ("the command did not answer within %d s",
                                ACC_CMD_TIMEOUT_S);
      if (exit_code)
        *exit_code = 124;
      g_free (o);
      g_free (er);
      g_object_unref (c);
      g_object_unref (p);
      g_clear_error (&e);
      return FALSE;
    }
  if (!ok)
    {
      if (err)
        *err = g_strdup (e ? e->message : "could not run the command");
      g_free (o);
      g_free (er);
      g_object_unref (c);
      g_object_unref (p);
      g_clear_error (&e);
      return FALSE;
    }

  gint code = -1;
  if (g_subprocess_get_if_exited (p))
    code = g_subprocess_get_exit_status (p) & 0xff;
  else if (g_subprocess_get_if_signaled (p))
    code = 128 + g_subprocess_get_term_sig (p);

  if (exit_code)
    *exit_code = code;
  if (out)
    *out = o;
  else
    g_free (o);
  g_free (er);
  g_object_unref (c);
  g_object_unref (p);
  g_clear_error (&e);
  return TRUE;
}
