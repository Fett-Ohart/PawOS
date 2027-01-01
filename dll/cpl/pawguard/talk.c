/*
 * PROJECT:     Paw Guard window
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Talks to the firewall and the scanner, remembers what happened lately
 */

#include "guard.h"
#include <winver.h>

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
    WCHAR szDrive[3] = L"A:", szTarget[MAX_PATH], szWindows[MAX_PATH];
    UINT i;
    SIZE_T cch;

    /* A drive can have two letters. PawOS's own files keep the one that PawOS itself uses, so ask
       for that one first. The live system has C: and X: for the same drive. */
    GetWindowsDirectoryW(szWindows, _countof(szWindows));
    for (i = 0; i <= 26; i++)
    {
        szDrive[0] = i ? L'A' + i - 1 : szWindows[0];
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

VOID
AboutFile(PCWSTR Path, PCWSTR Field, PWSTR Out, SIZE_T cchOut)
{
    struct { WORD Language, CodePage; } *Translation;
    WCHAR szQuery[80];
    DWORD cb, dwUnused;
    PVOID pInfo;
    PWSTR Text;
    UINT cch;
    SIZE_T i;

    Out[0] = 0;
    cb = GetFileVersionInfoSizeW(Path, &dwUnused);
    pInfo = cb && cb < 1024 * 1024 ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb) : NULL;
    if (!pInfo)
        return;
    if (GetFileVersionInfoW(Path, 0, cb, pInfo) &&
        VerQueryValueW(pInfo, L"\\VarFileInfo\\Translation", (PVOID*)&Translation, &cch) && cch >= sizeof(*Translation))
    {
        StringCchPrintfW(szQuery, _countof(szQuery), L"\\StringFileInfo\\%04x%04x\\%s",
                         Translation->Language, Translation->CodePage, Field);
        if (VerQueryValueW(pInfo, szQuery, (PVOID*)&Text, &cch) && cch)
        {
            /* It is a stranger's text on our card: one short line, nothing else */
            for (i = 0; i < cch && Text[i] && i + 1 < min(cchOut, 60); i++)
                Out[i] = Text[i] < L' ' || (Text[i] >= 0x2000 && Text[i] <= 0x206F) ? L' ' : Text[i];
            while (i && Out[i - 1] == L' ')
                i--;
            Out[i] = 0;
        }
    }
    HeapFree(GetProcessHeap(), 0, pInfo);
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
NoteEvent(EVENT_KIND Kind, ULONG Bark, PCWSTR Name, PCWSTR Path)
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
            if (All[i].Kind == (ULONG)Kind && All[i].Bark == Bark && !_wcsicmp(All[i].Path, Path))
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
        All[0].Bark = Bark;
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

BOOL
ForgetBarks(VOID)
{
    HANDLE hMutex = LockEvents();
    PGUARD_EVENT All;
    ULONG Count, i, Kept = 0;
    LONG lError = ERROR_NOT_ENOUGH_MEMORY;
    HKEY hKey;

    All = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MAX_EVENTS * sizeof(*All));
    if (All)
    {
        Count = LoadEvents(All, MAX_EVENTS);
        for (i = 0; i < Count; i++)
        {
            if (All[i].Kind != EventBark)
                All[Kept++] = All[i];
        }
        lError = ERROR_SUCCESS;
        if (Kept != Count)
        {
            lError = RegOpenKeyExW(HKEY_CURRENT_USER, EVENT_KEY, 0, KEY_SET_VALUE, &hKey);
            if (lError == ERROR_SUCCESS)
            {
                /* As long as before, so that zeros go over the old lines, then shorter */
                ZeroMemory(All + Kept, (Count - Kept) * sizeof(*All));
                RegSetValueExW(hKey, L"Lately", 0, REG_BINARY, (PBYTE)All, Count * sizeof(*All));
                lError = RegSetValueExW(hKey, L"Lately", 0, REG_BINARY, (PBYTE)All, Kept * sizeof(*All));
                RegCloseKey(hKey);
            }
        }
        HeapFree(GetProcessHeap(), 0, All);
    }
    UnlockEvents(hMutex);
    return lError == ERROR_SUCCESS;
}

/* GOOD REASONS ***************************************************************/

UINT
WhyOdd(PCWSTR Win32Path)
{
    switch (PgWhyOdd(Win32Path))
    {
        case PG_ODD_DISGUISE:   return IDS_ODD_DISGUISE;
        case PG_ODD_SYSTEM:     return IDS_ODD_SYSTEM;
        case PG_ODD_TEMP:       return IDS_ODD_TEMP;
        case PG_ODD_HIDDEN:     return IDS_ODD_HIDDEN;
    }
    return 0;
}
