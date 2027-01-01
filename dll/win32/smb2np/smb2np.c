/*
 * PROJECT:     PawOS network files, network provider
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     "Microsoft Windows Network" for Explorer, "net use" and others
 *
 * mpr.dll calls this for drive letters on other computers and for the list of
 * computers. The work is done by the service smb2d, see pawshares.h. Nothing
 * is kept here: a network drive is a link in the system's list of drives, so
 * every program sees the same ones.
 */
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <winuser.h>
#include <winnetwk.h>
#include <npapi.h>
#include <wincred.h>
#include <strsafe.h>
#include <reactos/pawshares.h>
#include "resource.h"

static const WCHAR Provider[] = L"Microsoft Windows Network";
static const WCHAR Prefix[] = L"\\Device\\smb2rdr\\;";
static HINSTANCE Instance;

typedef struct {
    WCHAR Server[256];
    WCHAR Share[256];           /* may be empty */
    WCHAR Rest[MAX_PATH];       /* \path, may be empty */
} REMOTE;

/* ---- helpers ---- */

static DWORD
Ask(PAWSHARES_ASK *Question, PAWSHARES_ANSWER *Answer, DWORD Size)
{
    DWORD Done, Error, Try;

    for (Try = 0; ; Try++)
    {
        if (CallNamedPipeW(PAWSHARES_PIPE, Question, sizeof(*Question), Answer,
                           Size, &Done, PAWSHARES_WAIT))
            return Done >= FIELD_OFFSET(PAWSHARES_ANSWER, Names)
                   ? Answer->Error : ERROR_BAD_NET_RESP;
        Error = GetLastError();
        /* The PC just started? The service comes up in a moment. Nothing to
         * let go of if it isn't there, and on shutting down it's gone for good:
         * whoever waits for it then waits for ever. */
        if (Error != ERROR_FILE_NOT_FOUND || Try == 10 ||
            Question->Ask == PAW_ASK_DISCONNECT)
            break;
        if (Try == 0)
        {
            SC_HANDLE Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
            SC_HANDLE Service = Manager ? OpenServiceW(Manager,
                PAWSHARES_SERVICE, SERVICE_START) : NULL;
            if (Service)
            {
                StartServiceW(Service, 0, NULL);
                CloseServiceHandle(Service);
            }
            if (Manager)
                CloseServiceHandle(Manager);
        }
        Sleep(300);
    }
    return Error == ERROR_FILE_NOT_FOUND ? WN_NO_NETWORK : Error;
}

/* \\server[\share[\path]] */
static BOOL
Split(PCWSTR Name, REMOTE *Remote)
{
    PCWSTR p, q;

    ZeroMemory(Remote, sizeof(*Remote));
    if (!Name || Name[0] != L'\\' || Name[1] != L'\\')
        return FALSE;
    p = Name + 2;
    q = p + wcscspn(p, L"\\");
    if (q == p || q - p >= ARRAYSIZE(Remote->Server))
        return FALSE;
    CopyMemory(Remote->Server, p, (q - p) * sizeof(WCHAR));
    if (!*q || !q[1])
        return TRUE;
    p = q + 1;
    q = p + wcscspn(p, L"\\");
    if (q == p || q - p >= ARRAYSIZE(Remote->Share))
        return FALSE;
    CopyMemory(Remote->Share, p, (q - p) * sizeof(WCHAR));
    if (*q && q[1])
        StringCchCopyW(Remote->Rest, ARRAYSIZE(Remote->Rest), q);
    return TRUE;
}

static BOOL
IsDrive(PCWSTR Name)
{
    return Name && ((Name[0] >= L'A' && Name[0] <= L'Z') ||
                    (Name[0] >= L'a' && Name[0] <= L'z')) &&
           Name[1] == L':' && !Name[2];
}

