// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     brcmfmac asks for both of its buses by name. This driver is for USB only
 */
#include <linux/types.h>

int brcmf_pcie_register(void);
void brcmf_pcie_exit(void);
int brcmf_pcie_register(void) { return 0; }
void brcmf_pcie_exit(void) { }
