/* diag/diagreport.cpp - the ASUSCraft PC Health PDF
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Cairo's PDF surface and Pango are already dependencies of GTK, so the
 * report is generated fully offline with no new library. It prints the
 * measured values, never a score, and never a serial number.
 */
#include "diag.h"

#include <cairo.h>
#include <cairo-pdf.h>
#include <pango/pangocairo.h>

#include <string.h>

#define PAGE_W   595.0   /* A4, points */
#define PAGE_H   842.0
#define MARGIN    48.0
#define CONTENT_W (PAGE_W - 2 * MARGIN)
#define FOOT_Y   (PAGE_H - 26.0)
#define BOTTOM_Y (PAGE_H - 54.0)

#define COL_TEXT    "#101828"
#define COL_SECOND  "#667085"
#define COL_BORDER  "#E5E8EE"
#define COL_ACCENT  "#006CE1"
#define COL_ACC_SOFT "#E8F1FD"

typedef struct {
  cairo_t *cr;
  gdouble  y;
  gint     page;
} Pdf;

/* ------------------------------------------------------------- helpers -- */

static void
set_color (cairo_t *cr, const gchar *hex)
{
  gint r = 0, g = 0, b = 0;
  if (hex && strlen (hex) == 7 && hex[0] == '#')
    {
      gchar *s = g_strdup (hex + 1);
      r = (gint) g_ascii_strtoll (s, NULL, 16) >> 16 & 0xff;
      g = ((gint) g_ascii_strtoll (s, NULL, 16) >> 8) & 0xff;
      b = (gint) g_ascii_strtoll (s, NULL, 16) & 0xff;
      g_free (s);
    }
  cairo_set_source_rgb (cr, r / 255.0, g / 255.0, b / 255.0);
}

static PangoLayout *
make_layout (cairo_t *cr, const gchar *text, gdouble size,
             PangoWeight weight, gdouble width, PangoWrapMode wrap)
{
  PangoLayout *l = pango_cairo_create_layout (cr);
  PangoFontDescription *fd = pango_font_description_new ();
  pango_font_description_set_family (fd, "Sans");
  pango_font_description_set_absolute_size (fd, size * PANGO_SCALE);
  pango_font_description_set_weight (fd, weight);
  pango_layout_set_font_description (l, fd);
  pango_font_description_free (fd);
  pango_layout_set_width (l, (int) (width * PANGO_SCALE));
  pango_layout_set_wrap (l, wrap);
  pango_layout_set_ellipsize (l, PANGO_ELLIPSIZE_NONE);
  pango_layout_set_text (l, text ? text : "", -1);
  return l;
}

/* Draw wrapped text at x,y; returns the height it used. */
static gdouble
text (cairo_t *cr, gdouble x, gdouble y, const gchar *s, gdouble size,
      PangoWeight weight, const gchar *color, gdouble width)
{
  if (!s || !*s)
    return 0;
  PangoLayout *l = make_layout (cr, s, size, weight, width,
                               PANGO_WRAP_WORD_CHAR);
  gint w = 0, h = 0;
  pango_layout_get_pixel_size (l, &w, &h);
  cairo_save (cr);
  set_color (cr, color);
  cairo_move_to (cr, x, y);
  pango_cairo_show_layout (cr, l);
  cairo_restore (cr);
  g_object_unref (l);
  return h;
}

