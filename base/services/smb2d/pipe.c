/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Answers programs: connect, who is there, what do they share
 */
#include "smb2d.h"
#include <sddl.h>
#include <reactos/pawshares.h>
#include "netfind.h"

#define THREADS 4

ULONG WINAPI RtlNtStatusToDosError(LONG Status);

static HANDLE StopEvent;

typedef struct {
    uint64_t owner;
    WCHAR sid[200];
    WCHAR name[128];
} CALLER;

/* Who is at the other end of the pipe? */
static BOOL
GetCaller(HANDLE pipe, CALLER *caller)
{
    union {
        TOKEN_USER user;
        BYTE bytes[256];
    } user;
    TOKEN_STATISTICS stats;
    WCHAR domain[128];
    DWORD size, count = 128, domain_count = 128;
    SID_NAME_USE use;
    HANDLE token = NULL;
    PWSTR sid = NULL;
    BOOL ok = FALSE;

    memset(caller, 0, sizeof(*caller));
    if (!ImpersonateNamedPipeClient(pipe))
        return FALSE;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) &&
        GetTokenInformation(token, TokenStatistics, &stats, sizeof(stats),
                            &size) &&
        GetTokenInformation(token, TokenUser, &user, sizeof(user), &size) &&
        ConvertSidToStringSidW(user.user.User.Sid, &sid)) {
        caller->owner = (uint64_t)(ULONG)stats.AuthenticationId.HighPart << 32 |
                        stats.AuthenticationId.LowPart;
        lstrcpynW(caller->sid, sid, 200);
        LocalFree(sid);
        ok = TRUE;
    }
    RevertToSelf();
    if (ok)
        LookupAccountSidW(NULL, user.user.User.Sid, caller->name, &count,
                          domain, &domain_count, &use);
    if (token)
        CloseHandle(token);
    return ok;
}

static DWORD
Error(nts status)
{
    switch (status) {
        case NTS_OK:
            return ERROR_SUCCESS;
        case NTS_DISCONNECTED:
            return ERROR_BAD_NETPATH;
        default:
            return RtlNtStatusToDosError((LONG)status);
    }
}

static DWORD
Connect(CALLER *caller, PAWSHARES_ASK *ask, const char *server,
        const char *share, PAWSHARES_ANSWER *answer)
{
    smbfs_login login, old;
    smbfs_state state = { 0 };
    PWSTR slash;
    nts s;

    if (ask->Flags & PAW_LOGIN) {
        memset(&login, 0, sizeof(login));
        slash = wcschr(ask->User, L'\\');
        if (slash) {
            *slash++ = 0;
            ToUtf8(ask->User, login.domain, sizeof(login.domain));
            ToUtf8(slash, login.user, sizeof(login.user));
        } else {
            ToUtf8(ask->User[0] ? ask->User : caller->name, login.user,
                   sizeof(login.user));
        }
        ToUtf8(ask->Password, login.password, sizeof(login.password));

        s = smbfs_try_login(server, share, &login, &state);
        if (!s) {
            memset(&old, 0, sizeof(old));
            LoginsGet(caller->owner, server, &old);
            if (memcmp(&old, &login, sizeof(old))) {
                /* One name for each server, or nobody could tell any more as
                 * who a file is opened */
                LoginsSet(caller->owner, caller->sid, server, &login,
                          ask->Flags & PAW_REMEMBER);
                smbfs_forget(caller->owner, server, NULL);
            } else if (ask->Flags & PAW_REMEMBER) {
                LoginsSet(caller->owner, caller->sid, server, &login, TRUE);
            }
            SecureZeroMemory(&old, sizeof(old));
        }
        SecureZeroMemory(&login, sizeof(login));
    } else {
        s = smbfs_check(caller->owner, server, share, &state);
    }
    answer->Version = state.dialect;
    answer->Encrypted = state.is_encrypted;
    answer->Guest = state.is_guest;
    return Error(s);
}

static void
AddShare(void *arg, const char *name, const char *remark)
{
    PAWSHARES_ANSWER *answer = arg;
    PAWSHARES_NAME *n = &answer->Names[answer->Count];

    if (answer->Count == PAWSHARES_MAX)
        return;
    if (!ToWide(name, n->Name, ARRAYSIZE(n->Name)))
        return;
    if (!ToWide(remark, n->About, ARRAYSIZE(n->About)))
        n->About[0] = 0;
    answer->Count++;
}

