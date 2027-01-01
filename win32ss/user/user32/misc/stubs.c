/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS user32.dll
 * FILE:            win32ss/user/user32/misc/stubs.c
 * PURPOSE:         User32.dll stubs
 * PROGRAMMER:      Casper S. Hornstrup (chorns@users.sourceforge.net)
 * NOTES:           If you implement a function, remove it from this file
 * UPDATE HISTORY:
 *      08-F05-2001  CSH  Created
 */

#include <user32.h>

WINE_DEFAULT_DEBUG_CHANNEL(user32);

/*
 * @unimplemented
 */
DWORD
WINAPI
WaitForInputIdle(
  HANDLE hProcess,
  DWORD dwMilliseconds)
{
// Need to call NtQueryInformationProcess and send ProcessId not hProcess.
  return NtUserWaitForInputIdle(hProcess, dwMilliseconds, FALSE);
}

/******************************************************************************
 * SetDebugErrorLevel [USER32.@]
 * Sets the minimum error level for generating debugging events
 *
 * PARAMS
 *    dwLevel [I] Debugging error level
 *
 * @unimplemented
 */
VOID
WINAPI
SetDebugErrorLevel( DWORD dwLevel )
{
    FIXME("(%lu): stub\n", dwLevel);
}


/*
 * @implemented
 */
DWORD
WINAPI
GetAppCompatFlags(HTASK hTask)
{
    PCLIENTINFO pci = GetWin32ClientInfo();

    return pci->dwCompatFlags;
}

/*
 * @implemented
 */
DWORD
WINAPI
GetAppCompatFlags2(HTASK hTask)
{
    PCLIENTINFO pci = GetWin32ClientInfo();

    return pci->dwCompatFlags2;
}

/*
 * @unimplemented
 */
VOID
WINAPI
LoadLocalFonts ( VOID )
{
  UNIMPLEMENTED;
}

/*
 * @unimplemented
 */
VOID
WINAPI
LoadRemoteFonts ( VOID )
{
  UNIMPLEMENTED;
}

/*
 * @unimplemented
 */
VOID
WINAPI
RegisterSystemThread ( DWORD flags, DWORD reserved )
{
  UNIMPLEMENTED;
}


/*
 * @implemented
 */
UINT
WINAPI
UserRealizePalette ( HDC hDC )
{
  return NtUserxRealizePalette(hDC);
}


/*************************************************************************
 *		SetSysColorsTemp (USER32.@) (Wine 10/22/2008)
 *
 * UNDOCUMENTED !!
 *
 * Called by W98SE desk.cpl Control Panel Applet:
 * handle = SetSysColorsTemp(ptr, ptr, nCount);     ("set" call)
 * result = SetSysColorsTemp(NULL, NULL, handle);   ("restore" call)
 *
 * pPens is an array of COLORREF values, which seems to be used
 * to indicate the color values to create new pens with.
 *
 * pBrushes is an array of solid brush handles (returned by a previous
 * CreateSolidBrush), which seems to contain the brush handles to set
 * for the system colors.
 *
 * n seems to be used for
 *   a) indicating the number of entries to operate on (length of pPens,
 *      pBrushes)
 *   b) passing the handle that points to the previously used color settings.
 *      I couldn't figure out in hell what kind of handle this is on
 *      Windows. I just use a heap handle instead. Shouldn't matter anyway.
 *
 * RETURNS
 *     heap handle of our own copy of the current syscolors in case of
 *                 "set" call, i.e. pPens, pBrushes != NULL.
 *     TRUE (unconditionally !) in case of "restore" call,
 *          i.e. pPens, pBrushes == NULL.
 *     FALSE in case of either pPens != NULL and pBrushes == NULL
 *          or pPens == NULL and pBrushes != NULL.
 *
 * I'm not sure whether this implementation is 100% correct. [AM]
 */

static HPEN SysColorPens[COLOR_MENUBAR + 1];
static HBRUSH SysColorBrushes[COLOR_MENUBAR + 1];

