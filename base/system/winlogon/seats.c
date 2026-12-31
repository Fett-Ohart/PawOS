/*
 * PROJECT:     PawOS Winlogon
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Several people logged on at the same time, one of them at the PC
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Windows gives everybody a session with a win32k of their own. Ours can't be
 * loaded more than once, so everybody gets a window station instead: the first
 * one WinSta0, like always, the next one WinSta1 and so on. That is enough to
 * keep windows, clipboard, hot keys and keyboard apart. The welcome screen
 * always stays on WinSta0.
 *
 * WLSESSION holds whoever sits at the PC. The others wait in a list: parked
 * with everything that is theirs, or empty, for the next one who comes.
 */

#include "winlogon.h"
#include <winreg.h>
#include <userenv.h>
#include <sddl.h>
#include <ndk/obfuncs.h>
#include <ndk/sefuncs.h>

typedef struct _WLSEAT
{
    LIST_ENTRY Entry;
    WCHAR WindowStationName[16];
    HWINSTA WindowStation;
    HDESK ApplicationDesktop;
    PVOID GinaContext;
    PWSTR UserName;
    PWSTR Domain;
    LUID LogonId;
    HANDLE UserToken;           /* NULL while nobody is here */
    HANDLE hProfileInfo;
    BOOL ShellIsGone;
} WLSEAT, *PWLSEAT;

static LIST_ENTRY SeatList = { &SeatList, &SeatList };
static ULONG LastSeat = 0;

static PTOKEN_USER
GetUserOfToken(HANDLE Token)
{
    PTOKEN_USER User;
    DWORD Size = 0;

    GetTokenInformation(Token, TokenUser, NULL, 0, &Size);
    if (!Size || !(User = HeapAlloc(GetProcessHeap(), 0, Size)))
        return NULL;
    if (!GetTokenInformation(Token, TokenUser, User, Size, &Size))
    {
        HeapFree(GetProcessHeap(), 0, User);
        return NULL;
    }
    return User;
}

/* Swaps what is in the session and what is in the seat */
static VOID
SwapSeat(PWLSESSION Session, PWLSEAT Seat)
{
    WLSEAT Old = *Seat;

    StringCchCopyW(Seat->WindowStationName, ARRAYSIZE(Seat->WindowStationName), Session->InteractiveWindowStationName);
    Seat->WindowStation = Session->InteractiveWindowStation;
    Seat->ApplicationDesktop = Session->ApplicationDesktop;
    Seat->GinaContext = Session->Gina.Context;
    Seat->UserName = Session->UserName;
    Seat->Domain = Session->Domain;
    Seat->LogonId = Session->LogonId;
    Seat->UserToken = Session->UserToken;
    Seat->hProfileInfo = Session->hProfileInfo;
    Seat->ShellIsGone = Session->ShellIsGone;

    StringCchCopyW(Session->SeatName, ARRAYSIZE(Session->SeatName), Old.WindowStationName);
    Session->InteractiveWindowStationName = Session->SeatName;
    Session->InteractiveWindowStation = Old.WindowStation;
    Session->ApplicationDesktop = Old.ApplicationDesktop;
    Session->Gina.Context = Old.GinaContext;
    Session->UserName = Old.UserName;
    Session->Domain = Old.Domain;
    Session->LogonId = Old.LogonId;
    Session->UserToken = Old.UserToken;
    Session->hProfileInfo = Old.hProfileInfo;
    Session->ShellIsGone = Old.ShellIsGone;
}

/*
 * Names of events, mutexes and so on belong to one person too, or a program that
 * is open at one person's desktop would refuse to start at the other's. Kernel32
 * looks for a directory with the name of the window station. It stays for good.
 */
