/*
 * PROJECT:     PawOS
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     What acpi.sys, the I2C controller driver and the I2C HID driver agree on
 *
 * All of these are IRP_MJ_INTERNAL_DEVICE_CONTROL, so only drivers can send them.
 */

#pragma once

/*
 * Asked of an ACPI device: where on which I2C bus are you?
 * Answered by acpi.sys from _CRS and, for the HID descriptor register, _DSM.
 */
#define IOCTL_PAWACPI_I2C_CONNECTION \
    CTL_CODE(FILE_DEVICE_ACPI, 0xA01, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _PAWACPI_I2C_CONNECTION
{
    PDEVICE_OBJECT Controller;      /* referenced, the caller lets go of it */
    ULONG          Speed;           /* Hz */
    USHORT         Address;
    USHORT         HidDescriptor;   /* register */
    BOOLEAN        TenBit;
    BOOLEAN        HasHidDescriptor;

    /* The line the device pulls while it has something to say, if its level can be read */
    BOOLEAN        LineLow;         /* pulled means low */
    ULONG          LineMask;        /* bit of the level, 0 if there is no such line */
    ULONGLONG      LineRegister;    /* physical address, 32 bits wide */
} PAWACPI_I2C_CONNECTION, *PPAWACPI_I2C_CONNECTION;

/*
 * Asked of an I2C controller: an optional write, then an optional read, in one go.
 * Parameters.DeviceIoControl.Type3InputBuffer is the PPAWI2C_TRANSFER. PASSIVE_LEVEL.
 */
#define IOCTL_PAWI2C_TRANSFER \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA02, METHOD_NEITHER, FILE_ANY_ACCESS)

/* Nobody is in a hurry: give the processor away while the bytes travel */
#define PAWI2C_RELAXED  0x1

typedef struct _PAWI2C_TRANSFER
{
    ULONG   Flags;
    ULONG   Speed;
    USHORT  Address;
    BOOLEAN TenBit;
    ULONG   WriteLength;
    ULONG   ReadLength;
    PUCHAR  WriteBuffer;
    PUCHAR  ReadBuffer;
} PAWI2C_TRANSFER, *PPAWI2C_TRANSFER;
