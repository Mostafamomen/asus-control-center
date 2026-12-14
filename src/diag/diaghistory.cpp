/* diag/diaghistory.cpp - local diagnostic history
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Reports are stored only on this machine, in a private directory
 * (~/.local/share/asus-control-center/diagnostics, 0700) as 0600 files.
 * Nothing is uploaded anywhere. The format is a small tab-separated text
 * file: a header of key/value lines and one line per result, so a report
 * stays readable and can be parsed without a JSON dependency.
 */
#include "diag.h"

#include <glib/gstdio.h>
#include <string.h>

#define MAGIC "asuscraft-diag\t1"

static gchar *s_dir = NULL;

void
acc_diag_history_set_dir (const gchar *dir)
{
  g_free (s_dir);
  s_dir = dir && *dir ? g_strdup (dir) : NULL;
}

static gchar *
history_dir (void)
{
  if (s_dir)
    return g_strdup (s_dir);
  return g_build_filename (g_get_user_data_dir (), "asus-control-center",
                           "diagnostics", NULL);
}

/* One field of the TSV format: a tab or newline would break the record. */
static gchar *
clean (const gchar *s)
{
  if (!s)
    return g_strdup ("");
  gchar *out = g_strdup (s);
  for (gchar *p = out; *p; p++)
    if (*p == '\t' || *p == '\n' || *p == '\r')
      *p = ' ';
  return out;
}

/* ---------------------------------------------------------------- save -- */

static void
append_header (GString *s, const gchar *key, const gchar *value)
{
  gchar *v = clean (value);
  g_string_append_printf (s, "H\t%s\t%s\n", key, v);
  g_free (v);
}

gboolean
acc_diag_history_save (const AccDiagReport *r, gchar **saved_id, gchar **err)
{
  if (saved_id)
    *saved_id = NULL;
  if (err)
    *err = NULL;
  if (!r)
    {
      if (err)
        *err = g_strdup ("no report");
      return FALSE;
    }

  gchar *dir = history_dir ();
  if (g_mkdir_with_parents (dir, 0700) != 0)
    {
      if (err)
        *err = g_strdup_printf ("cannot create %s", dir);
      g_free (dir);
      return FALSE;
    }

  GString *s = g_string_new (MAGIC "\n");
  append_header (s, "stamp", r->stamp);
  gchar *scope = g_strdup_printf ("%u", r->scope);
  append_header (s, "scope", scope);
  g_free (scope);
  gchar *sum = acc_diag_summary (r);
  append_header (s, "summary", sum);
  g_free (sum);
  append_header (s, "host_model", r->host_model);
  append_header (s, "host_vendor", r->host_vendor);
  append_header (s, "host_bios", r->host_bios);
  append_header (s, "os", r->os);
  append_header (s, "kernel", r->kernel);
  append_header (s, "cpu", r->cpu);
  gchar *num = g_strdup_printf ("%d", r->cores);
  append_header (s, "cores", num);
  g_free (num);
  num = g_strdup_printf ("%d", r->threads);
  append_header (s, "threads", num);
  g_free (num);
  num = g_strdup_printf ("%.2f", r->ram_gb);
  append_header (s, "ram_gb", num);
  g_free (num);

  for (guint i = 0; i < r->results->len; i++)
    {
      const AccDiagResult *x =
        (const AccDiagResult *) g_ptr_array_index (r->results, i);
      gchar *id = clean (x->id);
      gchar *title = clean (x->title);
      gchar *obs = clean (x->observed);
      gchar *det = clean (x->detail);
      gchar *act = clean (x->action);
      /* the kind is part of the result: without it a reloaded reading
       * would come back as a judged check and inflate the healthy count */
      g_string_append_printf (s, "R\t%s\t%d\t%d\t%d\t%s\t%s\t%s\t%s\n",
                              id, (int) x->category, (int) x->kind,
                              (int) x->status, title, obs, det, act);
      g_free (id); g_free (title); g_free (obs); g_free (det); g_free (act);
    }

  /* the id is second-resolution: never overwrite an earlier scan */
  gchar *base = g_strdup (r->id && *r->id ? r->id : "scan");
  gchar *id = g_strdup (base);
  gchar *path = NULL;
  for (int n = 2; ; n++)
    {
      g_free (path);
      gchar *name = g_strdup_printf ("%s.diag", id);
      path = g_build_filename (dir, name, NULL);
      g_free (name);
      if (!g_file_test (path, G_FILE_TEST_EXISTS))
        break;
      g_free (id);
      id = g_strdup_printf ("%s-%d", base, n);
    }
  g_free (base);
  g_free (dir);

  gboolean ok = g_file_set_contents (path, s->str, (gssize) s->len, NULL);
  if (ok)
    g_chmod (path, 0600);   /* g_file_set_contents honours the umask */
  g_string_free (s, TRUE);

  if (!ok)
    {
      if (err)
        *err = g_strdup_printf ("cannot write %s", path);
      g_free (path);
      g_free (id);
      return FALSE;
    }
  if (saved_id)
    *saved_id = id;
  else
    g_free (id);
  g_free (path);
  return TRUE;
}

