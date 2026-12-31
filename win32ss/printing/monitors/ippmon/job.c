/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sending a finished document to the printer and following it until it's on paper
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "precomp.h"

static PJOB_INFO_1W
GetJobInfo(PJOB pJob)
{
    DWORD cb = 0;
    PJOB_INFO_1W pInfo;

    if (!pJob->hPrinter)
        return NULL;

    GetJobW(pJob->hPrinter, pJob->dwJobId, 1, NULL, 0, &cb);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return NULL;

    pInfo = HeapAlloc(GetProcessHeap(), 0, cb + 256);
    if (pInfo && !GetJobW(pJob->hPrinter, pJob->dwJobId, 1, (PBYTE)pInfo, cb + 256, &cb))
    {
        HeapFree(GetProcessHeap(), 0, pInfo);
        pInfo = NULL;
    }
    return pInfo;
}

VOID
SetStatus(PJOB pJob, UINT uText, DWORD dwFlags)
{
    PJOB_INFO_1W pInfo;
    WCHAR wszText[128];

    if (pJob->uStatusText == uText)
        return;
    pJob->uStatusText = uText;

    pInfo = GetJobInfo(pJob);
    if (!pInfo)
        return;

    if (!LoadStringW(hinstIppmon, uText, wszText, _countof(wszText)))
        wszText[0] = 0;
    pInfo->pStatus = wszText;
    pInfo->Status = (pInfo->Status & JOB_STATUS_PAUSED) | dwFlags;
    pInfo->Position = JOB_POSITION_UNSPECIFIED;
    SetJobW(pJob->hPrinter, pJob->dwJobId, 1, (PBYTE)pInfo, 0);
    HeapFree(GetProcessHeap(), 0, pInfo);
}

BOOL
JobCanceled(PVOID pContext)
{
    DWORD dwNow = GetTickCount();
    PJOB pJob = pContext;
    PJOB_INFO_1W pInfo;

    if (!pJob->bCanceled && dwNow - pJob->dwLastCheck >= 500)
    {
        pJob->dwLastCheck = dwNow;
        pInfo = GetJobInfo(pJob);
        if (pInfo)
        {
            pJob->bCanceled = (pInfo->Status & JOB_STATUS_DELETING) != 0;
            HeapFree(GetProcessHeap(), 0, pInfo);
        }
    }

    return pJob->bCanceled;
}

/** FALSE if the job was canceled in the meantime. */
BOOL
WaitJob(PJOB pJob, DWORD dwMilliseconds)
{
    DWORD dwStart = GetTickCount();

    while (GetTickCount() - dwStart < dwMilliseconds)
    {
        if (JobCanceled(pJob))
            return FALSE;
        Sleep(250);
    }
    return !JobCanceled(pJob);
}

/* TURNING THE DOCUMENT INTO WHAT THE PRINTER TAKES **************************/

typedef struct _CONVERT
{
    HANDLE hIn;
    HANDLE hOut;
    DWORD cj;
    DWORD off;
    BYTE aj[65536];
} CONVERT, *PCONVERT;

static BOOL
ConvertRead(PVOID pContext, PVOID pBuffer, ULONG cb)
{
    PCONVERT pConvert = pContext;
    PBYTE pj = pBuffer;
    ULONG cbNow;

    while (cb)
    {
        if (pConvert->off == pConvert->cj)
        {
            pConvert->off = 0;
            if (!ReadFile(pConvert->hIn, pConvert->aj, sizeof(pConvert->aj), &pConvert->cj, NULL) || !pConvert->cj)
            {
                pConvert->cj = 0;
                return FALSE;
            }
        }
        cbNow = min(cb, pConvert->cj - pConvert->off);
        CopyMemory(pj, pConvert->aj + pConvert->off, cbNow);
        pConvert->off += cbNow;
        pj += cbNow;
        cb -= cbNow;
    }
    return TRUE;
}

static BOOL
ConvertWrite(PVOID pContext, const VOID *pBuffer, ULONG cb)
{
    DWORD cbWritten;
    return WriteFile(((PCONVERT)pContext)->hOut, pBuffer, cb, &cbWritten, NULL) && cbWritten == cb;
}