DWORD_PTR
WINAPI
SetSysColorsTemp(const COLORREF *pPens,
                 const HBRUSH *pBrushes,
				 DWORD_PTR n)
{
    DWORD i;

    if (pPens && pBrushes) /* "set" call */
    {
        /* allocate our structure to remember old colors */
        LPVOID pOldCol = HeapAlloc(GetProcessHeap(), 0, sizeof(DWORD)+n*sizeof(HPEN)+n*sizeof(HBRUSH));
        LPVOID p = pOldCol;
        *(DWORD_PTR *)p = n; p = (char*)p + sizeof(DWORD);
        memcpy(p, SysColorPens, n*sizeof(HPEN)); p = (char*)p + n*sizeof(HPEN);
        memcpy(p, SysColorBrushes, n*sizeof(HBRUSH)); p = (char*)p + n*sizeof(HBRUSH);

        for (i=0; i < n; i++)
        {
            SysColorPens[i] = CreatePen( PS_SOLID, 1, pPens[i] );
            SysColorBrushes[i] = pBrushes[i];
        }

        return (DWORD_PTR) pOldCol;
    }
    if (!pPens && !pBrushes) /* "restore" call */
    {
        LPVOID pOldCol = (LPVOID)n;
        LPVOID p = pOldCol;
        DWORD nCount = *(DWORD *)p;
        p = (char*)p + sizeof(DWORD);

        for (i=0; i < nCount; i++)
        {
            DeleteObject(SysColorPens[i]);
            SysColorPens[i] = *(HPEN *)p; p = (char*)p + sizeof(HPEN);
        }
        for (i=0; i < nCount; i++)
        {
            SysColorBrushes[i] = *(HBRUSH *)p; p = (char*)p + sizeof(HBRUSH);
        }
        /* get rid of storage structure */
        HeapFree(GetProcessHeap(), 0, pOldCol);

        return TRUE;
    }
    return FALSE;
}

/*
 * @unimplemented
 */
HDESK
WINAPI
GetInputDesktop ( VOID )
{
  UNIMPLEMENTED;
  return FALSE;
}

/*
 * @unimplemented
 */
BOOL
WINAPI
GetAccCursorInfo ( PCURSORINFO pci )
{
  UNIMPLEMENTED;
  return FALSE;
}

/*
 * @unimplemented
 */
LONG
WINAPI
CsrBroadcastSystemMessageExW(
    DWORD dwflags,
    LPDWORD lpdwRecipients,
    UINT uiMessage,
    WPARAM wParam,
    LPARAM lParam,
    PBSMINFO pBSMInfo)
{
  UNIMPLEMENTED;
  return FALSE;
}

/*
 * @implemented
 */
UINT
WINAPI
GetRawInputDeviceInfoA(
    _In_opt_ HANDLE hDevice,
    _In_ UINT uiCommand,
    _Inout_opt_ LPVOID pData,
    _Inout_ PUINT pcbSize)
{
    UINT Ret;
    LPVOID pDataW = pData;
    UINT cbSize = *pcbSize;

    if (uiCommand == RIDI_DEVICENAME && pData)
    {
        pDataW = HeapAlloc(GetProcessHeap(), 0, cbSize * sizeof(WCHAR));
        if (!pDataW)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return (UINT)-1;
        }
    }

    Ret = NtUserGetRawInputDeviceInfo(hDevice, uiCommand, pDataW, &cbSize);
    if (Ret >= 0 && uiCommand == RIDI_DEVICENAME && pDataW)
    {
        if (WideCharToMultiByte(CP_THREAD_ACP, 0, pDataW, cbSize, pData, *pcbSize, NULL, NULL) == 0)
            Ret = (UINT)-1;
    }
    if (pData != pDataW)
        HeapFree(GetProcessHeap(), 0, pDataW);
    *pcbSize = cbSize;
    return Ret;
}

/*
 * @unimplemented
 */
BOOL
WINAPI
AlignRects(LPRECT rect, DWORD b, DWORD c, DWORD d)
{
  UNIMPLEMENTED;
  return FALSE;
}

/*
 * @implemented
 */
LRESULT
WINAPI
DefRawInputProc(
    PRAWINPUT* paRawInput,
    INT nInput,
    UINT cbSizeHeader)
{
  if (cbSizeHeader == sizeof(RAWINPUTHEADER))
     return S_OK;
  return 1;
}

/*
 * @implemented
 */
