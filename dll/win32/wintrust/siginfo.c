/*
 * PROJECT:     PawOS wintrust
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     WTGetSignatureInfo: is a file signed, by whom, and is the signature good?
 * COPYRIGHT:   Copyright 2027 The PawOS Project
 *
 * Microsoft doesn't describe this function, but the source of PowerShell 7.0 (MIT licence,
 * src/System.Management.Automation/security/nativeMethods.cs) says how it's called.
 */

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "wincrypt.h"
#include "wintrust.h"
#include "softpub.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(wintrust);

typedef enum
{
    SIGNATURE_STATE_UNSIGNED_MISSING,
    SIGNATURE_STATE_UNSIGNED_UNSUPPORTED,
    SIGNATURE_STATE_UNSIGNED_POLICY,
    SIGNATURE_STATE_INVALID_CORRUPT,
    SIGNATURE_STATE_INVALID_POLICY,
    SIGNATURE_STATE_VALID,
    SIGNATURE_STATE_TRUSTED,
    SIGNATURE_STATE_UNTRUSTED
} SIGNATURE_STATE;

typedef enum
{
    SIT_UNKNOWN,
    SIT_AUTHENTICODE,
    SIT_CATALOG
} SIGNATURE_INFO_TYPE;

typedef struct
{
    DWORD cbSize;
    SIGNATURE_STATE nSignatureState;
    SIGNATURE_INFO_TYPE nSignatureType;
    DWORD dwSignatureInfoAvailability;
    DWORD dwInfoAvailability;
    PWSTR pszDisplayName;
    DWORD cchDisplayName;
    PWSTR pszPublisherName;
    DWORD cchPublisherName;
    PWSTR pszMoreInfoURL;
    DWORD cchMoreInfoURL;
    BYTE *prgbHash;
    DWORD cbHash;
    BOOL fOSBinary;
} SIGNATURE_INFO;

static SIGNATURE_STATE state_from_result( LONG result )
{
    switch (result)
    {
    case ERROR_SUCCESS:
        return SIGNATURE_STATE_VALID;
    case TRUST_E_NOSIGNATURE:
        return SIGNATURE_STATE_UNSIGNED_MISSING;
    case TRUST_E_SUBJECT_FORM_UNKNOWN:
    case TRUST_E_PROVIDER_UNKNOWN:
        return SIGNATURE_STATE_UNSIGNED_UNSUPPORTED;
    case TRUST_E_BAD_DIGEST:
        return SIGNATURE_STATE_INVALID_CORRUPT;
    case TRUST_E_EXPLICIT_DISTRUST:
        return SIGNATURE_STATE_UNTRUSTED;
    default:
        return SIGNATURE_STATE_INVALID_POLICY;
    }
}

/***********************************************************************
 *              WTGetSignatureInfo (WINTRUST.@)
 *
 * Only looks at the signature in the file itself. A file that's only signed by a catalog
 * counts as unsigned.
 */
HRESULT WINAPI WTGetSignatureInfo( const WCHAR *filename, HANDLE file, DWORD flags, SIGNATURE_INFO *info,
                                   PCCERT_CONTEXT *cert, HANDLE *state )
{
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_FILE_INFO fileinfo = { sizeof(fileinfo) };
    WINTRUST_DATA data = { sizeof(data) };
    CRYPT_PROVIDER_DATA *provider;
    CRYPT_PROVIDER_SGNR *signer;
    DWORD size;
    LONG result;

    TRACE( "%s %p %#lx %p %p %p\n", debugstr_w(filename), file, flags, info, cert, state );

    if (!info || info->cbSize < sizeof(*info) || (!filename && (!file || file == INVALID_HANDLE_VALUE)))
        return E_INVALIDARG;

    size = info->cbSize;
    memset( info, 0, sizeof(*info) );
    info->cbSize = size;
    if (cert) *cert = NULL;
    if (state) *state = NULL;

    fileinfo.pcwszFilePath = filename;
    fileinfo.hFile = (file == INVALID_HANDLE_VALUE) ? NULL : file;

    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &fileinfo;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_REVOCATION_CHECK_NONE | WTD_CACHE_ONLY_URL_RETRIEVAL;

    result = WinVerifyTrust( INVALID_HANDLE_VALUE, &action, &data );
    info->nSignatureState = state_from_result( result );
    if (info->nSignatureState > SIGNATURE_STATE_UNSIGNED_POLICY)
        info->nSignatureType = SIT_AUTHENTICODE;

    if (cert && (provider = WTHelperProvDataFromStateData( data.hWVTStateData )) &&
        (signer = WTHelperGetProvSignerFromChain( provider, 0, FALSE, 0 )) && signer->csCertChain)
    {
        *cert = CertDuplicateCertificateContext( signer->pasCertChain[0].pCert );
    }

    /* The caller closes the state, if it wants it */
    if (state)
    {
        *state = data.hWVTStateData;
    }
    else
    {
        data.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust( INVALID_HANDLE_VALUE, &action, &data );
    }

    TRACE( "result %#lx, state %u\n", result, info->nSignatureState );
    return S_OK;
}
