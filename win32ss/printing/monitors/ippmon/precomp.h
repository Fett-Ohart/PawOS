/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Precompiled header for all source files
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#ifndef _PRECOMP_H
#define _PRECOMP_H

#define WIN32_NO_STATUS
#include <stdlib.h>
#include <stdio.h>

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winnls.h>
#include <winreg.h>
#include <winspool.h>
#include <winsplp.h>
#include <winuser.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <winhttp.h>
#include <strsafe.h>
#include <ndk/rtlfuncs.h>

#include <spoolss.h>
#include <pawprint.h>

#include <wine/debug.h>
WINE_DEFAULT_DEBUG_CHANNEL(ippmon);

#include "raster.h"
#include "resource.h"

#define MONITOR_NAME    L"PawOS Network Printers"

/* Where a printer is */
/* A USB printer that none of our drivers knows. Only the driver of its maker can print on it */
#define NO_DRIVER   L"none"

typedef struct _ENDPOINT
{
    WCHAR wszHost[128];         /* Address as text, or a name */
    WCHAR wszPath[128];         /* Always begins with a slash */
    WORD wPort;
    BOOL bTls;
    WCHAR wszDriver[32];        /* Older printers: the family of drivers that is for it, or NO_DRIVER. The host is "usb" */
    WCHAR wszId[512];           /* and the name the printer has for itself */
} ENDPOINT, *PENDPOINT;

/* What the printer told about itself, as far as the monitor needs it */
typedef struct _PRINTER_INFO
{
    WCHAR wszName[128];
    WCHAR wszModel[128];
    WCHAR wszUuid[64];
    BOOL bPwg, bUrf, bPdf, bJpeg, bText, bOctet;
    BOOL bGray, bColor;
    BOOL bCopies, bDuplex;
    ULONG ulDpi;                /* Resolution to send */
    SHEET_BACK Back;
    PPAWPRINT_CAPS pCaps;       /* HeapFree */
    DWORD cbCaps;
    CHAR (*paszMedia)[64];      /* The printer's own word for each paper in pCaps. HeapFree */
} PRINTER_INFO, *PPRINTER_INFO;

/* http.c */
typedef struct _BUFFER
{
    PBYTE pj;
    ULONG cj;
    ULONG cjMax;
    BOOL bFailed;
} BUFFER, *PBUFFER;

VOID BufferPut(PBUFFER pBuffer, const VOID *pv, ULONG cj);
VOID BufferFree(PBUFFER pBuffer);

/* Whether the job isn't wanted anymore */
typedef BOOL (*PCANCELED)(PVOID pContext);

/* Posts the head and what follows in the file (if there is one). Answers a Win32 error code */
DWORD HttpPost(const ENDPOINT *pEndpoint, const BUFFER *pHead, HANDLE hFile, PCANCELED pfnCanceled, PVOID pContext, PBUFFER pResponse);

/* One question in HTTP and its answer */
typedef struct _HTTP_EXCHANGE
{
    PCWSTR pwszMethod;
    PCWSTR pwszPath;            /* NULL for the one of the endpoint */
    PCSTR pszType;              /* What is sent. NULL if there is nothing */
    const BUFFER *pHead;        /* May be NULL */
    HANDLE hFile;               /* Follows the head. May be NULL */
    PCANCELED pfnCanceled;
    PVOID pContext;
    ULONG cjMax;                /* The longest answer that makes sense */

    DWORD dwStatus;
    CHAR szLocation[512];
    BUFFER Answer;              /* BufferFree */
} HTTP_EXCHANGE, *PHTTP_EXCHANGE;

/* Success means that there was an answer, whatever its status is */
DWORD HttpExchange(const ENDPOINT *pEndpoint, PHTTP_EXCHANGE pExchange);

/* ipp.c */
#define IPP_PRINT_JOB               0x0002
#define IPP_CANCEL_JOB              0x0008
#define IPP_GET_JOB_ATTRIBUTES      0x0009
#define IPP_GET_PRINTER_ATTRIBUTES  0x000B

#define IPP_TAG_OPERATION   0x01
#define IPP_TAG_JOB         0x02
#define IPP_TAG_END         0x03
#define IPP_TAG_PRINTER     0x04
#define IPP_TAG_INTEGER     0x21
#define IPP_TAG_BOOLEAN     0x22
#define IPP_TAG_ENUM        0x23
#define IPP_TAG_RESOLUTION  0x32
#define IPP_TAG_RANGE       0x33
#define IPP_TAG_BEGCOLL     0x34
#define IPP_TAG_ENDCOLL     0x37
#define IPP_TAG_TEXT        0x41
#define IPP_TAG_NAME        0x42
#define IPP_TAG_KEYWORD     0x44
#define IPP_TAG_URI         0x45
#define IPP_TAG_CHARSET     0x47
#define IPP_TAG_LANGUAGE    0x48
#define IPP_TAG_MIMETYPE    0x49