static void
rounded_rect (cairo_t *cr, gdouble x, gdouble y, gdouble w, gdouble h,
              gdouble r)
{
  cairo_new_sub_path (cr);
  cairo_arc (cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc (cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc (cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc (cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path (cr);
}

static const gchar *
status_color (AccDiagStatus s)
{
  switch (s)
    {
    case ACC_DIAG_HEALTHY:   return "#0F7B3A";
    case ACC_DIAG_ATTENTION: return "#9A5B00";
    case ACC_DIAG_PROBLEM:   return "#C42B1C";
    default:                return "#667085";
    }
}

static const gchar *
status_soft (AccDiagStatus s)
{
  switch (s)
    {
    case ACC_DIAG_HEALTHY:   return "#E7F6EC";
    case ACC_DIAG_ATTENTION: return "#FFF3DC";
    case ACC_DIAG_PROBLEM:   return "#FDECEA";
    default:                return "#F3F5F8";
    }
}

/* the little coloured status chip */
static gdouble
chip (cairo_t *cr, gdouble x, gdouble y, AccDiagStatus s)
{
  const gchar *label = acc_diag_status_label (s);
  PangoLayout *l = make_layout (cr, label, 7.6, PANGO_WEIGHT_BOLD, 200,
                                PANGO_WRAP_WORD);
  gint w = 0, h = 0;
  pango_layout_get_pixel_size (l, &w, &h);
  gdouble cw = w + 14, ch = 15;
  cairo_save (cr);
  set_color (cr, status_soft (s));
  rounded_rect (cr, x, y, cw, ch, 7.5);
  cairo_fill (cr);
  set_color (cr, status_color (s));
  cairo_move_to (cr, x + 7, y + 3.5);
  pango_cairo_show_layout (cr, l);
  cairo_restore (cr);
  g_object_unref (l);
  return cw;
}

/* --------------------------------------------------------------- pages -- */

static void
footer (Pdf *p)
{
  cairo_t *cr = p->cr;
  cairo_save (cr);
  set_color (cr, COL_BORDER);
  cairo_set_line_width (cr, 0.7);
  cairo_move_to (cr, MARGIN, FOOT_Y - 8);
  cairo_line_to (cr, PAGE_W - MARGIN, FOOT_Y - 8);
  cairo_stroke (cr);
  char buf[32];
  g_snprintf (buf, sizeof buf, "%d", p->page);
  PangoLayout *l = make_layout (cr, "ASUSCraft  ·  PC Health report", 7.5,
                                PANGO_WEIGHT_NORMAL, 260, PANGO_WRAP_WORD);
  set_color (cr, COL_SECOND);
  cairo_move_to (cr, MARGIN, FOOT_Y - 2);
  pango_cairo_show_layout (cr, l);
  g_object_unref (l);
  l = make_layout (cr, buf, 7.5, PANGO_WEIGHT_BOLD, 40, PANGO_WRAP_WORD);
  cairo_move_to (cr, PAGE_W - MARGIN - 10, FOOT_Y - 2);
  pango_cairo_show_layout (cr, l);
  g_object_unref (l);
  cairo_restore (cr);
}

static void
new_page (Pdf *p)
{
  p->page++;
  p->y = MARGIN;
  if (p->page > 1)
    {
      /* a quiet continuation header */
      p->y += text (p->cr, MARGIN, p->y, "ASUSCraft PC Health report",
                    12, PANGO_WEIGHT_BOLD, COL_ACCENT, CONTENT_W);
      p->y += 8;
    }
}

static void
break_page (Pdf *p)
{
  footer (p);
  cairo_show_page (p->cr);
  new_page (p);
}

/* Keep a block of h points together on one page. */
static void
need (Pdf *p, gdouble h)
{
  if (p->y + h > BOTTOM_Y)
    break_page (p);
}

/* --------------------------------------------------------------- blocks -- */

static void
identity (Pdf *p, const AccDiagReport *r)
{
  cairo_t *cr = p->cr;
  gdouble y = p->y;

  /* brand + title */
  cairo_save (cr);
  set_color (cr, COL_ACCENT);
  rounded_rect (cr, MARGIN, y + 1, 4, 34, 2);
  cairo_fill (cr);
  cairo_restore (cr);
  text (cr, MARGIN + 14, y, "ASUSCraft", 22, PANGO_WEIGHT_BOLD, COL_ACCENT,
        CONTENT_W - 14);
  text (cr, MARGIN + 14, y + 27, "PC Health report", 11.5,
        PANGO_WEIGHT_NORMAL, COL_SECOND, CONTENT_W - 14);
  if (r->stamp)
    {
      gint w = 0, h = 0;
      PangoLayout *l = make_layout (cr, r->stamp, 8, PANGO_WEIGHT_NORMAL, 200,
                                    PANGO_WRAP_WORD);
      pango_layout_get_pixel_size (l, &w, &h);
      text (cr, PAGE_W - MARGIN - w, y + 2, r->stamp, 8, PANGO_WEIGHT_NORMAL,
            COL_SECOND, 200);
      g_object_unref (l);
    }
  y += 44;

  cairo_save (cr);
  set_color (cr, COL_BORDER);
  cairo_set_line_width (cr, 0.8);
  cairo_move_to (cr, MARGIN, y);
  cairo_line_to (cr, PAGE_W - MARGIN, y);
  cairo_stroke (cr);
  cairo_restore (cr);
  y += 12;

  /* the machine: model / vendor / BIOS / OS / kernel / CPU / RAM.
   * Deliberately no serial number or other unique identifier. */
  gchar *cpu = NULL;
  if (r->cpu && r->threads > 0)
    cpu = g_strdup_printf ("%s (%d threads)", r->cpu, r->threads);
  else
    cpu = g_strdup (r->cpu ? r->cpu : "unknown");
  gchar *ram = r->ram_gb > 0 ? g_strdup_printf ("%.1f GB", r->ram_gb)
                            : g_strdup ("unknown");

  const gchar *k[7] = { "Computer", "Vendor", "BIOS", "Operating system",
                        "Kernel", "Processor", "Memory" };
  gchar *v[7] = {
    (gchar *) (r->host_model ? r->host_model : "unknown"),
    (gchar *) (r->host_vendor ? r->host_vendor : "unknown"),
    (gchar *) (r->host_bios ? r->host_bios : "unknown"),
    (gchar *) (r->os ? r->os : "unknown"),
    (gchar *) (r->kernel ? r->kernel : "unknown"),
    cpu, ram
  };
  for (int i = 0; i < 7; i++)
    {
      text (cr, MARGIN, y, k[i], 8.2, PANGO_WEIGHT_BOLD, COL_SECOND, 82);
      gdouble h = text (cr, MARGIN + 86, y, v[i], 8.6, PANGO_WEIGHT_NORMAL,
                        COL_TEXT, CONTENT_W - 86);
      y += MAX (h, 11) + 2.5;
    }
  g_free (cpu);
  g_free (ram);

  y += 8;
  p->y = y;
}

static void
summary_strip (Pdf *p, const AccDiagReport *r)
{
  cairo_t *cr = p->cr;
  const AccDiagStatus order[4] = { ACC_DIAG_HEALTHY, ACC_DIAG_ATTENTION,
                                   ACC_DIAG_PROBLEM, ACC_DIAG_NOT_TESTED };
  gdouble w = (CONTENT_W - 3 * 8) / 4;
  gdouble h = 44;
  need (p, h + 14);
  for (int i = 0; i < 4; i++)
    {
      gdouble x = MARGIN + i * (w + 8);
      cairo_save (cr);
      set_color (cr, status_soft (order[i]));
      rounded_rect (cr, x, p->y, w, h, 8);
      cairo_fill (cr);
      cairo_restore (cr);
      gchar *num = g_strdup_printf ("%u", acc_diag_count (r, order[i]));
      text (cr, x + 10, p->y + 6, num, 16, PANGO_WEIGHT_BOLD,
            status_color (order[i]), w - 20);
      text (cr, x + 10, p->y + 28, acc_diag_status_label (order[i]), 7.6,
            PANGO_WEIGHT_BOLD, status_color (order[i]), w - 20);
      g_free (num);
    }
  p->y += h + 14;
}

static void
section_title (Pdf *p, const gchar *title)
{
  need (p, 34);
  text (p->cr, MARGIN, p->y, title, 11.5, PANGO_WEIGHT_BOLD, COL_TEXT,
        CONTENT_W);
  p->y += 18;
  cairo_save (p->cr);
  set_color (p->cr, COL_BORDER);
  cairo_set_line_width (p->cr, 0.7);
  cairo_move_to (p->cr, MARGIN, p->y - 6);
  cairo_line_to (p->cr, PAGE_W - MARGIN, p->y - 6);
  cairo_stroke (p->cr);
  cairo_restore (p->cr);
}

static void
result_block (Pdf *p, const AccDiagResult *x)
{
  cairo_t *cr = p->cr;
  /* estimate: title + up to three wrapped lines */
  need (p, 46);
  gdouble y = p->y;
  gdouble chip_w = chip (cr, MARGIN, y, x->status);

  gdouble tx = MARGIN + chip_w + 8;
  gdouble tw = CONTENT_W - (tx - MARGIN);
  gdouble h = text (cr, tx, y, x->title, 9.4, PANGO_WEIGHT_BOLD, COL_TEXT, tw);
  y += MAX (h, 14) + 1;

  if (x->observed && *x->observed)
    y += text (cr, MARGIN, y, x->observed, 8.4, PANGO_WEIGHT_NORMAL, COL_TEXT,
               CONTENT_W) + 1.5;
  if (x->detail && *x->detail)
    y += text (cr, MARGIN, y, x->detail, 7.6, PANGO_WEIGHT_NORMAL, COL_SECOND,
               CONTENT_W) + 1.5;
  if (x->action && *x->action)
    y += text (cr, MARGIN, y, x->action, 7.8, PANGO_WEIGHT_BOLD, COL_ACCENT,
               CONTENT_W) + 1.5;

  p->y = y + 7;
  cairo_save (cr);
  set_color (cr, COL_BORDER);
  cairo_set_line_width (cr, 0.5);
  cairo_move_to (cr, MARGIN, p->y - 3.5);
  cairo_line_to (cr, PAGE_W - MARGIN, p->y - 3.5);
  cairo_stroke (cr);
  cairo_restore (cr);
}

static void
recommendations (Pdf *p, const AccDiagReport *r)
{
  gboolean any = FALSE;
  for (guint i = 0; i < r->results->len; i++)
    {
      const AccDiagResult *x =
        (const AccDiagResult *) g_ptr_array_index (r->results, i);
      if (x->action && *x->action)
        any = TRUE;
    }

  need (p, 60);
  section_title (p, "Warnings and recommendations");
  if (!any)
    {
      p->y += text (p->cr, MARGIN, p->y, "No check reported an action to take.",
                    8.6, PANGO_WEIGHT_NORMAL, COL_SECOND, CONTENT_W) + 6;
      return;
    }
  for (guint i = 0; i < r->results->len; i++)
    {
      const AccDiagResult *x =
        (const AccDiagResult *) g_ptr_array_index (r->results, i);
      if (!x->action || !*x->action)
        continue;
      need (p, 26);
      gchar *line = g_strdup_printf ("%s: %s", x->title, x->action);
      p->y += text (p->cr, MARGIN, p->y, line, 8.2, PANGO_WEIGHT_NORMAL,
                    x->status == ACC_DIAG_PROBLEM ? status_color (x->status)
                                                 : COL_TEXT, CONTENT_W) + 4;
      g_free (line);
    }
}

static void
coverage (Pdf *p, const AccDiagReport *r)
{
  struct { guint bit; const gchar *name; } scopes[] = {
    { ACC_DIAG_QUICK, "quick system scan" },
    { ACC_DIAG_HARDWARE, "full hardware scan" },
    { ACC_DIAG_BATTERY, "battery scan" },
    { ACC_DIAG_GRAPHICS, "graphics scan" },
    { ACC_DIAG_STORAGE, "storage scan" },
    { ACC_DIAG_SECURITY, "security scan" },
  };
  GString *ran = g_string_new (NULL);
  GString *skipped = g_string_new (NULL);
  for (guint i = 0; i < G_N_ELEMENTS (scopes); i++)
    {
      GString *dst = (r->scope & scopes[i].bit) ? ran : skipped;
      if (dst->len)
        g_string_append (dst, ", ");
      g_string_append (dst, scopes[i].name);
    }
  need (p, 44);
  section_title (p, "Tests that were skipped or unsupported");
  gchar *l1 = skipped->len
    ? g_strdup_printf ("Scopes not requested: %s.", skipped->str)
    : g_strdup ("Every scope was requested.");
  p->y += text (p->cr, MARGIN, p->y, l1, 8.2, PANGO_WEIGHT_NORMAL, COL_SECOND,
                CONTENT_W) + 2;
  g_free (l1);
  gchar *l2 = ran->len ? g_strdup_printf ("Scopes run: %s.", ran->str)
                       : g_strdup ("No scope ran.");
  p->y += text (p->cr, MARGIN, p->y, l2, 8.2, PANGO_WEIGHT_NORMAL, COL_SECOND,
                CONTENT_W) + 2;
  g_free (l2);
  guint nt = acc_diag_count (r, ACC_DIAG_NOT_TESTED);
  gchar *line = g_strdup_printf
    ("%u individual check(s) are Not Tested: the hardware or the tool does "
     "not expose them on this machine. They are listed above with the reason "
     "and are not counted as healthy.", nt);
  p->y += text (p->cr, MARGIN, p->y, line, 8.2, PANGO_WEIGHT_NORMAL,
                COL_SECOND, CONTENT_W) + 2;
  g_free (line);
  g_string_free (ran, TRUE);
  g_string_free (skipped, TRUE);
}

/* ---------------------------------------------------------------- save -- */

gboolean
acc_diag_pdf_save (const AccDiagReport *r, const gchar *path, gchar **err)
{
  if (err)
    *err = NULL;
  if (!r || !path || !*path)
    {
      if (err)
        *err = g_strdup ("no report or no destination");
      return FALSE;
    }

  cairo_surface_t *surface = cairo_pdf_surface_create (path, PAGE_W, PAGE_H);
  cairo_t *cr = cairo_create (surface);
  if (cairo_surface_status (surface) != CAIRO_STATUS_SUCCESS
      || cairo_status (cr) != CAIRO_STATUS_SUCCESS)
    {
      if (err)
        *err = g_strdup (cairo_status_to_string (cairo_status (cr)));
      cairo_destroy (cr);
      cairo_surface_destroy (surface);
      return FALSE;
    }

  Pdf p = { cr, MARGIN, 0 };
  new_page (&p);
  identity (&p, r);
  summary_strip (&p, r);

  for (guint cat = 0; cat < ACC_DIAG_CAT_COUNT; cat++)
    {
      gboolean has = FALSE;
      for (guint i = 0; i < r->results->len && !has; i++)
        {
          const AccDiagResult *x =
            (const AccDiagResult *) g_ptr_array_index (r->results, i);
          has = x->category == (AccDiagCategory) cat;
        }
      if (!has)
        continue;
      need (&p, 50);
      section_title (&p, acc_diag_category_label ((AccDiagCategory) cat));
      for (guint i = 0; i < r->results->len; i++)
        {
          const AccDiagResult *x =
            (const AccDiagResult *) g_ptr_array_index (r->results, i);
          if (x->category == (AccDiagCategory) cat)
            result_block (&p, x);
        }
      p.y += 6;
    }

  recommendations (&p, r);
  coverage (&p, r);
  footer (&p);
  cairo_show_page (cr);

  cairo_status_t st = cairo_status (cr);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  if (st != CAIRO_STATUS_SUCCESS)
    {
      if (err)
        *err = g_strdup (cairo_status_to_string (st));
      return FALSE;
    }
  return TRUE;
}
