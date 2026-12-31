/*
 * PROJECT:     Paw Guard window
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Talks to the firewall and the scanner, remembers what happened lately
 */

#include "guard.h"

#define EVENT_KEY   L"Software\\PawOS\\Paw Guard"

/* THE FIREWALL, IN TCPIP.SYS *************************************************/

BOOL
FirewallCall(DWORD dwCode, PVOID pIn, DWORD cbIn, PVOID pOut, DWORD cbOut)
{
    DWORD cbReturned = 0;
    HANDLE hDevice;
    BOOL bResult;

    hDevice = CreateFileW(PAWFW_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return FALSE;

    bResult = DeviceIoControl(hDevice, dwCode, pIn, cbIn, pOut, cbOut, &cbReturned, NULL);
    CloseHandle(hDevice);
    return bResult && cbReturned == cbOut;
}

BOOL
FirewallDecide(PCWSTR Program, ULONG Action)
{
    PAWFW_RULE Rule;

    ZeroMemory(&Rule, sizeof(Rule));
    Rule.Action = Action;
    StringCchCopyW(Rule.Program, _countof(Rule.Program), Program);
    return FirewallCall(IOCTL_PAWFW_SET_RULE, &Rule, sizeof(Rule), NULL, 0);
}

ULONG
FirewallDecision(PCWSTR Program)
{
    PAWFW_RULE Rule;
    ULONG Index;

    for (Index = 0; Index < PAWFW_MAX_RULES; Index++)
    {
        if (!FirewallCall(IOCTL_PAWFW_GET_RULE, &Index, sizeof(Index), &Rule, sizeof(Rule)))
            break;
        if (!_wcsicmp(Rule.Program, Program))
            return Rule.Action;
    }
    return PAWFW_FORGET;
}

/* THE SCANNER, PAWGUARD.EXE **************************************************/

DWORD
GuardCall(ULONG Command, ULONG Value, ULONGLONG Id, PCWSTR Path, PPAWGUARD_REPLY Reply)
{
    PAWGUARD_CALL Call;
    DWORD cb, dwStart = GetTickCount();

    ZeroMemory(&Call, sizeof(Call));
    ZeroMemory(Reply, sizeof(*Reply));
    Call.Command = Command;
    Call.Value = Value;
    Call.Id = Id;
    if (Path && FAILED(StringCchCopyW(Call.Path, _countof(Call.Path), Path)))
        return ERROR_FILENAME_EXCED_RANGE;

    while (!CallNamedPipeW(PAWGUARD_PIPE_NAME, &Call, sizeof(Call), Reply, sizeof(*Reply), &cb, 5000))
    {
        /* It talks to one caller at a time. Wait for our turn, else a check would leave files out. */
        if (GetLastError() != ERROR_PIPE_BUSY || GetTickCount() - dwStart > 10000)
            return GetLastError();
        Sleep(5);
    }
    if (cb != sizeof(*Reply))
        return ERROR_INVALID_DATA;
    return Reply->Error;
}

/* TEXT ***********************************************************************/

/* "\Device\HarddiskVolume1\Games\chess.exe" becomes "C:\Games\chess.exe" */
VOID
FriendlyPath(PCWSTR NtPath, PWSTR Out, SIZE_T cchOut)
{
    WCHAR szDrive[3] = L"A:", szTarget[MAX_PATH];
    SIZE_T cch;

    for (; szDrive[0] <= L'Z'; szDrive[0]++)
    {
        if (!QueryDosDeviceW(szDrive, szTarget, _countof(szTarget)))
            continue;

        cch = wcslen(szTarget);
        if (cch && !_wcsnicmp(NtPath, szTarget, cch) && NtPath[cch] == L'\\')
        {
            StringCchPrintfW(Out, cchOut, L"%s%s", szDrive, NtPath + cch);
            return;
        }
    }
    StringCchCopyW(Out, cchOut, NtPath);
}

PCWSTR
FileName(PCWSTR Path)
{
    PCWSTR Slash = wcsrchr(Path, L'\\');
    return Slash ? Slash + 1 : Path;
}

PCWSTR
Words(UINT idString, PCWSTR psz1, PCWSTR psz2)
{
    static WCHAR Buffers[8][768];
    static LONG Next;
    DWORD_PTR Args[2] = { (DWORD_PTR)(psz1 ? psz1 : L""), (DWORD_PTR)(psz2 ? psz2 : L"") };
    PWSTR Out = Buffers[(ULONG)InterlockedIncrement(&Next) % _countof(Buffers)];
    WCHAR szFormat[512];

    Out[0] = 0;
    LoadStringW(hApplet, idString, szFormat, _countof(szFormat));
    FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY,
                   szFormat, 0, 0, Out, _countof(Buffers[0]), (va_list*)Args);
    return Out;
}

/* LATELY *********************************************************************/

static
HANDLE
LockEvents(VOID)
{
    HANDLE hMutex = CreateMutexW(NULL, FALSE, L"Local\\PawGuardLately");

    if (hMutex)
        WaitForSingleObject(hMutex, 2000);
    return hMutex;
}

static
VOID
UnlockEvents(HANDLE hMutex)
{
    if (hMutex)
    {
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
    }
}

static
ULONG
LoadEvents(PGUARD_EVENT Events, ULONG Max)
{
    DWORD cb = Max * sizeof(*Events), dwType;
    ULONG i, Count = 0;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, EVENT_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return 0;
    if (RegQueryValueExW(hKey, L"Lately", NULL, &dwType, (PBYTE)Events, &cb) == ERROR_SUCCESS &&
        dwType == REG_BINARY)
    {
        Count = cb / sizeof(*Events);
    }
    RegCloseKey(hKey);

    for (i = 0; i < Count; i++)
    {
        Events[i].Name[_countof(Events[i].Name) - 1] = 0;
        Events[i].Path[_countof(Events[i].Path) - 1] = 0;
    }
    return Count;
}

