/*
 * PROJECT:     PawOS new hardware
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tells the user in one short tray message about a device without a driver,
 *              or one where PawOS's own driver stepped in for the maker's
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Installing runs hidden and one device at a time, so it must not wait for a message.
 * ShowDeviceNotice therefore starts a second rundll32 (DeviceNoticeW). Only one of those
 * stays: a later one hands its device to the first, which shows them all together.
 */

#include "newdev_private.h"

#include <shellapi.h>
#include <shlwapi.h>
#include <strsafe.h>

#define NOTICE_CLASS    L"PawDeviceNotice"
#define NOTICE_ICON     1
#define NOTICE_TIMER    1
#define WM_NOTICE_ICON  (WM_USER + 20)

#define WAIT_FOR_MORE   3000    /* Several devices often arrive together */
#define SHOW_TIME       20000

/* What people call the device. An empty name means: a part inside the PC, say nothing. */
static const struct
{
    PCWSTR Id;
    UINT Name;
} DeviceKinds[] =
{
    { L"PCI\\CC_0280",      IDS_KIND_WIFI },
    { L"PCI\\CC_02",        IDS_KIND_NETWORK },
    { L"PCI\\CC_03",        IDS_KIND_GRAPHICS },
    { L"PCI\\CC_0401",      IDS_KIND_SOUND },
    { L"PCI\\CC_0403",      IDS_KIND_SOUND },
    { L"PCI\\CC_0480",      0 },
    { L"PCI\\CC_0400",      IDS_KIND_TV },
    { L"PCI\\CC_0",         0 },
    { L"PCI\\CC_1",         0 },
    { L"PCI\\",             0 },
    { L"ACPI\\",            0 },
    { L"*",                 0 },
    { L"ROOT\\",            0 },
    { L"HDAUDIO\\",         IDS_KIND_SOUND },
    { L"USB\\CLASS_01",     IDS_KIND_SOUND },
    { L"USB\\CLASS_06",     IDS_KIND_CAMERA },
    { L"USB\\CLASS_07",     IDS_KIND_PRINTER },
    { L"USB\\CLASS_0E",     IDS_KIND_WEBCAM },
    { L"USB\\CLASS_E0",     IDS_KIND_BLUETOOTH },
};

/* A name with this in front: our own driver stepped in */
#define STEPIN_MARK     L'+'

static WCHAR NoticeDevices[256], StepInDevices[256];
static UINT NoticeTaskbarCreated;

static BOOL
FindKind(
    _In_ PCWSTR Ids,
    _Out_ PUINT Name)
{
    UINT i;
    PCWSTR Id;

    /* Try the kinds in their order: the exact ones come before the general ones */
    for (i = 0; i < ARRAYSIZE(DeviceKinds); i++)
    {
        for (Id = Ids; *Id; Id += wcslen(Id) + 1)
        {
            if (_wcsnicmp(Id, DeviceKinds[i].Id, wcslen(DeviceKinds[i].Id)) == 0)
            {
                *Name = DeviceKinds[i].Name;
                return TRUE;
            }
        }
    }

    return FALSE;
}

static BOOL
SetupIsActive(VOID)
{
    DWORD Active = 0, Size = sizeof(Active);
    HKEY hKey;

    /* The desktop from the stick says "Setup" all the time, but nobody restarts it later */
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\MiniNT",
                      0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        RegCloseKey(hKey);
        return FALSE;
    }

    return SHGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", L"SystemSetupInProgress",
                       NULL, &Active, &Size) == ERROR_SUCCESS && Active;
}