/* Where a drive letter leads: \\server\share, if it's one of ours */
static BOOL
DriveTarget(WCHAR Letter, PWSTR Target, DWORD Count)
{
    WCHAR Device[3] = { Letter, L':', 0 }, Link[1024];
    PCWSTR p;

    if (!QueryDosDeviceW(Device, Link, ARRAYSIZE(Link)) ||
        _wcsnicmp(Link, Prefix, ARRAYSIZE(Prefix) - 1))
        return FALSE;
    p = wcschr(Link + ARRAYSIZE(Prefix) - 1, L'\\');
    return p && SUCCEEDED(StringCchPrintfW(Target, Count, L"\\%s", p));
}

static BOOL
Remembered(PCWSTR Drive, PCWSTR Remote)
{
    WCHAR Key[] = L"Network\\?", Path[1024];
    DWORD Size = sizeof(Path), Type;
    BOOL Same = FALSE;
    HKEY User, Network;

    Key[8] = Drive[0];
    if (RegOpenCurrentUser(KEY_READ, &User))
        return FALSE;
    if (!RegOpenKeyExW(User, Key, 0, KEY_READ, &Network))
    {
        Same = !RegQueryValueExW(Network, L"RemotePath", NULL, &Type,
                                 (LPBYTE)Path, &Size) && Type == REG_SZ &&
               !lstrcmpiW(Path, Remote);
        RegCloseKey(Network);
    }
    RegCloseKey(User);
    return Same;
}

static BOOL
NeedsPassword(DWORD Error)
{
    switch (Error)
    {
        case ERROR_ACCESS_DENIED:
        case ERROR_LOGON_FAILURE:
        case ERROR_INVALID_PASSWORD:
        case ERROR_BAD_USERNAME:
        case ERROR_ACCOUNT_RESTRICTION:
        case ERROR_ACCOUNT_DISABLED:
        case ERROR_PASSWORD_EXPIRED:
        case ERROR_NO_SUCH_USER:
            return TRUE;
    }
    return FALSE;
}

/* ---- connecting ---- */

/* XP's own window for name and password. TRUE: try again. */
static BOOL
Prompt(HWND Owner, const REMOTE *Remote, PAWSHARES_ASK *Question, BOOL Again)
{
    typedef DWORD (WINAPI *PROMPT)(PCREDUI_INFOW, PCWSTR, PVOID, DWORD, PWSTR,
                                   ULONG, PWSTR, ULONG, PBOOL, DWORD);
    CREDUI_INFOW Info = { sizeof(Info) };
    WCHAR Text[400], Format[200], Caption[300];
    HMODULE Module = LoadLibraryW(L"credui.dll");
    PROMPT Show = Module ? (PROMPT)GetProcAddress(Module,
                                    "CredUIPromptForCredentialsW") : NULL;
    BOOL Save = TRUE, Ok = FALSE;

    if (Show)
    {
        LoadStringW(Instance, IDS_CONNECT_TO, Format, ARRAYSIZE(Format));
        StringCchPrintfW(Caption, ARRAYSIZE(Caption), Format, Remote->Server);
        LoadStringW(Instance, Again ? IDS_WRONG_PASSWORD : IDS_ASK_PASSWORD,
                    Format, ARRAYSIZE(Format));
        StringCchPrintfW(Text, ARRAYSIZE(Text), Format, Remote->Server);
        Info.hwndParent = Owner;
        Info.pszCaptionText = Caption;
        Info.pszMessageText = Text;
        Question->Password[0] = 0;
        Ok = Show(&Info, Remote->Server, NULL, 0, Question->User,
                  ARRAYSIZE(Question->User), Question->Password,
                  ARRAYSIZE(Question->Password), &Save,
                  CREDUI_FLAGS_ALWAYS_SHOW_UI | CREDUI_FLAGS_DO_NOT_PERSIST |
                  CREDUI_FLAGS_GENERIC_CREDENTIALS |
                  CREDUI_FLAGS_SHOW_SAVE_CHECK_BOX) == NO_ERROR;
        Question->Flags = PAW_LOGIN | (Save ? PAW_REMEMBER : 0);
    }
    if (Module)
        FreeLibrary(Module);
    return Ok;
}