ULONG
ReadEvents(PGUARD_EVENT Events, ULONG Max)
{
    HANDLE hMutex = LockEvents();
    PGUARD_EVENT All;
    ULONG Count = 0;

    All = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAX_EVENTS * sizeof(*All));
    if (All)
    {
        Count = min(LoadEvents(All, MAX_EVENTS), Max);
        CopyMemory(Events, All, Count * sizeof(*All));
        HeapFree(GetProcessHeap(), 0, All);
    }
    UnlockEvents(hMutex);
    return Count;
}

VOID
NoteEvent(EVENT_KIND Kind, PCWSTR Name, PCWSTR Path)
{
    HANDLE hMutex = LockEvents();
    PGUARD_EVENT All;
    ULONG Count, i;
    HKEY hKey;

    All = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAX_EVENTS * sizeof(*All));
    if (All)
    {
        Count = LoadEvents(All, MAX_EVENTS);

        /* The same thing again moves to the top instead of filling the list */
        for (i = 0; i < Count; i++)
        {
            if (All[i].Kind == (ULONG)Kind && !_wcsicmp(All[i].Path, Path))
                break;
        }
        if (i == Count)
        {
            if (Count < MAX_EVENTS)
                Count++;
            i = Count - 1;
        }
        MoveMemory(All + 1, All, i * sizeof(*All));
        ZeroMemory(All, sizeof(*All));
        All[0].Kind = Kind;
        GetSystemTimeAsFileTime(&All[0].Time);
        StringCchCopyW(All[0].Name, _countof(All[0].Name), Name ? Name : L"");
        StringCchCopyW(All[0].Path, _countof(All[0].Path), Path);

        if (RegCreateKeyExW(HKEY_CURRENT_USER, EVENT_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
        {
            RegSetValueExW(hKey, L"Lately", 0, REG_BINARY, (PBYTE)All, Count * sizeof(*All));
            RegCloseKey(hKey);
        }
        HeapFree(GetProcessHeap(), 0, All);
    }
    UnlockEvents(hMutex);
}

/* GOOD REASONS ***************************************************************/

static
BOOL
IsOneOf(PCWSTR Name, const PCWSTR *List)
{
    for (; *List; List++)
    {
        if (!_wcsicmp(Name, *List))
            return TRUE;
    }
    return FALSE;
}

static
BOOL
IsHidden(PCWSTR Path)
{
    DWORD dwAttributes = GetFileAttributesW(Path);
    return dwAttributes != INVALID_FILE_ATTRIBUTES && (dwAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM));
}

UINT
WhyOdd(PCWSTR Win32Path)
{
    static const PCWSTR Programs[] = { L".exe", L".scr", L".com", L".pif", L".bat", L".cmd", NULL };
    static const PCWSTR Documents[] =
    {
        L".jpg", L".jpeg", L".png", L".gif", L".bmp", L".pdf", L".txt", L".rtf", L".doc", L".docx",
        L".xls", L".xlsx", L".ppt", L".pptx", L".mp3", L".mp4", L".avi", L".mkv", L".zip", L".htm", L".html", NULL
    };
    static const PCWSTR SystemNames[] =
    {
        L"svchost.exe", L"lsass.exe", L"csrss.exe", L"smss.exe", L"services.exe", L"winlogon.exe",
        L"explorer.exe", L"rundll32.exe", L"userinit.exe", L"spoolsv.exe", L"rpcss.exe", L"pawguard.exe", NULL
    };
    static const PCWSTR TempFolders[] =
    {
        L"\\temp\\", L"\\tmp\\", L"\\temporary internet files\\", L"\\recycler\\", L"\\$recycle.bin\\", NULL
    };
    WCHAR szWork[PAWFW_MAX_PATH], szWindows[MAX_PATH];
    PCWSTR Name = FileName(Win32Path);
    const PCWSTR *Folder;
    PWSTR Dot;
    UINT cch;

    /* "photo.jpg.exe", also with blanks in between to push the end out of sight */
    StringCchCopyW(szWork, _countof(szWork), Name);
    Dot = wcsrchr(szWork, L'.');
    if (Dot && IsOneOf(Dot, Programs))
    {
        do
            *Dot = 0;
        while (Dot > szWork && *--Dot == L' ');
        Dot = wcsrchr(szWork, L'.');
        if (Dot && IsOneOf(Dot, Documents))
            return IDS_ODD_DISGUISE;
    }

    /* A PawOS name in the wrong folder */
    cch = GetWindowsDirectoryW(szWindows, _countof(szWindows));
    if (IsOneOf(Name, SystemNames) &&
        (_wcsnicmp(Win32Path, szWindows, cch) || Win32Path[cch] != L'\\'))
    {
        return IDS_ODD_SYSTEM;
    }

    StringCchCopyW(szWork, _countof(szWork), Win32Path);
    _wcslwr(szWork);
    for (Folder = TempFolders; *Folder; Folder++)
    {
        if (wcsstr(szWork, *Folder))
            return IDS_ODD_TEMP;
    }

    /* The file or its folder is hidden */
    if (IsHidden(szWork))
        return IDS_ODD_HIDDEN;
    Dot = wcsrchr(szWork, L'\\');
    if (Dot && Dot - szWork > 2)
    {
        *Dot = 0;
        if (IsHidden(szWork))
            return IDS_ODD_HIDDEN;
    }
    return 0;
}
