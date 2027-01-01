/*
 * PROJECT:     ReactOS certutil
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CertUtil hashfile implementation
 * COPYRIGHT:   Copyright 2020 Mark Jansen (mark.jansen@reactos.org)
 */

#include "precomp.h"
#include <wincrypt.h>
#include <stdlib.h>


static const struct
{
    LPCWSTR Name;
    ALG_ID Algorithm;
} Algorithms[] =
{
    { L"SHA1", CALG_SHA1 },
    { L"MD2", CALG_MD2 },
    { L"MD4", CALG_MD4 },
    { L"MD5", CALG_MD5 },
    { L"SHA256", CALG_SHA_256 },
    { L"SHA384", CALG_SHA_384 },
    { L"SHA512", CALG_SHA_512 },
};

/* Name: the kind of hash, or NULL for SHA1 */
BOOL hash_file(LPCWSTR Filename, LPCWSTR Name)
{
    HCRYPTPROV hProv;
    SIZE_T Kind = 0;
    BOOL bSuccess = FALSE;

    if (Name)
    {
        while (Kind < RTL_NUMBER_OF(Algorithms) && _wcsicmp(Algorithms[Kind].Name, Name))
            ++Kind;
        if (Kind == RTL_NUMBER_OF(Algorithms))
        {
            ConPrintf(StdOut, L"CertUtil: -hashfile command failed: unknown hash algorithm '%s'\n", Name);
            return FALSE;
        }
    }

    HANDLE hFile = CreateFileW(Filename, GENERIC_READ, FILE_SHARE_READ, NULL,
                               OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);

    if (hFile == INVALID_HANDLE_VALUE)
    {
        ConPrintf(StdOut, L"CertUtil: -hashfile command failed: %d\n", GetLastError());
        return bSuccess;
    }

    if (CryptAcquireContextW(&hProv, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
    {
        HCRYPTHASH hHash;

        if (CryptCreateHash(hProv, Algorithms[Kind].Algorithm, 0, 0, &hHash))
        {
            static BYTE Buffer[65536];
            DWORD cbRead;

            while ((bSuccess = ReadFile(hFile, Buffer, sizeof(Buffer), &cbRead, NULL)))
            {
                if (cbRead == 0)
                    break;

                if (!CryptHashData(hHash, Buffer, cbRead, 0))
                {
                    bSuccess = FALSE;
                    ConPrintf(StdOut, L"CertUtil: -hashfile command failed to hash: %d\n", GetLastError());
                    break;
                }
            }

            if (bSuccess)
            {
                BYTE rgbHash[64];
                DWORD cbHash = sizeof(rgbHash), n;

                if (CryptGetHashParam(hHash, HP_HASHVAL, rgbHash, &cbHash, 0))
                {
                    ConPrintf(StdOut, L"%s hash of %s:\n", Algorithms[Kind].Name, Filename);
                    for (n = 0; n < cbHash; ++n)
                    {
                        ConPrintf(StdOut, L"%02x", rgbHash[n]);
                    }
                    ConPuts(StdOut, L"\n");
                }
                else
                {
                    ConPrintf(StdOut, L"CertUtil: -hashfile command failed to extract hash: %d\n", GetLastError());
                    bSuccess = FALSE;
                }
            }

            CryptDestroyHash(hHash);
        }
        else
        {
            ConPrintf(StdOut, L"CertUtil: -hashfile command no algorithm: %d\n", GetLastError());
        }

        CryptReleaseContext(hProv, 0);
    }
    else
    {
        ConPrintf(StdOut, L"CertUtil: -hashfile command no context: %d\n", GetLastError());
    }

    CloseHandle(hFile);
    return bSuccess;
}