static DWORD
Link(PCWSTR Drive, const REMOTE *Remote)
{
    WCHAR Target[1024], Letter[3] = { Drive[0], L':', 0 };

    CharUpperW(Letter);
    if (FAILED(StringCchPrintfW(Target, ARRAYSIZE(Target), L"%s%s\\%s\\%s%s",
                                Prefix, Letter, Remote->Server, Remote->Share,
                                Remote->Rest)))
        return WN_BAD_NETNAME;
    if (!DefineDosDeviceW(DDD_RAW_TARGET_PATH, Letter, Target))
        return GetLastError();
    return WN_SUCCESS;
}

DWORD WINAPI
NPAddConnection3(HWND Owner, LPNETRESOURCEW Resource, LPWSTR Password,
                 LPWSTR User, DWORD Flags)
{
    PAWSHARES_ASK Question;
    PAWSHARES_ANSWER Answer;
    WCHAR Now[1024];
    REMOTE Remote;
    DWORD Error, Try;

    if (!Resource || !Resource->lpRemoteName)
        return WN_BAD_POINTER;
    if (Resource->dwType != RESOURCETYPE_DISK &&
        Resource->dwType != RESOURCETYPE_ANY)
        return WN_BAD_DEV_TYPE;
    if (!Split(Resource->lpRemoteName, &Remote))
        return WN_BAD_NETNAME;
    if (Resource->lpLocalName && Resource->lpLocalName[0])
    {
        if (!IsDrive(Resource->lpLocalName))
            return WN_BAD_LOCALNAME;
        if (!Remote.Share[0])
            return WN_BAD_NETNAME;
        if (QueryDosDeviceW(Resource->lpLocalName, Now, ARRAYSIZE(Now)))
            return WN_ALREADY_CONNECTED;
        /* A drive from last time: put the letter back without knocking, so
         * that nobody waits at the start for a server that is off. It is
         * looked for when somebody opens the drive. */
        if (!User && !Password && !(Flags & CONNECT_INTERACTIVE) &&
            Remembered(Resource->lpLocalName, Resource->lpRemoteName))
            return Link(Resource->lpLocalName, &Remote);
    }

    ZeroMemory(&Question, sizeof(Question));
    Question.Ask = PAW_ASK_CONNECT;
    lstrcpyW(Question.Server, Remote.Server);
    lstrcpyW(Question.Share, Remote.Share);
    if ((User && User[0]) || (Password && Password[0]))
    {
        Question.Flags = PAW_LOGIN;
        if (Flags & (CONNECT_UPDATE_PROFILE | CONNECT_CMD_SAVECRED))
            Question.Flags |= PAW_REMEMBER;
        if (User)
            StringCchCopyW(Question.User, ARRAYSIZE(Question.User), User);
        if (Password)
            StringCchCopyW(Question.Password, ARRAYSIZE(Question.Password),
                           Password);
    }
    if ((Flags & (CONNECT_INTERACTIVE | CONNECT_PROMPT)) ==
        (CONNECT_INTERACTIVE | CONNECT_PROMPT) &&
        !Prompt(Owner, &Remote, &Question, FALSE))
        return WN_CANCEL;

    for (Try = 0; ; Try++)
    {
        Error = Ask(&Question, &Answer, sizeof(Answer));
        if (!(Flags & CONNECT_INTERACTIVE) || !NeedsPassword(Error) || Try == 5)
            break;
        if (!Prompt(Owner, &Remote, &Question,
                    (Question.Flags & PAW_LOGIN) != 0))
        {
            Error = WN_CANCEL;
            break;
        }
    }
    SecureZeroMemory(&Question, sizeof(Question));
    if (Error == WN_SUCCESS && Resource->lpLocalName &&
        Resource->lpLocalName[0])
        Error = Link(Resource->lpLocalName, &Remote);
    return Error;
}

DWORD WINAPI
NPAddConnection(LPNETRESOURCEW Resource, LPWSTR Password, LPWSTR User)
{
    return NPAddConnection3(NULL, Resource, Password, User, 0);
}