/* -------------------------------------------------------------- parsing -- */

typedef struct {
  gchar *id;
  gchar *stamp;
  gchar *summary;
  guint  scope;
  gchar *host_model, *host_vendor, *host_bios, *os, *kernel, *cpu;
  gint   cores, threads;
  gdouble ram_gb;
  GPtrArray *results;
} Parsed;

static void
parsed_free (Parsed *p)
{
  if (!p)
    return;
  g_free (p->id);
  g_free (p->stamp);
  g_free (p->summary);
  g_free (p->host_model); g_free (p->host_vendor); g_free (p->host_bios);
  g_free (p->os); g_free (p->kernel); g_free (p->cpu);
  if (p->results)
    g_ptr_array_free (p->results, TRUE);
  g_free (p);
}

static void
parsed_result_free (gpointer p)
{
  AccDiagResult *r = (AccDiagResult *) p;
  if (!r)
    return;
  g_free (r->id); g_free (r->title); g_free (r->observed);
  g_free (r->detail); g_free (r->action);
  g_free (r);
}

static Parsed *
parse_file (const gchar *path)
{
  gchar *txt = NULL;
  if (!g_file_get_contents (path, &txt, NULL, NULL) || !txt)
    return NULL;
  gchar **lines = g_strsplit (txt, "\n", -1);
  g_free (txt);

  if (g_strcmp0 (lines[0], MAGIC) != 0)
    {
      g_strfreev (lines);
      return NULL;
    }

  Parsed *p = g_new0 (Parsed, 1);
  p->results = g_ptr_array_new_with_free_func (parsed_result_free);
  for (guint i = 1; lines[i]; i++)
    {
      gchar **f = g_strsplit (lines[i], "\t", -1);
      if (g_strcmp0 (f[0], "H") == 0 && f[1] && f[2])
        {
          const gchar *k = f[1], *v = f[2];
          if      (g_strcmp0 (k, "stamp") == 0)      p->stamp = g_strdup (v);
          else if (g_strcmp0 (k, "summary") == 0)    p->summary = g_strdup (v);
          else if (g_strcmp0 (k, "scope") == 0)      p->scope = (guint) g_ascii_strtoull (v, NULL, 10);
          else if (g_strcmp0 (k, "host_model") == 0) p->host_model = g_strdup (v);
          else if (g_strcmp0 (k, "host_vendor") == 0) p->host_vendor = g_strdup (v);
          else if (g_strcmp0 (k, "host_bios") == 0)  p->host_bios = g_strdup (v);
          else if (g_strcmp0 (k, "os") == 0)         p->os = g_strdup (v);
          else if (g_strcmp0 (k, "kernel") == 0)     p->kernel = g_strdup (v);
          else if (g_strcmp0 (k, "cpu") == 0)        p->cpu = g_strdup (v);
          else if (g_strcmp0 (k, "cores") == 0)      p->cores = (gint) g_ascii_strtoll (v, NULL, 10);
          else if (g_strcmp0 (k, "threads") == 0)    p->threads = (gint) g_ascii_strtoll (v, NULL, 10);
          else if (g_strcmp0 (k, "ram_gb") == 0)     p->ram_gb = g_ascii_strtod (v, NULL);
        }
      else if (g_strcmp0 (f[0], "R") == 0 && f[1] && f[4])
        {
          /* Two layouts: 1.2.9 wrote id/category/status/title/...
           * (no kind); 1.3.0 writes id/category/kind/status/title/... so a
           * reading stays a reading after a reload. */
          guint nf = 0;
          while (f[nf])
            nf++;
          gboolean with_kind = nf >= 9;
          AccDiagResult *r = g_new0 (AccDiagResult, 1);
          r->id = g_strdup (f[1]);
          r->category = (AccDiagCategory) g_ascii_strtoll (f[2], NULL, 10);
          r->kind = with_kind ? (AccDiagKind) g_ascii_strtoll (f[3], NULL, 10)
                              : ACC_DIAG_CHECK;
          r->status = (AccDiagStatus)
            g_ascii_strtoll (f[with_kind ? 4 : 3], NULL, 10);
          r->title = g_strdup (f[with_kind ? 5 : 4]);
          r->observed = g_strdup (f[with_kind ? 6 : 5] ? f[with_kind ? 6 : 5] : "");
          r->detail = g_strdup (f[with_kind ? 7 : 6] ? f[with_kind ? 7 : 6] : "");
          r->action = g_strdup (f[with_kind ? 8 : 7] ? f[with_kind ? 8 : 7] : "");
          g_ptr_array_add (p->results, r);
        }
      g_strfreev (f);
    }
  g_strfreev (lines);
  return p;
}

