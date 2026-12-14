/* diag/diag.h - the headless diagnostics engine
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One structured result list feeds three consumers: the PC Health page,
 * the PDF report and the local history. Nothing here writes to hardware,
 * and nothing here is UI code: it can run in --check or in a worker thread.
 *
 * Every result is one of two kinds:
 *   CHECK  a judgement. It has a measured value and one of four states.
 *   FACT   a reading that is reported, never scored ("Detected: ...").
 *
 * A check that cannot be performed is NOT_TESTED with the reason, and a
 * check that read real data is judged only by what that data says. The
 * four-state tally counts CHECKS only: a readable string is a fact, not
 * a health result, and it never inflates the healthy count.
 *
 * Every result answers four questions: what was checked (title), what was
 * detected (observed), why it got this status (why), and what the user can
 * do (action). The source of the data is kept separately (detail).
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

/* A FACT is reported, a CHECK is judged. Only CHECK results are counted in
 * the status tally and only they decide whether the machine needs care. */
typedef enum {
  ACC_DIAG_CHECK = 0,
  ACC_DIAG_FACT  = 1
} AccDiagKind;

/* Scopes are a bitmask. The first six are the user-facing scans; the last
 * eight select one area, so the Testing page can run a single category
 * without duplicating any collector. */
typedef enum {
  ACC_DIAG_QUICK    = 1u << 0,
  ACC_DIAG_HARDWARE = 1u << 1,
  ACC_DIAG_BATTERY  = 1u << 2,
  ACC_DIAG_GRAPHICS = 1u << 3,
  ACC_DIAG_STORAGE  = 1u << 4,
  ACC_DIAG_SECURITY = 1u << 5,
  ACC_DIAG_SYS      = 1u << 6,
  ACC_DIAG_CPU      = 1u << 7,
  ACC_DIAG_GPU      = 1u << 8,
  ACC_DIAG_STOR     = 1u << 9,
  ACC_DIAG_BAT      = 1u << 10,
  ACC_DIAG_COOL     = 1u << 11,
  ACC_DIAG_DISP     = 1u << 12,
  ACC_DIAG_SEC      = 1u << 13
} AccDiagScope;

#define ACC_DIAG_ALL (ACC_DIAG_QUICK | ACC_DIAG_HARDWARE | ACC_DIAG_BATTERY \
                      | ACC_DIAG_GRAPHICS | ACC_DIAG_STORAGE \
                      | ACC_DIAG_SECURITY | ACC_DIAG_SYS | ACC_DIAG_CPU \
                      | ACC_DIAG_GPU | ACC_DIAG_STOR | ACC_DIAG_BAT \
                      | ACC_DIAG_COOL | ACC_DIAG_DISP | ACC_DIAG_SEC)

/* One registered check. The registry is static: it can be listed before
 * anything runs, which is what the Testing page shows as "not run yet". */
typedef struct {
  const gchar    *id;          /* stable, e.g. "cpu.temperature"        */
  AccDiagCategory category;
  AccDiagKind     kind;
  guint           scope;       /* the scope bits that include this check */
  const gchar    *title;       /* English; the report language          */
} AccDiagDef;

guint             acc_diag_def_count (void);
const AccDiagDef *acc_diag_def_at    (guint i);
const AccDiagDef *acc_diag_def_find  (const gchar *id);

/* The scope bit that selects one category (0 for an invalid category). */
guint acc_diag_scope_for_category (AccDiagCategory c);

/* How many entries a verdict would judge: the registry size when the
 * registry is filtered by scope, CHECKS only. */
guint acc_diag_scope_check_count (guint scope);
guint acc_diag_scope_total_count (guint scope);

typedef struct {
  gchar           *id;         /* matches AccDiagDef.id                  */
  AccDiagCategory  category;
  AccDiagKind      kind;
  gchar           *title;      /* what was checked                       */
  AccDiagStatus    status;
  gchar           *observed;   /* what was detected, with units          */
  gchar           *why;        /* why it has this status                 */
  gchar           *detail;     /* data source, e.g. "/proc/meminfo"      */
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

  /* the graphics verdict, when the graphics scope ran */
  gchar     *gpu_mode;         /* "Hybrid", "Integrated", ... or ""      */
  gchar     *gpu_evidence;     /* how the mode was determined            */
} AccDiagReport;