UINT
WINAPI
DECLSPEC_HOTPATCH
GetRawInputBuffer(
    _In_opt_ PRAWINPUT pData,
    _Inout_ PUINT pcbSize,
    _In_ UINT cbSizeHeader)
{
    PCLIENTTHREADINFO pcti = WOW64_CAST_TO_PTR(GetWin32ClientInfo()->pClientThreadInfo);

    if (!pcbSize || cbSizeHeader != sizeof(RAWINPUTHEADER))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return (UINT)-1;
    }

    if (!pcti || !(pcti->fsWakeBits & QS_RAWINPUT))
    {
        *pcbSize = 0;
        return 0;
    }

    return NtUserGetRawInputBuffer(pData, pcbSize, cbSizeHeader);
}

/*
 * @unimplemented
 */
BOOL WINAPI DisplayExitWindowsWarnings(ULONG flags)
{
  UNIMPLEMENTED;
  return FALSE;
}

/*
 * @unimplemented
 */
BOOL WINAPI ReasonCodeNeedsBugID(ULONG reasoncode)
{
  UNIMPLEMENTED;
  return FALSE;
}

/*
 * @unimplemented
 */
BOOL WINAPI ReasonCodeNeedsComment(ULONG reasoncode)
{
  UNIMPLEMENTED;
  return FALSE;
}

/*
 * @unimplemented
 */
BOOL WINAPI CtxInitUser32(VOID)
{
  UNIMPLEMENTED;
  return FALSE;
}

/*
 * @unimplemented
 */
BOOL WINAPI EnterReaderModeHelper(HWND hwnd)
{
  UNIMPLEMENTED;
  return FALSE;
}

/*
 * @unimplemented
 */
VOID WINAPI InitializeLpkHooks(FARPROC *hookfuncs)
{
  UNIMPLEMENTED;
}

/*
 * @unimplemented
 */
WORD WINAPI InitializeWin32EntryTable(UCHAR* EntryTablePlus0x1000)
{
  UNIMPLEMENTED;
  return FALSE;
}

/*
 * @unimplemented
 */
VOID WINAPI AllowForegroundActivation(VOID)
{
  UNIMPLEMENTED;
}

/*
 * @unimplemented
 */
VOID WINAPI ShowStartGlass(DWORD unknown)
{
  UNIMPLEMENTED;
}

/*
 * @implemented
 */
DWORD WINAPI GetMenuIndex(HMENU hMenu, HMENU hSubMenu)
{
  return NtUserGetMenuIndex(hMenu, hSubMenu);
}

/*
 * @unimplemented
 */
DWORD WINAPI UserRegisterWowHandlers(PVOID Unknown1, PVOID Unknown2)
{
  UNIMPLEMENTED;
  return 0;
}

BOOL
WINAPI
BuildReasonArray(PVOID Pointer)
{
    UNIMPLEMENTED;
    return FALSE;
}

VOID
WINAPI
CreateSystemThreads(DWORD Unused)
{
    /* Thread call for remote processes (non-CSRSS) only */
    NtUserxCreateSystemThreads(TRUE);
    ExitThread(0);
}

BOOL
WINAPI
DestroyReasons(PVOID Pointer)
{
    UNIMPLEMENTED;
    return FALSE;
}

NTSTATUS
WINAPI
DeviceEventWorker(HWND hwnd, WPARAM wParam, LPARAM lParam, DWORD Data, ULONG_PTR *uResult)
{
    USER_API_MESSAGE ApiMessage;
    PUSER_DEVICE_EVENT_MSG pusem = &ApiMessage.Data.DeviceEventMsg;

    pusem->hwnd = (LPC_PTRTYPE(HWND))(ULONG_PTR)hwnd;
    pusem->wParam = wParam;
    pusem->lParam = lParam;
    pusem->Data = Data;
    pusem->Result = 0;

    TRACE("DeviceEventWorker : hwnd %p, wParam %d, lParam %d, Data %d, uResult %p\n", hwnd, wParam, lParam, Data, uResult);

    if ( lParam == 0 )
    {
        CsrClientCallServer( (PCSR_API_MESSAGE)&ApiMessage,
                              NULL,
                              CSR_CREATE_API_NUMBER( USERSRV_SERVERDLL_INDEX, UserpDeviceEvent ),
                              sizeof(*pusem) );
    }
    else
    {
        PCSR_CAPTURE_BUFFER pcsrcb = NULL;
        PDEV_BROADCAST_HDR pdev_br = (PDEV_BROADCAST_HDR)lParam;
        ULONG BufferSize = pdev_br->dbch_size;

        pcsrcb = CsrAllocateCaptureBuffer( 1, BufferSize );

        if ( !pcsrcb )
        {
            return STATUS_NO_MEMORY;
        }

        CsrCaptureMessageBufferNative( pcsrcb, (PVOID)lParam, BufferSize, (LPC_PVOID*)&pusem->lParam );

        CsrClientCallServer( (PCSR_API_MESSAGE)&ApiMessage,
                              pcsrcb,
                              CSR_CREATE_API_NUMBER( USERSRV_SERVERDLL_INDEX, UserpDeviceEvent ),
                              sizeof(*pusem) );

        CsrFreeCaptureBuffer( pcsrcb );
    }

    if (NT_SUCCESS(ApiMessage.Status))
    {
        *uResult = pusem->Result;
    }

    return ApiMessage.Status;
}

