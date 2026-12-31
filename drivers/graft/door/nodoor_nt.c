/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     For drivers that programs don't open themselves (network cards): no door, and no files to share
 */
#include <ntifs.h>
#include <graft/host.h>

size_t host_copy_user(void *to, const void *from, size_t n, int to_user) { return n; } /* no program ever gives us memory */
int host_thread_dying(void) { return PsIsThreadTerminating(PsGetCurrentThread()); }
int host_file_new(void) { return -38; } /* Linux's "not here" */
int host_file_give(int Handle, void *Linux) { return -38; }
void host_file_drop(int Handle) { }
void *host_file_get(int Handle) { return NULL; }
