// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     brcmfmac asks for both of its buses by name. This driver is for PCI Express only
 */
#include <linux/types.h>

int brcmf_usb_register(void);
void brcmf_usb_exit(void);
int brcmf_usb_register(void) { return 0; }
void brcmf_usb_exit(void) { }
