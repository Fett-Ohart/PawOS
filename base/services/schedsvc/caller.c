/*
 * PROJECT:     PawOS task service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Who is asking, and what they may do
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The service runs as the system itself, so this is the lock on the door: people see and change their own
 * tasks, administrators all of them, and nobody gets in over the network or without a name.
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(schedsvc);

static BOOL
IsMember(HANDLE Token, PCWSTR SidText)
{
    BOOL Member = FALSE;
    PSID Sid;

    if (!ConvertStringSidToSidW(SidText, &Sid))
        return FALSE;
    if (!CheckTokenMembership(Token, Sid, &Member))
        Member = FALSE;
    LocalFree(Sid);
    return Member;
}

HRESULT
GetCaller(RPC_BINDING_HANDLE Binding, PCALLER Caller)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    HANDLE Token = NULL;
    PWSTR Sid;
    DWORD Size;
    HRESULT hr = E_ACCESSDENIED;

    ZeroMemory(Caller, sizeof(*Caller));
    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return E_ACCESSDENIED;
    /* RpcImpersonateClient can say yes without having done it. Without the caller's token there is no
     * thread token at all, so this is where it shows. */
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        Token = NULL;
    RpcRevertToSelf();
    if (!Token)
    {
        ERR("No token of the caller\n");
        return E_ACCESSDENIED;
    }

    if (GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Size) &&
        ConvertSidToStringSidW(((PTOKEN_USER)Buffer)->User.Sid, &Sid))
    {
        hr = StringCchCopyW(Caller->Sid, _countof(Caller->Sid), Sid);
        LocalFree(Sid);
        /* nobody, a guest without a name, or from another computer */
        if (!wcscmp(Caller->Sid, L"S-1-5-7") || IsMember(Token, L"S-1-5-2"))
            hr = E_ACCESSDENIED;
        Caller->Admin = IsSystemSid(Caller->Sid) || IsMember(Token, L"S-1-5-32-544");
    }
    CloseHandle(Token);
    return hr;
}

BOOL
MayRead(const CALLER *Caller, PTASK Task)
{
    PCWSTR User = TaskNode_Get(Task->Root, L"Principals/Principal/UserId");

    return MayChange(Caller, Task) || (User && !wcscmp(User, Caller->Sid));
}

BOOL
MayChange(const CALLER *Caller, PTASK Task)
{
    return Caller->Admin || !wcscmp(Task->Owner, Caller->Sid);
}
