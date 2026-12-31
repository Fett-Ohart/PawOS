/* SPDX-License-Identifier: GPL-2.0-only */
/* core/guard_nt.c: a driver that takes PawOS down steps aside by itself. For NT's side only */
#pragma once
int  host_guard_open(void *registry_path, int never_met_a_chip); /* in DriverEntry. 0: don't start. Otherwise host_guard_close() must follow */
void host_guard_busy(int now);  /* 1 before a card is touched, 0 after */
void host_guard_shutdown(void); /* any level */
void host_guard_close(void);
