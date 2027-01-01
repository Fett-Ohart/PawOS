/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Printers on the USB cable
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Modern USB printers speak the same language as network printers, just over the cable (IPP over USB).
 * So every one of them gets a door of its own on this computer (127.0.0.1), and everything else treats it like
 * a printer on the network. Scanning goes through the same door.
 */

#include "precomp.h"
#include <winioctl.h>
#include <setupapi.h>
#include <initguid.h>
#include <pawusbprint.h>

#define FIRST_PORT          60100
#define LAST_PORT           60199
#define MAX_HEAD            16384
#define PIECE               16384
#define ANSWER_TIMEOUT      (3 * 60 * 1000)
#define WRITE_TIMEOUT       (10 * 60 * 1000)

typedef struct _USB_PRINTER
{
    LIST_ENTRY Entry;
    WCHAR wszPath[MAX_PATH];
    HANDLE hDevice;
    HANDLE hEvent;
    SOCKET sListen;
    WORD wPort;
    BOOL bSeen;
    volatile BOOL bGone;
    PAWUSB_INFO Info;
} USB_PRINTER, *PUSB_PRINTER;

typedef struct _STREAM
{
    PUSB_PRINTER pPrinter;
    SOCKET s;
    DWORD dwError;
    DWORD cj;
    DWORD off;
    BYTE aj[PIECE];
} STREAM, *PSTREAM;

/* THE CABLE *****************************************************************/

/** Whether the program on the other end of the socket has hung up. */
static BOOL
HungUp(SOCKET s)
{
    CHAR ch;
    fd_set Ready;
    struct timeval tv = { 0, 0 };

    FD_ZERO(&Ready);
    FD_SET(s, &Ready);
    return select(0, &Ready, NULL, NULL, &tv) > 0 && recv(s, &ch, 1, MSG_PEEK) <= 0;
}

static DWORD
Transfer(PUSB_PRINTER pPrinter, BOOL bWrite, PBYTE pj, DWORD cj, PDWORD pcjDone, DWORD dwTimeout, SOCKET sWatch)
{
    BOOL bOk;
    DWORD dwError, dwStart = GetTickCount();
    OVERLAPPED Overlapped;

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = pPrinter->hEvent;
    ResetEvent(pPrinter->hEvent);

    *pcjDone = 0;
    if (bWrite)
        bOk = WriteFile(pPrinter->hDevice, pj, cj, pcjDone, &Overlapped);
    else
        bOk = ReadFile(pPrinter->hDevice, pj, cj, pcjDone, &Overlapped);

    if (!bOk && GetLastError() != ERROR_IO_PENDING)
        return GetLastError();

    while (WaitForSingleObject(pPrinter->hEvent, 500) == WAIT_TIMEOUT)
    {
        if (pPrinter->bGone || GetTickCount() - dwStart > dwTimeout || (sWatch != INVALID_SOCKET && HungUp(sWatch)))
        {
            CancelIo(pPrinter->hDevice);
            GetOverlappedResult(pPrinter->hDevice, &Overlapped, pcjDone, TRUE);
            return pPrinter->bGone ? ERROR_DEVICE_NOT_CONNECTED : ERROR_TIMEOUT;
        }
    }

    dwError = GetOverlappedResult(pPrinter->hDevice, &Overlapped, pcjDone, TRUE) ? ERROR_SUCCESS : GetLastError();
    return dwError;
}

static DWORD
SendToPrinter(PSTREAM pStream, PBYTE pj, DWORD cj)
{
    DWORD cjDone, dwError;

    while (cj)
    {
        dwError = Transfer(pStream->pPrinter, TRUE, pj, min(cj, PIECE), &cjDone, WRITE_TIMEOUT, pStream->s);
        if (dwError != ERROR_SUCCESS)
            return dwError;
        if (!cjDone)
            return ERROR_WRITE_FAULT;
        pj += cjDone;
        cj -= cjDone;
    }
    return ERROR_SUCCESS;
}

