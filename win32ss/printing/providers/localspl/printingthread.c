/*
 * PROJECT:     ReactOS Local Spooler
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Implementation of the Thread that actually performs the printing process
 * COPYRIGHT:   Copyright 2015-2017 Colin Finck (colin@reactos.org)
 */

#include "precomp.h"

/** Prints the job. The port belongs to it until this returns. */
static DWORD
_PrintJob(PLOCAL_JOB pJob)
{
    const DWORD cchMaxJobIdDigits = 5;              // Job ID is limited to 5 decimal digits, see IS_VALID_JOB_ID
    const WCHAR wszJobAppendix[] = L", Job ";
    const DWORD cchJobAppendix = _countof(wszJobAppendix) - 1;
    const WCHAR wszPortAppendix[] = L", Port";

    DWORD cchPortName;
    DWORD cchPrinterName;
    DWORD dwErrorCode;
    HANDLE hPrintProcessor = NULL;
    PLOCAL_PRINT_PROCESSOR pPrintProcessor = pJob->pPrintProcessor;
    PRINTPROCESSOROPENDATA OpenData;
    PWSTR pwszPrinterAndJob = NULL;
    PWSTR pwszPrinterPort = NULL;

    TRACE("PrintingThreadProc(%p)\n", pJob);

    // Prepare the pPrinterName parameter.
    // This is the string for LocalOpenPrinter to open a port (e.g. "LPT1:, Port").
    cchPortName = wcslen(pJob->pPrinter->pPort->pwszName);
    pwszPrinterPort = DllAllocSplMem(cchPortName * sizeof(WCHAR) + sizeof(wszPortAppendix));
    if (!pwszPrinterPort)
    {
        dwErrorCode = ERROR_NOT_ENOUGH_MEMORY;
        ERR("DllAllocSplMem failed!\n");
        goto Cleanup;
    }

    CopyMemory(pwszPrinterPort, pJob->pPrinter->pPort->pwszName, cchPortName * sizeof(WCHAR));
    CopyMemory(&pwszPrinterPort[cchPortName], wszPortAppendix, sizeof(wszPortAppendix));

    // Prepare the pPrintProcessorOpenData parameter.
    OpenData.JobId = pJob->dwJobID;
    OpenData.pDatatype = pJob->pwszDatatype;
    OpenData.pDevMode = pJob->pDevMode;
    OpenData.pDocumentName = pJob->pwszDocumentName;
    OpenData.pOutputFile = NULL;
    OpenData.pParameters = pJob->pwszPrintProcessorParameters;
    OpenData.pPrinterName = pJob->pPrinter->pwszPrinterName;

    // Associate our job to the port. The next port handle created through LocalOpenPrinter will pick this up.
    // LocalStartDocPrinter needs this information to call StartDocPort of the Print Monitor, but as the parameters
    // for LocalOpenPrinter and LocalStartDocPrinter are fixed, we can only pass over the information this way.
    pJob->pPrinter->pPort->pNextJobToProcess = pJob;

    // Open a handle to the Print Processor.
    hPrintProcessor = pPrintProcessor->pfnOpenPrintProcessor(pwszPrinterPort, &OpenData);
    if (!hPrintProcessor)
    {
        dwErrorCode = GetLastError();
        ERR("OpenPrintProcessor failed with error %lu!\n", dwErrorCode);
        goto Cleanup;
    }

    // Let other functions use the Print Processor as well while it's opened.
    pJob->hPrintProcessor = hPrintProcessor;

    // Prepare the pDocumentName parameter.
    cchPrinterName = wcslen(OpenData.pPrinterName);
    pwszPrinterAndJob = DllAllocSplMem((cchPrinterName + cchJobAppendix + cchMaxJobIdDigits + 1) * sizeof(WCHAR));
    if (!pwszPrinterAndJob)
    {
        dwErrorCode = ERROR_NOT_ENOUGH_MEMORY;
        ERR("DllAllocSplMem failed!\n");
        goto Cleanup;
    }

    CopyMemory(pwszPrinterAndJob, OpenData.pPrinterName, cchPrinterName * sizeof(WCHAR));
    CopyMemory(&pwszPrinterAndJob[cchPrinterName], wszJobAppendix, cchJobAppendix * sizeof(WCHAR));
    _ultow(OpenData.JobId, &pwszPrinterAndJob[cchPrinterName + cchJobAppendix], 10);

    // Print the document.
    if (!pPrintProcessor->pfnPrintDocumentOnPrintProcessor(hPrintProcessor, pwszPrinterAndJob))
    {
        dwErrorCode = GetLastError();
        ERR("PrintDocumentOnPrintProcessor failed with error %lu!\n", dwErrorCode);
        goto Cleanup;
    }

    // Close the Print Processor.
    pPrintProcessor->pfnClosePrintProcessor(hPrintProcessor);
    hPrintProcessor = NULL;

    // We were successful!
    dwErrorCode = ERROR_SUCCESS;

Cleanup:
    if (hPrintProcessor)
        pPrintProcessor->pfnClosePrintProcessor(hPrintProcessor);

    if (pwszPrinterPort)
        DllFreeSplMem(pwszPrinterPort);

    if (pwszPrinterAndJob)
        DllFreeSplMem(pwszPrinterAndJob);

    return dwErrorCode;
}

