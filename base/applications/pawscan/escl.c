/*
 * PROJECT:     PawOS Scan
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Talking to scanners (eSCL, the driver-free way of scanning)
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "pawscan.h"

#define MAX_TEXT    (1024 * 1024)
#define MAX_PAGE    (256 * 1024 * 1024)

/* READING XML ***************************************************************/

/*
 * Finds the next element with this name, whatever its prefix is, between p and pEnd.
 * Answers where its content begins and sets where it ends. An empty element has no content.
 */
static const CHAR *
FindElement(const CHAR *p, const CHAR *pEnd, PCSTR pszName, const CHAR **ppContentEnd)
{
    const CHAR *pName, *pContent, *q;
    int iDepth;
    size_t cch = strlen(pszName);

    while (p < pEnd)
    {
        p = memchr(p, '<', pEnd - p);
        if (!p || ++p >= pEnd)
            return NULL;

        pName = p;
        while (p < pEnd && *p != '>' && *p != '/' && *p > ' ')
        {
            if (*p++ == ':')
                pName = p;
        }
        if ((size_t)(p - pName) != cch || strncmp(pName, pszName, cch))
            continue;

        p = memchr(p, '>', pEnd - p);
        if (!p)
            return NULL;
        pContent = p + 1;
        if (p[-1] == '/')
        {
            *ppContentEnd = pContent;
            return pContent;
        }

        /* The closing tag that belongs to it. The same name inside counts */
        iDepth = 1;
        for (q = pContent; q < pEnd; )
        {
            BOOL bClosing;

            q = memchr(q, '<', pEnd - q);
            if (!q || ++q >= pEnd)
                return NULL;
            bClosing = (*q == '/');
            if (bClosing)
                q++;
            pName = q;
            while (q < pEnd && *q != '>' && *q != '/' && *q > ' ')
            {
                if (*q++ == ':')
                    pName = q;
            }
            if ((size_t)(q - pName) != cch || strncmp(pName, pszName, cch))
                continue;
            q = memchr(q, '>', pEnd - q);
            if (!q)
                return NULL;
            if (bClosing)
                iDepth--;
            else if (q[-1] != '/')
                iDepth++;
            if (!iDepth)
            {
                for (*ppContentEnd = q; **ppContentEnd != '<'; (*ppContentEnd)--);
                return pContent;
            }
        }
        return NULL;
    }
    return NULL;
}

static BOOL
ElementText(const CHAR *p, const CHAR *pEnd, PCSTR pszName, PSTR pszOut, size_t cchOut)
{
    const CHAR *pContentEnd;

    pszOut[0] = 0;
    p = FindElement(p, pEnd, pszName, &pContentEnd);
    if (!p)
        return FALSE;
    while (p < pContentEnd && *p <= ' ')
        p++;
    while (pContentEnd > p && pContentEnd[-1] <= ' ')
        pContentEnd--;
    StringCchCopyNA(pszOut, cchOut, p, pContentEnd - p);
    return TRUE;
}

static ULONG
ElementNumber(const CHAR *p, const CHAR *pEnd, PCSTR pszName)
{
    CHAR szText[32];

    ElementText(p, pEnd, pszName, szText, sizeof(szText));
    return strtoul(szText, NULL, 10);
}

/* WHAT THE SCANNER CAN DO ***************************************************/

static VOID
AddDpi(PSCAN_SOURCE pSource, ULONG ulDpi)
{
    ULONG i;

    for (i = 0; i < pSource->cDpi; i++)
    {
        if (pSource->aulDpi[i] == ulDpi)
            return;
    }
    if (ulDpi && pSource->cDpi < _countof(pSource->aulDpi))
        pSource->aulDpi[pSource->cDpi++] = ulDpi;
}