/** The next bytes of the answer. Printers send empty packets while they think. */
static BOOL
Refill(PSTREAM pStream)
{
    DWORD dwStart = GetTickCount();

    pStream->off = pStream->cj = 0;
    do
    {
        pStream->dwError = Transfer(pStream->pPrinter, FALSE, pStream->aj, sizeof(pStream->aj), &pStream->cj, ANSWER_TIMEOUT, pStream->s);
        if (pStream->dwError != ERROR_SUCCESS)
            return FALSE;
        if (pStream->cj)
            return TRUE;
        Sleep(20);
    }
    while (GetTickCount() - dwStart < ANSWER_TIMEOUT);

    pStream->dwError = ERROR_TIMEOUT;
    return FALSE;
}

static VOID
ResetPrinterPipes(PUSB_PRINTER pPrinter)
{
    BYTE aj[512];
    DWORD cb;
    int i;
    OVERLAPPED Overlapped;

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = pPrinter->hEvent;
    if (!DeviceIoControl(pPrinter->hDevice, IOCTL_PAWUSB_RESET, NULL, 0, NULL, 0, &cb, &Overlapped) && GetLastError() == ERROR_IO_PENDING)
        GetOverlappedResult(pPrinter->hDevice, &Overlapped, &cb, TRUE);

    /* The rest of an answer nobody wants anymore */
    for (i = 0; i < 2000 && Transfer(pPrinter, FALSE, aj, sizeof(aj), &cb, 400, INVALID_SOCKET) == ERROR_SUCCESS; i++)
        if (!cb)
            break;
}

/* ONE QUESTION, ONE ANSWER **************************************************/

static BOOL
SendAll(SOCKET s, const BYTE *pj, DWORD cj)
{
    int iSent;

    while (cj)
    {
        iSent = send(s, (const char*)pj, cj, 0);
        if (iSent <= 0)
            return FALSE;
        pj += iSent;
        cj -= iSent;
    }
    return TRUE;
}

/** Finds a header line. The head ends with a zero. */
static PSTR
FindHeader(PSTR pszHead, PCSTR pszName)
{
    PSTR p = pszHead;
    size_t cch = strlen(pszName);

    while ((p = strchr(p, '\n')))
    {
        p++;
        if (!_strnicmp(p, pszName, cch) && p[cch] == ':')
        {
            for (p += cch + 1; *p == ' '; p++);
            return p;
        }
    }
    return NULL;
}

/** Copies the head without the lines that are only about the way to us. */
static DWORD
CopyHead(PCSTR pszHead, PSTR pszOut, DWORD cbOut, PCSTR pszExtra)
{
    static const PCSTR apszSkip[] = { "Host:", "Connection:", "Keep-Alive:" };
    DWORD cb = 0, i;
    PCSTR p = pszHead, pEnd;

    while (*p && (pEnd = strchr(p, '\n')))
    {
        pEnd++;
        if (*p == '\r' || *p == '\n')
            break;
        for (i = 0; i < _countof(apszSkip) && _strnicmp(p, apszSkip[i], strlen(apszSkip[i])); i++);
        if (i == _countof(apszSkip))
        {
            if (cb + (pEnd - p) + strlen(pszExtra) + 3 > cbOut)
                return 0;
            CopyMemory(pszOut + cb, p, pEnd - p);
            cb += pEnd - p;
        }
        p = pEnd;
    }

    if (cb + strlen(pszExtra) + 3 > cbOut)
        return 0;
    strcpy(pszOut + cb, pszExtra);
    strcat(pszOut + cb, "\r\n");
    return cb + strlen(pszExtra) + 2;
}

/** The answer's head, up to and with the empty line. */
static DWORD
ReadHead(PSTREAM pStream, PSTR pszHead)
{
    DWORD cb = 0;

    for (;;)
    {
        if (pStream->off >= pStream->cj && !Refill(pStream))
            return 0;
        if (cb + 1 >= MAX_HEAD)
        {
            pStream->dwError = ERROR_INVALID_DATA;
            return 0;
        }
        pszHead[cb++] = pStream->aj[pStream->off++];
        pszHead[cb] = 0;
        if (cb >= 4 && !memcmp(pszHead + cb - 4, "\r\n\r\n", 4))
            return cb;
    }
}

/** Passes that many bytes of the answer on. */
static BOOL
PassOn(PSTREAM pStream, ULONGLONG cj)
{
    DWORD cjNow;

    while (cj)
    {
        if (pStream->off >= pStream->cj && !Refill(pStream))
            return FALSE;
        cjNow = (DWORD)min(cj, pStream->cj - pStream->off);
        if (!SendAll(pStream->s, pStream->aj + pStream->off, cjNow))
        {
            pStream->dwError = ERROR_CONNECTION_ABORTED;
            return FALSE;
        }
        pStream->off += cjNow;
        cj -= cjNow;
    }
    return TRUE;
}