/** A file of our own that vanishes when it's closed. */
HANDLE
CreateSpoolTemp(VOID)
{
    DWORD cb;
    HKEY hKey;
    LONG lError;
    WCHAR wszPath[MAX_PATH], wszFile[MAX_PATH];

    if (!GetTempPathW(_countof(wszPath), wszPath) || !GetTempFileNameW(wszPath, L"ipp", 0, wszFile))
    {
        /* On the live disc the folder moves to a RAM disk, after the spooler was started */
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment",
                          0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        {
            return INVALID_HANDLE_VALUE;
        }
        ZeroMemory(wszFile, sizeof(wszFile));
        cb = sizeof(wszFile) - sizeof(WCHAR);
        lError = RegQueryValueExW(hKey, L"TEMP", NULL, NULL, (PBYTE)wszFile, &cb);
        RegCloseKey(hKey);
        if (lError != ERROR_SUCCESS || !ExpandEnvironmentStringsW(wszFile, wszPath, _countof(wszPath)) ||
            !GetTempFileNameW(wszPath, L"ipp", 0, wszFile))
        {
            return INVALID_HANDLE_VALUE;
        }
    }

    return CreateFileW(wszFile, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
}

DWORD
ConvertRaster(HANDLE hFile, const PRINTER_INFO *pInfo, PHANDLE phResult)
{
    BYTE ajCount[4];
    DWORD cbWritten;
    PCONVERT pConvert;
    RASTER_TARGET Target;
    ULONG cPages;

    pConvert = HeapAlloc(GetProcessHeap(), 0, sizeof(*pConvert));
    if (!pConvert)
        return ERROR_NOT_ENOUGH_MEMORY;

    pConvert->cj = pConvert->off = 0;
    pConvert->hIn = hFile;
    pConvert->hOut = CreateSpoolTemp();
    if (pConvert->hOut == INVALID_HANDLE_VALUE)
    {
        HeapFree(GetProcessHeap(), 0, pConvert);
        return ERROR_CANNOT_MAKE;
    }

    Target.bUrf = !pInfo->bPwg;
    Target.ulDpi = pInfo->ulDpi;
    Target.bGray = pInfo->bGray;
    Target.bColor = pInfo->bColor;
    Target.Back = pInfo->Back;

    SetFilePointer(hFile, 4, NULL, FILE_BEGIN);
    if (!RasterConvert(ConvertRead, ConvertWrite, pConvert, &Target, &cPages))
    {
        ERR("The document is damaged\n");
        CloseHandle(pConvert->hOut);
        HeapFree(GetProcessHeap(), 0, pConvert);
        return ERROR_INVALID_DATA;
    }

    if (Target.bUrf)
    {
        /* The number of pages comes at the front, after "UNIRAST" and a zero */
        ajCount[0] = (BYTE)(cPages >> 24);
        ajCount[1] = (BYTE)(cPages >> 16);
        ajCount[2] = (BYTE)(cPages >> 8);
        ajCount[3] = (BYTE)cPages;
        SetFilePointer(pConvert->hOut, 8, NULL, FILE_BEGIN);
        WriteFile(pConvert->hOut, ajCount, sizeof(ajCount), &cbWritten, NULL);
    }

    *phResult = pConvert->hOut;
    HeapFree(GetProcessHeap(), 0, pConvert);
    return ERROR_SUCCESS;
}

/* TALKING TO THE PRINTER ****************************************************/

typedef struct _JOB_STATE
{
    LONG lJobId;
    LONG lState;
    LONG lPrinterState;
    UINT uReason;
} JOB_STATE, *PJOB_STATE;

static BOOL
StateCallback(PVOID pContext, const IPP_VALUE *pValue)
{
    static const struct
    {
        PCSTR psz;
        UINT uText;
    } Reasons[] =
    {
        { "media-empty", IDS_PAPER_EMPTY },
        { "media-needed", IDS_PAPER_EMPTY },
        { "media-jam", IDS_PAPER_JAM },
        { "cover-open", IDS_DOOR_OPEN },
        { "door-open", IDS_DOOR_OPEN },
        { "marker-supply-empty", IDS_INK_EMPTY },
        { "toner-empty", IDS_INK_EMPTY },
        { "output-area-full", IDS_OUTPUT_FULL },
        { "paused", IDS_PAUSED },
    };
    PJOB_STATE pState = pContext;
    ULONG i, cj;

    if (IppNameIs(pValue, "job-id"))
        pState->lJobId = IppGetInteger(pValue);
    else if (IppNameIs(pValue, "job-state"))
        pState->lState = IppGetInteger(pValue);
    else if (IppNameIs(pValue, "printer-state"))
        pState->lPrinterState = IppGetInteger(pValue);
    else if (IppNameIs(pValue, "printer-state-reasons") && !pState->uReason)
    {
        /* These may end in -error, -warning or -report. Warnings don't stop it */
        for (i = 0; i < _countof(Reasons); i++)
        {
            cj = strlen(Reasons[i].psz);
            if (pValue->cjValue >= cj && !memcmp(pValue->pjValue, Reasons[i].psz, cj) &&
                (pValue->cjValue == cj || (pValue->cjValue == cj + 6 && !memcmp(pValue->pjValue + cj, "-error", 6))))
            {
                pState->uReason = Reasons[i].uText;
            }
        }
    }

    return TRUE;
}

static VOID
PutUserName(PBUFFER pRequest, PJOB pJob)
{
    PJOB_INFO_1W pInfo = GetJobInfo(pJob);

    IppStringW(pRequest, IPP_TAG_NAME, "requesting-user-name", (pInfo && pInfo->pUserName && pInfo->pUserName[0]) ? pInfo->pUserName : L"PawOS");
    if (pInfo)
        HeapFree(GetProcessHeap(), 0, pInfo);
}

/** Asks something about the job (or the printer), or cancels the job. */
static DWORD
SimpleRequest(const ENDPOINT *pEndpoint, WORD wOperation, PJOB pJob, LONG lJobId, PCSTR pszWanted1, PCSTR pszWanted2, PJOB_STATE pState)
{
    BUFFER Request, Response;
    DWORD dwError;
    WORD wStatus;

    IppBegin(&Request, wOperation, pEndpoint);
    if (lJobId)
        IppInteger(&Request, IPP_TAG_INTEGER, "job-id", lJobId);
    PutUserName(&Request, pJob);
    if (pszWanted1)
    {
        IppString(&Request, IPP_TAG_KEYWORD, "requested-attributes", pszWanted1);
        IppString(&Request, IPP_TAG_KEYWORD, NULL, pszWanted2);
    }
    IppByte(&Request, IPP_TAG_END);

    dwError = HttpPost(pEndpoint, &Request, NULL, NULL, NULL, &Response);
    BufferFree(&Request);
    if (dwError == ERROR_SUCCESS && (!IppParse(&Response, &wStatus, StateCallback, pState) || wStatus >= 0x0100))
        dwError = ERROR_BAD_NET_RESP;
    BufferFree(&Response);
    return dwError;
}

/** Waits until the printer is through with the job. */
static DWORD
FollowJob(const ENDPOINT *pEndpoint, PJOB pJob, LONG lJobId)
{
    DWORD cFailures = 0, dwWait = 1000;
    JOB_STATE State;

    for (;;)
    {
        if (!WaitJob(pJob, dwWait))
        {
            ZeroMemory(&State, sizeof(State));
            SimpleRequest(pEndpoint, IPP_CANCEL_JOB, pJob, lJobId, NULL, NULL, &State);
            return ERROR_CANCELLED;
        }
        dwWait = 2000;

        ZeroMemory(&State, sizeof(State));
        if (SimpleRequest(pEndpoint, IPP_GET_JOB_ATTRIBUTES, pJob, lJobId, "job-id", "job-state", &State) != ERROR_SUCCESS)
        {
            /* It has the whole document. Many forget a job as soon as it is printed */
            if (++cFailures == 5)
                return ERROR_SUCCESS;
            continue;
        }
        cFailures = 0;

        switch (State.lState)
        {
            case 7:     /* canceled */
                SetStatus(pJob, IDS_PRINTER_CANCELED, 0);
                return ERROR_SUCCESS;

            case 8:     /* aborted */
                SetStatus(pJob, IDS_REFUSED, JOB_STATUS_ERROR);
                return ERROR_PRINT_CANCELLED;

            case 9:     /* completed */
                return ERROR_SUCCESS;
        }

        SimpleRequest(pEndpoint, IPP_GET_PRINTER_ATTRIBUTES, pJob, 0, "printer-state", "printer-state-reasons", &State);
        if (State.uReason)
            SetStatus(pJob, State.uReason, State.uReason == IDS_PAPER_EMPTY ? JOB_STATUS_PAPEROUT : JOB_STATUS_USER_INTERVENTION);
        else if (State.lState == 6 || State.lPrinterState == 5)
            SetStatus(pJob, IDS_ATTENTION, JOB_STATUS_USER_INTERVENTION);
        else
            SetStatus(pJob, IDS_PRINTING, 0);
    }
}

/** What kind of file this is. NULL if the printer can't do anything with it. */
PCSTR
DetectFormat(HANDLE hFile, const PRINTER_INFO *pInfo, PRASTER_JOB pRaster)
{
    BYTE aj[4 + PWG_HEADER_SIZE];
    DWORD cb = 0;

    ZeroMemory(aj, sizeof(aj));
    ZeroMemory(pRaster, sizeof(*pRaster));
    SetFilePointer(hFile, 0, NULL, FILE_BEGIN);
    ReadFile(hFile, aj, sizeof(aj), &cb, NULL);

    if (cb >= 4 && !memcmp(aj, "RaS2", 4))
    {
        if (cb == sizeof(aj) && RasterParseHeader(aj + 4, pRaster) &&
            pInfo->ulDpi % pRaster->ulDpi == 0)
        {
            return pInfo->bPwg ? "image/pwg-raster" : "image/urf";
        }

        /* Not one of ours. Whoever made it knows what they are doing */
        pRaster->ulWidth = 0;
        return pInfo->bPwg ? "image/pwg-raster" : NULL;
    }

    if (cb >= 8 && !memcmp(aj, "UNIRAST", 8))
        return pInfo->bUrf ? "image/urf" : NULL;

    if (cb >= 5 && !memcmp(aj, "%PDF-", 5))
        return pInfo->bPdf ? "application/pdf" : NULL;

    if (cb >= 3 && aj[0] == 0xFF && aj[1] == 0xD8 && aj[2] == 0xFF)
        return pInfo->bJpeg ? "image/jpeg" : NULL;

    /* Printer languages that programs write by themselves: the printer finds out */
    return pInfo->bOctet ? "application/octet-stream" : pInfo->bText ? "text/plain" : NULL;
}

DWORD
PrintFile(const ENDPOINT *pEndpoint, HANDLE hFile, HANDLE hPrinter, DWORD dwJobId, PCWSTR pwszDocument)
{
    BOOL bPlain = FALSE;
    BUFFER Request, Response;
    DWORD dwError, dwWait = 2000;
    HANDLE hSend = INVALID_HANDLE_VALUE;
    JOB Job;
    JOB_STATE State;
    PCSTR pszFormat, pszMedia;
    PRINTER_INFO Info;
    RASTER_JOB Raster;
    ULONG cDocuments = 1, i;
    WORD wStatus;

    ZeroMemory(&Info, sizeof(Info));
    ZeroMemory(&Job, sizeof(Job));
    Job.hPrinter = hPrinter;
    Job.dwJobId = dwJobId;

    if (pEndpoint->wszDriver[0])
        return PrintOldFile(pEndpoint, hFile, &Job);

    /* First ask what it takes, which also shows whether it is there at all */
    SetStatus(&Job, IDS_CONNECTING, 0);
    for (;;)
    {
        dwError = QueryPrinter(pEndpoint, &Info);
        if (dwError == ERROR_SUCCESS)
            break;

        TRACE("The printer can't be asked, error %lu\n", dwError);
        if (dwError == ERROR_ACCESS_DENIED)
        {
            SetStatus(&Job, IDS_PASSWORD, JOB_STATUS_ERROR);
            return dwError;
        }
        SetStatus(&Job, IDS_OFFLINE, JOB_STATUS_OFFLINE);
        if (!WaitJob(&Job, dwWait))
            return ERROR_CANCELLED;
        dwWait = min(dwWait + 2000, 15000);
    }

    pszFormat = DetectFormat(hFile, &Info, &Raster);
    if (!pszFormat)
    {
        SetStatus(&Job, IDS_WRONG_FORMAT, JOB_STATUS_ERROR);
        dwError = ERROR_INVALID_DATATYPE;
        goto Cleanup;
    }

    if (Raster.ulWidth)
    {
        dwError = ConvertRaster(hFile, &Info, &hSend);
        if (dwError != ERROR_SUCCESS)
        {
            SetStatus(&Job, IDS_WRONG_FORMAT, JOB_STATUS_ERROR);
            goto Cleanup;
        }
        if (Raster.cCopies > 1 && !Info.bCopies)
            cDocuments = Raster.cCopies;
    }

    for (i = 0; i < cDocuments; )
    {
        SetStatus(&Job, IDS_SENDING, 0);

        IppBegin(&Request, IPP_PRINT_JOB, pEndpoint);
        PutUserName(&Request, &Job);
        IppStringW(&Request, IPP_TAG_NAME, "job-name", pwszDocument);
        IppString(&Request, IPP_TAG_MIMETYPE, "document-format", pszFormat);

        if (Raster.ulWidth && !bPlain)
        {
            IppByte(&Request, IPP_TAG_JOB);
            if (Raster.cCopies > 1 && Info.bCopies)
            {
                IppInteger(&Request, IPP_TAG_INTEGER, "copies", Raster.cCopies);
                IppString(&Request, IPP_TAG_KEYWORD, "multiple-document-handling", Raster.bCollate ?
                          "separate-documents-collated-copies" : "separate-documents-uncollated-copies");
            }
            pszMedia = FindMedia(&Info, (Raster.ulWidth * 2540 + Raster.ulDpi / 2) / Raster.ulDpi,
                                 (Raster.ulHeight * 2540 + Raster.ulDpi / 2) / Raster.ulDpi);
            if (pszMedia)
                IppString(&Request, IPP_TAG_KEYWORD, "media", pszMedia);
            if (Info.bDuplex)
            {
                IppString(&Request, IPP_TAG_KEYWORD, "sides", !Raster.bDuplex ? "one-sided" :
                          Raster.bTumble ? "two-sided-short-edge" : "two-sided-long-edge");
            }
            if (Info.bColor && !Raster.bColor)
                IppString(&Request, IPP_TAG_KEYWORD, "print-color-mode", "monochrome");
        }
        IppByte(&Request, IPP_TAG_END);

        dwError = HttpPost(pEndpoint, &Request, hSend != INVALID_HANDLE_VALUE ? hSend : hFile, JobCanceled, &Job, &Response);
        BufferFree(&Request);

        if (JobCanceled(&Job) && dwError != ERROR_SUCCESS)
        {
            dwError = ERROR_CANCELLED;
            goto Cleanup;
        }

        if (dwError == ERROR_ACCESS_DENIED)
        {
            SetStatus(&Job, IDS_PASSWORD, JOB_STATUS_ERROR);
            goto Cleanup;
        }

        ZeroMemory(&State, sizeof(State));
        wStatus = 0xFFFF;
        if (dwError == ERROR_SUCCESS)
            IppParse(&Response, &wStatus, StateCallback, &State);
        BufferFree(&Response);

        if (dwError != ERROR_SUCCESS || wStatus == 0x0503 || wStatus == 0x0506 || wStatus == 0x0507)
        {
            /* Unreachable, or it has something else to do right now */
            TRACE("Error %lu, IPP status %04x\n", dwError, wStatus);
            SetStatus(&Job, dwError ? IDS_OFFLINE : IDS_BUSY, dwError ? JOB_STATUS_OFFLINE : 0);
            if (!WaitJob(&Job, 5000))
            {
                dwError = ERROR_CANCELLED;
                goto Cleanup;
            }
            continue;
        }

        if (wStatus >= 0x0100)
        {
            WARN("The printer refused the job: %04x\n", wStatus);
            if (Raster.ulWidth && !bPlain)
            {
                /* Maybe it was only our wishes. The size of the paper is also in the document */
                bPlain = TRUE;
                cDocuments = Raster.cCopies;
                continue;
            }
            SetStatus(&Job, IDS_REFUSED, JOB_STATUS_ERROR);
            dwError = ERROR_PRINT_CANCELLED;
            goto Cleanup;
        }

        SetStatus(&Job, IDS_PRINTING, 0);
        if (State.lJobId)
        {
            dwError = FollowJob(pEndpoint, &Job, State.lJobId);
            if (dwError != ERROR_SUCCESS)
                goto Cleanup;
        }
        i++;
    }

Cleanup:
    if (hSend != INVALID_HANDLE_VALUE)
        CloseHandle(hSend);
    FreePrinterInfo(&Info);
    return dwError;
}
