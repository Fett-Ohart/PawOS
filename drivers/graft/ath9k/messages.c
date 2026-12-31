// SPDX-License-Identifier: GPL-2.0-only
/* Linux's ath9k asks for the wire unless told otherwise. PawOS prefers messages: which wire a card has is hard to know on a real
 * PC. If it has to be the wire after all, the driver notices by itself (pci_alloc_irq_vectors). */
#include <linux/init.h>
extern int ath9k_use_msi;
static int __init messages_first(void) { ath9k_use_msi = 1; return 0; }
core_initcall(messages_first);
