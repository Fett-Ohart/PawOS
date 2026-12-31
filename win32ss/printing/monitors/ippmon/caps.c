/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Asking a printer what it can do
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "precomp.h"

#define MAX_MEDIA   64

#ifndef DMPAPER_A6
#define DMPAPER_A6                  70
#endif
#ifndef DMPAPER_JAPANESE_POSTCARD
#define DMPAPER_JAPANESE_POSTCARD   43
#endif

static const struct
{
    ULONG ulWidth;
    ULONG ulHeight;
    LONG lPaper;
    PCWSTR pwszName;
} KnownPapers[] =
{
    { 21590, 27940, DMPAPER_LETTER, L"Letter" },
    { 21590, 35560, DMPAPER_LEGAL, L"Legal" },
    { 27940, 43180, DMPAPER_TABLOID, L"Tabloid" },
    { 18415, 26670, DMPAPER_EXECUTIVE, L"Executive" },
    { 13970, 21590, DMPAPER_STATEMENT, L"Statement" },
    { 21590, 33020, DMPAPER_FOLIO, L"Folio" },
    { 29700, 42000, DMPAPER_A3, L"A3" },
    { 21000, 29700, DMPAPER_A4, L"A4" },
    { 14800, 21000, DMPAPER_A5, L"A5" },
    { 10500, 14800, DMPAPER_A6, L"A6" },
    { 25700, 36400, DMPAPER_B4, L"B4 (JIS)" },
    { 18200, 25700, DMPAPER_B5, L"B5 (JIS)" },
    { 10477, 24130, DMPAPER_ENV_10, L"Envelope #10" },
    { 9843, 19050, DMPAPER_ENV_MONARCH, L"Envelope Monarch" },
    { 11000, 22000, DMPAPER_ENV_DL, L"Envelope DL" },
    { 16200, 22900, DMPAPER_ENV_C5, L"Envelope C5" },
    { 11400, 16200, DMPAPER_ENV_C6, L"Envelope C6" },
    { 10000, 14800, DMPAPER_JAPANESE_POSTCARD, L"Japanese Postcard" },
    { 10160, 15240, 0, L"4 x 6 in photo" },
    { 12700, 17780, 0, L"5 x 7 in photo" },
    { 20320, 25400, 0, L"8 x 10 in photo" },
    { 8890, 12700, 0, L"3.5 x 5 in photo" },
    { 10000, 15000, 0, L"10 x 15 cm photo" },
    { 13000, 18000, 0, L"13 x 18 cm photo" },
};

typedef struct _MEDIA_SIZE
{
    CHAR szKeyword[64];
    ULONG ulWidth;
    ULONG ulHeight;
} MEDIA_SIZE, *PMEDIA_SIZE;

typedef struct _QUERY
{
    PPRINTER_INFO pInfo;
    MEDIA_SIZE aMedia[MAX_MEDIA];
    ULONG cMedia;
    CHAR szDefault[64];
    LONG lMargin[4];                /* Left, top, right, bottom */
    BOOL abDpi[2][32];              /* PWG and Apple, in steps of 100 dpi */
    BOOL bUrfGray, bUrfColor, bPwgGray, bPwgColor;
    SHEET_BACK BackPwg, BackUrf;
} QUERY, *PQUERY;

static BOOL
NearlyEqual(ULONG a, ULONG b)
{
    return (a > b ? a - b : b - a) <= 60;
}

/** Reads a number with decimals as hundredths. */
static BOOL
ParseHundredths(PCSTR *ppsz, PULONG pulValue)
{
    PCSTR psz = *ppsz;
    ULONG ul = 0, cDecimals = 0;
    BOOL bPoint = FALSE, bAny = FALSE;

    for (; (*psz >= '0' && *psz <= '9') || (*psz == '.' && !bPoint); psz++)
    {
        if (*psz == '.')
        {
            bPoint = TRUE;
            continue;
        }
        bAny = TRUE;
        if (bPoint && cDecimals >= 3)
            continue;
        if (ul > 10000000)
            return FALSE;
        ul = ul * 10 + (*psz - '0');
        if (bPoint)
            cDecimals++;
    }

    /* Thousandths first, since inches come with three decimals */
    for (; cDecimals < 3; cDecimals++)
        ul *= 10;

    *ppsz = psz;
    *pulValue = ul;
    return bAny;
}