static VOID
ReadSource(const CHAR *p, const CHAR *pEnd, PSCAN_SOURCE pSource)
{
    CHAR szText[64];
    const CHAR *q, *qEnd;
    ULONG ul, ulMin, ulMax, ulStep;

    pSource->bPresent = TRUE;
    pSource->ulMaxWidth = ElementNumber(p, pEnd, "MaxWidth");
    pSource->ulMaxHeight = ElementNumber(p, pEnd, "MaxHeight");
    if (!pSource->ulMaxWidth || !pSource->ulMaxHeight)
    {
        pSource->ulMaxWidth = 2550;
        pSource->ulMaxHeight = 3300;
    }

    for (q = p; (q = FindElement(q, pEnd, "ColorMode", &qEnd)); q = qEnd)
    {
        StringCchCopyNA(szText, sizeof(szText), q, qEnd - q);
        if (strstr(szText, "RGB24"))
            pSource->bColor = TRUE;
        else if (strstr(szText, "Grayscale8"))
            pSource->bGray = TRUE;
    }
    if (!pSource->bColor && !pSource->bGray)
        pSource->bColor = TRUE;

    for (q = p; (q = FindElement(q, pEnd, "XResolution", &qEnd)); q = qEnd)
        AddDpi(pSource, strtoul(q, NULL, 10));

    q = FindElement(p, pEnd, "XResolutionRange", &qEnd);
    if (q)
    {
        ulMin = ElementNumber(q, qEnd, "Min");
        ulMax = ElementNumber(q, qEnd, "Max");
        ulStep = max(ElementNumber(q, qEnd, "Step"), 1);
        for (ul = 75; ul <= 1200; ul *= 2)
        {
            if (ul >= ulMin && ul <= ulMax && !((ul - ulMin) % ulStep))
                AddDpi(pSource, ul);
        }
        if (!pSource->cDpi)
            AddDpi(pSource, ulMax);
    }
    if (!pSource->cDpi)
        AddDpi(pSource, 300);
}

static VOID
MakePath(const SCANNER *pScanner, PCSTR pszWhat, PWSTR pwszPath, size_t cch)
{
    StringCchPrintfW(pwszPath, cch, L"%s/%S", pScanner->Endpoint.wszPath, pszWhat);
}

/** One device that doesn't answer must not keep the others off the list. */
static BOOL
IsTooLate(PVOID pContext)
{
    return GetTickCount() - *(PDWORD)pContext > 10000;
}

DWORD
AskScanner(PSCANNER pScanner)
{
    DWORD dwStart = GetTickCount();
    CHAR szText[128];
    const CHAR *p, *pEnd, *pSource, *pSourceEnd;
    DWORD dwError;
    HTTP_EXCHANGE Exchange;
    WCHAR wszPath[256];

    MakePath(pScanner, "ScannerCapabilities", wszPath, _countof(wszPath));
    ZeroMemory(&Exchange, sizeof(Exchange));
    Exchange.pwszMethod = L"GET";
    Exchange.pwszPath = wszPath;
    Exchange.cjMax = MAX_TEXT;
    Exchange.pfnCanceled = IsTooLate;
    Exchange.pContext = &dwStart;
    dwError = HttpExchange(&pScanner->Endpoint, &Exchange);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = ERROR_NOT_SUPPORTED;
    if (Exchange.dwStatus == 200 && Exchange.Answer.cj)
    {
        p = (const CHAR*)Exchange.Answer.pj;
        pEnd = p + Exchange.Answer.cj;

        ElementText(p, pEnd, "Version", pScanner->szVersion, sizeof(pScanner->szVersion));
        if (!pScanner->szVersion[0])
            strcpy(pScanner->szVersion, "2.0");
        if (!pScanner->wszName[0] && ElementText(p, pEnd, "MakeAndModel", szText, sizeof(szText)))
            MultiByteToWideChar(CP_UTF8, 0, szText, -1, pScanner->wszName, _countof(pScanner->wszName));

        ZeroMemory(&pScanner->Glass, sizeof(pScanner->Glass));
        ZeroMemory(&pScanner->Feeder, sizeof(pScanner->Feeder));
        if ((pSource = FindElement(p, pEnd, "PlatenInputCaps", &pSourceEnd)))
            ReadSource(pSource, pSourceEnd, &pScanner->Glass);
        if ((pSource = FindElement(p, pEnd, "AdfSimplexInputCaps", &pSourceEnd)))
            ReadSource(pSource, pSourceEnd, &pScanner->Feeder);

        if (pScanner->Glass.bPresent || pScanner->Feeder.bPresent)
        {
            pScanner->bAsked = TRUE;
            dwError = ERROR_SUCCESS;
        }
    }
    BufferFree(&Exchange.Answer);
    return dwError;
}

/* SCANNING ******************************************************************/

