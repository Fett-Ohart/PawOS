/*
 * PROJECT:     PawOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The two security IDs that stand for a capability of a Store program, by its name
 * COPYRIGHT:   Copyright 2027 Rune Paw Games
 */

#include "k32_vista.h"

#define APP_PACKAGE_AUTHORITY_ID { { 0, 0, 0, 0, 0, 15 } }
#define CAPABILITY_RID 3
#define NAMED_CAPABILITY_RID 1024

/* SHA-256 (FIPS 180-4). One call, whole message in memory */
static const ULONG ShaK[64] =
{
    0x428A2F98, 0x71374491, 0xB5C0FBCF, 0xE9B5DBA5, 0x3956C25B, 0x59F111F1, 0x923F82A4, 0xAB1C5ED5,
    0xD807AA98, 0x12835B01, 0x243185BE, 0x550C7DC3, 0x72BE5D74, 0x80DEB1FE, 0x9BDC06A7, 0xC19BF174,
    0xE49B69C1, 0xEFBE4786, 0x0FC19DC6, 0x240CA1CC, 0x2DE92C6F, 0x4A7484AA, 0x5CB0A9DC, 0x76F988DA,
    0x983E5152, 0xA831C66D, 0xB00327C8, 0xBF597FC7, 0xC6E00BF3, 0xD5A79147, 0x06CA6351, 0x14292967,
    0x27B70A85, 0x2E1B2138, 0x4D2C6DFC, 0x53380D13, 0x650A7354, 0x766A0ABB, 0x81C2C92E, 0x92722C85,
    0xA2BFE8A1, 0xA81A664B, 0xC24B8B70, 0xC76C51A3, 0xD192E819, 0xD6990624, 0xF40E3585, 0x106AA070,
    0x19A4C116, 0x1E376C08, 0x2748774C, 0x34B0BCB5, 0x391C0CB3, 0x4ED8AA4A, 0x5B9CCA4F, 0x682E6FF3,
    0x748F82EE, 0x78A5636F, 0x84C87814, 0x8CC70208, 0x90BEFFFA, 0xA4506CEB, 0xBEF9A3F7, 0xC67178F2
};

static const ULONG ShaStart[8] =
{
    0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19
};

#define ROR(x, n) _rotr(x, n)

static VOID
ShaBlock(_Inout_updates_(8) PULONG State, _In_reads_(64) const UCHAR *Data)
{
    ULONG W[64], S[8], i, T1, T2;

    for (i = 0; i < 16; i++)
        W[i] = ((ULONG)Data[4 * i] << 24) | (Data[4 * i + 1] << 16) | (Data[4 * i + 2] << 8) | Data[4 * i + 3];
    for (; i < 64; i++)
    {
        T1 = ROR(W[i - 2], 17) ^ ROR(W[i - 2], 19) ^ (W[i - 2] >> 10);
        T2 = ROR(W[i - 15], 7) ^ ROR(W[i - 15], 18) ^ (W[i - 15] >> 3);
        W[i] = T1 + W[i - 7] + T2 + W[i - 16];
    }

    RtlCopyMemory(S, State, sizeof(S));
    for (i = 0; i < 64; i++)
    {
        T1 = S[7] + (ROR(S[4], 6) ^ ROR(S[4], 11) ^ ROR(S[4], 25)) + ((S[4] & S[5]) ^ (~S[4] & S[6])) + ShaK[i] + W[i];
        T2 = (ROR(S[0], 2) ^ ROR(S[0], 13) ^ ROR(S[0], 22)) + ((S[0] & S[1]) ^ (S[0] & S[2]) ^ (S[1] & S[2]));
        RtlMoveMemory(S + 1, S, 7 * sizeof(ULONG));
        S[4] += T1;
        S[0] = T1 + T2;
    }
    for (i = 0; i < 8; i++)
        State[i] += S[i];
}