/** The names of papers carry their size at the end, like "na_letter_8.5x11in" or "iso_a4_210x297mm". */
static BOOL
ParseMedia(PMEDIA_SIZE pMedia)
{
    PCSTR psz = strrchr(pMedia->szKeyword, '_');
    ULONG cx, cy;

    if (!psz || !strncmp(pMedia->szKeyword, "custom_m", 8))
        return FALSE;       /* custom_min_... and custom_max_... are limits */

    psz++;
    if (!ParseHundredths(&psz, &cx) || *psz++ != 'x' || !ParseHundredths(&psz, &cy))
        return FALSE;

    if (!strcmp(psz, "in"))
    {
        pMedia->ulWidth = (cx * 254 + 50) / 100;
        pMedia->ulHeight = (cy * 254 + 50) / 100;
    }
    else if (!strcmp(psz, "mm"))
    {
        pMedia->ulWidth = cx / 10;
        pMedia->ulHeight = cy / 10;
    }
    else
    {
        return FALSE;
    }

    /* From business cards up to a bit more than A3 */
    return pMedia->ulWidth >= 5000 && pMedia->ulWidth <= 33100 &&
           pMedia->ulHeight >= 7000 && pMedia->ulHeight <= 48400;
}

static VOID
CopyValue(PSTR pszOut, ULONG cchOut, const IPP_VALUE *pValue)
{
    ULONG cj = min(pValue->cjValue, cchOut - 1);

    CopyMemory(pszOut, pValue->pjValue, cj);
    pszOut[cj] = 0;
}

static VOID
CopyValueW(PWSTR pwszOut, ULONG cchOut, const IPP_VALUE *pValue)
{
    int cch = MultiByteToWideChar(CP_UTF8, 0, (PCSTR)pValue->pjValue, pValue->cjValue, pwszOut, cchOut - 1);
    pwszOut[max(cch, 0)] = 0;
}

static VOID
AddDpi(PQUERY pQuery, ULONG iKind, ULONG ulDpi)
{
    if (ulDpi && !(ulDpi % 100) && ulDpi / 100 < _countof(pQuery->abDpi[0]))
        pQuery->abDpi[iKind][ulDpi / 100] = TRUE;
}