/** Why the feeder doesn't go on, or success if it doesn't say. */
static DWORD
FeederTrouble(PSCANNER pScanner)
{
    CHAR szState[64] = "";
    HTTP_EXCHANGE Exchange;
    WCHAR wszPath[256];

    MakePath(pScanner, "ScannerStatus", wszPath, _countof(wszPath));
    ZeroMemory(&Exchange, sizeof(Exchange));
    Exchange.pwszMethod = L"GET";
    Exchange.pwszPath = wszPath;
    Exchange.cjMax = MAX_TEXT;
    if (HttpExchange(&pScanner->Endpoint, &Exchange) == ERROR_SUCCESS)
    {
        if (Exchange.dwStatus == 200)
            ElementText((PCHAR)Exchange.Answer.pj, (PCHAR)Exchange.Answer.pj + Exchange.Answer.cj, "AdfState", szState, sizeof(szState));
        BufferFree(&Exchange.Answer);
    }

    if (strstr(szState, "Empty"))
        return ERROR_OUT_OF_PAPER;
    if (strstr(szState, "Jam") || strstr(szState, "Open") || strstr(szState, "Mispick"))
        return ERROR_PRINTER_DRIVER_WARNED;
    return ERROR_SUCCESS;
}

static ULONG
ClosestDpi(const SCAN_SOURCE *pSource, ULONG ulWanted)
{
    ULONG i, ulBest = pSource->aulDpi[0];

    for (i = 1; i < pSource->cDpi; i++)
    {
        if (abs((LONG)pSource->aulDpi[i] - (LONG)ulWanted) < abs((LONG)ulBest - (LONG)ulWanted))
            ulBest = pSource->aulDpi[i];
    }
    return ulBest;
}

/*
 * Success after at least one page. ERROR_OUT_OF_PAPER, ERROR_PRINTER_DRIVER_WARNED (stuck paper or an open lid),
 * ERROR_BUSY and ERROR_CANCELLED mean what they say, everything else is a problem on the way.
 */