static void
Answer(CALLER *caller, PAWSHARES_ASK *ask, PAWSHARES_ANSWER *answer)
{
    char server[256] = "", share[256] = "";
    net_server *found;
    smbfs_login login;
    int i, n;

    ToUtf8(ask->Server, server, sizeof(server));
    ToUtf8(ask->Share, share, sizeof(share));
    if (ask->Ask != PAW_ASK_SERVERS && !server[0]) {
        answer->Error = ERROR_BAD_NET_NAME;
        return;
    }
    switch (ask->Ask) {
        case PAW_ASK_CONNECT:
            answer->Error = Connect(caller, ask, server,
                                    share[0] ? share : "IPC$", answer);
            break;
        case PAW_ASK_SERVERS:
            found = calloc(PAWSHARES_MAX, sizeof(*found));
            if (!found)
                break;
            n = net_list_servers(found, PAWSHARES_MAX, 2000);
            for (i = 0; i < n; i++)
                AddShare(answer, found[i].name, found[i].about);
            free(found);
            break;
        case PAW_ASK_SHARES:
            answer->Error = Error(smbfs_shares(caller->owner, server, AddShare,
                                               answer));
            break;
        case PAW_ASK_DISCONNECT:
            if (!(ask->Flags & PAW_FORCE) &&
                smbfs_open_files(caller->owner, server, share)) {
                answer->Error = ERROR_OPEN_FILES;
                break;
            }
            smbfs_forget(caller->owner, server, share);
            break;
        case PAW_ASK_FORGET:
            LoginsForget(caller->owner, caller->sid, server);
            smbfs_forget(caller->owner, server, NULL);
            break;
        case PAW_ASK_USER:
            memset(&login, 0, sizeof(login));
            LoginsGet(caller->owner, server, &login);
            if (login.user[0]) {
                char name[260];
                sprintf(name, "%s%s%s", login.domain,
                        login.domain[0] ? "\\" : "", login.user);
                AddShare(answer, name, "");
            }
            SecureZeroMemory(&login, sizeof(login));
            break;
        default:
            answer->Error = ERROR_INVALID_FUNCTION;
    }
}

static DWORD WINAPI
PipeThread(LPVOID param)
{
    DWORD size = FIELD_OFFSET(PAWSHARES_ANSWER, Names[PAWSHARES_MAX]), done;
    PAWSHARES_ANSWER *answer = malloc(size);
    SECURITY_ATTRIBUTES security = { sizeof(security) };
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL), pipe;
    HANDLE wait[2] = { StopEvent, event };
    PAWSHARES_ASK ask;
    CALLER caller;

    UNREFERENCED_PARAMETER(param);
    /* Everybody who is signed in may ask, nobody else may pose as us */
    if (!answer || !event ||
        !ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;SY)(A;;0x12019b;;;AU)", SDDL_REVISION_1,
            &security.lpSecurityDescriptor, NULL))
        return 1;
    pipe = CreateNamedPipeW(PAWSHARES_PIPE,
                            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE,
                            THREADS, size, sizeof(ask), 0, &security);
    if (pipe == INVALID_HANDLE_VALUE)
        return 1;
    for (;;) {
        OVERLAPPED o = { 0 };
        BOOL ok;

        o.hEvent = event;
        ok = ConnectNamedPipe(pipe, &o);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForMultipleObjects(2, wait, FALSE, INFINITE) !=
                WAIT_OBJECT_0 + 1)
                break;
        } else if (!ok && GetLastError() != ERROR_PIPE_CONNECTED) {
            if (WaitForSingleObject(StopEvent, 200) == WAIT_OBJECT_0)
                break;
        }
        ResetEvent(event);
        ok = ReadFile(pipe, &ask, sizeof(ask), &done, &o);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            /* Somebody who opens the pipe and says nothing */
            if (WaitForMultipleObjects(2, wait, FALSE, 5000) !=
                WAIT_OBJECT_0 + 1)
                CancelIo(pipe);
            ok = GetOverlappedResult(pipe, &o, &done, TRUE);
        }
        if (ok && done == sizeof(ask) && GetCaller(pipe, &caller)) {
            ask.Server[255] = ask.Share[255] = ask.User[255] = 0;
            ask.Password[255] = 0;
            memset(answer, 0, size);
            Answer(&caller, &ask, answer);
            ResetEvent(event);
            done = FIELD_OFFSET(PAWSHARES_ANSWER, Names[answer->Count]);
            if (!WriteFile(pipe, answer, done, &done, &o) &&
                GetLastError() == ERROR_IO_PENDING) {
                if (WaitForMultipleObjects(2, wait, FALSE, 5000) !=
                    WAIT_OBJECT_0 + 1)
                    CancelIo(pipe);
                GetOverlappedResult(pipe, &o, &done, TRUE);
            }
            /* Wait until it has read that: it closes its end then */
            ResetEvent(event);
            if (!ReadFile(pipe, &ask, 1, &done, &o) &&
                GetLastError() == ERROR_IO_PENDING) {
                if (WaitForMultipleObjects(2, wait, FALSE, 5000) !=
                    WAIT_OBJECT_0 + 1)
                    CancelIo(pipe);
                GetOverlappedResult(pipe, &o, &done, TRUE);
            }
        }
        SecureZeroMemory(&ask, sizeof(ask));
        DisconnectNamedPipe(pipe);
        ResetEvent(event);
        if (WaitForSingleObject(StopEvent, 0) == WAIT_OBJECT_0)
            break;
    }
    CloseHandle(pipe);
    return 0;
}

BOOL
PipeStart(VOID)
{
    int i;

    StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    for (i = 0; i < THREADS; i++) {
        HANDLE thread = CreateThread(NULL, 0, PipeThread, NULL, 0, NULL);
        if (thread)
            CloseHandle(thread);
    }
    return TRUE;
}

VOID
PipeStop(VOID)
{
    SetEvent(StopEvent);
}
