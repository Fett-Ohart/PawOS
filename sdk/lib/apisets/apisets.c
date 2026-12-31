/*
 * PROJECT:     ReactOS apisets
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Resolving the apiset to a ReactOS system dll
 * COPYRIGHT:   Copyright 2024 Mark Jansen <mark.jansen@reactos.org>
 */

#include <ndk/umtypes.h>
#include <ndk/rtlfuncs.h>
#include "apisetsp.h"


const ULONGLONG API_ = (ULONGLONG)0x2D004900500041; /// L"API-"
const ULONGLONG EXT_ = (ULONGLONG)0x2D005400580045; /// L"EXT-";

WORD PrefixSize = sizeof(L"api-") - sizeof(WCHAR);
WORD ExtensionSize = sizeof(L".dll") - sizeof(WCHAR);


// The official prototype according to the Windows kit 8.1 is:
//NTSTATUS
//ApiSetResolveToHost (
//    _In_ PCAPI_SET_NAMESPACE_ARRAY Schema,
//    _In_ PCUNICODE_STRING FileNameIn,
//    _In_opt_ PCUNICODE_STRING ParentName,
//    _Out_ PBOOLEAN Resolved,
//    _Out_ PUNICODE_STRING HostBinary
//    );


// Length in bytes of an apiset name without its last number, "-0" in "api-ms-win-core-synch-l1-2-0"
static USHORT
ApiSetpContractLength(
    _In_ PCUNICODE_STRING Name
)
{
    USHORT Chars = Name->Length / sizeof(WCHAR);

    while (Chars > 0 && Name->Buffer[Chars - 1] != L'-')
        Chars--;

    return Chars ? (Chars - 1) * sizeof(WCHAR) : 0;
}

// Windows 10 ignores the last number of an apiset name: a program that asks for l1-2-0 gets the
// host of l1-2-1. The names are sorted, so the candidates are all next to each other.
static BOOLEAN
ApiSetpResolveContract(
    _In_ DWORD ApisetVersion,
    _In_ PCUNICODE_STRING Name,
    _In_ LONG Near,
    _Out_ PUNICODE_STRING Output
)
{
    UNICODE_STRING Contract = *Name;
    LONG Step, Index;

    // A name past the end of the table has its neighbors before it
    if (Near >= g_ApisetsCount)
        Near = g_ApisetsCount - 1;

    Contract.Length = ApiSetpContractLength(Name);
    if (Contract.Length == 0)
        return FALSE;

    for (Step = -1; Step <= 1; Step += 2)
    {
        for (Index = (Step < 0) ? Near : Near + 1; Index >= 0 && Index < g_ApisetsCount; Index += Step)
        {
            UNICODE_STRING Other = g_Apisets[Index].Name;

            Other.Length = ApiSetpContractLength(&Other);
            if (!RtlEqualUnicodeString(&Contract, &Other, TRUE))
            {
                // Near itself may be the neighbor of the first candidate
                if (Index == Near)
                    continue;
                break;
            }

            if (g_Apisets[Index].dwOsVersions & ApisetVersion)
            {
                *Output = g_Apisets[Index].Target;
                return TRUE;
            }
        }
    }

    return FALSE;
}

NTSTATUS
ApiSetResolveToHost(
    _In_ DWORD ApisetVersion,
    _In_ PCUNICODE_STRING ApiToResolve,
    _Out_ PBOOLEAN Resolved,
    _Out_ PUNICODE_STRING Output
)
{
    if (ApiToResolve->Length < PrefixSize)
    {
        *Resolved = FALSE;
        return STATUS_SUCCESS;
    }

    // Grab the first four chars from the string, converting the first 3 to uppercase
    PWSTR ApiSetNameBuffer = ApiToResolve->Buffer;
    ULONGLONG ApiSetNameBufferPrefix = ((ULONGLONG *)ApiSetNameBuffer)[0] & 0xFFFFFFDFFFDFFFDF;
    // Check if it matches either 'api-' or 'ext-'
    if (!(ApiSetNameBufferPrefix == API_ || ApiSetNameBufferPrefix == EXT_))
    {
        *Resolved = FALSE;
        return STATUS_SUCCESS;
    }

    // If there is an extension, cut it off (we store apisets without extension)
    UNICODE_STRING Tmp = *ApiToResolve;
    const WCHAR *Extension = Tmp.Buffer + (Tmp.Length - ExtensionSize) / sizeof(WCHAR);
    if (!_wcsnicmp(Extension, L".dll", ExtensionSize / sizeof(WCHAR)))
        Tmp.Length -= ExtensionSize;

    // Binary search the apisets
    // Ideally we should use bsearch here, but that drags in another dependency and we do not want that here.
    LONG UBnd = g_ApisetsCount - 1;
    LONG LBnd = 0;
    while (LBnd <= UBnd)
    {
        LONG Index = (UBnd - LBnd) / 2 + LBnd;

        LONG result = RtlCompareUnicodeString(&Tmp, &g_Apisets[Index].Name, TRUE);
        if (result == 0)
        {
            /* Win10/11 inherit every downlevel apiset name as a forwarder
             * alias, so match this entry if the requested version or any
             * older bit is set on it. The auto-generated table only marks
             * the highest Windows release that exposes a given name in its
             * apisetschema, but the real schema contains all earlier names
             * as downlevel aliases pointing at the same host DLL. */
            DWORD VersionMask = ApisetVersion | (ApisetVersion - 1);
            if (g_Apisets[Index].dwOsVersions & VersionMask)
            {
                // Return a static string (does not have to be freed)
                *Resolved = TRUE;
                *Output = g_Apisets[Index].Target;
                return STATUS_SUCCESS;
            }
            LBnd = Index;
            break;
        }
        else if (result < 0)
        {
            UBnd = Index - 1;
        }
        else
        {
            LBnd = Index + 1;
        }
    }

    // LBnd is now the entry itself, or the place where it would have been
    *Resolved = (ApisetVersion & APISET_WIN10) &&
                ApiSetpResolveContract(ApisetVersion, &Tmp, LBnd, Output);
    return STATUS_SUCCESS;
}