DWORD WINAPI
NPCancelConnection(LPWSTR Name, BOOL Force)
{
    WCHAR Target[1024], Raw[1024], Other[1024], Letter;
    PAWSHARES_ASK Question;
    PAWSHARES_ANSWER Answer;
    REMOTE Remote;
    DWORD Error;
    BOOL Used = FALSE;

    if (!Name)
        return WN_BAD_POINTER;
    if (IsDrive(Name))
    {
        if (!DriveTarget(Name[0], Target, ARRAYSIZE(Target)))
            return WN_NOT_CONNECTED;
    }
    else
    {
        StringCchCopyW(Target, ARRAYSIZE(Target), Name);
    }
    if (!Split(Target, &Remote) || !Remote.Share[0])
        return WN_NOT_CONNECTED;

    /* Another letter may lead to the same place */
    for (Letter = L'A'; Letter <= L'Z'; Letter++)
    {
        REMOTE Second;
        if (IsDrive(Name) && Letter == (Name[0] & ~0x20))
            continue;
        if (DriveTarget(Letter, Other, ARRAYSIZE(Other)) &&
            Split(Other, &Second) &&
            !lstrcmpiW(Second.Server, Remote.Server) &&
            !lstrcmpiW(Second.Share, Remote.Share))
            Used = TRUE;
    }
    if (!Used)
    {
        ZeroMemory(&Question, sizeof(Question));
        Question.Ask = PAW_ASK_DISCONNECT;
        Question.Flags = Force ? PAW_FORCE : 0;
        lstrcpyW(Question.Server, Remote.Server);
        lstrcpyW(Question.Share, Remote.Share);
        Error = Ask(&Question, &Answer, sizeof(Answer));
        if (Error == ERROR_OPEN_FILES)
            return WN_OPEN_FILES;
    }
    if (IsDrive(Name))
    {
        if (!QueryDosDeviceW(Name, Raw, ARRAYSIZE(Raw)) ||
            !DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_RAW_TARGET_PATH |
                              DDD_EXACT_MATCH_ON_REMOVE, Name, Raw))
            return GetLastError();
    }
    return WN_SUCCESS;
}

DWORD WINAPI
NPGetConnection(LPWSTR Local, LPWSTR Remote, LPDWORD Count)
{
    WCHAR Target[1024];
    DWORD Needed;

    if (!Local || !Count)
        return WN_BAD_POINTER;
    if (!IsDrive(Local) || !DriveTarget(Local[0], Target, ARRAYSIZE(Target)))
        return WN_NOT_CONNECTED;
    Needed = lstrlenW(Target) + 1;
    if (*Count < Needed)
    {
        *Count = Needed;
        return WN_MORE_DATA;
    }
    lstrcpyW(Remote, Target);
    *Count = Needed;
    return WN_SUCCESS;
}

DWORD WINAPI
NPGetUser(LPWSTR Name, LPWSTR User, LPDWORD Count)
{
    WCHAR Target[1024];
    PAWSHARES_ASK Question;
    union
    {
        PAWSHARES_ANSWER Answer;
        BYTE Bytes[sizeof(PAWSHARES_ANSWER)];
    } u;
    REMOTE Remote;
    DWORD Error, Needed;

    if (!Count)
        return WN_BAD_POINTER;
    if (!Name || !Name[0])
        return WN_NOT_CONNECTED;
    if (IsDrive(Name))
    {
        if (!DriveTarget(Name[0], Target, ARRAYSIZE(Target)))
            return WN_NOT_CONNECTED;
    }
    else
    {
        StringCchCopyW(Target, ARRAYSIZE(Target), Name);
    }
    if (!Split(Target, &Remote))
        return WN_NOT_CONNECTED;
    ZeroMemory(&Question, sizeof(Question));
    Question.Ask = PAW_ASK_USER;
    lstrcpyW(Question.Server, Remote.Server);
    Error = Ask(&Question, &u.Answer, sizeof(u));
    if (Error)
        return Error;
    if (!u.Answer.Count)
        lstrcpyW(u.Answer.Names[0].Name, L"Guest");
    Needed = lstrlenW(u.Answer.Names[0].Name) + 1;
    if (*Count < Needed)
    {
        *Count = Needed;
        return WN_MORE_DATA;
    }
    lstrcpyW(User, u.Answer.Names[0].Name);
    *Count = Needed;
    return WN_SUCCESS;
}