/** Whether an older job for the same printer is waiting for its turn as well. */
static BOOL
_IsFirstInLine(PLOCAL_JOB pJob)
{
    PLOCAL_JOB pOther;
    PSKIPLIST_NODE pNode;

    for (pNode = pJob->pPrinter->JobList.Head.Next[0]; pNode; pNode = pNode->Next[0])
    {
        pOther = pNode->Element;
        if (pOther == pJob)
            return TRUE;

        if (pOther->bThread && !(pOther->dwStatus & JOB_STATUS_PAUSED))
            return FALSE;
    }

    return TRUE;
}

static DWORD WINAPI
_PrintingThreadProc(PLOCAL_JOB pJob)
{
    DWORD dwErrorCode = ERROR_CANCELLED;
    DWORD dwJobID = pJob->dwJobID;
    PLOCAL_PORT pPort = NULL;
    WCHAR wszFullPath[MAX_PATH];

    // Give the rest of the spooler some time if we are left over from the last start.
    if (pJob->bRecovered)
        Sleep(10000);

    // A port can only do one job at a time.
    for (;;)
    {
        EnterCriticalSection(&SpoolerLock);

        if (pJob->dwStatus & JOB_STATUS_DELETING)
            break;

        if (!(pJob->dwStatus & JOB_STATUS_PAUSED) && !(pJob->pPrinter->dwStatus & PRINTER_STATUS_PAUSED) &&
            !pJob->pPrinter->pPort->pActiveJob && _IsFirstInLine(pJob))
        {
            pPort = pJob->pPrinter->pPort;
            pPort->pActiveJob = pJob;
            pJob->dwStatus |= JOB_STATUS_PRINTING;
            pJob->pPrinter->dwStatus |= PRINTER_STATUS_PRINTING;
            break;
        }

        LeaveCriticalSection(&SpoolerLock);
        Sleep(250);
    }

    LeaveCriticalSection(&SpoolerLock);

    if (pPort)
        dwErrorCode = _PrintJob(pJob);

    EnterCriticalSection(&SpoolerLock);

    pJob->hPrintProcessor = NULL;
    pJob->bThread = FALSE;
    pJob->dwStatus &= ~JOB_STATUS_PRINTING;

    if (pPort)
    {
        pPort->pNextJobToProcess = NULL;
        pPort->pActiveJob = NULL;
        pJob->pPrinter->dwStatus &= ~PRINTER_STATUS_PRINTING;
    }

    if ((dwErrorCode == ERROR_SUCCESS && !(pJob->dwStatus & JOB_STATUS_ERROR)) || (pJob->dwStatus & JOB_STATUS_DELETING))
    {
        // It is printed or not wanted anymore.
        FreeJob(pJob);
        GetJobFilePath(L"SPL", dwJobID, wszFullPath);
        DeleteFileW(wszFullPath);
    }
    else
    {
        // Keep it, so that it can be seen, tried again or removed.
        ERR("Job %lu couldn't be printed, error %lu\n", dwJobID, dwErrorCode);
        pJob->dwStatus |= JOB_STATUS_ERROR;
    }

    LeaveCriticalSection(&SpoolerLock);
    return dwErrorCode;
}

/** Expects the lock to be held. */
DWORD
StartPrintingThread(PLOCAL_JOB pJob)
{
    DWORD dwErrorCode;
    HANDLE hThread;

    pJob->bThread = TRUE;
    hThread = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)_PrintingThreadProc, pJob, 0, NULL);
    if (!hThread)
    {
        dwErrorCode = GetLastError();
        ERR("CreateThread failed with error %lu!\n", dwErrorCode);
        pJob->bThread = FALSE;
        return dwErrorCode;
    }

    // We don't need the thread handle.
    CloseHandle(hThread);
    return ERROR_SUCCESS;
}
