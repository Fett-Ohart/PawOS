/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          Video initialization and display settings
 * FILE:             win32ss/user/ntuser/display.c
 * PROGRAMER:        Timo Kreuzer (timo.kreuzer@reactos.org)
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserDisplay);

BOOL gbBaseVideo = FALSE;
static PPROCESSINFO gpFullscreen = NULL;

static const PWCHAR KEY_VIDEO = L"\\Registry\\Machine\\HARDWARE\\DEVICEMAP\\VIDEO";

VOID
RegWriteDisplaySettings(HKEY hkey, PDEVMODEW pdm)
{
    RegWriteDWORD(hkey, L"DefaultSettings.BitsPerPel", pdm->dmBitsPerPel);
    RegWriteDWORD(hkey, L"DefaultSettings.XResolution", pdm->dmPelsWidth);
    RegWriteDWORD(hkey, L"DefaultSettings.YResolution", pdm->dmPelsHeight);
    RegWriteDWORD(hkey, L"DefaultSettings.Flags", pdm->dmDisplayFlags);
    RegWriteDWORD(hkey, L"DefaultSettings.VRefresh", pdm->dmDisplayFrequency);
    RegWriteDWORD(hkey, L"DefaultSettings.XPanning", pdm->dmPanningWidth);
    RegWriteDWORD(hkey, L"DefaultSettings.YPanning", pdm->dmPanningHeight);
    RegWriteDWORD(hkey, L"DefaultSettings.Orientation", pdm->dmDisplayOrientation);
    RegWriteDWORD(hkey, L"DefaultSettings.FixedOutput", pdm->dmDisplayFixedOutput);
    /* The place on the desktop: see EngpSetDisplayAttachment */
}