static BOOL
PassLine(PSTREAM pStream, PSTR psz, DWORD cch)
{
    DWORD i = 0;

    do
    {
        if (pStream->off >= pStream->cj && !Refill(pStream))
            return FALSE;
        if (i + 1 >= cch)
        {
            pStream->dwError = ERROR_INVALID_DATA;
            return FALSE;
        }
        psz[i++] = pStream->aj[pStream->off++];
    }
    while (psz[i - 1] != '\n');
    psz[i] = 0;
    return SendAll(pStream->s, (PBYTE)psz, i);
}

static BOOL
HandleQuestion(PSTREAM pStream, PSTR pszHead, PSTR pszOut)
{
    BOOL bHeadOnly;
    CHAR szLine[1024], szExtra[128];
    DWORD cb = 0, cbHead, dwStatus;
    int iGot;
    PBYTE pjPiece = (PBYTE)pszOut;
    PSTR p, pszEnd = NULL;
    ULONGLONG cjLeft = 0;

    /* The question's head, with maybe the start of what comes after it */
    while (!pszEnd)
    {
        if (cb + 1 >= MAX_HEAD)
            return TRUE;
        iGot = recv(pStream->s, pszHead + cb, MAX_HEAD - 1 - cb, 0);
        if (iGot <= 0)
            return TRUE;
        cb += iGot;
        pszHead[cb] = 0;
        pszEnd = strstr(pszHead, "\r\n\r\n");
    }
    pszEnd[2] = 0;
    pszEnd += 4;
    cbHead = pszEnd - pszHead;

    if (FindHeader(pszHead, "Transfer-Encoding"))
    {
        static const CHAR szNo[] = "HTTP/1.1 411 Length Required\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        SendAll(pStream->s, (PBYTE)szNo, sizeof(szNo) - 1);
        return TRUE;
    }
    p = FindHeader(pszHead, "Content-Length");
    if (p)
        cjLeft = _strtoui64(p, NULL, 10);
    bHeadOnly = !strncmp(pszHead, "HEAD ", 5);

    StringCbPrintfA(szExtra, sizeof(szExtra), "Host: localhost:%u\r\nConnection: keep-alive\r\n", pStream->pPrinter->wPort);
    iGot = CopyHead(pszHead, pszOut, MAX_HEAD, szExtra);
    if (!iGot)
        return TRUE;

    pStream->dwError = SendToPrinter(pStream, (PBYTE)pszOut, iGot);
    if (pStream->dwError != ERROR_SUCCESS)
        return FALSE;

    if (cb > cbHead && cjLeft)
    {
        iGot = (int)min((ULONGLONG)(cb - cbHead), cjLeft);
        pStream->dwError = SendToPrinter(pStream, (PBYTE)pszEnd, iGot);
        if (pStream->dwError != ERROR_SUCCESS)
            return FALSE;
        cjLeft -= iGot;
    }
    while (cjLeft)
    {
        /* Full pieces go over the cable much quicker than crumbs */
        cb = 0;
        while (cb < PIECE && cb < cjLeft)
        {
            iGot = recv(pStream->s, (char*)pjPiece + cb, (int)min(PIECE - cb, cjLeft - cb), 0);
            if (iGot <= 0)
                return FALSE;
            cb += iGot;
        }
        pStream->dwError = SendToPrinter(pStream, pjPiece, cb);
        if (pStream->dwError != ERROR_SUCCESS)
            return FALSE;
        cjLeft -= cb;
    }

    /* The answer */
    do
    {
        if (!ReadHead(pStream, pszHead))
            return FALSE;
        p = strchr(pszHead, ' ');
        if (strncmp(pszHead, "HTTP/", 5) || !p)
        {
            pStream->dwError = ERROR_INVALID_DATA;
            return FALSE;
        }
        dwStatus = atoi(p + 1);
    }
    while (dwStatus >= 100 && dwStatus < 200);

    iGot = CopyHead(pszHead, pszOut, MAX_HEAD, "Connection: close\r\n");
    if (!iGot || !SendAll(pStream->s, (PBYTE)pszOut, iGot))
        return FALSE;

    if (bHeadOnly || dwStatus == 204 || dwStatus == 304)
        return TRUE;

    p = FindHeader(pszHead, "Transfer-Encoding");
    if (p && !_strnicmp(p, "chunked", 7))
    {
        for (;;)
        {
            if (!PassLine(pStream, szLine, sizeof(szLine)))
                return FALSE;
            cjLeft = _strtoui64(szLine, NULL, 16);
            if (!cjLeft)
                break;
            if (!PassOn(pStream, cjLeft + 2))
                return FALSE;
        }
        do
        {
            if (!PassLine(pStream, szLine, sizeof(szLine)))
                return FALSE;
        }
        while (szLine[0] != '\r' && szLine[0] != '\n');
        return TRUE;
    }

    p = FindHeader(pszHead, "Content-Length");
    return !p || PassOn(pStream, _strtoui64(p, NULL, 10));
}