static BOOL
QueryCallback(PVOID pContext, const IPP_VALUE *pValue)
{
    static const PCSTR apszMargins[] = { "media-left-margin-supported", "media-top-margin-supported",
                                         "media-right-margin-supported", "media-bottom-margin-supported" };
    PQUERY pQuery = pContext;
    PPRINTER_INFO pInfo = pQuery->pInfo;
    PMEDIA_SIZE pMedia;
    CHAR szValue[64];
    PSTR p;
    ULONG i;

    if (IppNameIs(pValue, "printer-info") || IppNameIs(pValue, "printer-name"))
    {
        if (!pInfo->wszName[0] || IppNameIs(pValue, "printer-info"))
            CopyValueW(pInfo->wszName, _countof(pInfo->wszName), pValue);
    }
    else if (IppNameIs(pValue, "printer-make-and-model"))
    {
        CopyValueW(pInfo->wszModel, _countof(pInfo->wszModel), pValue);
    }
    else if (IppNameIs(pValue, "printer-uuid"))
    {
        CopyValueW(pInfo->wszUuid, _countof(pInfo->wszUuid), pValue);
        if (!_wcsnicmp(pInfo->wszUuid, L"urn:uuid:", 9))
            MoveMemory(pInfo->wszUuid, pInfo->wszUuid + 9, (wcslen(pInfo->wszUuid + 9) + 1) * sizeof(WCHAR));
    }
    else if (IppNameIs(pValue, "document-format-supported"))
    {
        pInfo->bPwg |= IppValueIs(pValue, "image/pwg-raster");
        pInfo->bUrf |= IppValueIs(pValue, "image/urf");
        pInfo->bPdf |= IppValueIs(pValue, "application/pdf");
        pInfo->bJpeg |= IppValueIs(pValue, "image/jpeg");
        pInfo->bText |= IppValueIs(pValue, "text/plain");
        pInfo->bOctet |= IppValueIs(pValue, "application/octet-stream");
    }
    else if (IppNameIs(pValue, "pwg-raster-document-resolution-supported") && pValue->cjValue == 9 && pValue->pjValue[8] == 3)
    {
        if (!memcmp(pValue->pjValue, pValue->pjValue + 4, 4))
            AddDpi(pQuery, 0, (ULONG)IppGetInteger(pValue));
    }
    else if (IppNameIs(pValue, "pwg-raster-document-type-supported"))
    {
        pQuery->bPwgGray |= IppValueIs(pValue, "sgray_8");
        pQuery->bPwgColor |= IppValueIs(pValue, "srgb_8");
    }
    else if (IppNameIs(pValue, "pwg-raster-document-sheet-back"))
    {
        pQuery->BackPwg = IppValueIs(pValue, "flipped") ? BackFlipped :
                          IppValueIs(pValue, "rotated") ? BackRotated :
                          IppValueIs(pValue, "manual-tumble") ? BackManualTumble : BackNormal;
    }
    else if (IppNameIs(pValue, "urf-supported"))
    {
        CopyValue(szValue, sizeof(szValue), pValue);
        if (!strncmp(szValue, "RS", 2))
        {
            for (p = szValue + 2; p; p = strchr(p, '-'))
            {
                if (*p == '-')
                    p++;
                AddDpi(pQuery, 1, strtoul(p, NULL, 10));
            }
        }
        else if (!strncmp(szValue, "W8", 2))
        {
            pQuery->bUrfGray = TRUE;
        }
        else if (!strncmp(szValue, "SRGB24", 6))
        {
            pQuery->bUrfColor = TRUE;
        }
        else if (!strncmp(szValue, "DM", 2) && szValue[2] >= '1' && szValue[2] <= '4')
        {
            pQuery->BackUrf = (SHEET_BACK)(szValue[2] - '1');
        }
    }
    else if (IppNameIs(pValue, "media-ready") || IppNameIs(pValue, "media-supported"))
    {
        if (pQuery->cMedia < MAX_MEDIA)
        {
            pMedia = &pQuery->aMedia[pQuery->cMedia];
            CopyValue(pMedia->szKeyword, sizeof(pMedia->szKeyword), pValue);
            if (pValue->cjValue < sizeof(pMedia->szKeyword) && ParseMedia(pMedia))
            {
                for (i = 0; i < pQuery->cMedia; i++)
                {
                    if (NearlyEqual(pQuery->aMedia[i].ulWidth, pMedia->ulWidth) &&
                        NearlyEqual(pQuery->aMedia[i].ulHeight, pMedia->ulHeight))
                    {
                        break;
                    }
                }
                if (i == pQuery->cMedia)
                    pQuery->cMedia++;
            }
        }
    }
    else if (IppNameIs(pValue, "media-default"))
    {
        CopyValue(pQuery->szDefault, sizeof(pQuery->szDefault), pValue);
    }
    else if (IppNameIs(pValue, "sides-supported"))
    {
        pInfo->bDuplex |= IppValueIs(pValue, "two-sided-long-edge");
    }
    else if (IppNameIs(pValue, "copies-supported"))
    {
        /* A range, the second number is the upper end */
        if (pValue->bTag == IPP_TAG_RANGE && pValue->cjValue == 8)
            pInfo->bCopies = pValue->pjValue[4] || pValue->pjValue[5] || pValue->pjValue[6] || pValue->pjValue[7] > 1;
    }
    else
    {
        /* Some can print without margins, but only with a loss at the edges. Take the largest ones */
        for (i = 0; i < _countof(apszMargins); i++)
        {
            if (IppNameIs(pValue, apszMargins[i]))
                pQuery->lMargin[i] = max(pQuery->lMargin[i], IppGetInteger(pValue));
        }
    }

    return TRUE;
}