BOOL
WINAPI
GetReasonTitleFromReasonCode(DWORD dw1, DWORD dw2, DWORD dw3)
{
    UNIMPLEMENTED;
    return FALSE;
}

BOOL
WINAPI
IsSETEnabled(VOID)
{
    /*
     * Determines whether the Shutdown Event Tracker is enabled.
     *
     * See http://undoc.airesoft.co.uk/user32.dll/IsSETEnabled.php
     * for more information.
     */
    UNIMPLEMENTED;
    return FALSE;
}

BOOL
WINAPI
RecordShutdownReason(DWORD dw0)
{
    UNIMPLEMENTED;
    return FALSE;
}

BOOL
WINAPI
UserLpkTabbedTextOut(
    DWORD dw1,
    DWORD dw2,
    DWORD dw3,
    DWORD dw4,
    DWORD dw5,
    DWORD dw6,
    DWORD dw7,
    DWORD dw8,
    DWORD dw9,
    DWORD dw10,
    DWORD dw11,
    DWORD dw12)
{
    UNIMPLEMENTED;
    return FALSE;
}

BOOL
WINAPI
Win32PoolAllocationStats(DWORD dw1, DWORD dw2, DWORD dw3, DWORD dw4, DWORD dw5)
{
    UNIMPLEMENTED;
    return FALSE;
}


/* DPI-aware variants of pre-existing window APIs and the timer extension.
 * All of PawOS has one dpi, the size of everything (win32ss/user/ntuser/scale.c), and
 * every program is told the truth about it, also those that never heard of it. */

static int ScaleToDpi(int value, UINT dpi)
{
    UINT system = GetDpiForSystem();
    return (dpi == system || !dpi || !system) ? value : MulDiv(value, dpi, system);
}

static void ScaleFontToDpi(LONG *height, UINT dpi)
{
    *height = ScaleToDpi(*height, dpi);
}

BOOL WINAPI AdjustWindowRectExForDpi(LPRECT lpRect, DWORD dwStyle, BOOL bMenu, DWORD dwExStyle, UINT dpi)
{
    RECT border = { 0, 0, 0, 0 };

    if (!lpRect || !AdjustWindowRectEx(&border, dwStyle, bMenu, dwExStyle))
        return FALSE;
    lpRect->left += ScaleToDpi(border.left, dpi);
    lpRect->top += ScaleToDpi(border.top, dpi);
    lpRect->right += ScaleToDpi(border.right, dpi);
    lpRect->bottom += ScaleToDpi(border.bottom, dpi);
    return TRUE;
}

BOOL WINAPI AreDpiAwarenessContextsEqual(HANDLE dpiContextA, HANDLE dpiContextB)
{
    return dpiContextA == dpiContextB;
}

BOOL WINAPI IsValidDpiAwarenessContext(DPI_AWARENESS_CONTEXT dpiContext)
{
    switch ((LONG_PTR)dpiContext)
    {
        case (LONG_PTR)DPI_AWARENESS_CONTEXT_UNAWARE:
        case (LONG_PTR)DPI_AWARENESS_CONTEXT_SYSTEM_AWARE:
        case (LONG_PTR)DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE:
        case (LONG_PTR)DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2:
        case (LONG_PTR)DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED:
            return TRUE;

        default:
            return FALSE;
    }
}

BOOL WINAPI EnableNonClientDpiScaling(HWND hwnd)
{
    UNREFERENCED_PARAMETER(hwnd);
    return TRUE;
}