/* Setup restarts before there is a desktop: the first one to log on gets the message */
static VOID
RememberDevice(
    _In_ PCWSTR Name)
{
    static const WCHAR Key[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\RunOnce";
    static const WCHAR Start[] = L"rundll32.exe newdev.dll,DeviceNotice ";
    WCHAR Command[512];
    DWORD Size = sizeof(Command);

    PCWSTR Value = *Name == STEPIN_MARK ? NOTICE_CLASS L"2" : NOTICE_CLASS;

    if (SHGetValueW(HKEY_LOCAL_MACHINE, Key, Value, NULL, Command, &Size) != ERROR_SUCCESS)
        StringCchPrintfW(Command, ARRAYSIZE(Command), L"%s%s", Start, Name);
    else if (StrStrIW(Command, *Name == STEPIN_MARK ? Name + 1 : Name))
        return;
    else if (FAILED(StringCchCatW(Command, ARRAYSIZE(Command), L", ")) ||
             FAILED(StringCchCatW(Command, ARRAYSIZE(Command), *Name == STEPIN_MARK ? Name + 1 : Name)))
        return;

    SHSetValueW(HKEY_LOCAL_MACHINE, Key, Value, REG_SZ,
                Command, (wcslen(Command) + 1) * sizeof(WCHAR));
}

static VOID
StartNotice(
    _In_ PDEVINSTDATA DevInstData,
    _In_ BOOL StepIn)
{
    static const DWORD Properties[] = { SPDRP_COMPATIBLEIDS, SPDRP_HARDWAREID };
    static WCHAR Desktop[] = L"WinSta0\\Default";
    WCHAR Ids[1024], Kind[64], Text[130], CommandLine[256], *p;
    PWSTR Name = Text + 1;
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    UINT i, KindId = 0;
    BOOL Found = FALSE;

    ZeroMemory(Text, sizeof(Text));
    for (i = 0; i < ARRAYSIZE(Properties) && !Found; i++)
    {
        ZeroMemory(Ids, sizeof(Ids));
        if (SetupDiGetDeviceRegistryPropertyW(DevInstData->hDevInfo,
                                              &DevInstData->devInfoData,
                                              Properties[i],
                                              NULL,
                                              (PBYTE)Ids,
                                              sizeof(Ids) - 2 * sizeof(WCHAR),
                                              NULL))
        {
            Found = FindKind(Ids, &KindId);
        }
    }

    if (Found && !KindId)
    {
        TRACE("Not worth a message\n");
        return;
    }

    /* Prefer the word people use, else the name the device gives itself */
    if (KindId && LoadStringW(hDllInstance, KindId, Kind, ARRAYSIZE(Kind)))
        StringCchCopyW(Name, ARRAYSIZE(Text) - 1, Kind);
    else if (DevInstData->buffer && *(PWSTR)DevInstData->buffer)
        StringCchCopyW(Name, ARRAYSIZE(Text) - 1, (PWSTR)DevInstData->buffer);
    else if (!SetupDiGetDeviceRegistryPropertyW(DevInstData->hDevInfo, &DevInstData->devInfoData,
                                                SPDRP_DEVICEDESC, NULL, (PBYTE)Name,
                                                (ARRAYSIZE(Text) - 2) * sizeof(WCHAR), NULL))
        return;

    /* The name comes from the device: keep it from changing the command line */
    for (p = Name; *p; p++)
    {
        if (*p < L' ' || *p == L'"')
            *p = L' ';
    }
    if (StepIn)
        *--Name = STEPIN_MARK;

    if (SetupIsActive())
    {
        RememberDevice(Name);
        return;
    }

    StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine),
                     L"rundll32.exe newdev.dll,DeviceNotice %s", Name);

    ZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    /* The installing runs in the desktop of the services, where nobody sees anything */
    StartupInfo.lpDesktop = Desktop;
    if (CreateProcessW(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }
}

/* umpnpmgr notes this when it tries a device once more because other INF files are here */
static BOOL
ToldBefore(
    _In_ PDEVINSTDATA DevInstData)
{
    WCHAR Key[MAX_PATH] = L"SYSTEM\\CurrentControlSet\\Enum\\";
    DWORD Length = lstrlenW(Key);

    return SetupDiGetDeviceInstanceIdW(DevInstData->hDevInfo, &DevInstData->devInfoData,
                                       Key + Length, ARRAYSIZE(Key) - Length, NULL) &&
           SHGetValueW(HKEY_LOCAL_MACHINE, Key, L"PawInfFilesSeen", NULL, NULL, NULL) == ERROR_SUCCESS;
}

VOID
ShowDeviceNotice(
    _In_ PDEVINSTDATA DevInstData)
{
    /* Once is enough: not again after every update */
    if (ToldBefore(DevInstData))
        return;

    StartNotice(DevInstData, FALSE);
}

VOID
ShowStepInNotice(
    _In_ PDEVINSTDATA DevInstData)
{
    StartNotice(DevInstData, TRUE);
}

static VOID
AddDevice(
    _In_ PCWSTR Name)
{
    PWSTR List = NoticeDevices;

    if (*Name == STEPIN_MARK)
    {
        List = StepInDevices;
        Name++;
    }

    /* Two of the same kind are one word */
    if (StrStrIW(List, Name))
        return;

    if (*List)
        StringCchCatW(List, ARRAYSIZE(NoticeDevices), L", ");
    StringCchCatW(List, ARRAYSIZE(NoticeDevices), Name);
}

static BOOL
ShowNotice(
    _In_ HWND hWnd,
    _In_ PCWSTR Devices,
    _In_ UINT Title,
    _In_ UINT Text)
{
    NOTIFYICONDATAW Data;
    WCHAR Format[192];

    ZeroMemory(&Data, sizeof(Data));
    Data.cbSize = sizeof(Data);
    Data.hWnd = hWnd;
    Data.uID = NOTICE_ICON;
    Data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    Data.uCallbackMessage = WM_NOTICE_ICON;
    Data.hIcon = LoadIconW(NULL, IDI_INFORMATION);
    LoadStringW(hDllInstance, Title, Data.szTip, ARRAYSIZE(Data.szTip));
    if (!Shell_NotifyIconW(NIM_ADD, &Data) && !Shell_NotifyIconW(NIM_MODIFY, &Data))
        return FALSE;

    Data.uFlags = NIF_INFO;
    Data.uTimeout = SHOW_TIME;
    Data.dwInfoFlags = NIIF_INFO;
    LoadStringW(hDllInstance, Title, Data.szInfoTitle, ARRAYSIZE(Data.szInfoTitle));
    LoadStringW(hDllInstance, Text, Format, ARRAYSIZE(Format));
    StringCchPrintfW(Data.szInfo, ARRAYSIZE(Data.szInfo), Format, Devices);
    Shell_NotifyIconW(NIM_MODIFY, &Data);
    return TRUE;
}