VOID
FreePrinterInfo(PPRINTER_INFO pInfo)
{
    if (pInfo->pCaps)
        HeapFree(GetProcessHeap(), 0, pInfo->pCaps);
    if (pInfo->paszMedia)
        HeapFree(GetProcessHeap(), 0, pInfo->paszMedia);
    pInfo->pCaps = NULL;
    pInfo->paszMedia = NULL;
}

PCSTR
FindMedia(const PRINTER_INFO *pInfo, ULONG ulWidth, ULONG ulHeight)
{
    ULONG i;

    for (i = 0; i < pInfo->pCaps->cMedia; i++)
    {
        if (NearlyEqual(pInfo->pCaps->aMedia[i].ulWidth, ulWidth) && NearlyEqual(pInfo->pCaps->aMedia[i].ulHeight, ulHeight))
            return pInfo->paszMedia[i][0] ? pInfo->paszMedia[i] : NULL;
    }
    return NULL;
}

static VOID
FillMedia(PPAWPRINT_MEDIA pOut, const MEDIA_SIZE *pIn, const LONG *plMargin, PLONG plNextPaper)
{
    ULONG i;

    pOut->ulWidth = pIn->ulWidth;
    pOut->ulHeight = pIn->ulHeight;
    pOut->ulMarginLeft = plMargin[0];
    pOut->ulMarginTop = plMargin[1];
    pOut->ulMarginRight = plMargin[2];
    pOut->ulMarginBottom = plMargin[3];

    for (i = 0; i < _countof(KnownPapers); i++)
    {
        if (NearlyEqual(KnownPapers[i].ulWidth, pIn->ulWidth) && NearlyEqual(KnownPapers[i].ulHeight, pIn->ulHeight))
        {
            pOut->lPaper = KnownPapers[i].lPaper;
            StringCchCopyW(pOut->szName, _countof(pOut->szName), KnownPapers[i].pwszName);
            break;
        }
    }

    if (i == _countof(KnownPapers))
    {
        /* A size without a name, at least people see what it is */
        if (!strcmp(pIn->szKeyword + strlen(pIn->szKeyword) - 2, "in"))
        {
            StringCchPrintfW(pOut->szName, _countof(pOut->szName), L"%lu.%02lu x %lu.%02lu in",
                             pIn->ulWidth / 2540, pIn->ulWidth % 2540 * 10 / 254,
                             pIn->ulHeight / 2540, pIn->ulHeight % 2540 * 10 / 254);
        }
        else
        {
            StringCchPrintfW(pOut->szName, _countof(pOut->szName), L"%lu x %lu mm",
                             (pIn->ulWidth + 50) / 100, (pIn->ulHeight + 50) / 100);
        }
    }

    if (!pOut->lPaper)
        pOut->lPaper = (*plNextPaper)++;
}

