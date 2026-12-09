/* probe/cpuinfo.h - CPU identity, topology and live frequency (read-only)
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ACC_CPUINFO_H
#define ACC_CPUINFO_H
#include <glib.h>

G_BEGIN_DECLS

typedef struct
{
  gchar   model[160];
  gint    logical;        /* logical processors                     */
  gint    cores;          /* physical cores from topology           */
  gdouble freq_cur_mhz;   /* average scaling_cur_freq, -1 unknown    */
  gdouble freq_max_mhz;   /* highest cpuinfo_max_freq, -1 unknown    */
  gchar   governor[32];
  gdouble temp_c;         /* package temperature, -1 unknown        */
} CpuInfo;

void cpuinfo_read (CpuInfo *out);
void cpuinfo_invalidate (void);

G_END_DECLS
#endif