/* ---- lists ---- */

typedef struct {
    DWORD Kind;                 /* RESOURCEDISPLAYTYPE_..., 0: our drives */
    DWORD Next;
    WCHAR Server[256];
    PAWSHARES_ANSWER *Answer;
} LIST;

DWORD WINAPI
NPOpenEnum(DWORD Scope, DWORD Type, DWORD Usage, LPNETRESOURCEW Resource,
           LPHANDLE Handle)
{
    DWORD Size = FIELD_OFFSET(PAWSHARES_ANSWER, Names[PAWSHARES_MAX]), Error;
    PAWSHARES_ASK Question;
    REMOTE Remote;
    LIST *List;

    UNREFERENCED_PARAMETER(Usage);
    if (!Handle)
        return WN_BAD_POINTER;
    *Handle = NULL;
    if (Type != RESOURCETYPE_ANY && !(Type & RESOURCETYPE_DISK))
        return WN_NOT_SUPPORTED;
    if (Scope != RESOURCE_CONNECTED && Scope != RESOURCE_GLOBALNET &&
        Scope != RESOURCE_CONTEXT)
        return WN_NOT_SUPPORTED;
    List = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*List));
    if (!List)
        return WN_OUT_OF_MEMORY;
    if (Scope != RESOURCE_CONNECTED)
    {
        ZeroMemory(&Question, sizeof(Question));
        if (Resource && Resource->lpRemoteName &&
            lstrcmpiW(Resource->lpRemoteName, Provider))
        {
            if (!Split(Resource->lpRemoteName, &Remote) || Remote.Share[0])
            {
                HeapFree(GetProcessHeap(), 0, List);
                return WN_NOT_CONTAINER;
            }
            List->Kind = RESOURCEDISPLAYTYPE_SHARE;
            lstrcpyW(List->Server, Remote.Server);
            Question.Ask = PAW_ASK_SHARES;
            lstrcpyW(Question.Server, Remote.Server);
        }
        else
        {
            List->Kind = RESOURCEDISPLAYTYPE_SERVER;
            Question.Ask = PAW_ASK_SERVERS;
        }
        List->Answer = HeapAlloc(GetProcessHeap(), 0, Size);
        Error = List->Answer ? Ask(&Question, List->Answer, Size)
                             : WN_OUT_OF_MEMORY;
        if (Error)
        {
            HeapFree(GetProcessHeap(), 0, List->Answer);
            HeapFree(GetProcessHeap(), 0, List);
            return Error;
        }
    }
    *Handle = List;
    return WN_SUCCESS;
}

/* Entries grow from the front of the buffer, their texts from its end */
static BOOL
Put(LPNETRESOURCEW Entry, PWSTR *Tail, PCWSTR Text, LPWSTR *Where)
{
    DWORD Count = lstrlenW(Text) + 1;

    if ((PBYTE)(*Tail - Count) < (PBYTE)(Entry + 1))
        return FALSE;
    *Tail -= Count;
    lstrcpyW(*Tail, Text);
    *Where = *Tail;
    return TRUE;
}