int WINAPI GetSystemMetricsForDpi(int nIndex, UINT dpi)
{
    int value = GetSystemMetrics(nIndex);

    switch (nIndex)
    {
        case SM_CXVSCROLL: case SM_CYHSCROLL: case SM_CYVTHUMB: case SM_CXHTHUMB:
        case SM_CYVSCROLL: case SM_CXHSCROLL: case SM_CXICON: case SM_CYICON:
        case SM_CXCURSOR: case SM_CYCURSOR: case SM_CXSIZE: case SM_CYSIZE:
        case SM_CXDLGFRAME: case SM_CYDLGFRAME: case SM_CXFRAME: case SM_CYFRAME:
        case SM_CXICONSPACING: case SM_CYICONSPACING: case SM_CXSMICON: case SM_CYSMICON:
        case SM_CXSMSIZE: case SM_CYSMSIZE: case SM_CXMENUSIZE: case SM_CYMENUSIZE:
        case SM_CXMENUCHECK: case SM_CYMENUCHECK: case SM_CXMIN: case SM_CYMIN:
        case SM_CXMINTRACK: case SM_CYMINTRACK: case SM_CXMINIMIZED: case SM_CYMINIMIZED:
        case SM_CXDRAG: case SM_CYDRAG:
            return ScaleToDpi(value, dpi);
        case SM_CYCAPTION: case SM_CYSMCAPTION: case SM_CYMENU:
            /* one thin line comes on top of these */
            return ScaleToDpi(value - 1, dpi) + 1;
        default:
            return value;
    }
}

static DPI_AWARENESS_CONTEXT ProcessDpiContext = DPI_AWARENESS_CONTEXT_SYSTEM_AWARE;

/* It changes nothing here, but the process and every thread remember what they asked for.
 * Chromium switches back and forth around each picture it draws. */
static DWORD DpiContextTlsIndex = TLS_OUT_OF_INDEXES;

static DWORD GetDpiContextTlsIndex(VOID)
{
    DWORD Index = InterlockedCompareExchange((PLONG)&DpiContextTlsIndex, 0, 0);
    DWORD NewIndex;

    if (Index != TLS_OUT_OF_INDEXES)
        return Index;

    NewIndex = TlsAlloc();
    if (NewIndex == TLS_OUT_OF_INDEXES)
        return NewIndex;

    Index = InterlockedCompareExchange((PLONG)&DpiContextTlsIndex, NewIndex, TLS_OUT_OF_INDEXES);
    if (Index == TLS_OUT_OF_INDEXES)
        return NewIndex;

    TlsFree(NewIndex);
    return Index;
}

HANDLE WINAPI GetThreadDpiAwarenessContext(VOID)
{
    DWORD LastError = GetLastError();
    DWORD Index = GetDpiContextTlsIndex();
    HANDLE Context = NULL;

    if (Index != TLS_OUT_OF_INDEXES)
        Context = TlsGetValue(Index);

    SetLastError(LastError);
    return Context ? Context : (HANDLE)ProcessDpiContext;
}

DPI_AWARENESS_CONTEXT WINAPI SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT dpiContext)
{
    HANDLE Previous;
    DWORD Index;

    if (!IsValidDpiAwarenessContext(dpiContext))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    Previous = GetThreadDpiAwarenessContext();
    Index = GetDpiContextTlsIndex();
    if (Index == TLS_OUT_OF_INDEXES || !TlsSetValue(Index, (PVOID)dpiContext))
        return NULL;

    return (DPI_AWARENESS_CONTEXT)Previous;
}

HANDLE WINAPI GetWindowDpiAwarenessContext(HWND hwnd)
{
    if (!IsWindow(hwnd))
    {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return NULL;
    }
    return (HANDLE)ProcessDpiContext;
}

BOOL WINAPI SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT context)
{
    if (!IsValidDpiAwarenessContext(context))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    ProcessDpiContext = context;
    return TRUE;
}

BOOL WINAPI SetProcessDpiAwarenessInternal(DPI_AWARENESS awareness)
{
    switch (awareness)
    {
        case DPI_AWARENESS_UNAWARE:
            return SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
        case DPI_AWARENESS_SYSTEM_AWARE:
            return SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
        case DPI_AWARENESS_PER_MONITOR_AWARE:
            return SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
        default:
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
    }
}

