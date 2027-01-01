/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Takes the signature out of a program, and has it checked
 *
 * Only asked when an engine doesn't like a program, which is rare. This part finds out what the
 * signature has to speak of: two fingerprints over the program without the signature itself
 * (Microsoft calls that Authenticode). Everything difficult about the signature is left to
 * signer/, a program without rights.
 */

#include "pawguard.h"
#include <wintrust.h>
#include <mbedtls/sha1.h>
#include <mbedtls/sha256.h>
#include "signer/sign.h"

#define CHUNK_SIZE      (256 * 1024)

/* Where the parts are that don't count */
typedef struct _SIGNED_FILE
{
    ULONG CheckSum, Directory;      /* 4 and 8 bytes in the headers */
    ULONG Start, Size;              /* the signature, always the last thing in the file */
} SIGNED_FILE, *PSIGNED_FILE;

static
BOOL
ReadHeaders(const BYTE *Data, ULONG cb, PSIGNED_FILE File)
{
    const IMAGE_DOS_HEADER *Dos = (const IMAGE_DOS_HEADER*)Data;
    const IMAGE_NT_HEADERS32 *Nt32;
    const IMAGE_NT_HEADERS64 *Nt64;
    const IMAGE_DATA_DIRECTORY *Directory;
    ULONG Nt;

    if (cb < sizeof(*Dos) || Dos->e_magic != IMAGE_DOS_SIGNATURE || Dos->e_lfanew < 0)
        return FALSE;
    Nt = Dos->e_lfanew;
    /* The headers of 64-bit programs are the longer ones */
    if (cb < sizeof(*Nt64) || Nt > cb - sizeof(*Nt64))
        return FALSE;
    Nt32 = (const IMAGE_NT_HEADERS32*)(Data + Nt);
    Nt64 = (const IMAGE_NT_HEADERS64*)(Data + Nt);
    if (Nt32->Signature != IMAGE_NT_SIGNATURE)
        return FALSE;

    if (Nt32->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
    {
        if (Nt32->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_SECURITY)
            return FALSE;
        Directory = &Nt32->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY];
    }
    else if (Nt64->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    {
        if (Nt64->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_SECURITY)
            return FALSE;
        Directory = &Nt64->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY];
    }
    else
    {
        return FALSE;
    }
    /* At the same place in both kinds */
    File->CheckSum = (ULONG)((const BYTE*)&Nt32->OptionalHeader.CheckSum - Data);
    File->Directory = (ULONG)((const BYTE*)Directory - Data);
    File->Start = Directory->VirtualAddress;
    File->Size = Directory->Size;
    return File->Start >= File->Directory + sizeof(*Directory) &&
           File->Size > FIELD_OFFSET(WIN_CERTIFICATE, bCertificate) && File->Size <= SIGN_MAX;
}

typedef struct _SUMS
{
    mbedtls_sha1_context Sha1;
    mbedtls_sha256_context Sha256;
} SUMS, *PSUMS;

/* Adds the part of a chunk that lies between From and To */
static
VOID
AddPart(PSUMS Sums, const BYTE *Data, ULONGLONG Offset, ULONG cb, ULONGLONG From, ULONGLONG To)
{
    From = max(From, Offset);
    To = min(To, Offset + cb);
    if (From >= To)
        return;
    mbedtls_sha1_update_ret(&Sums->Sha1, Data + (From - Offset), (SIZE_T)(To - From));
    mbedtls_sha256_update_ret(&Sums->Sha256, Data + (From - Offset), (SIZE_T)(To - From));
}

BOOL
PgFindMaker(const PG_SOURCE *Source, HANDLE hEvent, PWSTR Maker, SIZE_T cchMaker)
{
    LPWIN_CERTIFICATE Certificate = NULL;
    SIGNED_FILE File;
    ULONGLONG Offset, From, To;
    SIGN_ASK *Ask = NULL;
    ULONG cbRead, cbMessage;
    LONG Found = -1;
    PBYTE Buffer;
    SUMS Sums;

    mbedtls_sha1_init(&Sums.Sha1);
    mbedtls_sha256_init(&Sums.Sha256);
    mbedtls_sha1_starts_ret(&Sums.Sha1);
    mbedtls_sha256_starts_ret(&Sums.Sha256, 0);

    Buffer = VirtualAlloc(NULL, CHUNK_SIZE, MEM_COMMIT, PAGE_READWRITE);
    if (!Buffer)
        return FALSE;

    for (Offset = 0; ; Offset += cbRead)
    {
        if (!NT_SUCCESS(PgReadAt(Source, hEvent, Offset, Buffer, CHUNK_SIZE, &cbRead)))
            goto Done;
        if (!cbRead)
            break;
        if (Offset == 0)
        {
            if (!ReadHeaders(Buffer, cbRead, &File))
                goto Done;
            Certificate = HeapAlloc(GetProcessHeap(), 0, File.Size);
            if (!Certificate)
                goto Done;
        }
        AddPart(&Sums, Buffer, Offset, cbRead, 0, File.CheckSum);
        AddPart(&Sums, Buffer, Offset, cbRead, File.CheckSum + sizeof(ULONG), File.Directory);
        AddPart(&Sums, Buffer, Offset, cbRead, File.Directory + sizeof(IMAGE_DATA_DIRECTORY), File.Start);

        From = max(Offset, File.Start);
        To = min(Offset + cbRead, (ULONGLONG)File.Start + File.Size);
        if (From < To)
            CopyMemory((PBYTE)Certificate + (From - File.Start), Buffer + (From - Offset), (SIZE_T)(To - From));
    }

    /* Something behind the signature isn't covered by it */
    if (!Certificate || Offset != (ULONGLONG)File.Start + File.Size ||
        Certificate->wCertificateType != WIN_CERT_TYPE_PKCS_SIGNED_DATA ||
        Certificate->dwLength <= FIELD_OFFSET(WIN_CERTIFICATE, bCertificate) || Certificate->dwLength > File.Size)
    {
        goto Done;
    }
    cbMessage = Certificate->dwLength - FIELD_OFFSET(WIN_CERTIFICATE, bCertificate);
    Ask = HeapAlloc(GetProcessHeap(), 0, sizeof(*Ask) + cbMessage);
    if (!Ask)
        goto Done;
    Ask->Magic = SIGN_MAGIC;
    Ask->Size = cbMessage;
    mbedtls_sha1_finish_ret(&Sums.Sha1, Ask->Sha1);
    mbedtls_sha256_finish_ret(&Sums.Sha256, Ask->Sha256);
    CopyMemory(Ask + 1, Certificate->bCertificate, cbMessage);

    Found = PgAskSigner(Ask, sizeof(*Ask) + cbMessage);
    if (Found >= 0 && Found < (LONG)SIGN_MAKERS)
        MultiByteToWideChar(CP_UTF8, 0, SignMakers[Found].Name, -1, Maker, (int)cchMaker);
    else
        Found = -1;

Done:
    if (Ask)
        HeapFree(GetProcessHeap(), 0, Ask);
    if (Certificate)
        HeapFree(GetProcessHeap(), 0, Certificate);
    VirtualFree(Buffer, 0, MEM_RELEASE);
    mbedtls_sha1_free(&Sums.Sha1);
    mbedtls_sha256_free(&Sums.Sha256);
    return Found >= 0;
}