/** The door of one printer. One question at a time, that's all the cable can do. */
static DWORD WINAPI
DoorThread(PVOID pParameter)
{
    int iTimeout = 30000;
    PSTR pszHead = HeapAlloc(GetProcessHeap(), 0, MAX_HEAD);
    PSTR pszOut = HeapAlloc(GetProcessHeap(), 0, max(MAX_HEAD, PIECE));
    PSTREAM pStream = HeapAlloc(GetProcessHeap(), 0, sizeof(*pStream));
    PUSB_PRINTER pPrinter = pParameter;
    SOCKET s;

    if (pszHead && pszOut && pStream)
    {
        ResetPrinterPipes(pPrinter);

        while (!pPrinter->bGone)
        {
            s = accept(pPrinter->sListen, NULL, NULL);
            if (s == INVALID_SOCKET)
                break;

            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char*)&iTimeout, sizeof(iTimeout));
            pStream->pPrinter = pPrinter;
            pStream->s = s;
            pStream->off = pStream->cj = 0;
            pStream->dwError = ERROR_SUCCESS;
            if (!HandleQuestion(pStream, pszHead, pszOut) && !pPrinter->bGone)
            {
                WARN("The talk with the USB printer broke off, error %lu\n", pStream->dwError);
                ResetPrinterPipes(pPrinter);
            }
            shutdown(s, SD_SEND);
            closesocket(s);
        }
    }

    if (pszHead)
        HeapFree(GetProcessHeap(), 0, pszHead);
    if (pszOut)
        HeapFree(GetProcessHeap(), 0, pszOut);
    if (pStream)
        HeapFree(GetProcessHeap(), 0, pStream);

    CloseHandle(pPrinter->hDevice);
    CloseHandle(pPrinter->hEvent);
    HeapFree(GetProcessHeap(), 0, pPrinter);
    return 0;
}

/* FINDING THEM **************************************************************/

static BOOL
OpenDoor(PUSB_PRINTER pPrinter)
{
    struct sockaddr_in Address;
    WORD wPort;

    pPrinter->sListen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (pPrinter->sListen == INVALID_SOCKET)
        return FALSE;

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (wPort = FIRST_PORT; wPort <= LAST_PORT; wPort++)
    {
        Address.sin_port = htons(wPort);
        if (!bind(pPrinter->sListen, (struct sockaddr*)&Address, sizeof(Address)) && !listen(pPrinter->sListen, 8))
        {
            pPrinter->wPort = wPort;
            return TRUE;
        }
    }

    closesocket(pPrinter->sListen);
    pPrinter->sListen = INVALID_SOCKET;
    return FALSE;
}

/** The serial number in a printer's ID. */
static PWSTR
FindSerial(PWSTR pwszId)
{
    static const PCWSTR apwszNames[] = { L"SN:", L"SERN:", L"SERIALNUMBER:" };
    PWSTR p = pwszId;
    ULONG i;

    while (p)
    {
        while (*p == L' ')
            p++;
        for (i = 0; i < _countof(apwszNames); i++)
        {
            if (!_wcsnicmp(p, apwszNames[i], wcslen(apwszNames[i])))
                return p + wcslen(apwszNames[i]);
        }
        p = wcschr(p, L';');
        if (p)
            p++;
    }
    return NULL;
}

