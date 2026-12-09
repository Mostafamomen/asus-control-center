/* probe/history.cpp - app-owned battery history
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "history.h"

#include <string.h>

#define HIST_KEEP 720
#define HIST_MIN_SECS 3600

gchar *
acc_hist_path (void)
{
  gchar *dir = g_build_filename (g_get_user_data_dir (),
                                 "asus-control-center", NULL);
  gchar *p = g_build_filename (dir, "battery-history.tsv", NULL);
  g_free (dir);
  return p;
}

GPtrArray *
acc_hist_read (void)
{
  GPtrArray *out = g_ptr_array_new_with_free_func (g_free);
  gchar *p = acc_hist_path ();
  gchar *txt = NULL;
  if (g_file_get_contents (p, &txt, NULL, NULL))
    {
      gchar **lines = g_strsplit (txt, "\n", -1);
      for (guint i = 0; lines[i]; i++)
        {
          if (!*lines[i])
            continue;
          gchar **c = g_strsplit (lines[i], "\t", 5);
          if (c[0] && c[3])
            {
              HistSample *s = g_new0 (HistSample, 1);
              s->ts = g_ascii_strtoll (c[0], NULL, 10);
              s->capacity = (gint) g_ascii_strtoll (c[1] ? c[1] : "0", NULL, 10);
              s->wh_full = c[2] ? g_ascii_strtod (c[2], NULL) : -1;
              s->wh_design = g_ascii_strtod (c[3], NULL);
              if (s->ts > 0)
                g_ptr_array_add (out, s);
              else
                g_free (s);
            }
          g_strfreev (c);
        }
      g_strfreev (lines);
    }
  g_free (txt);
  g_free (p);
  return out;
}

void
acc_hist_free (GPtrArray *samples)
{
  if (samples)
    g_ptr_array_free (samples, TRUE);
}

void
acc_hist_record (const BatInfo *b)
{
  if (!b || !b->ok || b->wh_full <= 0 || b->wh_design <= 0)
    return;

  GPtrArray *old = acc_hist_read ();
  GDateTime *dt = g_date_time_new_now_local ();
  gint64 now = g_date_time_to_unix (dt);
  g_date_time_unref (dt);
  if (old->len)
    {
      HistSample *last = (HistSample *) g_ptr_array_index (old, old->len - 1);
      if (now - last->ts < HIST_MIN_SECS)
        {
          acc_hist_free (old);
          return;
        }
    }

  GString *s = g_string_new (NULL);
  guint start = old->len >= HIST_KEEP ? old->len - HIST_KEEP + 1 : 0;
  for (guint i = start; i < old->len; i++)
    {
      HistSample *h = (HistSample *) g_ptr_array_index (old, i);
      g_string_append_printf (s, "%" G_GINT64_FORMAT "\t%d\t%.2f\t%.2f\n",
                              h->ts, h->capacity, h->wh_full, h->wh_design);
    }
  g_string_append_printf (s, "%" G_GINT64_FORMAT "\t%d\t%.2f\t%.2f\n",
                          now, b->capacity, b->wh_full, b->wh_design);

  gchar *p = acc_hist_path ();
  gchar *dir = g_path_get_dirname (p);
  g_mkdir_with_parents (dir, 0700);
  GError *e = NULL;
  if (!g_file_set_contents (p, s->str, (gssize) s->len, &e))
    {
      g_printerr ("battery history not saved: %s\n", e ? e->message : "?");
      g_clear_error (&e);
    }
  g_free (dir);
  g_free (p);
  g_string_free (s, TRUE);
  acc_hist_free (old);
}