/* ---------------------------------------------------------------- list -- */

static void
entry_free (gpointer p)
{
  AccDiagEntry *e = (AccDiagEntry *) p;
  if (!e)
    return;
  g_free (e->id);
  g_free (e->stamp);
  g_free (e->summary);
  g_free (e->path);
  g_free (e);
}

/* g_ptr_array_sort passes pointers to the elements, newest first: the
 * stamp is YYYY-MM-DD HH:MM:SS, so a string comparison is chronological. */
static gint
entry_cmp (gconstpointer a, gconstpointer b)
{
  const AccDiagEntry *x = *(const AccDiagEntry * const *) a;
  const AccDiagEntry *y = *(const AccDiagEntry * const *) b;
  return g_strcmp0 (y->stamp, x->stamp);
}

void
acc_diag_history_free_list (GPtrArray *list)
{
  if (list)
    g_ptr_array_free (list, TRUE);
}

GPtrArray *
acc_diag_history_list (void)
{
  GPtrArray *out = g_ptr_array_new_with_free_func (entry_free);
  gchar *dir = history_dir ();
  GDir *d = g_dir_open (dir, 0, NULL);
  if (!d)
    {
      g_free (dir);
      return out;
    }

  const gchar *n;
  while ((n = g_dir_read_name (d)))
    {
      if (!g_str_has_suffix (n, ".diag"))
        continue;
      gchar *path = g_build_filename (dir, n, NULL);
      Parsed *p = parse_file (path);
      if (p)
        {
          AccDiagEntry *e = g_new0 (AccDiagEntry, 1);
          e->id = g_strdup (n);
          e->id[strlen (e->id) - 5] = '\0';   /* drop ".diag" */
          e->stamp = g_strdup (p->stamp ? p->stamp : "");
          e->summary = g_strdup (p->summary ? p->summary : "");
          e->path = g_strdup (path);
          g_ptr_array_add (out, e);
        }
      parsed_free (p);
      g_free (path);
    }
  g_dir_close (d);
  g_free (dir);

  g_ptr_array_sort (out, entry_cmp);
  return out;
}

/* -------------------------------------------------------------- delete -- */

