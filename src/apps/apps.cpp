/* apps/apps.cpp - installed application discovery
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "apps.h"

#include <string.h>

/* ------------------------------------------------------------ classification */

static AccAppCategory
classify (const gchar *cats)
{
  if (!cats)
    return ACC_APP_CAT_OTHER;
  /* order matters: a game can also carry AudioVideo/Graphics */
  if (strstr (cats, "Game"))
    return ACC_APP_CAT_GAME;
  if (strstr (cats, "Graphics") || strstr (cats, "Photography"))
    return ACC_APP_CAT_GRAPHICS;
  if (strstr (cats, "Development"))
    return ACC_APP_CAT_DEV;
  if (strstr (cats, "AudioVideo"))
    return ACC_APP_CAT_AV;
  if (strstr (cats, "Utility") || strstr (cats, "System"))
    return ACC_APP_CAT_UTILITY;
  return ACC_APP_CAT_OTHER;
}

const gchar *
acc_app_category_label (AccAppCategory c)
{
  switch (c)
    {
    case ACC_APP_CAT_GAME:     return "Games";
    case ACC_APP_CAT_GRAPHICS: return "Creative";
    case ACC_APP_CAT_DEV:      return "Development";
    case ACC_APP_CAT_AV:       return "Audio & video";
    case ACC_APP_CAT_UTILITY:  return "Utilities";
    default:                   return "Other";
    }
}

/* ------------------------------------------------------------ /proc scan */

/* Basenames of every executable the current user can inspect. Used only to
 * answer "was a matching process seen", never to claim GPU usage. */
static GHashTable *
running_basenames (void)
{
  GHashTable *set = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  GDir *d = g_dir_open ("/proc", 0, NULL);
  if (!d)
    return set;
  const gchar *n;
  while ((n = g_dir_read_name (d)))
    {
      if (!g_ascii_isdigit (n[0]))
        continue;
      gchar *exe = g_build_filename ("/proc", n, "exe", NULL);
      gchar *target = g_file_read_link (exe, NULL);
      if (target)
        {
          gchar *base = g_path_get_basename (target);
          g_hash_table_add (set, base);
          g_free (target);
        }
      g_free (exe);
    }
  g_dir_close (d);
  return set;
}

/* first real executable in an Exec line: skips env assignments and the
 * usual wrappers; the result is only compared by basename */
static gchar *
exec_basename (const gchar *exec)
{
  if (!exec)
    return NULL;
  gchar **parts = g_strsplit_set (exec, " \t", -1);
  gchar *found = NULL;
  for (guint i = 0; parts[i] && !found; i++)
    {
      const gchar *p = parts[i];
      if (!*p)
        continue;
      if (strchr (p, '=') && p[0] != '/')
        continue;                       /* VAR=value */
      if (strcmp (p, "env") == 0 || strcmp (p, "flatpak") == 0
          || strcmp (p, "sh") == 0 || strcmp (p, "bash") == 0
          || strcmp (p, "run") == 0 || strcmp (p, "steam") == 0)
        continue;
      found = g_path_get_basename (p);
    }
  g_strfreev (parts);
  return found;
}

/* --------------------------------------------------------- desktop entries */

static void
scan_desktop_dir (const gchar *dir, AccAppSource src, GHashTable *seen,
                  GPtrArray *out, GHashTable *running)
{
  GDir *d = g_dir_open (dir, 0, NULL);
  if (!d)
    return;
  const gchar *n;
  while ((n = g_dir_read_name (d)))
    {
      if (!g_str_has_suffix (n, ".desktop"))
        continue;
      if (g_hash_table_contains (seen, n))
        continue;
      gchar *path = g_build_filename (dir, n, NULL);
      GKeyFile *kf = g_key_file_new ();
      if (g_key_file_load_from_file (kf, path, G_KEY_FILE_NONE, NULL))
        {
          gchar *type = g_key_file_get_string (kf, "Desktop Entry", "Type", NULL);
          gboolean type_ok = g_strcmp0 (type, "Application") == 0;
          g_free (type);
          gboolean hidden =
            g_key_file_get_boolean (kf, "Desktop Entry", "NoDisplay", NULL)
            || g_key_file_get_boolean (kf, "Desktop Entry", "Hidden", NULL);
          gchar *name = g_key_file_get_string (kf, "Desktop Entry", "Name", NULL);
          gchar *exec = g_key_file_get_string (kf, "Desktop Entry", "Exec", NULL);
          if (type_ok && !hidden && name && *name && exec && *exec)
            {
              gchar *cats = g_key_file_get_string (kf, "Desktop Entry",
                                                   "Categories", NULL);
              gchar *icon = g_key_file_get_string (kf, "Desktop Entry",
                                                   "Icon", NULL);
              gchar *fpid = g_key_file_get_string (kf, "Desktop Entry",
                                                   "X-Flatpak", NULL);
              AccApp *a = g_new0 (AccApp, 1);
              a->id = g_strdup (fpid && *fpid ? fpid : n);
              a->name = g_strdup (name);
              a->exec = g_strdup (exec);
              a->icon = icon && *icon ? g_strdup (icon) : NULL;
              a->src = src;
              a->cat = classify (cats);
              a->source = g_strdup (src == ACC_APP_SRC_FLATPAK ? "Flatpak"
                                    : "Desktop");
              gchar *base = exec_basename (exec);
              a->running = base && g_hash_table_contains (running, base);
              g_free (base);
              g_ptr_array_add (out, a);
              g_hash_table_add (seen, g_strdup (n));
              g_free (cats);
              g_free (icon);
              g_free (fpid);
            }
          g_free (name);
          g_free (exec);
        }
      g_key_file_free (kf);
      g_free (path);
    }
  g_dir_close (d);
}