DWORD WINAPI
NPEnumResource(HANDLE Handle, LPDWORD Count, LPVOID Buffer, LPDWORD Size)
{
    LPNETRESOURCEW Entry = Buffer;
    LIST *List = Handle;
    DWORD Got = 0;
    PWSTR Tail;

    if (!List || !Count || !Buffer || !Size)
        return WN_BAD_POINTER;
    Tail = (PWSTR)((PBYTE)Buffer + (*Size & ~1));
    while (Got < *Count)
    {
        WCHAR Name[1100], Drive[3] = L"?:";
        PCWSTR About = L"";
        PWSTR Before = Tail;
        BOOL Fits;

        if (!List->Kind)
        {
            if (List->Next >= 26)
                break;
            Drive[0] = (WCHAR)(L'A' + List->Next);
            if (!DriveTarget(Drive[0], Name, ARRAYSIZE(Name)))
            {
                List->Next++;
                continue;
            }
        }
        else
        {
            if (List->Next >= List->Answer->Count)
                break;
            About = List->Answer->Names[List->Next].About;
            if (List->Kind == RESOURCEDISPLAYTYPE_SERVER)
                StringCchPrintfW(Name, ARRAYSIZE(Name), L"\\\\%s",
                                 List->Answer->Names[List->Next].Name);
            else
                StringCchPrintfW(Name, ARRAYSIZE(Name), L"\\\\%s\\%s",
                                 List->Server,
                                 List->Answer->Names[List->Next].Name);
        }

        Fits = (PBYTE)(Entry + 1) <= (PBYTE)Tail;
        if (Fits)
        {
            ZeroMemory(Entry, sizeof(*Entry));
            Entry->dwScope = List->Kind ? RESOURCE_GLOBALNET
                                        : RESOURCE_CONNECTED;
            Entry->dwType = RESOURCETYPE_DISK;
            Entry->dwDisplayType = RESOURCEDISPLAYTYPE_SHARE;
            Entry->dwUsage = RESOURCEUSAGE_CONNECTABLE;
            if (List->Kind == RESOURCEDISPLAYTYPE_SERVER)
            {
                Entry->dwType = RESOURCETYPE_ANY;
                Entry->dwDisplayType = RESOURCEDISPLAYTYPE_SERVER;
                Entry->dwUsage = RESOURCEUSAGE_CONTAINER;
            }
            Fits = Put(Entry, &Tail, Name, &Entry->lpRemoteName) &&
                   Put(Entry, &Tail, Provider, &Entry->lpProvider) &&
                   Put(Entry, &Tail, About, &Entry->lpComment) &&
                   (List->Kind || Put(Entry, &Tail, Drive,
                                      &Entry->lpLocalName));
        }
        if (!Fits)
        {
            Tail = Before;
            if (!Got)
            {
                *Size = sizeof(*Entry) + (lstrlenW(Name) + lstrlenW(About) +
                        ARRAYSIZE(Provider) + 8) * sizeof(WCHAR);
                return WN_MORE_DATA;
            }
            break;
        }
        Entry++;
        Got++;
        List->Next++;
    }
    *Count = Got;
    return Got ? WN_SUCCESS : WN_NO_MORE_ENTRIES;
}

DWORD WINAPI
NPCloseEnum(HANDLE Handle)
{
    LIST *List = Handle;

    if (!List)
        return WN_BAD_HANDLE;
    if (List->Answer)
        HeapFree(GetProcessHeap(), 0, List->Answer);
    HeapFree(GetProcessHeap(), 0, List);
    return WN_SUCCESS;
}

/* ---- questions about a name ---- */

