/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     For drivers that aren't graphics cards: nothing behind the graphics door (kernel/door.c is left out)
 */

#include <ntifs.h>
#include <graft/host.h>

int kpi_door_info(int card, struct pawdoor_info *out) { return -38; }
int kpi_card_read(int card, const char *name, char *buf, int size, h_u32 pid, const char *program) { return -38; }
int kpi_card_write(int card, const char *name, const char *text, int at_start, h_u32 pid, const char *program) { return -38; }
int kpi_light(int level) { return -38; }
int kpi_door_open(int card, int card_node, h_u32 pid, const char *name, void **door) { return -38; }
long long kpi_door_ioctl(void *door, h_u32 request, h_u64 argument, h_u32 pid, const char *name) { return -38; }
int kpi_door_map(void *door, h_u64 offset, h_u64 size, h_u32 pid, const char *name, struct kpi_map *out) { return -38; }
void kpi_door_unmap(struct kpi_map *map) { }
void kpi_door_close(void *door) { }
void kpi_door_end(void) { }
long long kpi_file_ioctl(void *file, h_u32 request, h_u64 argument, h_u32 pid, const char *name) { return -38; }
h_i64 kpi_file_size(void *file) { return -38; }
int kpi_file_wait(void *file, int write, h_i64 ns, h_u32 pid, const char *name) { return -38; }
int kpi_file_map(void *file, h_u64 offset, h_u64 size, h_u32 pid, const char *name, struct kpi_map *out) { return -38; }