VOID
RegReadDisplaySettings(HKEY hkey, PDEVMODEW pdm)
{
    DWORD dwValue;

    /* Zero out the structure */
    RtlZeroMemory(pdm, sizeof(DEVMODEW));

/* Helper macro */
#define READ(field, str, flag) \
    if (RegReadDWORD(hkey, L##str, &dwValue)) \
    { \
        pdm->field = dwValue; \
        pdm->dmFields |= flag; \
    }

    /* Read all present settings */
    READ(dmBitsPerPel, "DefaultSettings.BitsPerPel", DM_BITSPERPEL);
    READ(dmPelsWidth, "DefaultSettings.XResolution", DM_PELSWIDTH);
    READ(dmPelsHeight, "DefaultSettings.YResolution", DM_PELSHEIGHT);
    READ(dmDisplayFlags, "DefaultSettings.Flags", DM_DISPLAYFLAGS);
    READ(dmDisplayFrequency, "DefaultSettings.VRefresh", DM_DISPLAYFREQUENCY);
    READ(dmPanningWidth, "DefaultSettings.XPanning", DM_PANNINGWIDTH);
    READ(dmPanningHeight, "DefaultSettings.YPanning", DM_PANNINGHEIGHT);
    READ(dmDisplayOrientation, "DefaultSettings.Orientation", DM_DISPLAYORIENTATION);
    READ(dmDisplayFixedOutput, "DefaultSettings.FixedOutput", DM_DISPLAYFIXEDOUTPUT);

    /* Without "Attach.ToDesktop" the position is only a leftover, see EngpGetDisplayAttachment */
    if (RegReadDWORD(hkey, L"Attach.ToDesktop", &dwValue) && dwValue)
    {
        READ(dmPosition.x, "Attach.RelativeX", DM_POSITION);
        READ(dmPosition.y, "Attach.RelativeY", DM_POSITION);
    }
}

PGRAPHICS_DEVICE
NTAPI
InitDisplayDriver(
    IN PWSTR pwszDeviceName,
    IN PWSTR pwszRegKey)
{
    PGRAPHICS_DEVICE pGraphicsDevice;
    UNICODE_STRING ustrDeviceName, ustrDisplayDrivers, ustrDescription;
    NTSTATUS Status;
    WCHAR awcBuffer[128];
    ULONG cbSize;
    HKEY hkey;
    DWORD dwVga;

    TRACE("InitDisplayDriver(%S, %S);\n",
          pwszDeviceName, pwszRegKey);

    /* Open the driver's registry key */
    Status = RegOpenKey(pwszRegKey, &hkey);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to open registry key: %ls\n", pwszRegKey);
        return NULL;
    }

    /* Query the diplay drivers */
    cbSize = sizeof(awcBuffer) - 10;
    Status = RegQueryValue(hkey,
                           L"InstalledDisplayDrivers",
                           REG_MULTI_SZ,
                           awcBuffer,
                           &cbSize);
    if (!NT_SUCCESS(Status))
    {
        ERR("Didn't find 'InstalledDisplayDrivers', status = 0x%lx\n", Status);
        ZwClose(hkey);
        return NULL;
    }

    /* Initialize the UNICODE_STRING */
    ustrDisplayDrivers.Buffer = awcBuffer;
    ustrDisplayDrivers.MaximumLength = (USHORT)cbSize;
    ustrDisplayDrivers.Length = (USHORT)cbSize;

    /* Set Buffer for description and size of remaining buffer */
    ustrDescription.Buffer = awcBuffer + (cbSize / sizeof(WCHAR));
    cbSize = sizeof(awcBuffer) - cbSize;

    /* Query the device string */
    Status = RegQueryValue(hkey,
                           L"Device Description",
                           REG_SZ,
                           ustrDescription.Buffer,
                           &cbSize);
    if (NT_SUCCESS(Status))
    {
        ustrDescription.MaximumLength = (USHORT)cbSize;
        ustrDescription.Length = (USHORT)cbSize;
    }
    else
    {
        RtlInitUnicodeString(&ustrDescription, L"<unknown>");
    }

    /* Query if this is a VGA compatible driver */
    cbSize = sizeof(DWORD);
    Status = RegQueryValue(hkey, L"VgaCompatible", REG_DWORD, &dwVga, &cbSize);
    if (!NT_SUCCESS(Status)) dwVga = 0;

    /* Close the registry key */
    ZwClose(hkey);

    /* Register the device with GDI */
    RtlInitUnicodeString(&ustrDeviceName, pwszDeviceName);
    pGraphicsDevice = EngpRegisterGraphicsDevice(&ustrDeviceName,
                                                 &ustrDisplayDrivers,
                                                 &ustrDescription);
    if (pGraphicsDevice && dwVga)
    {
        pGraphicsDevice->StateFlags |= DISPLAY_DEVICE_VGA_COMPATIBLE;
    }

    return pGraphicsDevice;
}

NTSTATUS
NTAPI
InitVideo(VOID)
{
    NTSTATUS Status;
    HKEY hkey;

    TRACE("----------------------------- InitVideo() -------------------------------\n");

    /* Check if VGA mode is requested, by finding the special volatile key created by VIDEOPRT */
    Status = RegOpenKey(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\GraphicsDrivers\\BaseVideo", &hkey);
    if (NT_SUCCESS(Status))
        ZwClose(hkey);
    gbBaseVideo = NT_SUCCESS(Status);
    if (gbBaseVideo)
        ERR("VGA mode requested.\n");

    /* Initialize all display devices */
    Status = EngpUpdateGraphicsDeviceList();
    if (!NT_SUCCESS(Status))
        return Status;

    InitSysParams();

    return STATUS_SUCCESS;
}

/* Sets the modes of all displays again, for example after a driver has restarted */
VOID
UserRefreshDisplay(VOID)
{
    PPDEVOBJ ppdevGlobal, ppdev;
    BOOL bResult;
    ULONG i;
    // PVOID pvOldCursor;

    // TODO: Re-enable the cursor reset code once this function becomes called
    // from within a Win32 thread... Indeed UserSetCursor() requires this, but
    // at the moment this function is directly called from a separate thread
    // from within videoprt, instead of by a separate win32k system thread.

    if (!gpmdev)
        return;

    ppdevGlobal = gpmdev->ppdevGlobal;
    PDEVOBJ_vReference(ppdevGlobal);

    /* Remove mouse pointer */
    // pvOldCursor = UserSetCursor(NULL, TRUE);

    /* Do the mode switch -- Use the actual same current mode */
    EngAcquireSemaphore(ppdevGlobal->hsemDevLock);
    for (i = 0; i < gpmdev->cDev; i++)
    {
        ppdev = gpmdev->dev[i].ppdev;
        bResult = PDEVOBJ_bSwitchMode(ppdev, ppdev->pdmwDev);
        ASSERT(bResult);
    }
    MULTI_vMarkDirty(ppdevGlobal, NULL);
    EngReleaseSemaphore(ppdevGlobal->hsemDevLock);

    /* Restore mouse pointer, no hooks called */
    // pvOldCursor = UserSetCursor(pvOldCursor, TRUE);
    // ASSERT(pvOldCursor == NULL);

    /* Update the system metrics */
    InitMetrics();

    UserRedrawDesktop();

    PDEVOBJ_vRelease(ppdevGlobal);
}

static
NTSTATUS
IntEnumDisplayDevices(
    PUNICODE_STRING pustrDevice,
    DWORD iDevNum,
    PDISPLAY_DEVICEW pdispdev,
    DWORD dwFlags)
{
    PGRAPHICS_DEVICE pGraphicsDevice;
    PDEVICE_OBJECT pdo;
    PWCHAR pHardwareId;
    ULONG cbSize, dwLength;
    HKEY hkey;
    NTSTATUS Status;

    if (!pustrDevice)
    {
        /* Check if some devices have been added since last time */
        EngpUpdateGraphicsDeviceList();
    }

    /* Ask gdi for the GRAPHICS_DEVICE */
    pGraphicsDevice = EngpFindGraphicsDevice(pustrDevice, iDevNum);
    if (!pGraphicsDevice)
    {
        /* No device found */
        if (iDevNum == 0)
            ERR("No GRAPHICS_DEVICE found for '%wZ', iDevNum %lu\n", pustrDevice, iDevNum);
        else
            TRACE("No GRAPHICS_DEVICE found for '%wZ', iDevNum %lu\n", pustrDevice, iDevNum);
        return STATUS_UNSUCCESSFUL;
    }

    if (!pustrDevice)
    {
        pdo = pGraphicsDevice->PhysDeviceHandle;
    }
    else
    {
        EngpUpdateMonitorDevices(pGraphicsDevice);
        if (iDevNum >= pGraphicsDevice->dwMonCnt)
        {
            TRACE("No monitor #%u for '%wZ'\n", iDevNum + 1, pustrDevice);
            return STATUS_UNSUCCESSFUL;
        }
        pdo = pGraphicsDevice->pvMonDev[iDevNum].pdo;
    }


    /* Open the device map registry key */
    Status = RegOpenKey(KEY_VIDEO, &hkey);
    if (!NT_SUCCESS(Status))
    {
        /* No device found */
        ERR("Could not open reg key\n");
        return STATUS_UNSUCCESSFUL;
    }

    /* Query the registry path */
    cbSize = sizeof(pdispdev->DeviceKey);
    RegQueryValue(hkey,
                  pGraphicsDevice->szNtDeviceName,
                  REG_SZ,
                  pdispdev->DeviceKey,
                  &cbSize);

    /* Close registry key */
    ZwClose(hkey);

    /* Copy device name, device string and StateFlags */
    if (!pustrDevice)
    {
        RtlStringCbCopyW(pdispdev->DeviceName, sizeof(pdispdev->DeviceName), pGraphicsDevice->szWinDeviceName);
        RtlStringCbCopyW(pdispdev->DeviceString, sizeof(pdispdev->DeviceString), pGraphicsDevice->pwszDescription);
        pdispdev->StateFlags = pGraphicsDevice->StateFlags;
    }
    else
    {
        _swprintf(pdispdev->DeviceName, L"%ws\\Monitor%u", pGraphicsDevice->szWinDeviceName, iDevNum);
        if (pdo)
        {
            Status = IoGetDeviceProperty(pdo,
                                         DevicePropertyDeviceDescription,
                                         sizeof(pdispdev->DeviceString),
                                         pdispdev->DeviceString,
                                         &dwLength);
            if (!NT_SUCCESS(Status))
                pdispdev->DeviceString[0] = UNICODE_NULL;
        }
        pdispdev->StateFlags = pGraphicsDevice->pvMonDev[iDevNum].flag;
    }
    pdispdev->DeviceID[0] = UNICODE_NULL;

    /* Fill in DeviceID */
    if (pdo != NULL)
    {
        Status = IoGetDeviceProperty(pdo,
                                     DevicePropertyHardwareID,
                                     0,
                                     NULL,
                                     &dwLength);

        if (Status == STATUS_BUFFER_TOO_SMALL)
        {
            pHardwareId = ExAllocatePoolWithTag(PagedPool,
                                                dwLength,
                                                USERTAG_DISPLAYINFO);
            if (!pHardwareId)
            {
                EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return STATUS_INSUFFICIENT_RESOURCES;
            }

            Status = IoGetDeviceProperty(pdo,
                                         DevicePropertyHardwareID,
                                         dwLength,
                                         pHardwareId,
                                         &dwLength);

            if (!NT_SUCCESS(Status))
            {
                ERR("IoGetDeviceProperty() failed with status 0x%08lx\n", Status);
            }
            else
            {
                /* For video adapters it should be the first Hardware ID
                 * which usually is the longest one and unique enough */
                RtlStringCbCopyW(pdispdev->DeviceID, sizeof(pdispdev->DeviceID), pHardwareId);

                if (pustrDevice)
                {
                    /* For monitors it should be the first Hardware ID,
                     * which we already have obtained above,
                     * concatenated with the unique driver registry key */

                    RtlStringCbCatW(pdispdev->DeviceID, sizeof(pdispdev->DeviceID), L"\\");

                    dwLength = wcslen(pdispdev->DeviceID) + 1;
                    Status = IoGetDeviceProperty(pdo,
                                                 DevicePropertyDriverKeyName,
                                                 (ARRAYSIZE(pdispdev->DeviceID) - dwLength) * sizeof(WCHAR),
                                                 pdispdev->DeviceID + dwLength - 1,
                                                 &dwLength);
                }

                TRACE("Hardware ID: %ls\n", pdispdev->DeviceID);
            }

            ExFreePoolWithTag(pHardwareId, USERTAG_DISPLAYINFO);
        }
        else
        {
            ERR("IoGetDeviceProperty() failed with status 0x%08lx\n", Status);
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
UserEnumDisplayDevices(
    PUNICODE_STRING pustrDevice,
    DWORD iDevNum,
    PDISPLAY_DEVICEW pdispdev,
    DWORD dwFlags)
{
    NTSTATUS Status;

    /* Asking for monitors makes their list anew, and the USER lock is only
     * shared here. Without this lock two threads that ask at the same time free
     * the same list twice. */
    EngAcquireSemaphore(ghsemMonitorDevices);
    Status = IntEnumDisplayDevices(pustrDevice, iDevNum, pdispdev, dwFlags);
    EngReleaseSemaphore(ghsemMonitorDevices);

    return Status;
}

//NTSTATUS
BOOL
NTAPI
NtUserEnumDisplayDevices(
    PUNICODE_STRING pustrDevice,
    DWORD iDevNum,
    PDISPLAY_DEVICEW pDisplayDevice,
    DWORD dwFlags)
{
    UNICODE_STRING ustrDevice;
    WCHAR awcDevice[CCHDEVICENAME];
    DISPLAY_DEVICEW dispdev;
    NTSTATUS Status;

    TRACE("Enter NtUserEnumDisplayDevices(%wZ, %lu)\n",
          pustrDevice, iDevNum);

    dispdev.cb = sizeof(dispdev);

    if (pustrDevice)
    {
        /* Initialize destination string */
        RtlInitEmptyUnicodeString(&ustrDevice, awcDevice, sizeof(awcDevice));

        _SEH2_TRY
        {
            /* Probe the UNICODE_STRING and the buffer */
            ProbeForRead(pustrDevice, sizeof(UNICODE_STRING), 1);
            ProbeForRead(pustrDevice->Buffer, pustrDevice->Length, 1);

            /* Copy the string */
            RtlCopyUnicodeString(&ustrDevice, pustrDevice);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
//            _SEH2_YIELD(return _SEH2_GetExceptionCode());
            _SEH2_YIELD(return NT_SUCCESS(_SEH2_GetExceptionCode()));
        }
        _SEH2_END

        if (ustrDevice.Length > 0)
            pustrDevice = &ustrDevice;
        else
            pustrDevice = NULL;
   }

    /* Acquire global USER lock */
    UserEnterShared();

    /* Call the internal function */
    Status = UserEnumDisplayDevices(pustrDevice, iDevNum, &dispdev, dwFlags);

    /* Release lock */
    UserLeave();

    /* On success copy data to caller */
    if (NT_SUCCESS(Status))
    {
        /* Enter SEH */
        _SEH2_TRY
        {
            /* First probe the cb field */
            ProbeForWrite(&pDisplayDevice->cb, sizeof(DWORD), 1);

            /* Check the buffer size */
            if (pDisplayDevice->cb)
            {
                /* Probe the output buffer */
                pDisplayDevice->cb = min(pDisplayDevice->cb, sizeof(dispdev));
                ProbeForWrite(pDisplayDevice, pDisplayDevice->cb, 1);

                /* Copy as much as the given buffer allows */
                RtlCopyMemory(pDisplayDevice, &dispdev, pDisplayDevice->cb);
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END
    }

    TRACE("Leave NtUserEnumDisplayDevices, Status = 0x%lx\n", Status);
    /* Return the result */
//    return Status;
    return NT_SUCCESS(Status); // FIXME
}

/* Finds the display with that name, or the primary one. Returns its index in
 * the MDEV, or gpmdev->cDev if it isn't part of the desktop. */
static
PGRAPHICS_DEVICE
UserFindDisplay(
    _In_opt_ PUNICODE_STRING pustrDevice,
    _Out_ PULONG piDisplay)
{
    PGRAPHICS_DEVICE pGraphicsDevice;
    ULONG i;

    if (!pustrDevice || !pustrDevice->Length)
    {
        *piDisplay = gpmdev->iPrimary;
        return gpmdev->dev[gpmdev->iPrimary].pGraphicsDevice;
    }

    pGraphicsDevice = EngpFindGraphicsDevice(pustrDevice, 0);
    for (i = 0; i < gpmdev->cDev; i++)
    {
        if (gpmdev->dev[i].pGraphicsDevice == pGraphicsDevice)
            break;
    }
    *piDisplay = i;
    return pGraphicsDevice;
}

NTSTATUS
NTAPI
UserEnumCurrentDisplaySettings(
    _In_opt_ PUNICODE_STRING pustrDevice,
    _Out_ PDEVMODEW pdm)
{
    PGRAPHICS_DEVICE pGraphicsDevice;
    PDEVMODEW pdmCurrent;
    ULONG iDisplay;

    pGraphicsDevice = UserFindDisplay(pustrDevice, &iDisplay);
    if (!pGraphicsDevice)
    {
        /* No device found */
        ERR("No display '%wZ' found!\n", pustrDevice);
        return STATUS_INVALID_PARAMETER_1;
    }

    RtlZeroMemory(pdm, sizeof(*pdm));
    if (iDisplay < gpmdev->cDev)
    {
        pdmCurrent = gpmdev->dev[iDisplay].ppdev->pdmwDev;
        RtlCopyMemory(pdm, pdmCurrent, min(sizeof(*pdm), pdmCurrent->dmSize));
        pdm->dmPosition.x = gpmdev->dev[iDisplay].rcl.left;
        pdm->dmPosition.y = gpmdev->dev[iDisplay].rcl.top;
    }
    /* else: a display without a size isn't part of the desktop */

    pdm->dmSize = sizeof(*pdm);
    pdm->dmDriverExtra = 0;
    pdm->dmFields |= DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT;

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
UserEnumDisplaySettings(
   PUNICODE_STRING pustrDevice,
   DWORD iModeNum,
   LPDEVMODEW *ppdm,
   DWORD dwFlags)
{
    PGRAPHICS_DEVICE pGraphicsDevice;
    PDEVMODEENTRY pdmentry;
    ULONG i, iFoundMode, iDisplay;

    TRACE("Enter UserEnumDisplaySettings('%wZ', %lu)\n",
          pustrDevice, iModeNum);

    /* Ask GDI for the GRAPHICS_DEVICE */
    pGraphicsDevice = UserFindDisplay(pustrDevice, &iDisplay);
    if (!pGraphicsDevice)
    {
        /* No device found */
        ERR("No device found!\n");
        return STATUS_INVALID_PARAMETER_1;
    }

    if (iDisplay < gpmdev->cDev)
    {
        /* let's politely ask the driver for an updated mode list,
           just in case there's something new in there (vbox) */
        PDEVOBJ_vRefreshModeList(gpmdev->dev[iDisplay].ppdev);
    }
    else if (!LDEVOBJ_bBuildDevmodeList(pGraphicsDevice))
    {
        return STATUS_INVALID_PARAMETER_2;
    }

    iFoundMode = 0;
    for (i = 0; i < pGraphicsDevice->cDevModes; i++)
    {
        pdmentry = &pGraphicsDevice->pDevModeList[i];

        /* FIXME: Consider EDS_RAWMODE */
#if 0
        if ((!(dwFlags & EDS_RAWMODE) && (pdmentry->dwFlags & 1)) ||!
            (dwFlags & EDS_RAWMODE))
#endif
        {
            /* Is this the one we want? */
            if (iFoundMode == iModeNum)
            {
                *ppdm = pdmentry->pdm;
                return STATUS_SUCCESS;
            }

            /* Increment number of found modes */
            iFoundMode++;
        }
    }

    /* Nothing was found */
    return STATUS_INVALID_PARAMETER_2;
}

NTSTATUS
NTAPI
UserOpenDisplaySettingsKey(
    OUT PHKEY phkey,
    IN PUNICODE_STRING pustrDevice,
    IN BOOL bGlobal)
{
    HKEY hkey;
    DISPLAY_DEVICEW dispdev;
    NTSTATUS Status;

    UNICODE_STRING ustrPrimary;

    /* Without a name it's about the primary display */
    if (!pustrDevice)
    {
        RtlInitUnicodeString(&ustrPrimary, gpmdev->dev[gpmdev->iPrimary].pGraphicsDevice->szWinDeviceName);
        pustrDevice = &ustrPrimary;
    }

    /* Get device info */
    Status = UserEnumDisplayDevices(pustrDevice, 0, &dispdev, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    if (bGlobal)
    {
        // FIXME: Need to fix the registry key somehow
    }

    /* Open the registry key */
    Status = RegOpenKey(dispdev.DeviceKey, &hkey);
    if (!NT_SUCCESS(Status))
        return Status;

    *phkey = hkey;

    return Status;
}

NTSTATUS
NTAPI
UserEnumRegistryDisplaySettings(
    IN PUNICODE_STRING pustrDevice,
    OUT LPDEVMODEW pdm)
{
    HKEY hkey;
    NTSTATUS Status = UserOpenDisplaySettingsKey(&hkey, pustrDevice, 0);
    if(NT_SUCCESS(Status))
    {
        RegReadDisplaySettings(hkey, pdm);
        ZwClose(hkey);
        return STATUS_SUCCESS;
    }
    return Status;
}

NTSTATUS
APIENTRY
NtUserEnumDisplaySettings(
    IN PUNICODE_STRING pustrDevice,
    IN DWORD iModeNum,
    OUT LPDEVMODEW lpDevMode,
    IN DWORD dwFlags)
{
    UNICODE_STRING ustrDeviceUser;
    UNICODE_STRING ustrDevice;
    WCHAR awcDevice[CCHDEVICENAME];
    NTSTATUS Status;
    ULONG cbSize, cbExtra;
    DEVMODEW dmReg, *pdm;

    TRACE("Enter NtUserEnumDisplaySettings(%wZ, %lu, %p, 0x%lx)\n",
          pustrDevice, iModeNum, lpDevMode, dwFlags);

    _SEH2_TRY
    {
        ProbeForRead(lpDevMode, sizeof(DEVMODEW), sizeof(UCHAR));

        cbSize = lpDevMode->dmSize;
        cbExtra = lpDevMode->dmDriverExtra;

        ProbeForWrite(lpDevMode, cbSize + cbExtra, sizeof(UCHAR));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (cbSize != sizeof(DEVMODEW))
    {
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (pustrDevice)
    {
        /* Initialize destination string */
        RtlInitEmptyUnicodeString(&ustrDevice, awcDevice, sizeof(awcDevice));

        _SEH2_TRY
        {
            /* Probe the UNICODE_STRING and the buffer */
            ustrDeviceUser = ProbeForReadUnicodeString(pustrDevice);

            if (!ustrDeviceUser.Length || !ustrDeviceUser.Buffer)
                ExRaiseStatus(STATUS_NO_MEMORY);

            ProbeForRead(ustrDeviceUser.Buffer,
                         ustrDeviceUser.Length,
                         sizeof(UCHAR));

            /* Copy the string */
            RtlCopyUnicodeString(&ustrDevice, &ustrDeviceUser);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return STATUS_INVALID_PARAMETER_1);
        }
        _SEH2_END;

        pustrDevice = &ustrDevice;
    }

    /* Acquire global USER lock */
    UserEnterShared();

    if (iModeNum == ENUM_REGISTRY_SETTINGS)
    {
        /* Get the registry settings */
        Status = UserEnumRegistryDisplaySettings(pustrDevice, &dmReg);
        pdm = &dmReg;
        pdm->dmSize = sizeof(DEVMODEW);
    }
    else if (iModeNum == ENUM_CURRENT_SETTINGS)
    {
        /* Get the current settings */
        Status = UserEnumCurrentDisplaySettings(pustrDevice, &dmReg);
        pdm = &dmReg;
    }
    else
    {
        /* Get specified settings */
        Status = UserEnumDisplaySettings(pustrDevice, iModeNum, &pdm, dwFlags);
    }

    /* Release lock */
    UserLeave();

    /* Did we succeed? */
    if (NT_SUCCESS(Status))
    {
        /* Copy some information back */
        _SEH2_TRY
        {
            /* Output what we got */
            RtlCopyMemory(lpDevMode, pdm, min(cbSize, pdm->dmSize));

            /* Output private/extra driver data */
            if (cbExtra > 0 && pdm->dmDriverExtra > 0)
            {
                RtlCopyMemory((PCHAR)lpDevMode + cbSize,
                              (PCHAR)pdm + pdm->dmSize,
                              min(cbExtra, pdm->dmDriverExtra));
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    return Status;
}

VOID
UserUpdateFullscreen(
    DWORD flags)
{
    if (flags & CDS_FULLSCREEN)
        gpFullscreen = gptiCurrent->ppi;
    else
        gpFullscreen = NULL;
}

/* While the PC is locked, a broadcast reaches the lock screen only. The user's
 * programs are on the caller's desktop, and have to know too. */
static
VOID
UserTellHiddenDesktop(VOID)
{
    PDESKTOP pdesk = gptiCurrent->rpdesk;
    PWND pwndDesktop, pwnd;
    HWND *List, *phWnd;
    ULONG_PTR ulResult;

    if (!pdesk || pdesk == IntGetActiveDesktop())
        return;

    pwndDesktop = UserGetWindowObject(pdesk->DesktopWindow);
    List = pwndDesktop ? IntWinListChildren(pwndDesktop) : NULL;
    if (!List)
        return;

    for (phWnd = List; *phWnd; phWnd++)
    {
        pwnd = UserGetWindowObject(*phWnd);
        if (!pwnd || pwnd->fnid == FNID_MENU)
            continue;
        co_IntSendMessageTimeout(*phWnd,
                                 WM_DISPLAYCHANGE,
                                 gpsi->BitCount,
                                 MAKELONG(gpsi->aiSysMet[SM_CXSCREEN], gpsi->aiSysMet[SM_CYSCREEN]),
                                 SMTO_NORMAL,
                                 100,
                                 &ulResult);
    }
    ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
}

/* The displays have new sizes, or a new arrangement. Tells everybody. */
static
VOID
UserDisplaysChanged(
    _In_ BOOL bSuccess,
    _In_ BOOL bLayout,
    _In_ DWORD flags)
{
    PPDEVOBJ ppdevPrimary;
    TEXTMETRICW tmw;
    ULONG_PTR ulResult;
    WORD OrigBC;

    /* Save original bit count */
    OrigBC = gpsi->BitCount;

    if (bSuccess)
    {
        UserUpdateFullscreen(flags);

        /* Window DCs draw to the new surface from now on */
        DceUpdateDisplay();

        /* Update the system metrics */
        InitMetrics();

        /* Set the new sizes of the monitors */
        UserUpdateMonitors();

        /* Update the SERVERINFO. It describes the primary display. */
        ppdevPrimary = gpmdev->ppdevGlobal;
        gpsi->dmLogPixels = ppdevPrimary->gdiinfo.ulLogPixelsY;
        gpsi->Planes      = ppdevPrimary->gdiinfo.cPlanes;
        gpsi->BitsPixel   = ppdevPrimary->gdiinfo.cBitsPixel;
        gpsi->BitCount    = gpsi->Planes * gpsi->BitsPixel;
        gpsi->aiSysMet[SM_CXSCREEN] = ppdevPrimary->gdiinfo.ulHorzRes;
        gpsi->aiSysMet[SM_CYSCREEN] = ppdevPrimary->gdiinfo.ulVertRes;
        if (ppdevPrimary->gdiinfo.flRaster & RC_PALETTE)
        {
            gpsi->PUSIFlags |= PUSIF_PALETTEDISPLAY;
        }
        else
        {
            gpsi->PUSIFlags &= ~PUSIF_PALETTEDISPLAY;
        }
        // Font is realized and this dc was previously set to internal DC_ATTR.
        gpsi->cxSysFontChar = IntGetCharDimensions(hSystemBM, &tmw, (DWORD*)&gpsi->cySysFontChar);
        gpsi->tmSysFont     = tmw;
    }

    /*
     * Refresh the display on success and even on failure,
     * since the display may have been messed up.
     */

    /* Remove all cursor clipping */
    UserClipCursor(NULL);

    if (bSuccess)
    {
        PDESKTOP pdesk;

        /* Another screen size may call for another scale, but a game that borrows
         * the screen for a while doesn't change the desktop */
        if (!(flags & CDS_FULLSCREEN))
            UserApplyScale();

        pdesk = IntGetActiveDesktop();

        /* The desktop first: other windows can't be seen outside of it */
        if (pdesk)
            co_IntShowDesktop(pdesk, FALSE);

        SpiReloadWallpaper();
    }

    if (bSuccess && bLayout)
    {
        /* The new global PDEV doesn't know the shape of the pointer. It gets it with
         * the next move. The pointer may also be on a display that is gone. */
        IntGetSysCursorInfo()->CurrentCursorObject = NULL;
        UserSetCursorPos(gpsi->ptCursor.x, gpsi->ptCursor.y, 0, 0, FALSE);
    }

    /* Send WM_DISPLAYCHANGE to all toplevel windows */
    co_IntSendMessageTimeout( HWND_BROADCAST,
                              WM_DISPLAYCHANGE,
                              gpsi->BitCount,
                              MAKELONG(gpsi->aiSysMet[SM_CXSCREEN], gpsi->aiSysMet[SM_CYSCREEN]),
                              SMTO_NORMAL,
                              100,
                              &ulResult );
    UserTellHiddenDesktop();

    TRACE("BitCount New %d Orig %d\n", gpsi->BitCount, OrigBC);

    /* Not full screen and different bit count, send messages */
    if (!(flags & CDS_FULLSCREEN) &&
        gpsi->BitCount != OrigBC)
    {
        ERR("Detect settings changed.\n");
        UserSendNotifyMessage(HWND_BROADCAST, WM_SETTINGCHANGE, 0, 0);
        UserSendNotifyMessage(HWND_BROADCAST, WM_SYSCOLORCHANGE, 0, 0);
    }

    if (bSuccess && bLayout)
        co_IntPullWindowsOnScreen();

    UserRedrawDesktop();
}

/* Changes the mode of the only display */
static
LONG
UserChangeSingleDisplay(
    _In_ PDEVMODEW pdmNew,
    _In_ DWORD flags)
{
    PPDEVOBJ ppdev = gpmdev->ppdevGlobal;
    PVOID pvOldCursor;
    BOOL bResult;

    /* Check if DEVMODE matches the current mode */
    if (pdmNew->dmSize == ppdev->pdmwDev->dmSize &&
        RtlCompareMemory(pdmNew, ppdev->pdmwDev, pdmNew->dmSize) == pdmNew->dmSize &&
        !(flags & CDS_RESET))
    {
        TRACE("DEVMODE matches, nothing to do\n");
        UserUpdateFullscreen(flags);
        return DISP_CHANGE_SUCCESSFUL;
    }

    /* Remove mouse pointer */
    pvOldCursor = UserSetCursor(NULL, TRUE);

    /* Do the mode switch */
    bResult = PDEVOBJ_bSwitchMode(ppdev, pdmNew);

    /* Restore mouse pointer, no hooks called */
    pvOldCursor = UserSetCursor(pvOldCursor, TRUE);
    ASSERT(pvOldCursor == NULL);

    if (!bResult)
        ERR("Failed to set mode\n");

    UserDisplaysChanged(bResult, FALSE, flags);
    return bResult ? DISP_CHANGE_SUCCESSFUL : DISP_CHANGE_FAILED;
}

static
VOID
UserFreeLayout(
    _In_opt_ PMDEVOBJ pmdev)
{
    ULONG i;

    if (!pmdev)
        return;

    for (i = 0; i < pmdev->cDev; i++)
    {
        if (pmdev->dev[i].pdm)
            ExFreePoolWithTag(pmdev->dev[i].pdm, GDITAG_DEVMODE);
    }
    ExFreePoolWithTag(pmdev, GDITAG_MDEV);
}

static
VOID
UserSetLayoutMode(
    _Inout_ PMDEVDISPLAY pDisplay,
    _In_ PDEVMODEW pdm)
{
    if (pDisplay->pdm && pDisplay->pdm != pdm)
        ExFreePoolWithTag(pDisplay->pdm, GDITAG_DEVMODE);
    pDisplay->pdm = pdm;
    pDisplay->rcl.right = pDisplay->rcl.left + pdm->dmPelsWidth;
    pDisplay->rcl.bottom = pDisplay->rcl.top + pdm->dmPelsHeight;
}

/* The arrangement as it is now, as the start for a new one */
static
PMDEVOBJ
UserCopyLayout(VOID)
{
    PMDEVOBJ pmdev;
    PDEVMODEW pdm, pdmCurrent;
    ULONG i;

    pmdev = MDEVOBJ_Alloc();
    if (!pmdev)
        return NULL;

    for (i = 0; i < gpmdev->cDev; i++)
    {
        pdmCurrent = gpmdev->dev[i].ppdev->pdmwDev;
        pdm = ExAllocatePoolWithTag(PagedPool, pdmCurrent->dmSize + pdmCurrent->dmDriverExtra, GDITAG_DEVMODE);
        if (!pdm)
        {
            UserFreeLayout(pmdev);
            return NULL;
        }
        RtlCopyMemory(pdm, pdmCurrent, pdmCurrent->dmSize + pdmCurrent->dmDriverExtra);

        pmdev->cDev++;
        pmdev->dev[i].pGraphicsDevice = gpmdev->dev[i].pGraphicsDevice;
        pmdev->dev[i].bPosition = TRUE;
        pmdev->dev[i].rcl = gpmdev->dev[i].rcl;
        UserSetLayoutMode(&pmdev->dev[i], pdm);
    }
    return pmdev;
}

/* The arrangement that is saved in the registry. Displays that nobody has
 * decided about yet become a part of the desktop if they have a monitor. */
static
PMDEVOBJ
UserLoadLayout(VOID)
{
    PMDEVOBJ pmdev;
    PGRAPHICS_DEVICE pGraphicsDevice;
    PMDEVDISPLAY pDisplay;
    DEVMODEW dm;
    PDEVMODEW pdm;
    BOOL bAttach, bPosition;
    POINTL ptl;
    ULONG i, iPass;

    pmdev = MDEVOBJ_Alloc();
    if (!pmdev)
        return NULL;

    /* Somebody may have plugged something in */
    EngpUpdateGraphicsDeviceList();
    for (i = 0; (pGraphicsDevice = EngpFindGraphicsDevice(NULL, i)) != NULL; i++)
    {
        EngpUpdateMonitorDevices(pGraphicsDevice);
        EngpRefreshModeList(pGraphicsDevice);
    }

    /* 1st pass: displays that belong to the desktop. 2nd pass: if none of them is
     * there any more, every display with a monitor, until they come back */
    for (iPass = 0; iPass < 2 && pmdev->cDev == 0; iPass++)
    for (i = 0; pmdev->cDev < MAX_DISPLAYS && (pGraphicsDevice = EngpFindGraphicsDevice(NULL, i)) != NULL; i++)
    {
        EngpGetDisplayAttachment(pGraphicsDevice, &bAttach, &bPosition, &ptl);
        if (iPass == 1)
        {
            bAttach = (pGraphicsDevice->dwMonCnt != 0);
            bPosition = FALSE;
        }
        if (!bAttach || (pGraphicsDevice->dwMonCnt == 0 && gpmdev->cDev != 1))
            continue;

        /* This one had a monitor, and somebody pulled it out */
        if (pGraphicsDevice->dwMonCnt == 0 && pGraphicsDevice->bMonitorSeen)
            continue;

        /* If there is only one display, it stays even if its monitor can't tell its name */
        if (pGraphicsDevice->dwMonCnt == 0 && gpmdev->dev[0].pGraphicsDevice != pGraphicsDevice)
            continue;

        RtlZeroMemory(&dm, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!LDEVOBJ_bProbeAndCaptureDevmode(pGraphicsDevice, &dm, &pdm, TRUE))
            continue;

        pDisplay = &pmdev->dev[pmdev->cDev++];
        pDisplay->pGraphicsDevice = pGraphicsDevice;
        pDisplay->bPosition = bPosition;
        pDisplay->rcl.left = ptl.x;
        pDisplay->rcl.top = ptl.y;
        UserSetLayoutMode(pDisplay, pdm);
    }

    if (pmdev->cDev == 0)
    {
        UserFreeLayout(pmdev);
        return UserCopyLayout();
    }
    return pmdev;
}

/* After a look at the monitors: TRUE if all displays of the desktop are still there
 * and can show what they show now, and no other one shall join */
static
BOOL
UserLayoutStillFits(
    _In_ PMDEVOBJ pmdev)
{
    PDEVMODEW pdm;
    ULONG i, j;

    if (pmdev->cDev != gpmdev->cDev)
        return FALSE;

    for (i = 0; i < gpmdev->cDev; i++)
    {
        for (j = 0; j < pmdev->cDev; j++)
        {
            if (pmdev->dev[j].pGraphicsDevice == gpmdev->dev[i].pGraphicsDevice)
                break;
        }
        if (j == pmdev->cDev)
            return FALSE;

        /* It can be another monitor at the same socket */
        if (!LDEVOBJ_bProbeAndCaptureDevmode(gpmdev->dev[i].pGraphicsDevice,
                                             gpmdev->dev[i].ppdev->pdmwDev,
                                             &pdm,
                                             FALSE))
        {
            return FALSE;
        }
        ExFreePoolWithTag(pdm, GDITAG_DEVMODE);
    }
    return TRUE;
}

/* Writes a mode to the registry */
static
BOOL
UserSaveDisplay(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice,
    _In_opt_ PDEVMODEW pdm,
    _In_ DWORD flags)
{
    UNICODE_STRING ustrDevice;
    NTSTATUS Status;
    HKEY hkey;

    if (!pdm)
        return TRUE;

    /* Open the local or global settings key */
    RtlInitUnicodeString(&ustrDevice, pGraphicsDevice->szWinDeviceName);
    Status = UserOpenDisplaySettingsKey(&hkey, &ustrDevice, flags & CDS_GLOBAL);
    if (!NT_SUCCESS(Status))
    {
        ERR("Could not open registry key\n");
        return FALSE;
    }

    /* Store the settings */
    RegWriteDisplaySettings(hkey, pdm);
    ZwClose(hkey);
    return TRUE;
}

static
BOOL
UserIsCurrentLayout(
    _In_ PMDEVOBJ pmdev)
{
    ULONG i, j;

    if (pmdev->cDev != gpmdev->cDev)
        return FALSE;

    for (i = 0; i < pmdev->cDev; i++)
    {
        for (j = 0; j < gpmdev->cDev; j++)
        {
            if (gpmdev->dev[j].pGraphicsDevice == pmdev->dev[i].pGraphicsDevice)
                break;
        }
        if (j == gpmdev->cDev ||
            !RtlEqualMemory(&gpmdev->dev[j].rcl, &pmdev->dev[i].rcl, sizeof(RECTL)) ||
            pmdev->dev[i].pdm->dmPelsWidth != gpmdev->dev[j].ppdev->pdmwDev->dmPelsWidth ||
            pmdev->dev[i].pdm->dmPelsHeight != gpmdev->dev[j].ppdev->pdmwDev->dmPelsHeight ||
            pmdev->dev[i].pdm->dmBitsPerPel != gpmdev->dev[j].ppdev->pdmwDev->dmBitsPerPel ||
            pmdev->dev[i].pdm->dmDisplayFrequency != gpmdev->dev[j].ppdev->pdmwDev->dmDisplayFrequency)
        {
            return FALSE;
        }
    }
    return TRUE;
}

/* Makes pmdev the arrangement of the displays, and frees it if that fails */
static
LONG
UserApplyLayout(
    _In_ PMDEVOBJ pmdev,
    _In_ DWORD flags)
{
    PVOID pvOldCursor;
    BOOL bResult;
    ULONG i;
    LONG lResult;
    POINTL ptl;

    MDEVOBJ_vArrange(pmdev);

    if (pmdev->cDev == 1 && gpmdev->cDev == 1 &&
        pmdev->dev[0].pGraphicsDevice == gpmdev->dev[0].pGraphicsDevice)
    {
        /* Nothing to arrange */
        lResult = UserChangeSingleDisplay(pmdev->dev[0].pdm, flags);
        UserFreeLayout(pmdev);
        return lResult;
    }

    if (UserIsCurrentLayout(pmdev) && !(flags & CDS_RESET))
    {
        UserUpdateFullscreen(flags);
        UserFreeLayout(pmdev);
        return DISP_CHANGE_SUCCESSFUL;
    }

    /* Remove mouse pointer */
    pvOldCursor = UserSetCursor(NULL, TRUE);

    bResult = PDEVOBJ_bChangeLayout(pmdev);

    /* Restore mouse pointer, no hooks called */
    pvOldCursor = UserSetCursor(pvOldCursor, TRUE);
    ASSERT(pvOldCursor == NULL);

    if (!bResult)
    {
        ERR("Failed to arrange the displays\n");
        UserFreeLayout(pmdev);
        UserDisplaysChanged(FALSE, TRUE, flags);
        return DISP_CHANGE_FAILED;
    }

    /* pmdev is gpmdev now. The PDEVs have copies of the modes. */
    for (i = 0; i < pmdev->cDev; i++)
    {
        ExFreePoolWithTag(pmdev->dev[i].pdm, GDITAG_DEVMODE);
        pmdev->dev[i].pdm = NULL;

        /* Remember the places that were really used */
        if (flags & CDS_UPDATEREGISTRY)
        {
            ptl.x = pmdev->dev[i].rcl.left;
            ptl.y = pmdev->dev[i].rcl.top;
            EngpSetDisplayAttachment(pmdev->dev[i].pGraphicsDevice, TRUE, ptl);
        }
    }

    UserDisplaysChanged(TRUE, TRUE, flags);
    return DISP_CHANGE_SUCCESSFUL;
}

/* A display changes its size: displays to the right of it and below it keep
 * their distance */
static
VOID
UserMakeRoom(
    _Inout_ PMDEVOBJ pmdev,
    _In_ ULONG iDisplay,
    _In_ const RECTL *prclOld)
{
    const RECTL *prclNew = &pmdev->dev[iDisplay].rcl;
    ULONG i;

    for (i = 0; i < pmdev->cDev; i++)
    {
        if (i == iDisplay)
            continue;
        if (pmdev->dev[i].rcl.left >= prclOld->right)
            RECTL_vOffsetRect(&pmdev->dev[i].rcl, prclNew->right - prclOld->right, 0);
        if (pmdev->dev[i].rcl.top >= prclOld->bottom)
            RECTL_vOffsetRect(&pmdev->dev[i].rcl, 0, prclNew->bottom - prclOld->bottom);
    }
}

/*
 * How programs arrange displays (the same as on Windows):
 * - DM_POSITION places a display. The one at (0,0) is the primary one.
 * - A size of 0 x 0 with DM_POSITION takes a display off the desktop.
 * - CDS_SET_PRIMARY makes a display the primary one, the others move along.
 * - CDS_UPDATEREGISTRY | CDS_NORESET for every display and then one call with
 *   nothing at all changes everything in one go.
 * Our own rule: a display at exactly the position of another one shows the same picture.
 */
LONG
APIENTRY
UserChangeDisplaySettings(
   PUNICODE_STRING pustrDevice,
   LPDEVMODEW pdm,
   DWORD flags,
   LPVOID lParam)
{
    PGRAPHICS_DEVICE pGraphicsDevice;
    PMDEVOBJ pmdev;
    PMDEVDISPLAY pDisplay;
    DEVMODEW dm;
    PDEVMODEW pdmNew;
    BOOL bAttach, bPosition, bSaved = TRUE;
    ULONG iCurrent, i;
    RECTL rclOld;
    POINTL ptl, ptlSaved;
    LONG lResult;

    if (pdm && pdm->dmSize < FIELD_OFFSET(DEVMODEW, dmFields))
        return DISP_CHANGE_BADMODE; /* This is what WinXP SP3 returns */

    pGraphicsDevice = UserFindDisplay(pustrDevice, &iCurrent);
    if (!pGraphicsDevice)
    {
        ERR("Failed to find the display\n");
        return DISP_CHANGE_BADPARAM;
    }

    /* If no DEVMODE is given, use registry settings */
    if (!pdm)
    {
        /* They can be on their way back from a mode for a full screen program,
         * so it is always about all displays */
        if (flags & CDS_NORESET)
            return DISP_CHANGE_SUCCESSFUL;

        pmdev = UserLoadLayout();
        if (!pmdev)
            return DISP_CHANGE_FAILED;
        if ((flags & CDS_TEST) ||
            ((flags & CDS_MONITORS_CHANGED) && UserLayoutStillFits(pmdev)))
        {
            UserFreeLayout(pmdev);
            return DISP_CHANGE_SUCCESSFUL;
        }
        return UserApplyLayout(pmdev, flags);
    }

    RtlZeroMemory(&dm, sizeof(dm));
    RtlCopyMemory(&dm, pdm, min(sizeof(dm), pdm->dmSize));
    if (dm.dmSize < RTL_SIZEOF_THROUGH_FIELD(DEVMODEW, dmPosition))
        dm.dmFields &= ~DM_POSITION;

    pmdev = UserCopyLayout();
    if (!pmdev)
        return DISP_CHANGE_FAILED;

    /* Take it off the desktop? */
    if ((dm.dmFields & DM_POSITION) &&
        (dm.dmFields & (DM_PELSWIDTH | DM_PELSHEIGHT)) == (DM_PELSWIDTH | DM_PELSHEIGHT) &&
        dm.dmPelsWidth == 0 && dm.dmPelsHeight == 0)
    {
        if (iCurrent < pmdev->cDev)
        {
            /* Not the last one */
            if (pmdev->cDev == 1 && !(flags & CDS_NORESET))
            {
                UserFreeLayout(pmdev);
                return DISP_CHANGE_FAILED;
            }
            ExFreePoolWithTag(pmdev->dev[iCurrent].pdm, GDITAG_DEVMODE);
            pmdev->cDev--;
            for (i = iCurrent; i < pmdev->cDev; i++)
                pmdev->dev[i] = pmdev->dev[i + 1];
        }

        if ((flags & CDS_UPDATEREGISTRY) && !(flags & CDS_TEST))
        {
            ptl.x = ptl.y = 0;
            EngpSetDisplayAttachment(pGraphicsDevice, FALSE, ptl);
        }

        if (flags & (CDS_TEST | CDS_NORESET))
        {
            UserFreeLayout(pmdev);
            return DISP_CHANGE_SUCCESSFUL;
        }
        return UserApplyLayout(pmdev, flags);
    }

    /* A display that joins the desktop */
    if (iCurrent == pmdev->cDev)
    {
        if (!(dm.dmFields & (DM_POSITION | DM_PELSWIDTH)) || pmdev->cDev == MAX_DISPLAYS)
        {
            UserFreeLayout(pmdev);
            return DISP_CHANGE_BADMODE;
        }
        pDisplay = &pmdev->dev[iCurrent];
        pDisplay->pGraphicsDevice = pGraphicsDevice;
        pDisplay->bPosition = FALSE;
    }
    pDisplay = &pmdev->dev[iCurrent];

    /* Fixup values */
    if ((dm.dmFields & (DM_PELSWIDTH | DM_PELSHEIGHT)) != (DM_PELSWIDTH | DM_PELSHEIGHT))
    {
        if (!(dm.dmFields & DM_POSITION) && !(flags & CDS_SET_PRIMARY))
        {
            ERR("Devmode doesn't specify the resolution.\n");
            UserFreeLayout(pmdev);
            return DISP_CHANGE_BADMODE;
        }

        /* Only another place: the mode stays */
        dm.dmFields &= ~(DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY);
        if (pDisplay->pdm)
        {
            dm.dmPelsWidth = pDisplay->pdm->dmPelsWidth;
            dm.dmPelsHeight = pDisplay->pdm->dmPelsHeight;
            dm.dmDisplayFrequency = pDisplay->pdm->dmDisplayFrequency;
            dm.dmFields |= DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
        }
    }

    if (pDisplay->pdm)
    {
        if (dm.dmBitsPerPel == 0 || !(dm.dmFields & DM_BITSPERPEL))
        {
            dm.dmBitsPerPel = pDisplay->pdm->dmBitsPerPel;
            dm.dmFields |= DM_BITSPERPEL;
        }
        if ((dm.dmFields & DM_DISPLAYFREQUENCY) && (dm.dmDisplayFrequency == 0))
            dm.dmDisplayFrequency = pDisplay->pdm->dmDisplayFrequency;
    }

    /* Look for the requested DEVMODE */
    if (!LDEVOBJ_bProbeAndCaptureDevmode(pGraphicsDevice, &dm, &pdmNew, FALSE))
    {
        ERR("Could not find a matching DEVMODE\n");
        UserFreeLayout(pmdev);
        return DISP_CHANGE_BADMODE;
    }

    rclOld = pDisplay->rcl;
    if (dm.dmFields & DM_POSITION)
    {
        pDisplay->bPosition = TRUE;
        pDisplay->rcl.left = dm.dmPosition.x;
        pDisplay->rcl.top = dm.dmPosition.y;
    }
    UserSetLayoutMode(pDisplay, pdmNew);
    if (iCurrent == pmdev->cDev)
        pmdev->cDev++;
    else if (!(dm.dmFields & DM_POSITION))
        UserMakeRoom(pmdev, iCurrent, &rclOld);

    if (flags & CDS_TEST)
    {
        /* It's possible, go ahead! */
        UserFreeLayout(pmdev);
        return DISP_CHANGE_SUCCESSFUL;
    }

    if (flags & CDS_SET_PRIMARY)
    {
        /* The others keep their places around it */
        ptl.x = (iCurrent < gpmdev->cDev) ? rclOld.left : pDisplay->rcl.left;
        ptl.y = (iCurrent < gpmdev->cDev) ? rclOld.top : pDisplay->rcl.top;
        for (i = 0; i < pmdev->cDev; i++)
        {
            if (i != iCurrent)
                RECTL_vOffsetRect(&pmdev->dev[i].rcl, -ptl.x, -ptl.y);
        }
        RECTL_vOffsetRect(&pDisplay->rcl, -pDisplay->rcl.left, -pDisplay->rcl.top);
        pDisplay->bPosition = TRUE;
    }

    /* Shall we update the registry? */
    if (flags & CDS_UPDATEREGISTRY)
    {
        bSaved = UserSaveDisplay(pGraphicsDevice, pdmNew, flags);

        if (pDisplay->bPosition && (pmdev->cDev > 1 || (dm.dmFields & DM_POSITION)))
        {
            ptl.x = pDisplay->rcl.left;
            ptl.y = pDisplay->rcl.top;
            EngpSetDisplayAttachment(pGraphicsDevice, TRUE, ptl);
        }

        /* The places of the others, if this is only a preparation */
        if ((flags & CDS_NORESET) && (flags & CDS_SET_PRIMARY))
        {
            for (i = 0; i < pmdev->cDev; i++)
            {
                ptl.x = pmdev->dev[i].rcl.left;
                ptl.y = pmdev->dev[i].rcl.top;
                EngpGetDisplayAttachment(pmdev->dev[i].pGraphicsDevice, &bAttach, &bPosition, &ptlSaved);
                if (i != iCurrent && bAttach)
                    EngpSetDisplayAttachment(pmdev->dev[i].pGraphicsDevice, TRUE, ptl);
            }
        }
    }

    /* Shall we apply the settings? */
    if (flags & CDS_NORESET)
    {
        UserFreeLayout(pmdev);
        return bSaved ? DISP_CHANGE_SUCCESSFUL : DISP_CHANGE_NOTUPDATED;
    }

    lResult = UserApplyLayout(pmdev, flags);
    if (!bSaved && lResult == DISP_CHANGE_SUCCESSFUL)
        lResult = DISP_CHANGE_NOTUPDATED;
    else if (lResult == DISP_CHANGE_FAILED && (flags & CDS_UPDATEREGISTRY) && bSaved)
        lResult = DISP_CHANGE_RESTART;

    return lResult;
}

VOID
UserDisplayNotifyShutdown(
    PPROCESSINFO ppiCurrent)
{
    if (ppiCurrent == gpFullscreen)
    {
        UserChangeDisplaySettings(NULL, NULL, 0, NULL);
        if (gpFullscreen)
            ERR("Failed to restore display mode!\n");
    }
}

LONG
APIENTRY
NtUserChangeDisplaySettings(
    PUNICODE_STRING pustrDevice,
    LPDEVMODEW lpDevMode,
    DWORD dwflags,
    LPVOID lParam)
{
    WCHAR awcDevice[CCHDEVICENAME];
    UNICODE_STRING ustrDevice;
    DEVMODEW dmLocal;
    LONG lRet;

    /* Check arguments */
    if ((dwflags != CDS_VIDEOPARAMETERS) && (lParam != NULL))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return DISP_CHANGE_BADPARAM;
    }

    /* Check flags */
    if ((dwflags & (CDS_GLOBAL|CDS_NORESET)) && !(dwflags & CDS_UPDATEREGISTRY))
    {
        return DISP_CHANGE_BADFLAGS;
    }

    if ((dwflags & CDS_RESET) && (dwflags & CDS_NORESET))
    {
        return DISP_CHANGE_BADFLAGS;
    }

    /* Copy the device name */
    if (pustrDevice)
    {
        /* Initialize destination string */
        RtlInitEmptyUnicodeString(&ustrDevice, awcDevice, sizeof(awcDevice));

        _SEH2_TRY
        {
            /* Probe the UNICODE_STRING and the buffer */
            ProbeForRead(pustrDevice, sizeof(UNICODE_STRING), 1);
            ProbeForRead(pustrDevice->Buffer, pustrDevice->Length, 1);

            /* Copy the string */
            RtlCopyUnicodeString(&ustrDevice, pustrDevice);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Set and return error */
            SetLastNtError(_SEH2_GetExceptionCode());
            _SEH2_YIELD(return DISP_CHANGE_BADPARAM);
        }
        _SEH2_END

        pustrDevice = &ustrDevice;
   }

    /* Copy devmode */
    if (lpDevMode)
    {
        _SEH2_TRY
        {
            /* Probe the size field of the structure */
            ProbeForRead(lpDevMode, sizeof(dmLocal.dmSize), 1);

            /* Calculate usable size */
            dmLocal.dmSize = min(sizeof(dmLocal), lpDevMode->dmSize);

            /* Probe and copy the full DEVMODE */
            ProbeForRead(lpDevMode, dmLocal.dmSize, 1);
            RtlCopyMemory(&dmLocal, lpDevMode, dmLocal.dmSize);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* Set and return error */
            SetLastNtError(_SEH2_GetExceptionCode());
            _SEH2_YIELD(return DISP_CHANGE_BADPARAM);
        }
        _SEH2_END

        /* Check for extra parameters */
        if (dmLocal.dmDriverExtra > 0)
        {
            /* FIXME: TODO */
            ERR("lpDevMode->dmDriverExtra is IGNORED!\n");
            dmLocal.dmDriverExtra = 0;
        }

        /* Use the local structure */
        lpDevMode = &dmLocal;
    }

    // FIXME: Copy videoparameters

    /* Acquire global USER lock */
    UserEnterExclusive();

    /* Call internal function */
    lRet = UserChangeDisplaySettings(pustrDevice, lpDevMode, dwflags, NULL);

    /* Release lock */
    UserLeave();

    return lRet;
}