DWORD WINAPI
NPGetResourceInformation(LPNETRESOURCEW Resource, LPVOID Buffer, LPDWORD Size,
                         LPWSTR *System)
{
    LPNETRESOURCEW Entry = Buffer;
    PAWSHARES_ASK Question;
    PAWSHARES_ANSWER Answer;
    WCHAR Name[600];
    REMOTE Remote;
    DWORD Error, Needed;
    PWSTR Tail;

    if (!Resource || !Resource->lpRemoteName || !Size)
        return WN_BAD_POINTER;
    if (!Split(Resource->lpRemoteName, &Remote))
        return WN_BAD_NETNAME;

    ZeroMemory(&Question, sizeof(Question));
    Question.Ask = PAW_ASK_CONNECT;
    lstrcpyW(Question.Server, Remote.Server);
    lstrcpyW(Question.Share, Remote.Share);
    Error = Ask(&Question, &Answer, sizeof(Answer));
    if (Error && !NeedsPassword(Error))
        return Error == ERROR_BAD_NETPATH ? WN_BAD_NETNAME : Error;

    StringCchPrintfW(Name, ARRAYSIZE(Name), Remote.Share[0] ? L"\\\\%s\\%s"
                                                             : L"\\\\%s",
                     Remote.Server, Remote.Share);
    Needed = sizeof(*Entry) + (lstrlenW(Name) + lstrlenW(Remote.Rest) +
                               ARRAYSIZE(Provider) + 8) * sizeof(WCHAR);
    if (!Buffer || *Size < Needed)
    {
        *Size = Needed;
        return WN_MORE_DATA;
    }
    ZeroMemory(Entry, sizeof(*Entry));
    Tail = (PWSTR)((PBYTE)Buffer + (*Size & ~1));
    Entry->dwScope = RESOURCE_GLOBALNET;
    if (Remote.Share[0])
    {
        Entry->dwType = RESOURCETYPE_DISK;
        Entry->dwDisplayType = RESOURCEDISPLAYTYPE_SHARE;
        Entry->dwUsage = RESOURCEUSAGE_CONNECTABLE;
    }
    else
    {
        Entry->dwType = RESOURCETYPE_ANY;
        Entry->dwDisplayType = RESOURCEDISPLAYTYPE_SERVER;
        Entry->dwUsage = RESOURCEUSAGE_CONTAINER;
    }
    Put(Entry, &Tail, Name, &Entry->lpRemoteName);
    Put(Entry, &Tail, Provider, &Entry->lpProvider);
    if (System)
    {
        *System = NULL;
        if (Remote.Rest[0])
            Put(Entry, &Tail, Remote.Rest, System);
    }
    return WN_SUCCESS;
}

DWORD WINAPI
NPGetResourceParent(LPNETRESOURCEW Resource, LPVOID Buffer, LPDWORD Size)
{
    LPNETRESOURCEW Entry = Buffer;
    WCHAR Name[300];
    REMOTE Remote;
    DWORD Needed;
    PWSTR Tail;

    if (!Resource || !Resource->lpRemoteName || !Size)
        return WN_BAD_POINTER;
    if (!Split(Resource->lpRemoteName, &Remote))
        return WN_BAD_NETNAME;
    if (Remote.Share[0])
        StringCchPrintfW(Name, ARRAYSIZE(Name), L"\\\\%s", Remote.Server);
    else
        lstrcpyW(Name, Provider);
    Needed = sizeof(*Entry) + (lstrlenW(Name) + ARRAYSIZE(Provider) + 4) *
             sizeof(WCHAR);
    if (!Buffer || *Size < Needed)
    {
        *Size = Needed;
        return WN_MORE_DATA;
    }
    ZeroMemory(Entry, sizeof(*Entry));
    Tail = (PWSTR)((PBYTE)Buffer + (*Size & ~1));
    Entry->dwScope = RESOURCE_GLOBALNET;
    Entry->dwType = RESOURCETYPE_ANY;
    Entry->dwDisplayType = Remote.Share[0] ? RESOURCEDISPLAYTYPE_SERVER
                                           : RESOURCEDISPLAYTYPE_NETWORK;
    Entry->dwUsage = RESOURCEUSAGE_CONTAINER;
    Put(Entry, &Tail, Name, &Entry->lpRemoteName);
    Put(Entry, &Tail, Provider, &Entry->lpProvider);
    return WN_SUCCESS;
}

