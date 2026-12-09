/* apps/apps.h - installed application discovery (read-only)
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Discovers applications from real metadata only:
 *   - freedesktop desktop entries (user, system and Flatpak exports)
 *   - Steam libraries (libraryfolders.vdf + appmanifest_*.acf)
 *
 * It never launches, modifies or removes anything, and it needs no
 * administrator rights. An installed application is never reported as
 * running or as using a GPU: "running" is only set when a matching process
 * was actually seen.
 */
#ifndef ACC_APPS_H
#define ACC_APPS_H
#include <glib.h>

G_BEGIN_DECLS

typedef enum
{
  ACC_APP_CAT_GAME = 0,
  ACC_APP_CAT_GRAPHICS,
  ACC_APP_CAT_DEV,
  ACC_APP_CAT_AV,
  ACC_APP_CAT_UTILITY,
  ACC_APP_CAT_OTHER,
  ACC_APP_CAT_COUNT
} AccAppCategory;

typedef enum
{
  ACC_APP_SRC_DESKTOP = 0,
  ACC_APP_SRC_FLATPAK,
  ACC_APP_SRC_STEAM
} AccAppSource;

typedef struct
{
  gchar         *id;       /* desktop file name, Flatpak id or steam:<appid> */
  gchar         *name;
  gchar         *exec;     /* the declared launch entry (never executed)      */
  gchar         *icon;     /* icon name or absolute path, or NULL            */
  gchar         *source;   /* display text: Desktop / Flatpak / Steam         */
  AccAppCategory cat;
  AccAppSource   src;
  gboolean       running;  /* a matching process was seen at discovery time   */
} AccApp;

/* Discover everything. Free with acc_apps_free(). */
GPtrArray  *acc_apps_discover (void);
void        acc_apps_free (GPtrArray *apps);

/* A 30-second shared snapshot for the pages. Do NOT free the result;
 * call acc_apps_cache_clear() to force a fresh discovery. */
GPtrArray  *acc_apps_cached (void);
void        acc_apps_cache_clear (void);

/* The executable basename of an app's launch entry, for matching against
 * running processes. Caller frees. */
gchar      *acc_app_exec_basename (const AccApp *a);

const gchar *acc_app_category_label (AccAppCategory c);

/* Per-application GPU preference stored by this app ("auto", "nvidia" or
 * "integrated"). It is a record of the user's choice: Linux applies it at
 * launch time through PRIME offload, not by a global mode change. */
const gchar *acc_app_gpu_pref (const gchar *id);
void         acc_app_gpu_pref_set (const gchar *id, const gchar *pref);

G_END_DECLS
#endif