static VOID
Sha256(_In_reads_bytes_(Size) const UCHAR *Data, _In_ ULONG Size, _Out_writes_(8) PULONG Hash)
{
    UCHAR Last[128];
    ULONG Left = Size, LastSize, i;

    RtlCopyMemory(Hash, ShaStart, sizeof(ShaStart));
    for (; Left >= 64; Left -= 64, Data += 64)
        ShaBlock(Hash, Data);

    RtlZeroMemory(Last, sizeof(Last));
    RtlCopyMemory(Last, Data, Left);
    Last[Left] = 0x80;
    LastSize = Left < 56 ? 64 : 128;
    for (i = 0; i < 8; i++)
        Last[LastSize - 1 - i] = (UCHAR)(((ULONGLONG)Size * 8) >> (8 * i));
    for (i = 0; i < LastSize; i += 64)
        ShaBlock(Hash, Last + i);

    /* The IDs take the bytes of the hash as little-endian numbers */
    for (i = 0; i < 8; i++)
        Hash[i] = RtlUlongByteSwap(Hash[i]);
}

static PSID *
MakeSid(_In_ PSID_IDENTIFIER_AUTHORITY Authority, _In_ UCHAR Count, _In_reads_(Count) const ULONG *Numbers)
{
    PSID *List = LocalAlloc(LMEM_ZEROINIT, sizeof(PSID));
    UCHAR i;

    if (!List)
        return NULL;
    List[0] = LocalAlloc(LMEM_ZEROINIT, RtlLengthRequiredSid(Count));
    if (!List[0])
    {
        LocalFree(List);
        return NULL;
    }
    RtlInitializeSid(List[0], Authority, Count);
    for (i = 0; i < Count; i++)
        *RtlSubAuthoritySid(List[0], i) = Numbers[i];
    return List;
}

/* A capability is known by a number of its own (the first ones) or by the hash of its name */
BOOL
WINAPI
DeriveCapabilitySidsFromName(
    _In_ LPCWSTR CapName,
    _Out_ PSID **CapabilityGroupSids,
    _Out_ DWORD *CapabilityGroupSidCount,
    _Out_ PSID **CapabilitySids,
    _Out_ DWORD *CapabilitySidCount)
{
    static const PCWSTR Numbered[] =
    {
        L"internetClient", L"internetClientServer", L"privateNetworkClientServer", L"picturesLibrary",
        L"videosLibrary", L"musicLibrary", L"documentsLibrary", L"enterpriseAuthentication",
        L"sharedUserCertificates", L"removableStorage", L"appointments", L"contacts"
    };
    SID_IDENTIFIER_AUTHORITY Package = APP_PACKAGE_AUTHORITY_ID, Nt = { SECURITY_NT_AUTHORITY };
    ULONG Capability[10], Group[9], Count = RTL_NUMBER_OF(Capability), i;
    UNICODE_STRING Name, Upper;
    NTSTATUS Status;

    if (!CapName || !CapabilityGroupSids || !CapabilityGroupSidCount || !CapabilitySids || !CapabilitySidCount)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *CapabilityGroupSids = *CapabilitySids = NULL;
    *CapabilityGroupSidCount = *CapabilitySidCount = 0;

    RtlInitUnicodeString(&Name, CapName);
    Status = RtlUpcaseUnicodeString(&Upper, &Name, TRUE);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }
    Group[0] = SECURITY_BUILTIN_DOMAIN_RID;
    Sha256((const UCHAR *)Upper.Buffer, Upper.Length, Group + 1);
    RtlFreeUnicodeString(&Upper);

    Capability[0] = CAPABILITY_RID;
    Capability[1] = NAMED_CAPABILITY_RID;
    RtlCopyMemory(Capability + 2, Group + 1, 8 * sizeof(ULONG));
    for (i = 0; i < RTL_NUMBER_OF(Numbered); i++)
    {
        if (!_wcsicmp(CapName, Numbered[i]))
        {
            Capability[1] = i + 1;
            Count = 2;
        }
    }

    *CapabilityGroupSids = MakeSid(&Nt, RTL_NUMBER_OF(Group), Group);
    *CapabilitySids = MakeSid(&Package, (UCHAR)Count, Capability);
    if (!*CapabilityGroupSids || !*CapabilitySids)
    {
        if (*CapabilityGroupSids)
        {
            LocalFree(**CapabilityGroupSids);
            LocalFree(*CapabilityGroupSids);
        }
        if (*CapabilitySids)
        {
            LocalFree(**CapabilitySids);
            LocalFree(*CapabilitySids);
        }
        *CapabilityGroupSids = *CapabilitySids = NULL;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    *CapabilityGroupSidCount = *CapabilitySidCount = 1;
    return TRUE;
}