DPI_AWARENESS WINAPI GetAwarenessFromDpiAwarenessContext(DPI_AWARENESS_CONTEXT context)
{
    switch ((LONG_PTR)context)
    {
        case (LONG_PTR)DPI_AWARENESS_CONTEXT_UNAWARE:
        case (LONG_PTR)DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED:
            return DPI_AWARENESS_UNAWARE;
        case (LONG_PTR)DPI_AWARENESS_CONTEXT_SYSTEM_AWARE:
            return DPI_AWARENESS_SYSTEM_AWARE;
        case (LONG_PTR)DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE:
        case (LONG_PTR)DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2:
            return DPI_AWARENESS_PER_MONITOR_AWARE;
        default:
            return DPI_AWARENESS_INVALID;
    }
}

BOOL WINAPI GetProcessDpiAwarenessInternal(HANDLE process, DPI_AWARENESS *awareness)
{
    if (!awareness)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    /* what others asked for isn't kept, they all get the true dpi anyway */
    if (!process || process == GetCurrentProcess() || GetProcessId(process) == GetCurrentProcessId())
        *awareness = GetAwarenessFromDpiAwarenessContext(ProcessDpiContext);
    else
        *awareness = DPI_AWARENESS_SYSTEM_AWARE;
    return TRUE;
}

BOOL WINAPI IsProcessDPIAware(VOID)
{
    return GetAwarenessFromDpiAwarenessContext(ProcessDpiContext) != DPI_AWARENESS_UNAWARE;
}

BOOL WINAPI SetProcessDPIAware(VOID)
{
    return SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
}

UINT WINAPI GetDpiFromDpiAwarenessContext(DPI_AWARENESS_CONTEXT context)
{
    /* 0 stands for "depends on the screen" */
    if (GetAwarenessFromDpiAwarenessContext(context) == DPI_AWARENESS_PER_MONITOR_AWARE)
        return 0;
    return IsValidDpiAwarenessContext(context) ? GetDpiForSystem() : 0;
}

UINT WINAPI GetSystemDpiForProcess(HANDLE process)
{
    UNREFERENCED_PARAMETER(process);
    return GetDpiForSystem();
}

BOOL WINAPI LogicalToPhysicalPointForPerMonitorDPI(HWND hwnd, POINT *point)
{
    return point && (!hwnd || IsWindow(hwnd));
}

BOOL WINAPI PhysicalToLogicalPointForPerMonitorDPI(HWND hwnd, POINT *point)
{
    return point && (!hwnd || IsWindow(hwnd));
}

BOOL WINAPI SystemParametersInfoForDpi(UINT uiAction, UINT uiParam, PVOID pvParam, UINT fWinIni, UINT dpi)
{
    if (!SystemParametersInfoW(uiAction, uiParam, pvParam, fWinIni))
        return FALSE;

    switch (uiAction)
    {
        case SPI_GETNONCLIENTMETRICS:
        {
            NONCLIENTMETRICSW *ncm = pvParam;
            ncm->iBorderWidth = ScaleToDpi(ncm->iBorderWidth, dpi);
            ncm->iScrollWidth = ScaleToDpi(ncm->iScrollWidth, dpi);
            ncm->iScrollHeight = ScaleToDpi(ncm->iScrollHeight, dpi);
            ncm->iCaptionWidth = ScaleToDpi(ncm->iCaptionWidth, dpi);
            ncm->iCaptionHeight = ScaleToDpi(ncm->iCaptionHeight, dpi);
            ncm->iSmCaptionWidth = ScaleToDpi(ncm->iSmCaptionWidth, dpi);
            ncm->iSmCaptionHeight = ScaleToDpi(ncm->iSmCaptionHeight, dpi);
            ncm->iMenuWidth = ScaleToDpi(ncm->iMenuWidth, dpi);
            ncm->iMenuHeight = ScaleToDpi(ncm->iMenuHeight, dpi);
            ScaleFontToDpi(&ncm->lfCaptionFont.lfHeight, dpi);
            ScaleFontToDpi(&ncm->lfSmCaptionFont.lfHeight, dpi);
            ScaleFontToDpi(&ncm->lfMenuFont.lfHeight, dpi);
            ScaleFontToDpi(&ncm->lfStatusFont.lfHeight, dpi);
            ScaleFontToDpi(&ncm->lfMessageFont.lfHeight, dpi);
            break;
        }
        case SPI_GETICONTITLELOGFONT:
            ScaleFontToDpi(&((LOGFONTW *)pvParam)->lfHeight, dpi);
            break;
        case SPI_GETICONMETRICS:
        {
            ICONMETRICSW *im = pvParam;
            im->iHorzSpacing = ScaleToDpi(im->iHorzSpacing, dpi);
            im->iVertSpacing = ScaleToDpi(im->iVertSpacing, dpi);
            ScaleFontToDpi(&im->lfFont.lfHeight, dpi);
            break;
        }
    }
    return TRUE;
}

