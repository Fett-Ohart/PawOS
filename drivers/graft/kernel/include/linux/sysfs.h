/* We build without CONFIG_SYSFS. Linux then turns the helper that writes a file's text into an empty shell, and every sensor of every card
 * would answer with nothing. Overpaw reads these texts through kernel/door.c, so here the helper writes again (kernel/extras.c). */
#include_next <linux/sysfs.h>
#ifndef _GRAFT_SYSFS
#define _GRAFT_SYSFS
__printf(2, 3) int graft_sysfs_emit(char *buf, const char *fmt, ...);
__printf(3, 4) int graft_sysfs_emit_at(char *buf, int at, const char *fmt, ...);
#define sysfs_emit graft_sysfs_emit
#define sysfs_emit_at graft_sysfs_emit_at
#endif