/* Run the requested scopes. Never NULL; an empty scope runs everything. */
AccDiagReport *acc_diag_run     (guint scope);
/* Run one registered entry by id (NULL when the id is unknown). */
AccDiagReport *acc_diag_run_one (const gchar *id);

/* Same run, with a callback after each entry. The callback runs on the
 * calling thread (for the UI: a worker), so it must not touch widgets and
 * must copy what it needs: the result belongs to the report. */
typedef void (*AccDiagProgressFunc) (const AccDiagResult *r,
                                     guint done, guint total,
                                     gpointer user_data);
AccDiagReport *acc_diag_run_with (guint scope, AccDiagProgressFunc cb,
                                  gpointer user_data);

void           acc_diag_report_free (AccDiagReport *r);

/* Copy one result (the UI keeps its own copy of a result that arrives from
 * a worker thread), and free such a copy. */
AccDiagResult *acc_diag_result_copy (const AccDiagResult *r);
void           acc_diag_result_free (AccDiagResult *r);

const gchar *acc_diag_status_id    (AccDiagStatus s);  /* "healthy", ... */
const gchar *acc_diag_status_label (AccDiagStatus s);  /* English label  */
const gchar *acc_diag_kind_id      (AccDiagKind k);    /* "check", "fact"*/
const gchar *acc_diag_category_id  (AccDiagCategory c);
const gchar *acc_diag_category_label (AccDiagCategory c);

/* How many results have this status. The plain form counts CHECKS only,
 * so a readable fact never looks like a passing test. */
guint acc_diag_count      (const AccDiagReport *r, AccDiagStatus s);
guint acc_diag_count_kind (const AccDiagReport *r, AccDiagStatus s,
                           AccDiagKind k);
/* Every result with this status, whatever its kind. */
guint acc_diag_count_all  (const AccDiagReport *r, AccDiagStatus s);

/* One line such as "24 checks: 21 healthy, 1 attention, 0 problem,
 * 2 not tested · 22 readings". */
gchar *acc_diag_summary (const AccDiagReport *r);
/* The four counts over checks only, ready for a compact UI row. */
gchar *acc_diag_summary_short (const AccDiagReport *r);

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

/* ---- pure helpers (unit-tested; no hardware, no files) ------------------ */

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

/* Memory in use: <85 healthy, <95 attention, else problem. -1 unknown. */
AccDiagStatus acc_diag_classify_memory_used (gdouble pct);

/* Charge cycles: <500 healthy, <800 attention, else attention too (a high
 * count is wear, not a fault). -1 (not reported) is NOT_TESTED. */
AccDiagStatus acc_diag_classify_cycles (gint cycles);

/* A fan reading is healthy when it exists. 0 RPM is normal at low load;
 * it is only worth attention when the CPU is already hot. */
AccDiagStatus acc_diag_classify_fan (gboolean readable, gint rpm,
                                     gdouble cpu_c);

/* Secure Boot EFI variable: 4 attribute bytes + 1 value byte.
 * Returns 1 enabled, 0 disabled, -1 unreadable/absent/invalid. */
gint acc_diag_decode_secure_boot (const guint8 *data, gsize len);

/* Kernel taint to a status, with a human explanation in *text (caller
 * frees). Proprietary drivers alone are expected; an unsigned module with
 * Secure Boot on is the combination that matters. */
AccDiagStatus acc_diag_classify_taint (gint taint, gboolean secure_boot,
                                       gchar **text);

/* SMART JSON, parsed without a JSON library: the keys read here are unique
 * in the NVMe log. Returns FALSE when the text is empty, not smartctl
 * output, or reports a permission problem, so the caller can say
 * "Not Tested" instead of inventing a pass or a failure. */
typedef struct {
  gboolean passed;
  gdouble  critical_warning;
  gdouble  percentage_used;
  gdouble  temperature_c;
  gdouble  media_errors;
  gdouble  available_spare;
} AccSmartInfo;

gboolean      acc_diag_smart_parse (const gchar *json, AccSmartInfo *out);
AccDiagStatus acc_diag_classify_smart (const AccSmartInfo *s,
                                       gchar **observed, gchar **why);

G_END_DECLS
#endif