/* Win8/10 pointer-input API stubs. The installer probes for these to
 * detect touch/pen capability; reporting failure makes it fall back to
 * mouse-only input. */

static LONG mouse_in_pointer = -1;

BOOL WINAPI EnableMouseInPointer(BOOL enable)
{
    LONG value = !!enable;
    LONG previous = InterlockedCompareExchange(&mouse_in_pointer, value, -1);

    if (previous == -1 || previous == value)
        return TRUE;

    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

BOOL WINAPI IsMouseInPointerEnabled(VOID)
{
    return InterlockedCompareExchange(&mouse_in_pointer, -1, -1) == TRUE;
}

BOOL WINAPI GetPointerDeviceRects(HANDLE device, RECT *pointerDeviceRect, RECT *displayRect)
{
    UNREFERENCED_PARAMETER(device);
    if (pointerDeviceRect) SetRectEmpty(pointerDeviceRect);
    if (displayRect) SetRectEmpty(displayRect);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI GetPointerFrameTouchInfo(UINT32 pointerId, UINT32 *pointerCount, PVOID touchInfo)
{
    UNREFERENCED_PARAMETER(pointerId);
    UNREFERENCED_PARAMETER(touchInfo);
    if (pointerCount) *pointerCount = 0;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI GetPointerFrameTouchInfoHistory(UINT32 pointerId, UINT32 *entriesCount, UINT32 *pointerCount, PVOID touchInfo)
{
    UNREFERENCED_PARAMETER(pointerId);
    UNREFERENCED_PARAMETER(touchInfo);
    if (entriesCount) *entriesCount = 0;
    if (pointerCount) *pointerCount = 0;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI GetPointerPenInfo(UINT32 pointerId, PVOID penInfo)
{
    UNREFERENCED_PARAMETER(pointerId);
    UNREFERENCED_PARAMETER(penInfo);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI GetPointerPenInfoHistory(UINT32 pointerId, UINT32 *entriesCount, PVOID penInfo)
{
    UNREFERENCED_PARAMETER(pointerId);
    UNREFERENCED_PARAMETER(penInfo);
    if (entriesCount) *entriesCount = 0;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI SkipPointerFrameMessages(UINT32 pointerId)
{
    UNREFERENCED_PARAMETER(pointerId);
    return TRUE;
}

/* PawOS snaps windows by moving them, and doesn't keep a note about it */
BOOL WINAPI IsWindowArranged(HWND hWnd)
{
    UNREFERENCED_PARAMETER(hWnd);
    return FALSE;
}

BOOL WINAPI InjectSyntheticPointerInput(HANDLE device, CONST VOID *pointerInfo, UINT32 count)
{
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(pointerInfo);
    UNREFERENCED_PARAMETER(count);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

/* A screen reader asks for all touches here. There are none to hand on yet. */
BOOL WINAPI RegisterPointerInputTarget(HWND hwnd, DWORD pointerType)
{
    UNREFERENCED_PARAMETER(hwnd);
    UNREFERENCED_PARAMETER(pointerType);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

BOOL WINAPI RegisterPointerInputTargetEx(HWND hwnd, DWORD pointerType, BOOL fObserve)
{
    UNREFERENCED_PARAMETER(fObserve);
    return RegisterPointerInputTarget(hwnd, pointerType);
}

BOOL WINAPI UnregisterPointerInputTarget(HWND hwnd, DWORD pointerType)
{
    return RegisterPointerInputTarget(hwnd, pointerType);
}

BOOL WINAPI UnregisterPointerInputTargetEx(HWND hwnd, DWORD pointerType)
{
    return RegisterPointerInputTarget(hwnd, pointerType);
}

/* PawOS doesn't put a pale copy in front of a window that stopped answering */
HWND WINAPI GhostWindowFromHungWindow(HWND hwnd)
{
    UNREFERENCED_PARAMETER(hwnd);
    return NULL;
}

HWND WINAPI HungWindowFromGhostWindow(HWND hwnd)
{
    UNREFERENCED_PARAMETER(hwnd);
    return NULL;
}