/* Z:\Films -> \\nas\family\Films */
DWORD WINAPI
NPGetUniversalName(LPCWSTR Local, DWORD Level, LPVOID Buffer, LPDWORD Size)
{
    WCHAR Target[1024];
    DWORD Full, Needed, Struct;
    PWSTR Text;

    if (!Local || !Size)
        return WN_BAD_POINTER;
    if (Level != UNIVERSAL_NAME_INFO_LEVEL && Level != REMOTE_NAME_INFO_LEVEL)
        return WN_BAD_LEVEL;
    if (!Local[0] || Local[1] != L':')
        return WN_BAD_LOCALNAME;
    if (!DriveTarget(Local[0], Target, ARRAYSIZE(Target)))
        return WN_NOT_CONNECTED;
    Local += 2;
    Full = lstrlenW(Target) + lstrlenW(Local) + 1;
    Struct = Level == UNIVERSAL_NAME_INFO_LEVEL
             ? sizeof(UNIVERSAL_NAME_INFOW) : sizeof(REMOTE_NAME_INFOW);
    Needed = Struct + Full * sizeof(WCHAR);
    if (Level == REMOTE_NAME_INFO_LEVEL)
        Needed += Full * sizeof(WCHAR) + sizeof(WCHAR);
    if (!Buffer || *Size < Needed)
    {
        *Size = Needed;
        return WN_MORE_DATA;
    }
    Text = (PWSTR)((PBYTE)Buffer + Struct);
    lstrcpyW(Text, Target);
    lstrcatW(Text, Local);
    ((LPUNIVERSAL_NAME_INFOW)Buffer)->lpUniversalName = Text;
    if (Level == REMOTE_NAME_INFO_LEVEL)
    {
        LPREMOTE_NAME_INFOW Info = Buffer;
        Text += Full;
        lstrcpyW(Text, Target);
        Info->lpConnectionName = Text;
        Text += lstrlenW(Target) + 1;
        lstrcpyW(Text, Local);
        Info->lpRemainingPath = Text;
    }
    return WN_SUCCESS;
}

DWORD WINAPI
NPFormatNetworkName(LPWSTR Remote, LPWSTR Text, LPDWORD Count, DWORD Flags,
                    DWORD Average)
{
    PCWSTR Name = Remote;

    UNREFERENCED_PARAMETER(Average);
    if (!Remote || !Count)
        return WN_BAD_POINTER;
    if ((Flags & WNFMT_ABBREVIATED) && wcsrchr(Remote, L'\\'))
        Name = wcsrchr(Remote, L'\\') + 1;
    if (*Count < (DWORD)lstrlenW(Name) + 1)
    {
        *Count = lstrlenW(Name) + 1;
        return WN_MORE_DATA;
    }
    lstrcpyW(Text, Name);
    *Count = lstrlenW(Name) + 1;
    return WN_SUCCESS;
}

DWORD WINAPI
NPGetCaps(DWORD Index)
{
    switch (Index)
    {
        case WNNC_SPEC_VERSION:
            return WNNC_SPEC_VERSION51;
        case WNNC_NET_TYPE:
            return WNNC_NET_LANMAN;
        case WNNC_DRIVER_VERSION:
            return 1;
        case WNNC_USER:
            return WNNC_USR_GETUSER;
        case WNNC_CONNECTION:
            return WNNC_CON_ADDCONNECTION | WNNC_CON_ADDCONNECTION3 |
                   WNNC_CON_CANCELCONNECTION | WNNC_CON_GETCONNECTIONS;
        case WNNC_DIALOG:
            return WNNC_DLG_GETRESOURCEINFORMATION |
                   WNNC_DLG_GETRESOURCEPARENT | WNNC_DLG_FORMATNETWORKNAME;
        case WNNC_ENUMERATION:
            return WNNC_ENUM_GLOBAL | WNNC_ENUM_LOCAL | WNNC_ENUM_CONTEXT;
        case WNNC_START:
            return WNNC_WAIT_FOR_START;
    }
    return 0;
}

/* ---- not needed by anybody so far ---- */

DWORD WINAPI
NPPropertyDialog(HWND a, DWORD b, DWORD c, LPWSTR d, DWORD e)
{
    return WN_NOT_SUPPORTED;
}

DWORD WINAPI
NPGetDirectoryType(LPWSTR a, LPINT b, BOOL c)
{
    return WN_NOT_SUPPORTED;
}

DWORD WINAPI
NPDirectoryNotify(HWND a, LPWSTR b, DWORD c)
{
    return WN_NOT_SUPPORTED;
}

BOOL WINAPI
DllMain(HINSTANCE Module, DWORD Reason, LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);
    if (Reason == DLL_PROCESS_ATTACH)
    {
        Instance = Module;
        DisableThreadLibraryCalls(Module);
    }
    return TRUE;
}