DWORD
Scan(PSCANNER pScanner, const SCAN_WISH *pWish, PGOT_PAGE pfnGotPage, PCANCELED pfnCanceled, PVOID pContext)
{
    const SCAN_SOURCE *pSource = pWish->bFeeder ? &pScanner->Feeder : &pScanner->Glass;
    BOOL bColor;
    BUFFER Settings;
    CHAR szSettings[1600];
    DWORD cPages = 0, cWaits = 0, dwError;
    HTTP_EXCHANGE Exchange;
    PCSTR p;
    ULONG ulDpi, ulHeight, ulWidth;
    WCHAR wszJob[600], wszPath[640];

    if (!pSource->bPresent)
        return ERROR_NOT_SUPPORTED;

    bColor = pSource->bColor && (pWish->bColor || !pSource->bGray);
    ulDpi = ClosestDpi(pSource, pWish->ulDpi);
    ulWidth = pWish->ulWidth ? min(pWish->ulWidth, pSource->ulMaxWidth) : pSource->ulMaxWidth;
    ulHeight = pWish->ulHeight ? min(pWish->ulHeight, pSource->ulMaxHeight) : pSource->ulMaxHeight;

    StringCbPrintfA(szSettings, sizeof(szSettings),
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"
        "<scan:ScanSettings xmlns:pwg=\"http://www.pwg.org/schemas/2010/12/sm\" xmlns:scan=\"http://schemas.hp.com/imaging/escl/2011/05/03\">"
        "<pwg:Version>%s</pwg:Version>"
        "<pwg:ScanRegions><pwg:ScanRegion>"
        "<pwg:ContentRegionUnits>escl:ThreeHundredthsOfInches</pwg:ContentRegionUnits>"
        "<pwg:XOffset>0</pwg:XOffset><pwg:YOffset>0</pwg:YOffset>"
        "<pwg:Width>%lu</pwg:Width><pwg:Height>%lu</pwg:Height>"
        "</pwg:ScanRegion></pwg:ScanRegions>"
        "<pwg:InputSource>%s</pwg:InputSource>"
        "%s"
        "<scan:ColorMode>%s</scan:ColorMode>"
        "<scan:XResolution>%lu</scan:XResolution><scan:YResolution>%lu</scan:YResolution>"
        "<pwg:DocumentFormat>image/jpeg</pwg:DocumentFormat>"
        "%s"
        "</scan:ScanSettings>",
        pScanner->szVersion, ulWidth, ulHeight, pWish->bFeeder ? "Feeder" : "Platen",
        pWish->bFeeder ? "<scan:Duplex>false</scan:Duplex>" : "",
        bColor ? "RGB24" : "Grayscale8", ulDpi, ulDpi,
        strcmp(pScanner->szVersion, "2.1") >= 0 ? "<scan:DocumentFormatExt>image/jpeg</scan:DocumentFormatExt>" : "");

    ZeroMemory(&Settings, sizeof(Settings));
    BufferPut(&Settings, szSettings, (ULONG)strlen(szSettings));

    /* A scanner that was just asleep is busy for a while */
    for (;;)
    {
        MakePath(pScanner, "ScanJobs", wszPath, _countof(wszPath));
        ZeroMemory(&Exchange, sizeof(Exchange));
        Exchange.pwszMethod = L"POST";
        Exchange.pwszPath = wszPath;
        Exchange.pszType = "text/xml";
        Exchange.pHead = &Settings;
        Exchange.pfnCanceled = pfnCanceled;
        Exchange.pContext = pContext;
        Exchange.cjMax = MAX_TEXT;
        dwError = HttpExchange(&pScanner->Endpoint, &Exchange);
        BufferFree(&Exchange.Answer);
        if (dwError == ERROR_SUCCESS && Exchange.dwStatus == 503 && ++cWaits < 20)
        {
            if (pWish->bFeeder && (dwError = FeederTrouble(pScanner)) != ERROR_SUCCESS)
                break;
            if (pfnCanceled(pContext))
            {
                dwError = ERROR_CANCELLED;
                break;
            }
            Sleep(1000);
            continue;
        }
        break;
    }
    BufferFree(&Settings);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    if (Exchange.dwStatus != 201 || !Exchange.szLocation[0])
    {
        if (pWish->bFeeder && (dwError = FeederTrouble(pScanner)) != ERROR_SUCCESS)
            return dwError;
        WARN("The scanner answered %lu\n", Exchange.dwStatus);
        return (Exchange.dwStatus == 503 || Exchange.dwStatus == 409) ? ERROR_BUSY : ERROR_BAD_NET_RESP;
    }

    /* The place of the job may be a whole address or only the part behind the host */
    p = strstr(Exchange.szLocation, "://");
    p = p ? strchr(p + 3, '/') : Exchange.szLocation;
    if (!p || *p != '/')
        return ERROR_BAD_NET_RESP;
    StringCchPrintfW(wszJob, _countof(wszJob), L"%S", p);
    if (wszJob[wcslen(wszJob) - 1] == L'/')
        wszJob[wcslen(wszJob) - 1] = 0;

    cWaits = 0;
    for (;;)
    {
        if (pfnCanceled(pContext))
        {
            dwError = ERROR_CANCELLED;
            break;
        }

        StringCchPrintfW(wszPath, _countof(wszPath), L"%s/NextDocument", wszJob);
        ZeroMemory(&Exchange, sizeof(Exchange));
        Exchange.pwszMethod = L"GET";
        Exchange.pwszPath = wszPath;
        Exchange.pfnCanceled = pfnCanceled;
        Exchange.pContext = pContext;
        Exchange.cjMax = MAX_PAGE;
        dwError = HttpExchange(&pScanner->Endpoint, &Exchange);
        if (dwError != ERROR_SUCCESS)
            break;

        if (Exchange.dwStatus == 200 && Exchange.Answer.cj)
        {
            cPages++;
            cWaits = 0;
            pfnGotPage(pContext, Exchange.Answer.pj, Exchange.Answer.cj);
            continue;
        }
        BufferFree(&Exchange.Answer);

        if (Exchange.dwStatus == 503 && ++cWaits < 60)
        {
            Sleep(1000);
            continue;
        }

        /* No more pages (404), or trouble */
        if (!cPages)
            dwError = (Exchange.dwStatus == 503) ? ERROR_BUSY : ERROR_BAD_NET_RESP;
        if (pWish->bFeeder && (Exchange.dwStatus != 404 || !cPages))
        {
            DWORD dwTrouble = FeederTrouble(pScanner);
            if (dwTrouble == ERROR_PRINTER_DRIVER_WARNED || (dwTrouble && !cPages))
                dwError = dwTrouble;
        }
        break;
    }

    /* Tidy up, or the scanner stays busy for a minute */
    if (dwError != ERROR_SUCCESS || cPages)
    {
        ZeroMemory(&Exchange, sizeof(Exchange));
        Exchange.pwszMethod = L"DELETE";
        Exchange.pwszPath = wszJob;
        Exchange.cjMax = MAX_TEXT;
        HttpExchange(&pScanner->Endpoint, &Exchange);
        BufferFree(&Exchange.Answer);
    }
    return dwError;
}
