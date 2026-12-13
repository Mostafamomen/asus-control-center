/* diag/diag.h - the headless diagnostics engine
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One structured result list feeds three consumers: the PC Health page,
 * the PDF report and the local history. Nothing here writes to hardware,
 * and nothing here is UI code: it can run in --check or in a worker thread.
 *
 * Every check reports one of four states. ABSENCE OF DATA IS NEVER
 * "HEALTHY": a check that cannot be performed is NOT_TESTED, and a check
 * that read real data is judged only by what that data says.
 */
#ifndef ACC_DIAG_H
#define ACC_DIAG_H
#include <glib.h>

G_BEGIN_DECLS

typedef enum {
  ACC_DIAG_HEALTHY = 0,   /* measured, within the expected range        */
  ACC_DIAG_ATTENTION,     /* measured, worth watching                   */
  ACC_DIAG_PROBLEM,       /* measured, outside the safe range           */
  ACC_DIAG_NOT_TESTED     /* unsupported, unreadable or deliberately off */
} AccDiagStatus;

typedef enum {
  ACC_DIAG_CAT_SYSTEM = 0,
  ACC_DIAG_CAT_CPU,
  ACC_DIAG_CAT_GPU,
  ACC_DIAG_CAT_STORAGE,
  ACC_DIAG_CAT_BATTERY,
  ACC_DIAG_CAT_COOLING,
  ACC_DIAG_CAT_DISPLAY,
  ACC_DIAG_CAT_SECURITY,
  ACC_DIAG_CAT_COUNT
} AccDiagCategory;

/* Scopes are a bitmask so "full" is simply every bit, and the Scans page
 * can offer one button per area without duplicating the collectors. */
typedef enum {
  ACC_DIAG_QUICK    = 1u << 0,
  ACC_DIAG_HARDWARE = 1u << 1,
  ACC_DIAG_BATTERY  = 1u << 2,
  ACC_DIAG_GRAPHICS = 1u << 3,
  ACC_DIAG_STORAGE  = 1u << 4,
  ACC_DIAG_SECURITY = 1u << 5
} AccDiagScope;

#define ACC_DIAG_ALL (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE | ACC_DIAG_BATTERY \
                      | ACC_DIAG_GRAPHICS | ACC_DIAG_STORAGE \
                      | ACC_DIAG_SECURITY)

typedef struct {
  gchar           *id;         /* stable, e.g. "cpu.temperature"          */
  AccDiagCategory  category;
  gchar           *title;      /* what was checked                       */
  AccDiagStatus    status;
  gchar           *observed;   /* what was detected, with units          */
  gchar           *detail;     /* how it was checked / where it came from */
  gchar           *action;     /* what the user should do ("" = nothing)  */
} AccDiagResult;

typedef struct {
  GPtrArray *results;          /* AccDiagResult*                          */
  guint      scope;            /* the AccDiagScope bits that ran          */
  gchar     *stamp;            /* local "YYYY-MM-DD HH:MM:SS"              */
  gchar     *id;               /* stamp without separators, history name  */

  /* identity for the report header (no serial numbers) */
  gchar     *host_model;
  gchar     *host_vendor;
  gchar     *host_bios;
  gchar     *os;
  gchar     *kernel;
  gchar     *cpu;
  gint       cores;
  gint       threads;
  gdouble    ram_gb;
} AccDiagReport;

/* Run the requested scopes. Never NULL; an empty scope runs everything. */
AccDiagReport *acc_diag_run   (guint scope);
void           acc_diag_report_free (AccDiagReport *r);

const gchar *acc_diag_status_id    (AccDiagStatus s);  /* "healthy", ... */
const gchar *acc_diag_status_label (AccDiagStatus s);  /* English label  */
const gchar *acc_diag_category_id  (AccDiagCategory c);
const gchar *acc_diag_category_label (AccDiagCategory c);

/* How many results have this status (0 for NULL). */
guint acc_diag_count (const AccDiagReport *r, AccDiagStatus s);

/* One line such as "3 healthy, 1 attention, 0 problem, 2 not tested". */
gchar *acc_diag_summary (const AccDiagReport *r);

/* The plain-text report (also what history stores). Caller frees. */
gchar *acc_diag_text (const AccDiagReport *r);

/* ---- PDF ---------------------------------------------------------------- */
/* Write the branded A4 report. Returns FALSE and sets *err on failure. */
gboolean acc_diag_pdf_save (const AccDiagReport *r, const gchar *path,
                           gchar **err);

/* ---- history ------------------------------------------------------------ */
typedef struct {
  gchar *id;        /* file name without extension */
  gchar *stamp;
  gchar *summary;
  gchar *path;
} AccDiagEntry;

/* Save under ~/.local/share/asus-control-center/diagnostics (0700/0600).
 * The directory can be overridden for tests with set_dir(). */
gboolean      acc_diag_history_save   (const AccDiagReport *r, gchar **saved_id,
                                      gchar **err);
GPtrArray    *acc_diag_history_list   (void);   /* newest first; free with free_list */
void          acc_diag_history_free_list (GPtrArray *list);
gboolean      acc_diag_history_delete (const gchar *id, gchar **err);
AccDiagReport *acc_diag_history_load  (const gchar *id);

/* Test hook: use another directory (NULL restores the default). */
void          acc_diag_history_set_dir (const gchar *dir);

/* Human-readable comparison of two reports (status changes, added and
 * removed checks). Caller frees. */
gchar *acc_diag_compare (const AccDiagReport *before,
                        const AccDiagReport *after);

/* ---- pure helpers (unit-tested) ----------------------------------------- */
/* Classify a temperature against the kernel's own crit/warn thresholds.
 * A missing threshold is NOT a reason to call it healthy: the caller
 * decides, this only maps measured values. */
AccDiagStatus acc_diag_classify_temp (gdouble temp_c, gdouble warn_c,
                                     gdouble crit_c);

/* Percentage used (0..100) to a status: <80 healthy, <95 attention,
 * else problem. -1 (unknown) is NOT_TESTED. */
AccDiagStatus acc_diag_classify_storage_used (gdouble pct);

/* Battery health percentage to a status: >=80 healthy, >=60 attention,
 * else problem. -1 (unknown) is NOT_TESTED. */
AccDiagStatus acc_diag_classify_battery_health (gdouble pct);

G_END_DECLS
#endif