typedef struct _IPP_VALUE
{
    BYTE bTag;
    const BYTE *pjName;         /* Name of the attribute this value belongs to */
    ULONG cjName;
    const BYTE *pjValue;
    ULONG cjValue;
} IPP_VALUE, *PIPP_VALUE;

/* Called for every value outside of collections. FALSE stops */
typedef BOOL (*PIPP_CALLBACK)(PVOID pContext, const IPP_VALUE *pValue);

VOID IppBegin(PBUFFER pBuffer, WORD wOperation, const ENDPOINT *pEndpoint);
VOID IppString(PBUFFER pBuffer, BYTE bTag, PCSTR pszName, PCSTR pszValue);
VOID IppStringW(PBUFFER pBuffer, BYTE bTag, PCSTR pszName, PCWSTR pwszValue);
VOID IppInteger(PBUFFER pBuffer, BYTE bTag, PCSTR pszName, LONG lValue);
VOID IppByte(PBUFFER pBuffer, BYTE bTag);
BOOL IppParse(const BUFFER *pResponse, PWORD pwStatus, PIPP_CALLBACK pfnCallback, PVOID pContext);
BOOL IppNameIs(const IPP_VALUE *pValue, PCSTR pszName);
BOOL IppValueIs(const IPP_VALUE *pValue, PCSTR pszValue);
LONG IppGetInteger(const IPP_VALUE *pValue);

/* caps.c */
DWORD QueryPrinter(const ENDPOINT *pEndpoint, PPRINTER_INFO pInfo);
VOID FreePrinterInfo(PPRINTER_INFO pInfo);
DWORD MakeCaps(PPRINTER_INFO pInfo, PAWPRINT_MEDIA *pMedia, ULONG cMedia);
PCSTR FindMedia(const PRINTER_INFO *pInfo, ULONG ulWidth, ULONG ulHeight);

/* mdns.c */
typedef struct _FOUND_PRINTER
{
    LIST_ENTRY Entry;
    ENDPOINT Endpoint;
    WCHAR wszName[128];
    WCHAR wszUuid[64];
} FOUND_PRINTER, *PFOUND_PRINTER;

VOID BrowsePrinters(PLIST_ENTRY pList, DWORD dwMilliseconds);
VOID BrowseScanners(PLIST_ENTRY pList, DWORD dwMilliseconds);

/* discover.c */
DWORD WINAPI DiscoveryThread(PVOID pParameter);
VOID HandleFound(PFOUND_PRINTER pFound);
DWORD AddByAddress(PCWSTR pwszAddress, PWSTR pwszPrinter, DWORD cchPrinter);

extern HANDLE hSearchNow;

/* port.c */
typedef struct _IPPMON_PORT
{
    LIST_ENTRY Entry;
    WCHAR wszName[64];
    WCHAR wszUuid[64];
    ENDPOINT Endpoint;
    BOOL bChecked;              /* Whether we asked it for news since the start */
} IPPMON_PORT, *PIPPMON_PORT;

extern HINSTANCE hinstIppmon;
extern CRITICAL_SECTION PortLock;
extern LIST_ENTRY PortList;

PIPPMON_PORT FindIppPort(PCWSTR pwszName);
BOOL SavePort(PCWSTR pwszName, PCWSTR pwszUuid, const ENDPOINT *pEndpoint);

/* usb.c */
DWORD WINAPI UsbThread(PVOID pParameter);

/* job.c */
typedef struct _JOB
{
    HANDLE hPrinter;
    DWORD dwJobId;
    UINT uStatusText;           /* What the user sees at the moment */
    DWORD dwLastCheck;
    BOOL bCanceled;
} JOB, *PJOB;

VOID SetStatus(PJOB pJob, UINT uText, DWORD dwFlags);
BOOL JobCanceled(PVOID pContext);
BOOL WaitJob(PJOB pJob, DWORD dwMilliseconds);
PCSTR DetectFormat(HANDLE hFile, const PRINTER_INFO *pInfo, PRASTER_JOB pRaster);
DWORD ConvertRaster(HANDLE hFile, const PRINTER_INFO *pInfo, PHANDLE phResult);
HANDLE CreateSpoolTemp(VOID);
DWORD PrintFile(const ENDPOINT *pEndpoint, HANDLE hFile, HANDLE hPrinter, DWORD dwJobId, PCWSTR pwszDocument);

/* old.c */
BOOL ReadUsbId(HANDLE hDevice, PWSTR pwszId, DWORD cchId, PBOOL pbFirmware);
BOOL ChooseDriver(PENDPOINT pEndpoint);
DWORD QueryOldPrinter(const ENDPOINT *pEndpoint, PPRINTER_INFO pInfo);
DWORD PrintOldFile(const ENDPOINT *pEndpoint, HANDLE hFile, PJOB pJob);

#endif /* _PRECOMP_H */