gboolean
acc_diag_history_delete (const gchar *id, gchar **err)
{
  if (err)
    *err = NULL;
  if (!id || !*id || strstr (id, "/") || strstr (id, ".."))
    {
      if (err)
        *err = g_strdup ("invalid history id");
      return FALSE;
    }
  gchar *dir = history_dir ();
  gchar *name = g_strdup_printf ("%s.diag", id);
  gchar *path = g_build_filename (dir, name, NULL);
  g_free (dir);
  g_free (name);
  gboolean ok = g_unlink (path) == 0;
  if (!ok && err)
    *err = g_strdup_printf ("cannot delete %s", path);
  g_free (path);
  return ok;
}

/* ---------------------------------------------------------------- load -- */

AccDiagReport *
acc_diag_history_load (const gchar *id)
{
  if (!id || !*id || strstr (id, "/") || strstr (id, ".."))
    return NULL;
  gchar *dir = history_dir ();
  gchar *name = g_strdup_printf ("%s.diag", id);
  gchar *path = g_build_filename (dir, name, NULL);
  g_free (dir);
  g_free (name);

  Parsed *p = parse_file (path);
  g_free (path);
  if (!p)
    return NULL;

  AccDiagReport *r = g_new0 (AccDiagReport, 1);
  r->results = p->results;   /* transfer */
  p->results = NULL;
  r->scope = p->scope;
  r->stamp = g_strdup (p->stamp);
  r->id = g_strdup (id);
  r->host_model = g_strdup (p->host_model);
  r->host_vendor = g_strdup (p->host_vendor);
  r->host_bios = g_strdup (p->host_bios);
  r->os = g_strdup (p->os);
  r->kernel = g_strdup (p->kernel);
  r->cpu = g_strdup (p->cpu);
  r->cores = p->cores;
  r->threads = p->threads;
  r->ram_gb = p->ram_gb;
  parsed_free (p);
  return r;
}

/* ------------------------------------------------------------- compare -- */

gchar *
acc_diag_compare (const AccDiagReport *before, const AccDiagReport *after)
{
  if (!before || !after)
    return g_strdup ("Two reports are needed for a comparison.");

  GString *s = g_string_new (NULL);
  g_string_append_printf (s, "Before: %s\nAfter:  %s\n\n",
                          before->stamp ? before->stamp : "?",
                          after->stamp ? after->stamp : "?");

  GHashTable *b = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < before->results->len; i++)
    {
      AccDiagResult *x = (AccDiagResult *) g_ptr_array_index (before->results, i);
      g_hash_table_insert (b, x->id, x);
    }

  guint same = 0, changed = 0, added = 0;
  for (guint i = 0; i < after->results->len; i++)
    {
      AccDiagResult *x = (AccDiagResult *) g_ptr_array_index (after->results, i);
      AccDiagResult *old = (AccDiagResult *) g_hash_table_lookup (b, x->id);
      if (!old)
        {
          g_string_append_printf (s, "+ %s: added (%s)\n", x->title,
                                  acc_diag_status_label (x->status));
          added++;
        }
      else if (old->status != x->status)
        {
          g_string_append_printf (s, "~ %s: %s -> %s\n", x->title,
                                  acc_diag_status_label (old->status),
                                  acc_diag_status_label (x->status));
          changed++;
        }
      else
        same++;
    }

  guint removed = 0;
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init (&it, b);
  while (g_hash_table_iter_next (&it, &k, &v))
    {
      AccDiagResult *old = (AccDiagResult *) v;
      gboolean found = FALSE;
      for (guint i = 0; i < after->results->len && !found; i++)
        found = g_strcmp0
          (((AccDiagResult *) g_ptr_array_index (after->results, i))->id,
           old->id) == 0;
      if (!found)
        {
          g_string_append_printf (s, "- %s: removed\n", old->title);
          removed++;
        }
    }
  g_hash_table_destroy (b);

  g_string_append_printf (s, "\n%u unchanged, %u changed, %u added, %u removed\n",
                          same, changed, added, removed);
  return g_string_free (s, FALSE);
}
