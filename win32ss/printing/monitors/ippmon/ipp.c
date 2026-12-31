/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The language printers speak: building and reading IPP messages (RFC 8010)
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "precomp.h"

static VOID
Put16(PBUFFER pBuffer, ULONG ul)
{
    BYTE aj[2] = { (BYTE)(ul >> 8), (BYTE)ul };
    BufferPut(pBuffer, aj, sizeof(aj));
}

static VOID
Put32(PBUFFER pBuffer, ULONG ul)
{
    Put16(pBuffer, ul >> 16);
    Put16(pBuffer, ul & 0xFFFF);
}

VOID
IppByte(PBUFFER pBuffer, BYTE bTag)
{
    BufferPut(pBuffer, &bTag, 1);
}

static VOID
PutName(PBUFFER pBuffer, BYTE bTag, PCSTR pszName)
{
    /* No name means one more value for the attribute before */
    ULONG cj = pszName ? strlen(pszName) : 0;

    IppByte(pBuffer, bTag);
    Put16(pBuffer, cj);
    BufferPut(pBuffer, pszName, cj);
}

VOID
IppString(PBUFFER pBuffer, BYTE bTag, PCSTR pszName, PCSTR pszValue)
{
    ULONG cj = strlen(pszValue);

    PutName(pBuffer, bTag, pszName);
    Put16(pBuffer, cj);
    BufferPut(pBuffer, pszValue, cj);
}

VOID
IppStringW(PBUFFER pBuffer, BYTE bTag, PCSTR pszName, PCWSTR pwszValue)
{
    CHAR szValue[256];

    /* The limit for names is 255 bytes. Cut whole characters only */
    if (!WideCharToMultiByte(CP_UTF8, 0, pwszValue, -1, szValue, sizeof(szValue), NULL, NULL))
    {
        WCHAR wszShort[64];
        StringCchCopyW(wszShort, _countof(wszShort), pwszValue);
        if (!WideCharToMultiByte(CP_UTF8, 0, wszShort, -1, szValue, sizeof(szValue), NULL, NULL))
            szValue[0] = 0;
    }

    IppString(pBuffer, bTag, pszName, szValue);
}

VOID
IppInteger(PBUFFER pBuffer, BYTE bTag, PCSTR pszName, LONG lValue)
{
    PutName(pBuffer, bTag, pszName);
    if (bTag == IPP_TAG_BOOLEAN)
    {
        Put16(pBuffer, 1);
        IppByte(pBuffer, lValue != 0);
    }
    else
    {
        Put16(pBuffer, 4);
        Put32(pBuffer, (ULONG)lValue);
    }
}

VOID
IppBegin(PBUFFER pBuffer, WORD wOperation, const ENDPOINT *pEndpoint)
{
    static LONG lRequest = 0;
    WCHAR wszUri[320];

    ZeroMemory(pBuffer, sizeof(*pBuffer));
    Put16(pBuffer, 0x0200);         /* IPP 2.0, which all of these printers know */
    Put16(pBuffer, wOperation);
    Put32(pBuffer, InterlockedIncrement(&lRequest) & 0x7FFFFFFF);
    IppByte(pBuffer, IPP_TAG_OPERATION);
    IppString(pBuffer, IPP_TAG_CHARSET, "attributes-charset", "utf-8");
    IppString(pBuffer, IPP_TAG_LANGUAGE, "attributes-natural-language", "en");

    StringCchPrintfW(wszUri, _countof(wszUri), L"%s://%s:%u%s", pEndpoint->bTls ? L"ipps" : L"ipp",
                     pEndpoint->wszHost, pEndpoint->wPort, pEndpoint->wszPath);
    IppStringW(pBuffer, IPP_TAG_URI, "printer-uri", wszUri);
}

BOOL
IppParse(const BUFFER *pResponse, PWORD pwStatus, PIPP_CALLBACK pfnCallback, PVOID pContext)
{
    const BYTE *pj = pResponse->pj;
    const BYTE *pjEnd = pj + pResponse->cj;
    ULONG cDepth = 0, cj;
    IPP_VALUE Value;

    if (pResponse->cj < 9)
        return FALSE;

    *pwStatus = MAKEWORD(pj[3], pj[2]);
    pj += 8;

    ZeroMemory(&Value, sizeof(Value));
    while (pj < pjEnd)
    {
        Value.bTag = *pj++;
        if (Value.bTag == IPP_TAG_END)
            return TRUE;

        if (Value.bTag < 0x10)
        {
            /* A new group begins */
            Value.cjName = 0;
            continue;
        }

        if (pjEnd - pj < 2)
            return FALSE;
        cj = (pj[0] << 8) | pj[1];
        pj += 2;
        if ((ULONG_PTR)(pjEnd - pj) < cj + 2)
            return FALSE;
        if (cj && !cDepth)
        {
            Value.pjName = pj;
            Value.cjName = cj;
        }
        pj += cj;

        cj = (pj[0] << 8) | pj[1];
        pj += 2;
        if ((ULONG_PTR)(pjEnd - pj) < cj)
            return FALSE;
        Value.pjValue = pj;
        Value.cjValue = cj;
        pj += cj;

        if (Value.bTag == IPP_TAG_BEGCOLL)
            cDepth++;
        else if (Value.bTag == IPP_TAG_ENDCOLL && cDepth)
            cDepth--;
        else if (!cDepth && pfnCallback && !pfnCallback(pContext, &Value))
            return TRUE;
    }

    /* The end was missing. What was there is still good */
    return TRUE;
}

BOOL
IppNameIs(const IPP_VALUE *pValue, PCSTR pszName)
{
    return pValue->cjName == strlen(pszName) && !memcmp(pValue->pjName, pszName, pValue->cjName);
}

BOOL
IppValueIs(const IPP_VALUE *pValue, PCSTR pszValue)
{
    return pValue->cjValue == strlen(pszValue) && !memcmp(pValue->pjValue, pszValue, pValue->cjValue);
}

LONG
IppGetInteger(const IPP_VALUE *pValue)
{
    const BYTE *pj = pValue->pjValue;

    if (pValue->cjValue == 1)
        return pj[0];

    if (pValue->cjValue < 4)
        return 0;

    return (LONG)(((ULONG)pj[0] << 24) | (pj[1] << 16) | (pj[2] << 8) | pj[3]);
}