/** The same for a printer whose driver counts its papers in numbers. The names are filled in here. */
DWORD
MakeCaps(PPRINTER_INFO pInfo, PAWPRINT_MEDIA *pMedia, ULONG cMedia)
{
    DWORD dwPaper = 0;
    LONG alMargin[4], lNextPaper = PAWPRINT_PAPER_FIRST;
    MEDIA_SIZE Size;
    PPAWPRINT_CAPS pCaps;
    ULONG i;

    pInfo->cbCaps = max(FIELD_OFFSET(PAWPRINT_CAPS, aMedia) + cMedia * sizeof(PAWPRINT_MEDIA), sizeof(PAWPRINT_CAPS));
    pCaps = pInfo->pCaps = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, pInfo->cbCaps);
    pInfo->paszMedia = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, max(cMedia, 1) * sizeof(*pInfo->paszMedia));
    if (!pCaps || !pInfo->paszMedia)
    {
        FreePrinterInfo(pInfo);
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    pCaps->ulVersion = PAWPRINT_CAPS_VERSION;
    pCaps->ulFlags = (pInfo->bColor ? PAWPRINT_CAP_COLOR : 0) | (pInfo->bDuplex ? PAWPRINT_CAP_DUPLEX : 0) | PAWPRINT_CAP_COPIES;
    pCaps->ulMaxCopies = 99;
    pCaps->ulDpi = pInfo->ulDpi;
    for (i = 2; pCaps->ulDpi > 400; i++)
    {
        if (!(pInfo->ulDpi % i))
            pCaps->ulDpi = pInfo->ulDpi / i;
    }

    /* These printers don't say what is in them, so it's the usual paper of the country */
    GetLocaleInfoW(LOCALE_SYSTEM_DEFAULT, LOCALE_IPAPERSIZE | LOCALE_RETURN_NUMBER, (PWSTR)&dwPaper, sizeof(dwPaper) / sizeof(WCHAR));

    pCaps->cMedia = cMedia;
    for (i = 0; i < cMedia; i++)
    {
        ZeroMemory(&Size, sizeof(Size));
        strcpy(Size.szKeyword, dwPaper == DMPAPER_A4 ? "mm" : "in");
        Size.ulWidth = pMedia[i].ulWidth;
        Size.ulHeight = pMedia[i].ulHeight;
        alMargin[0] = pMedia[i].ulMarginLeft;
        alMargin[1] = pMedia[i].ulMarginTop;
        alMargin[2] = pMedia[i].ulMarginRight;
        alMargin[3] = pMedia[i].ulMarginBottom;
        FillMedia(&pCaps->aMedia[i], &Size, alMargin, &lNextPaper);
        if (pCaps->aMedia[i].lPaper == (LONG)dwPaper)
            pCaps->iDefaultMedia = i;
    }
    return ERROR_SUCCESS;
}

