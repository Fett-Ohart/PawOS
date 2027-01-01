
#pragma once

#define TAG_GDEV 'gdev'

extern HSEMAPHORE ghsemMonitorDevices;

VOID
NTAPI
PDEVOBJ_vRefreshModeList(
    PPDEVOBJ ppdev);

VOID
APIENTRY
EngFileWrite(
    _In_ PFILE_OBJECT pFileObject,
    _In_reads_(nLength) PVOID lpBuffer,
    _In_ SIZE_T nLength,
    _Out_ PSIZE_T lpBytesWritten);

BOOL
NTAPI
EngpRefreshModeList(
    _Inout_ PGRAPHICS_DEVICE pGraphicsDevice);

NTSTATUS
NTAPI
EngpUpdateMonitorDevices(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice);

PGRAPHICS_DEVICE
NTAPI
EngpFindGraphicsDevice(
    _In_opt_ PUNICODE_STRING pustrDevice,
    _In_ ULONG iDevNum);

PGRAPHICS_DEVICE
NTAPI
EngpRegisterGraphicsDevice(
    _In_ PUNICODE_STRING pustrDeviceName,
    _In_ PUNICODE_STRING pustrDiplayDrivers,
    _In_ PUNICODE_STRING pustrDescription);

NTSTATUS
EngpUpdateGraphicsDeviceList(VOID);

/* Read configuration of a graphics card from registry:
 * - pGraphicsDevice: instance of the graphics card
 * - pdm: on output, contains the values read in registry
 * Return value: a STATUS_* value
 * Assume that pdm has already been zero-filled.
 * Note that dmFields is not updated. */
NTSTATUS
EngpGetDisplayDriverParameters(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice,
    _Out_ PDEVMODEW pdm);

/* Read acceleration level of a graphics card from registry
 * - pGraphicsDevice: instance of the graphics card
 * - Return value: acceleration level stored in registry */
DWORD
EngpGetDisplayDriverAccelerationLevel(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice);

VOID
EngpGetDisplayAttachment(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice,
    _Out_ PBOOL pbAttach,
    _Out_ PBOOL pbPosition,
    _Out_ PPOINTL pptl);

VOID
EngpSetDisplayAttachment(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice,
    _In_ BOOL bAttach,
    _In_ POINTL ptl);

VOID
EngpUpdateDisplayFlags(
    _In_ struct _MDEVOBJ *pmdev);

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitDeviceImpl(VOID);