static LRESULT CALLBACK
NoticeWndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    static BOOL Shown;

    switch (Msg)
    {
        case WM_COPYDATA:
        {
            PCOPYDATASTRUCT Copy = (PCOPYDATASTRUCT)lParam;
            PCWSTR Name = Copy->lpData;

            if (Copy->cbData < sizeof(WCHAR) || Copy->cbData % sizeof(WCHAR) ||
                Name[Copy->cbData / sizeof(WCHAR) - 1] != UNICODE_NULL)
            {
                return FALSE;
            }

            AddDevice(Name);
            Shown = FALSE;
            SetTimer(hWnd, NOTICE_TIMER, WAIT_FOR_MORE, NULL);
            return TRUE;
        }

        case WM_TIMER:
            if (Shown || (!*StepInDevices && !*NoticeDevices))
            {
                DestroyWindow(hWnd);
            }
            else if (*StepInDevices
                     ? ShowNotice(hWnd, StepInDevices, IDS_STEPIN_TITLE, IDS_STEPIN_TEXT)
                     : ShowNotice(hWnd, NoticeDevices, IDS_NOTICE_TITLE, IDS_NOTICE_TEXT))
            {
                /* Both kinds at once: one after the other */
                if (*StepInDevices)
                    *StepInDevices = UNICODE_NULL;
                else
                    *NoticeDevices = UNICODE_NULL;
                Shown = !*NoticeDevices;
                SetTimer(hWnd, NOTICE_TIMER, SHOW_TIME, NULL);
            }
            /* else the taskbar isn't there yet, the timer comes again */
            return 0;

        case WM_NOTICE_ICON:
            if (lParam == WM_LBUTTONUP || lParam == NIN_BALLOONUSERCLICK)
                DestroyWindow(hWnd);
            return 0;

        case WM_DESTROY:
        {
            NOTIFYICONDATAW Data;

            ZeroMemory(&Data, sizeof(Data));
            Data.cbSize = sizeof(Data);
            Data.hWnd = hWnd;
            Data.uID = NOTICE_ICON;
            Shell_NotifyIconW(NIM_DELETE, &Data);
            PostQuitMessage(0);
            return 0;
        }
    }

    if (Msg == NoticeTaskbarCreated && Msg != 0)
    {
        Shown = FALSE;
        SetTimer(hWnd, NOTICE_TIMER, WAIT_FOR_MORE, NULL);
        return 0;
    }

    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* rundll32 newdev.dll,DeviceNotice <name of the device> */
VOID WINAPI
DeviceNoticeW(
    _In_ HWND hWndOwner,
    _In_ HINSTANCE hInstance,
    _In_ LPWSTR Name,
    _In_ INT Show)
{
    WNDCLASSW Class;
    COPYDATASTRUCT Copy;
    DWORD_PTR Result = 0;
    HANDLE hMutex;
    HWND hWnd;
    MSG Msg;

    UNREFERENCED_PARAMETER(hWndOwner);
    UNREFERENCED_PARAMETER(hInstance);
    UNREFERENCED_PARAMETER(Show);

    if (!Name || !*Name)
        return;

    /* One at a time, so that two starting together don't both open a window */
    hMutex = CreateMutexW(NULL, FALSE, NOTICE_CLASS);
    if (hMutex)
        WaitForSingleObject(hMutex, 10000);

    hWnd = FindWindowW(NOTICE_CLASS, NULL);
    if (hWnd)
    {
        Copy.dwData = 0;
        Copy.cbData = (wcslen(Name) + 1) * sizeof(WCHAR);
        Copy.lpData = Name;
        SendMessageTimeoutW(hWnd, WM_COPYDATA, 0, (LPARAM)&Copy, SMTO_NORMAL, 5000, &Result);
    }

    if (!Result)
    {
        ZeroMemory(&Class, sizeof(Class));
        Class.lpfnWndProc = NoticeWndProc;
        Class.hInstance = hDllInstance;
        Class.lpszClassName = NOTICE_CLASS;
        RegisterClassW(&Class);

        NoticeTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        AddDevice(Name);
        hWnd = CreateWindowExW(WS_EX_TOOLWINDOW, NOTICE_CLASS, NULL, WS_POPUP,
                               0, 0, 0, 0, NULL, NULL, hDllInstance, NULL);
        if (hWnd)
            SetTimer(hWnd, NOTICE_TIMER, WAIT_FOR_MORE, NULL);
    }
    else
    {
        hWnd = NULL;
    }

    if (hMutex)
    {
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
    }

    if (!hWnd)
        return;

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        DispatchMessageW(&Msg);
}