DWORD
QueryPrinter(const ENDPOINT *pEndpoint, PPRINTER_INFO pInfo)
{
    static const PCSTR apszWanted[] =
    {
        "printer-info", "printer-make-and-model", "printer-uuid", "document-format-supported",
        "pwg-raster-document-resolution-supported", "pwg-raster-document-type-supported",
        "pwg-raster-document-sheet-back", "urf-supported", "media-ready", "media-supported",
        "media-default", "media-left-margin-supported", "media-top-margin-supported",
        "media-right-margin-supported", "media-bottom-margin-supported", "sides-supported",
        "copies-supported"
    };

    BUFFER Request, Response;
    DWORD dwError;
    LONG lNextPaper = PAWPRINT_PAPER_FIRST;
    PPAWPRINT_CAPS pCaps;
    PQUERY pQuery;
    ULONG i, iKind, ulBest = 0, ulPage;
    WORD wStatus = 0;

    if (pEndpoint->wszDriver[0])
        return QueryOldPrinter(pEndpoint, pInfo);

    ZeroMemory(pInfo, sizeof(*pInfo));

    pQuery = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pQuery));
    if (!pQuery)
        return ERROR_NOT_ENOUGH_MEMORY;
    pQuery->pInfo = pInfo;

    IppBegin(&Request, IPP_GET_PRINTER_ATTRIBUTES, pEndpoint);
    for (i = 0; i < _countof(apszWanted); i++)
        IppString(&Request, IPP_TAG_KEYWORD, i ? NULL : "requested-attributes", apszWanted[i]);
    IppByte(&Request, IPP_TAG_END);

    dwError = HttpPost(pEndpoint, &Request, NULL, NULL, NULL, &Response);
    BufferFree(&Request);
    if (dwError != ERROR_SUCCESS)
        goto Cleanup;

    if (!IppParse(&Response, &wStatus, QueryCallback, pQuery) || wStatus >= 0x0100)
    {
        WARN("The printer answered %04x\n", wStatus);
        dwError = ERROR_BAD_NET_RESP;
        goto Cleanup;
    }

    /* PWG Raster is the open standard, Apple Raster is what a few older ones have instead */
    if (!pInfo->bPwg && !pInfo->bUrf)
    {
        dwError = ERROR_NOT_SUPPORTED;
        goto Cleanup;
    }

    iKind = pInfo->bPwg ? 0 : 1;
    pInfo->Back = iKind ? pQuery->BackUrf : pQuery->BackPwg;
    pInfo->bGray = iKind ? pQuery->bUrfGray : pQuery->bPwgGray;
    pInfo->bColor = iKind ? pQuery->bUrfColor : pQuery->bPwgColor;
    if (!pInfo->bGray && !pInfo->bColor)
        pInfo->bGray = pInfo->bColor = TRUE;

    /* 300 dpi is what we draw with. Printers that only take more get every pixel several times */
    if (pQuery->abDpi[iKind][3])
        ulBest = 300;
    else if (pQuery->abDpi[iKind][6])
        ulBest = 600;
    else
    {
        for (i = 1; i < _countof(pQuery->abDpi[0]) && !ulBest; i++)
        {
            if (pQuery->abDpi[iKind][i])
                ulBest = i * 100;
        }
        if (!ulBest)
            ulBest = 300;
    }
    pInfo->ulDpi = ulBest;
    ulPage = ulBest;
    for (i = 2; ulPage > 400; i++)
    {
        if (!(ulBest % i))
            ulPage = ulBest / i;
    }

    if (!pQuery->cMedia)
    {
        strcpy(pQuery->aMedia[0].szKeyword, "na_letter_8.5x11in");
        strcpy(pQuery->aMedia[1].szKeyword, "iso_a4_210x297mm");
        ParseMedia(&pQuery->aMedia[0]);
        ParseMedia(&pQuery->aMedia[1]);
        pQuery->cMedia = 2;
    }

    for (i = 0; i < 4; i++)
    {
        if (pQuery->lMargin[i] <= 0 || pQuery->lMargin[i] > 2540)
            pQuery->lMargin[i] = 423;       /* A sixth of an inch */
    }

    pInfo->cbCaps = FIELD_OFFSET(PAWPRINT_CAPS, aMedia) + pQuery->cMedia * sizeof(PAWPRINT_MEDIA);
    pCaps = pInfo->pCaps = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, max(pInfo->cbCaps, sizeof(PAWPRINT_CAPS)));
    pInfo->paszMedia = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, pQuery->cMedia * sizeof(*pInfo->paszMedia));
    if (!pCaps || !pInfo->paszMedia)
    {
        FreePrinterInfo(pInfo);
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto Cleanup;
    }

    pInfo->cbCaps = max(pInfo->cbCaps, sizeof(PAWPRINT_CAPS));
    pCaps->ulVersion = PAWPRINT_CAPS_VERSION;
    pCaps->ulFlags = (pInfo->bColor ? PAWPRINT_CAP_COLOR : 0) | (pInfo->bDuplex ? PAWPRINT_CAP_DUPLEX : 0) | PAWPRINT_CAP_COPIES;
    pCaps->ulDpi = ulPage;
    pCaps->ulMaxCopies = 99;
    pCaps->cMedia = pQuery->cMedia;
    for (i = 0; i < pQuery->cMedia; i++)
    {
        FillMedia(&pCaps->aMedia[i], &pQuery->aMedia[i], pQuery->lMargin, &lNextPaper);
        strcpy(pInfo->paszMedia[i], pQuery->aMedia[i].szKeyword);
        if (!strcmp(pQuery->aMedia[i].szKeyword, pQuery->szDefault))
            pCaps->iDefaultMedia = i;
    }

Cleanup:
    BufferFree(&Response);
    HeapFree(GetProcessHeap(), 0, pQuery);
    return dwError;
}