static BOOL
CreateSeatNames(PCWSTR Station)
{
    static const PCWSTR Links[][2] =
    {
        { L"Global", L"\\BaseNamedObjects" },
        { L"Session", L"\\Sessions\\BNOLINKS" },
        { L"Local", NULL },
        /* These exist once for the PC, but whoever uses them doesn't say so */
        { L"WinSta0_DesktopSwitch", L"\\BaseNamedObjects\\WinSta0_DesktopSwitch" },
        { L"SvcctrlStartEvent_A3752DX", L"\\BaseNamedObjects\\SvcctrlStartEvent_A3752DX" },
    };
    WCHAR Path[64];
    UNICODE_STRING Name, Target;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Parent, Directory, Link;
    PSECURITY_DESCRIPTOR Security = NULL;
    ULONG Size = 0, i;
    NTSTATUS Status;

    /* Whoever may use the usual directory may use this one */
    RtlInitUnicodeString(&Name, L"\\BaseNamedObjects");
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenDirectoryObject(&Parent, READ_CONTROL, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return FALSE;
    NtQuerySecurityObject(Parent, DACL_SECURITY_INFORMATION, NULL, 0, &Size);
    if (Size)
        Security = HeapAlloc(GetProcessHeap(), 0, Size);
    Status = STATUS_NO_MEMORY;
    if (Security)
        Status = NtQuerySecurityObject(Parent, DACL_SECURITY_INFORMATION, Security, Size, &Size);
    NtClose(Parent);

    if (NT_SUCCESS(Status))
    {
        StringCchPrintfW(Path, ARRAYSIZE(Path), L"\\BaseNamedObjects\\%s", Station);
        RtlInitUnicodeString(&Name, Path);
        InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, Security);
        Status = NtCreateDirectoryObject(&Directory, DIRECTORY_ALL_ACCESS, &ObjectAttributes);
    }
    if (!NT_SUCCESS(Status))
    {
        ERR("WL: No names directory for %S (status 0x%08lx)\n", Station, Status);
        if (Security)
            HeapFree(GetProcessHeap(), 0, Security);
        return FALSE;
    }

    /* The handles are kept open on purpose, everything goes away with the last one */
    for (i = 0; i < ARRAYSIZE(Links); i++)
    {
        RtlInitUnicodeString(&Name, Links[i][0]);
        RtlInitUnicodeString(&Target, Links[i][1] ? Links[i][1] : Path);
        InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, Directory, Security);
        Status = NtCreateSymbolicLinkObject(&Link, SYMBOLIC_LINK_ALL_ACCESS, &ObjectAttributes, &Target);
        if (!NT_SUCCESS(Status))
            ERR("WL: No link %S for %S (status 0x%08lx)\n", Links[i][0], Station, Status);
    }
    HeapFree(GetProcessHeap(), 0, Security);
    return TRUE;
}

static PWLSEAT
CreateSeat(PWLSESSION Session)
{
    PWLSEAT Seat;

    Seat = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Seat));
    if (!Seat)
        return NULL;

    StringCchPrintfW(Seat->WindowStationName, ARRAYSIZE(Seat->WindowStationName), L"WinSta%lu", ++LastSeat);
    if (!CreateSeatStation(Seat->WindowStationName, &Seat->WindowStation, &Seat->ApplicationDesktop))
    {
        ERR("WL: No window station for one more person (error %lu)\n", GetLastError());
        HeapFree(GetProcessHeap(), 0, Seat);
        return NULL;
    }

    /* Not worth sending anybody away: some programs just won't start twice */
    CreateSeatNames(Seat->WindowStationName);

    /* The GINA remembers name, password and token of one person per context */
    if (!Session->Gina.Functions.WlxInitialize(Seat->WindowStationName,
                                               (HANDLE)Session,
                                               NULL,
                                               WlxFunctionTable(),
                                               &Seat->GinaContext))
    {
        ERR("WL: The GINA doesn't take one more person\n");
        CloseDesktop(Seat->ApplicationDesktop);
        CloseWindowStation(Seat->WindowStation);
        HeapFree(GetProcessHeap(), 0, Seat);
        return NULL;
    }
    return Seat;
}

/* How many people are logged on but not at the PC */
ULONG
CountParkedUsers(VOID)
{
    PLIST_ENTRY Entry;
    ULONG Count = 0;

    for (Entry = SeatList.Flink; Entry != &SeatList; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, WLSEAT, Entry)->UserToken)
            Count++;
    }
    return Count;
}

/* Win32k says that the shell of somebody who isn't at the PC ended. It starts again when they come back. */
VOID
MarkSeatWithoutShell(DWORD LogonIdLowPart)
{
    PLIST_ENTRY Entry;

    for (Entry = SeatList.Flink; Entry != &SeatList; Entry = Entry->Flink)
    {
        PWLSEAT Seat = CONTAINING_RECORD(Entry, WLSEAT, Entry);

        if (Seat->UserToken && Seat->LogonId.LowPart == LogonIdLowPart)
            Seat->ShellIsGone = TRUE;
    }
}