/** Adds a printer that gets its own language over the cable. */
static VOID
IntroduceByCable(PUSB_PRINTER pPrinter, PFOUND_PRINTER pFound)
{
    PWSTR p, pwszEnd;

    StringCchCopyW(pFound->Endpoint.wszHost, _countof(pFound->Endpoint.wszHost), L"usb");
    StringCchCopyW(pFound->Endpoint.wszPath, _countof(pFound->Endpoint.wszPath), L"/");

    /* Two of the same kind differ in their serial number, if they have one */
    StringCchPrintfW(pFound->wszUuid, _countof(pFound->wszUuid), L"usb-%04x-%04x%s", pPrinter->Info.idVendor, pPrinter->Info.idProduct,
                     pPrinter->Info.bHasLanguage ? L"-own" : L"");
    p = FindSerial(pFound->Endpoint.wszId);
    if (p)
    {
        pwszEnd = p + wcscspn(p, L";");
        StringCchCatW(pFound->wszUuid, _countof(pFound->wszUuid), L"-");
        StringCchCatNW(pFound->wszUuid, _countof(pFound->wszUuid), p, pwszEnd - p);
    }

    HandleFound(pFound);
}

/** A printer from before IPP: if one of the drivers knows it, it is ready to use. */
static VOID
IntroduceOld(PUSB_PRINTER pPrinter)
{
    FOUND_PRINTER Found;
    PRINTER_INFO Info;

    ZeroMemory(&Found, sizeof(Found));
    if (!ReadUsbId(pPrinter->hDevice, Found.Endpoint.wszId, _countof(Found.Endpoint.wszId), NULL))
    {
        ERR("The USB printer %04x:%04x doesn't tell its name\n", pPrinter->Info.idVendor, pPrinter->Info.idProduct);
        return;
    }
    if (!ChooseDriver(&Found.Endpoint))
    {
        ERR("No driver for the USB printer %04x:%04x, it calls itself \"%S\"\n",
            pPrinter->Info.idVendor, pPrinter->Info.idProduct, Found.Endpoint.wszId);
        StringCchCopyW(Found.Endpoint.wszDriver, _countof(Found.Endpoint.wszDriver), NO_DRIVER);
    }
    else if (QueryPrinter(&Found.Endpoint, &Info) != ERROR_SUCCESS)
    {
        return;
    }
    else
    {
        ERR("The USB printer %04x:%04x works with %S as \"%S\"\n",
            pPrinter->Info.idVendor, pPrinter->Info.idProduct, Found.Endpoint.wszDriver, Info.wszModel);
        StringCchCopyW(Found.wszName, _countof(Found.wszName), Info.wszModel);
        FreePrinterInfo(&Info);
    }

    IntroduceByCable(pPrinter, &Found);
}

static PUSB_PRINTER
OpenUsbPrinter(PCWSTR pwszPath)
{
    DWORD cb;
    HANDLE hThread;
    OVERLAPPED Overlapped;
    PUSB_PRINTER pPrinter = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pPrinter));

    if (!pPrinter)
        return NULL;

    StringCchCopyW(pPrinter->wszPath, _countof(pPrinter->wszPath), pwszPath);
    pPrinter->sListen = INVALID_SOCKET;
    pPrinter->hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    pPrinter->hDevice = CreateFileW(pwszPath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                    OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (pPrinter->hDevice == INVALID_HANDLE_VALUE)
        goto Failure;

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = pPrinter->hEvent;
    if (!DeviceIoControl(pPrinter->hDevice, IOCTL_PAWUSB_GET_INFO, NULL, 0, &pPrinter->Info, sizeof(pPrinter->Info), &cb, &Overlapped) &&
        (GetLastError() != ERROR_IO_PENDING || !GetOverlappedResult(pPrinter->hDevice, &Overlapped, &cb, TRUE)))
    {
        goto Failure;
    }
    if (cb != sizeof(pPrinter->Info))
        goto Failure;

    if (pPrinter->Info.bProtocol != USBPRINT_PROTOCOL_IPP || !pPrinter->Info.bCanRead)
    {
        /* An older one. It is opened again for every document, by its ID */
        IntroduceOld(pPrinter);
        return pPrinter;
    }

    if (!OpenDoor(pPrinter))
        goto Failure;

    hThread = CreateThread(NULL, 0, DoorThread, pPrinter, 0, NULL);
    if (!hThread)
        goto Failure;
    CloseHandle(hThread);
    return pPrinter;

Failure:
    WARN("Opening the USB printer %S failed with error %lu\n", pwszPath, GetLastError());
    if (pPrinter->sListen != INVALID_SOCKET)
        closesocket(pPrinter->sListen);
    if (pPrinter->hDevice != INVALID_HANDLE_VALUE)
        CloseHandle(pPrinter->hDevice);
    CloseHandle(pPrinter->hEvent);
    HeapFree(GetProcessHeap(), 0, pPrinter);
    return NULL;
}