/* ------------------------------------------------------------------- Steam */

/* Every quoted value that follows "key" in a Valve KeyValues file. */
static GPtrArray *
vdf_values (const gchar *text, const gchar *key)
{
  GPtrArray *out = g_ptr_array_new_with_free_func (g_free);
  gchar *pat = g_strdup_printf ("\"%s\"", key);
  const gchar *p = text;
  while (p && (p = strstr (p, pat)))
    {
      p += strlen (pat);
      while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
        p++;
      if (*p != '"')
        continue;
      p++;
      const gchar *e = strchr (p, '"');
      if (!e)
        break;
      g_ptr_array_add (out, g_strndup (p, e - p));
      p = e + 1;
    }
  g_free (pat);
  return out;
}

static void
scan_steam_library (const gchar *lib, GHashTable *seen, GPtrArray *out)
{
  gchar *apps = g_build_filename (lib, "steamapps", NULL);
  GDir *d = g_dir_open (apps, 0, NULL);
  if (!d)
    {
      g_free (apps);
      return;
    }
  const gchar *n;
  while ((n = g_dir_read_name (d)))
    {
      if (!g_str_has_prefix (n, "appmanifest_") || !g_str_has_suffix (n, ".acf"))
        continue;
      gchar *path = g_build_filename (apps, n, NULL);
      gchar *txt = NULL;
      if (g_file_get_contents (path, &txt, NULL, NULL))
        {
          GPtrArray *names = vdf_values (txt, "name");
          GPtrArray *ids = vdf_values (txt, "appid");
          if (names->len && ids->len)
            {
              const gchar *nm = (const gchar *) g_ptr_array_index (names, 0);
              const gchar *id = (const gchar *) g_ptr_array_index (ids, 0);
              gchar *full = g_strdup_printf ("steam:%s", id);
              if (!g_hash_table_contains (seen, full))
                {
                  AccApp *a = g_new0 (AccApp, 1);
                  a->id = full;
                  a->name = g_strdup (nm);
                  a->exec = g_strdup_printf ("steam -applaunch %s", id);
                  a->source = g_strdup ("Steam");
                  a->src = ACC_APP_SRC_STEAM;
                  a->cat = ACC_APP_CAT_GAME;
                  g_ptr_array_add (out, a);
                  g_hash_table_add (seen, g_strdup (full));
                }
              else
                g_free (full);
            }
          g_ptr_array_unref (names);
          g_ptr_array_unref (ids);
        }
      g_free (txt);
      g_free (path);
    }
  g_dir_close (d);
  g_free (apps);
}

static void
scan_steam (GHashTable *seen, GPtrArray *out)
{
  const gchar *const homes[] = { ".steam/steam", ".local/share/Steam",
                                 ".steam/root", NULL };
  GHashTable *libs = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  for (int i = 0; homes[i]; i++)
    {
      gchar *base = g_build_filename (g_get_home_dir (), homes[i], NULL);
      if (!g_file_test (base, G_FILE_TEST_IS_DIR))
        {
          g_free (base);
          continue;
        }
      g_hash_table_add (libs, base);

      gchar *lf = g_build_filename (base, "steamapps", "libraryfolders.vdf", NULL);
      gchar *txt = NULL;
      if (g_file_get_contents (lf, &txt, NULL, NULL))
        {
          GPtrArray *paths = vdf_values (txt, "path");
          for (guint k = 0; k < paths->len; k++)
            {
              const gchar *p = (const gchar *) g_ptr_array_index (paths, k);
              g_hash_table_add (libs, g_strdup (p));
            }
          g_ptr_array_unref (paths);
        }
      g_free (txt);
      g_free (lf);
    }

  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init (&it, libs);
  while (g_hash_table_iter_next (&it, &k, NULL))
    scan_steam_library ((const gchar *) k, seen, out);

  g_hash_table_destroy (libs);
}

