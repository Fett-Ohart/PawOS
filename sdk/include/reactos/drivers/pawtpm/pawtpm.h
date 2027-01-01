/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the TPM driver, acpi.sys and tbs.dll agree on
 */

#pragma once

/*
 * Asked of the TPM's ACPI device by pawtpm.sys, IRP_MJ_INTERNAL_DEVICE_CONTROL only.
 * TABLE: out is the PC's "TPM2" table as it is.
 * START: tells the firmware that a command (or a cancel) is waiting, for TPMs that want it that way.
 */
#define IOCTL_PAWACPI_TPM_TABLE CTL_CODE(FILE_DEVICE_ACPI, 0xA11, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PAWACPI_TPM_START CTL_CODE(FILE_DEVICE_ACPI, 0xA12, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* \\.\PawTpm, for tbs.dll. Other programs should ask tbs.dll. */
#define PAWTPM_PATH             L"\\\\.\\PawTpm"
#define PAWTPM_MAX_COMMAND      4096

#define PAWTPM_CODE(Number)     CTL_CODE(FILE_DEVICE_UNKNOWN, Number, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define IOCTL_PAWTPM_INFO       PAWTPM_CODE(0xA20)  /* out: PAWTPM_INFO */
#define IOCTL_PAWTPM_SUBMIT     PAWTPM_CODE(0xA21)  /* in: a TPM 2.0 command, out: the TPM's answer */
#define IOCTL_PAWTPM_CANCEL     PAWTPM_CODE(0xA22)  /* stops what this same handle has the TPM doing */

typedef struct _PAWTPM_INFO
{
    ULONG Version;              /* 2 for TPM 2.0 */
    ULONG StartMethod;          /* as in the "TPM2" table: 6 registers, 7 command buffer, 2 and 8 with the firmware */
    ULONG Firmware[2];
    CHAR  Maker[8];             /* "AMD", "INTC", "IFX", ... */
} PAWTPM_INFO, *PPAWTPM_INFO;