static VOID
Forget(PUSB_PRINTER pPrinter)
{
    SOCKET s = pPrinter->sListen;

    if (s == INVALID_SOCKET)
    {
        CloseHandle(pPrinter->hDevice);
        CloseHandle(pPrinter->hEvent);
        HeapFree(GetProcessHeap(), 0, pPrinter);
        return;
    }

    /* The thread at the door cleans up */
    pPrinter->bGone = TRUE;
    closesocket(s);
}

/** A printer with more than one IPP interface shows up once for each. One is enough. */
static BOOL
IsSecondInterface(PLIST_ENTRY pList, PUSB_PRINTER pNew)
{
    PLIST_ENTRY pEntry;
    PUSB_PRINTER pOther;

    for (pEntry = pList->Flink; pEntry != pList; pEntry = pEntry->Flink)
    {
        pOther = CONTAINING_RECORD(pEntry, USB_PRINTER, Entry);
        if (pOther->sListen != INVALID_SOCKET && pOther->Info.idVendor == pNew->Info.idVendor &&
            pOther->Info.idProduct == pNew->Info.idProduct && pOther->Info.bInterface != pNew->Info.bInterface)
        {
            return TRUE;
        }
    }
    return FALSE;
}

static VOID
Introduce(PUSB_PRINTER pPrinter)
{
    DWORD dwError, i;
    FOUND_PRINTER Found;
    PRINTER_INFO Info;

    ZeroMemory(&Found, sizeof(Found));
    StringCchCopyW(Found.Endpoint.wszHost, _countof(Found.Endpoint.wszHost), L"127.0.0.1");
    StringCchCopyW(Found.Endpoint.wszPath, _countof(Found.Endpoint.wszPath), L"/ipp/print");
    Found.Endpoint.wPort = pPrinter->wPort;
    /* So that the two ways to a printer can be told to belong together */
    if (pPrinter->Info.bHasLanguage && !ReadUsbId(pPrinter->hDevice, Found.Endpoint.wszId, _countof(Found.Endpoint.wszId), NULL))
        Found.Endpoint.wszId[0] = 0;

    /* Right after the start some printers need a while */
    for (i = 0; i < 5; i++)
    {
        dwError = QueryPrinter(&Found.Endpoint, &Info);
        if (dwError == ERROR_SUCCESS || dwError == ERROR_NOT_SUPPORTED)
            break;
        Sleep(3000);
    }
    if (dwError != ERROR_SUCCESS)
    {
        ERR("The USB printer %04x:%04x can't be used, error %lu\n", pPrinter->Info.idVendor, pPrinter->Info.idProduct, dwError);
        return;
    }

    StringCchCopyW(Found.wszUuid, _countof(Found.wszUuid), Info.wszUuid);
    if (!Found.wszUuid[0])
        StringCchPrintfW(Found.wszUuid, _countof(Found.wszUuid), L"usb-%04x-%04x", pPrinter->Info.idVendor, pPrinter->Info.idProduct);
    StringCchCopyW(Found.wszName, _countof(Found.wszName), Info.wszModel[0] ? Info.wszModel : Info.wszName);
    FreePrinterInfo(&Info);

    HandleFound(&Found);
}

/** Printers with IPP mostly understand the driver of their maker as well. That needs a port of its own. */
static VOID
IntroduceLanguage(PUSB_PRINTER pPrinter)
{
    FOUND_PRINTER Found;

    if (!pPrinter->Info.bHasLanguage)
        return;
    ZeroMemory(&Found, sizeof(Found));
    if (!ReadUsbId(pPrinter->hDevice, Found.Endpoint.wszId, _countof(Found.Endpoint.wszId), NULL))
        return;
    StringCchCopyW(Found.Endpoint.wszDriver, _countof(Found.Endpoint.wszDriver), NO_DRIVER);
    IntroduceByCable(pPrinter, &Found);
}