/* ----------------------------------------------------------------- public */

GPtrArray *
acc_apps_discover (void)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) NULL);
  GHashTable *seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  GHashTable *running = running_basenames ();

  /* user entries first, then Flatpak exports, then the system dirs */
  gchar *udir = g_build_filename (g_get_user_data_dir (), "applications", NULL);
  scan_desktop_dir (udir, ACC_APP_SRC_DESKTOP, seen, out, running);
  g_free (udir);

  gchar *fuser = g_build_filename (g_get_user_data_dir (), "flatpak", "exports",
                                   "share", "applications", NULL);
  scan_desktop_dir (fuser, ACC_APP_SRC_FLATPAK, seen, out, running);
  g_free (fuser);
  scan_desktop_dir ("/var/lib/flatpak/exports/share/applications",
                    ACC_APP_SRC_FLATPAK, seen, out, running);

  const gchar *const *sys = g_get_system_data_dirs ();
  for (int i = 0; sys && sys[i]; i++)
    {
      gchar *dir = g_build_filename (sys[i], "applications", NULL);
      scan_desktop_dir (dir, ACC_APP_SRC_DESKTOP, seen, out, running);
      g_free (dir);
    }

  scan_steam (seen, out);

  g_hash_table_destroy (running);
  g_hash_table_destroy (seen);
  return out;
}

void
acc_apps_free (GPtrArray *apps)
{
  if (!apps)
    return;
  for (guint i = 0; i < apps->len; i++)
    {
      AccApp *a = (AccApp *) g_ptr_array_index (apps, i);
      g_free (a->id);
      g_free (a->name);
      g_free (a->exec);
      g_free (a->icon);
      g_free (a->source);
      g_free (a);
    }
  g_ptr_array_free (apps, TRUE);
}

/* one shared snapshot for every page; the scan touches ~160 files */
static GPtrArray *s_cache = NULL;
static gint64     s_cache_at = 0;

GPtrArray *
acc_apps_cached (void)
{
  gint64 now = g_get_monotonic_time ();
  if (!s_cache || now - s_cache_at > 30 * G_USEC_PER_SEC)
    {
      acc_apps_free (s_cache);
      s_cache = acc_apps_discover ();
      s_cache_at = now;
    }
  return s_cache;
}

void
acc_apps_cache_clear (void)
{
  acc_apps_free (s_cache);
  s_cache = NULL;
  s_cache_at = 0;
}

gchar *
acc_app_exec_basename (const AccApp *a)
{
  return a ? exec_basename (a->exec) : NULL;
}

/* ------------------------------------------------------- GPU preferences */

static gchar *
pref_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "asus-control-center",
                           "settings.conf", NULL);
}

/* one-entry cache: the GPU page asks for the same id many times per refresh */
static gchar *s_pref_id = NULL;
static gchar *s_pref_val = NULL;

const gchar *
acc_app_gpu_pref (const gchar *id)
{
  if (!id)
    return "auto";
  if (g_strcmp0 (s_pref_id, id) == 0 && s_pref_val)
    return s_pref_val;

  g_free (s_pref_id);
  g_free (s_pref_val);
  s_pref_id = g_strdup (id);
  s_pref_val = NULL;

  gchar *p = pref_path ();
  GKeyFile *kf = g_key_file_new ();
  if (g_key_file_load_from_file (kf, p, G_KEY_FILE_NONE, NULL))
    s_pref_val = g_key_file_get_string (kf, "gpu-prefs", id, NULL);
  g_key_file_free (kf);
  g_free (p);

  if (!s_pref_val)
    s_pref_val = g_strdup ("auto");
  return s_pref_val;
}

void
acc_app_gpu_pref_set (const gchar *id, const gchar *pref)
{
  if (!id || !pref)
    return;
  gchar *p = pref_path ();
  gchar *dir = g_path_get_dirname (p);
  g_mkdir_with_parents (dir, 0700);
  GKeyFile *kf = g_key_file_new ();
  g_key_file_load_from_file (kf, p, G_KEY_FILE_NONE, NULL);
  g_key_file_set_string (kf, "gpu-prefs", id, pref);
  GError *e = NULL;
  if (!g_key_file_save_to_file (kf, p, &e))
    {
      g_printerr ("GPU preference not saved: %s\n", e ? e->message : "?");
      g_clear_error (&e);
    }
  g_key_file_free (kf);
  g_free (dir);
  g_free (p);

  /* drop the cache so the next read sees the new value */
  g_free (s_pref_id);
  g_free (s_pref_val);
  s_pref_id = s_pref_val = NULL;
}