/* Whoever is at the PC steps aside, the session is empty after this */
BOOL
ParkUser(PWLSESSION Session)
{
    PLIST_ENTRY Entry;
    PWLSEAT Seat = NULL;

    for (Entry = SeatList.Flink; Entry != &SeatList; Entry = Entry->Flink)
    {
        Seat = CONTAINING_RECORD(Entry, WLSEAT, Entry);
        if (!Seat->UserToken)
            break;
        Seat = NULL;
    }
    if (!Seat)
    {
        Seat = CreateSeat(Session);
        if (!Seat)
            return FALSE;
        InsertTailList(&SeatList, &Seat->Entry);
    }

    SwapSeat(Session, Seat);
    return TRUE;
}

/* The next one who is logged on but not at the PC gets into the session, which has to be empty */
BOOL
UnparkNextUser(PWLSESSION Session)
{
    PLIST_ENTRY Entry;

    ASSERT(!Session->UserToken);
    for (Entry = SeatList.Flink; Entry != &SeatList; Entry = Entry->Flink)
    {
        PWLSEAT Seat = CONTAINING_RECORD(Entry, WLSEAT, Entry);

        if (Seat->UserToken)
        {
            SwapSeat(Session, Seat);
            return TRUE;
        }
    }
    return FALSE;
}

/*
 * Somebody just typed their name and password. If they are logged on already,
 * they get back what they left, and what the new logon brought is thrown away.
 */
BOOL
UnparkSameUser(PWLSESSION Session)
{
    PTOKEN_USER New, Old;
    PLIST_ENTRY Entry;
    BOOL Found = FALSE;

    New = GetUserOfToken(Session->UserToken);
    if (!New)
        return FALSE;

    for (Entry = SeatList.Flink; Entry != &SeatList && !Found; Entry = Entry->Flink)
    {
        PWLSEAT Seat = CONTAINING_RECORD(Entry, WLSEAT, Entry);

        if (!Seat->UserToken || !(Old = GetUserOfToken(Seat->UserToken)))
            continue;
        if (EqualSid(New->User.Sid, Old->User.Sid))
        {
            /* This also closes the new token */
            Session->Gina.Functions.WlxLogoff(Session->Gina.Context);
            Session->UserToken = NULL;
            Session->LogonId = LuidNone;
            SwapSeat(Session, Seat);
            Found = TRUE;
        }
        HeapFree(GetProcessHeap(), 0, Old);
    }
    HeapFree(GetProcessHeap(), 0, New);
    return Found;
}

/*
 * Everybody shares one session number, so services that have to know who is at
 * the PC (sound: who may record) read it here. Empty on the welcome screen.
 */
VOID
PublishUser(PWLSESSION Session)
{
    PTOKEN_USER User = Session->UserToken ? GetUserOfToken(Session->UserToken) : NULL;
    PWSTR Sid = NULL;
    HKEY hKey;

    if (User && !ConvertSidToStringSidW(User->User.Sid, &Sid))
        Sid = NULL;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon\\Seat",
                        0, NULL, REG_OPTION_VOLATILE, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hKey, L"ActiveUser", 0, REG_SZ, (const BYTE*)(Sid ? Sid : L""),
                       (Sid ? wcslen(Sid) + 1 : 1) * sizeof(WCHAR));
        RegCloseKey(hKey);
    }

    LocalFree(Sid);
    if (User)
        HeapFree(GetProcessHeap(), 0, User);
}

/* Colors, mouse, wallpaper and so on exist once for the whole PC: take those of whoever came back */
VOID
ApplyUserSettings(PWLSESSION Session)
{
    HKEY hUser, hKey;
    WCHAR Text[MAX_PATH + 1], Path[MAX_PATH + 1];
    DWORD Size, Type;

    if (!ImpersonateLoggedOnUser(Session->UserToken))
    {
        ERR("WL: ImpersonateLoggedOnUser() failed with error %lu\n", GetLastError());
        return;
    }

    UpdatePerUserSystemParameters(1, TRUE);

    if (RegOpenCurrentUser(KEY_READ, &hUser) == ERROR_SUCCESS)
    {
        SetColorsOf(hUser);

        if (RegOpenKeyExW(hUser, L"Control Panel\\Desktop", 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
        {
            ZeroMemory(Text, sizeof(Text));
            Size = sizeof(Text) - sizeof(WCHAR);
            Path[0] = UNICODE_NULL;
            if (RegQueryValueExW(hKey, L"Wallpaper", NULL, &Type, (LPBYTE)Text, &Size) == ERROR_SUCCESS)
                ExpandEnvironmentStringsForUserW(Session->UserToken, Text, Path, ARRAYSIZE(Path));
            SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, Path[0] ? Path : NULL, 0);
            RegCloseKey(hKey);
        }
        RegCloseKey(hUser);
    }
    RevertToSelf();

    SetDefaultLanguage(Session);
}
