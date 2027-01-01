/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Names and passwords for other computers
 *
 * Until somebody signs off they're in this service's memory. The ones to
 * remember go into the system's own store for secrets (LSA), one entry for
 * each person and server. Only the system itself can read that; programs can't
 * ask this service for a password either. Somebody who takes the drive out of
 * the PC can get at them, as at everything on a drive that isn't encrypted.
 */
#include "smb2d.h"
#include <ntsecapi.h>
#include <sddl.h>

ULONG __cdecl DbgPrint(PCCH Format, ...);

typedef struct _SAVED {
    struct _SAVED *next;
    uint64_t owner;
    char server[256];
    BOOL known;             /* FALSE: looked, there is none */
    smbfs_login login;
} SAVED;

static CRITICAL_SECTION Lock;
static SAVED *All;

VOID
LoginsInit(VOID)
{
    InitializeCriticalSection(&Lock);
}

/* ---- the store ---- */

static BOOL
SecretName(PCWSTR sid, const char *server, PWSTR name, DWORD count)
{
    WCHAR wide[256];

    if (!ToWide(server, wide, 256))
        return FALSE;
    CharLowerW(wide);
    return _snwprintf(name, count, L"L$PawShare_%s_%s", sid, wide) > 0;
}

/* text NULL: delete it */
static BOOL
SecretWrite(PCWSTR name, PCWSTR text, USHORT bytes)
{
    LSA_OBJECT_ATTRIBUTES attributes = { sizeof(attributes) };
    LSA_UNICODE_STRING key, data;
    LSA_HANDLE policy;
    NTSTATUS status;

    if (LsaOpenPolicy(NULL, &attributes, POLICY_CREATE_SECRET, &policy) < 0)
        return FALSE;
    key.Buffer = (PWSTR)name;
    key.Length = (USHORT)(wcslen(name) * sizeof(WCHAR));
    key.MaximumLength = key.Length + sizeof(WCHAR);
    data.Buffer = (PWSTR)text;
    data.Length = data.MaximumLength = bytes;
    status = LsaStorePrivateData(policy, &key, text ? &data : NULL);
    LsaClose(policy);
    if (status < 0)
        DbgPrint("smb2d: remembering a password failed, %08lx\n", status);
    return status >= 0;
}

static BOOL
SecretRead(PCWSTR name, smbfs_login *login)
{
    LSA_OBJECT_ATTRIBUTES attributes = { sizeof(attributes) };
    PLSA_UNICODE_STRING data = NULL;
    LSA_UNICODE_STRING key;
    LSA_HANDLE policy;
    BOOL ok = FALSE;

    if (LsaOpenPolicy(NULL, &attributes, POLICY_GET_PRIVATE_INFORMATION,
                      &policy) < 0)
        return FALSE;
    key.Buffer = (PWSTR)name;
    key.Length = (USHORT)(wcslen(name) * sizeof(WCHAR));
    key.MaximumLength = key.Length + sizeof(WCHAR);
    NTSTATUS status = LsaRetrievePrivateData(policy, &key, &data);
    if (status >= 0 && data) {
        /* user, domain, password. LSA may cut off the end of the last one. */
        WCHAR text[600] = { 0 };
        PCWSTR user = text, domain, password;

        memcpy(text, data->Buffer, min(data->Length, sizeof(text) - 3 *
                                                     sizeof(WCHAR)));
        domain = user + wcslen(user) + 1;
        password = domain + wcslen(domain) + 1;
        ok = ToUtf8(user, login->user, sizeof(login->user)) &&
             ToUtf8(domain, login->domain, sizeof(login->domain)) &&
             ToUtf8(password, login->password, sizeof(login->password));
        SecureZeroMemory(text, sizeof(text));
        SecureZeroMemory(data->Buffer, data->Length);
        LsaFreeMemory(data);
    }
    LsaClose(policy);
    return ok;
}

/* The driver only knows a session's number */
static BOOL
SidOfOwner(uint64_t owner, PWSTR text, DWORD count)
{
    LUID id = { (DWORD)owner, (LONG)(owner >> 32) };
    PSECURITY_LOGON_SESSION_DATA data = NULL;
    PWSTR sid = NULL;

    NTSTATUS status = LsaGetLogonSessionData(&id, &data);

    if (status < 0 || !data) {
        DbgPrint("smb2d: whose session is %lx? %08lx\n", id.LowPart, status);
        return FALSE;
    }
    if (data->Sid)
        ConvertSidToStringSidW(data->Sid, &sid);
    if (sid) {
        lstrcpynW(text, sid, count);
        LocalFree(sid);
    }
    LsaFreeReturnBuffer(data);
    return sid != NULL;
}

/* ---- in memory ---- */

static SAVED *
Find(uint64_t owner, const char *server, BOOL make)
{
    SAVED *s;

    for (s = All; s; s = s->next) {
        if (s->owner == owner && !_stricmp(s->server, server))
            return s;
    }
    if (!make || strlen(server) >= sizeof(s->server))
        return NULL;
    s = calloc(1, sizeof(*s));
    if (s) {
        s->owner = owner;
        strcpy(s->server, server);
        s->next = All;
        All = s;
    }
    return s;
}

VOID
LoginsGet(uint64_t owner, const char *server, smbfs_login *login)
{
    WCHAR sid[200], name[600];
    smbfs_login found;
    BOOL ok = FALSE;
    SAVED *s;

    EnterCriticalSection(&Lock);
    s = Find(owner, server, FALSE);
    if (s && s->known)
        *login = s->login;
    LeaveCriticalSection(&Lock);
    if (s)
        return;

    memset(&found, 0, sizeof(found));
    if (SidOfOwner(owner, sid, 200) && SecretName(sid, server, name, 600))
        ok = SecretRead(name, &found);

    EnterCriticalSection(&Lock);
    s = Find(owner, server, TRUE);
    if (s && !s->known) {
        s->login = found;
        s->known = ok;
    }
    if (s && s->known)
        *login = s->login;
    LeaveCriticalSection(&Lock);
    SecureZeroMemory(&found, sizeof(found));
}

VOID
LoginsSet(uint64_t owner, PCWSTR sid, const char *server,
          const smbfs_login *login, BOOL remember)
{
    WCHAR name[600], text[600];
    SAVED *s;
    int n;

    EnterCriticalSection(&Lock);
    s = Find(owner, server, TRUE);
    if (s) {
        s->login = *login;
        s->known = TRUE;
    }
    LeaveCriticalSection(&Lock);

    if (remember && SecretName(sid, server, name, 600)) {
        n = ToWide(login->user, text, 200);
        n += ToWide(login->domain, text + n, 200);
        n += ToWide(login->password, text + n, 200);
        SecretWrite(name, text, (USHORT)(n * sizeof(WCHAR)));
        SecureZeroMemory(text, sizeof(text));
    }
}

VOID
LoginsForget(uint64_t owner, PCWSTR sid, const char *server)
{
    WCHAR name[600];
    SAVED *s;

    EnterCriticalSection(&Lock);
    s = Find(owner, server, TRUE);
    if (s) {
        SecureZeroMemory(&s->login, sizeof(s->login));
        s->known = FALSE;
    }
    LeaveCriticalSection(&Lock);
    if (SecretName(sid, server, name, 600))
        SecretWrite(name, NULL, 0);
}