/** Pulled out and plugged in again, a printer keeps its path, but our old handle leads nowhere. */
static BOOL
IsStillThere(PUSB_PRINTER pPrinter)
{
    BOOL bOk;
    DWORD cb = 0;
    OVERLAPPED Overlapped;
    PAWUSB_INFO Info;

    /* The event of the printer belongs to the thread at its door */
    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent)
        return TRUE;

    bOk = DeviceIoControl(pPrinter->hDevice, IOCTL_PAWUSB_GET_INFO, NULL, 0, &Info, sizeof(Info), &cb, &Overlapped);
    if (!bOk && GetLastError() == ERROR_IO_PENDING)
        bOk = GetOverlappedResult(pPrinter->hDevice, &Overlapped, &cb, TRUE);

    CloseHandle(Overlapped.hEvent);
    return bOk && cb == sizeof(Info);
}

static VOID
LookAround(PLIST_ENTRY pList)
{
    BYTE ajDetail[sizeof(DWORD) + MAX_PATH * sizeof(WCHAR) + 8];
    DWORD i;
    HDEVINFO hInfo;
    PLIST_ENTRY pEntry, pNext;
    PSP_DEVICE_INTERFACE_DETAIL_DATA_W pDetail = (PVOID)ajDetail;
    PUSB_PRINTER pPrinter;
    SP_DEVICE_INTERFACE_DATA Interface;

    for (pEntry = pList->Flink; pEntry != pList; pEntry = pNext)
    {
        pNext = pEntry->Flink;
        pPrinter = CONTAINING_RECORD(pEntry, USB_PRINTER, Entry);
        if (!IsStillThere(pPrinter))
        {
            RemoveEntryList(&pPrinter->Entry);
            Forget(pPrinter);
        }
    }

    hInfo = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_USBPRINT, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (hInfo == INVALID_HANDLE_VALUE)
        return;

    for (pEntry = pList->Flink; pEntry != pList; pEntry = pEntry->Flink)
        CONTAINING_RECORD(pEntry, USB_PRINTER, Entry)->bSeen = FALSE;

    Interface.cbSize = sizeof(Interface);
    for (i = 0; SetupDiEnumDeviceInterfaces(hInfo, NULL, &GUID_DEVINTERFACE_USBPRINT, i, &Interface); i++)
    {
        pDetail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(hInfo, &Interface, pDetail, sizeof(ajDetail), NULL, NULL))
            continue;

        for (pEntry = pList->Flink; pEntry != pList; pEntry = pEntry->Flink)
        {
            pPrinter = CONTAINING_RECORD(pEntry, USB_PRINTER, Entry);
            if (!_wcsicmp(pPrinter->wszPath, pDetail->DevicePath))
            {
                pPrinter->bSeen = TRUE;
                break;
            }
        }
        if (pEntry != pList)
            continue;

        pPrinter = OpenUsbPrinter(pDetail->DevicePath);
        if (!pPrinter)
            continue;

        pPrinter->bSeen = TRUE;
        if (pPrinter->sListen != INVALID_SOCKET && !IsSecondInterface(pList, pPrinter))
        {
            Introduce(pPrinter);
            IntroduceLanguage(pPrinter);
        }
        InsertTailList(pList, &pPrinter->Entry);
    }
    SetupDiDestroyDeviceInfoList(hInfo);

    for (pEntry = pList->Flink; pEntry != pList; pEntry = pNext)
    {
        pNext = pEntry->Flink;
        pPrinter = CONTAINING_RECORD(pEntry, USB_PRINTER, Entry);
        if (!pPrinter->bSeen)
        {
            RemoveEntryList(&pPrinter->Entry);
            Forget(pPrinter);
        }
    }
}

DWORD WINAPI
UsbThread(PVOID pParameter)
{
    HANDLE hServer;
    LIST_ENTRY List;
    WSADATA Data;

    WSAStartup(MAKEWORD(2, 2), &Data);
    InitializeListHead(&List);

    do
    {
        Sleep(1000);
    }
    while (!OpenPrinterW(NULL, &hServer, NULL));
    ClosePrinter(hServer);

    for (;;)
    {
        LookAround(&List);
        Sleep(3000);
    }
}
