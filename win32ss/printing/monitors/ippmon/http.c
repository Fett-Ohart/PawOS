/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Carrying messages to printers and back (HTTP)
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "precomp.h"

#define CONNECT_TIMEOUT     8000
#define RESPONSE_TIMEOUT    60000
#define MAX_RESPONSE        (4 * 1024 * 1024)
#define CHUNK_SIZE          16384

VOID
BufferPut(PBUFFER pBuffer, const VOID *pv, ULONG cj)
{
    PBYTE pjNew;
    ULONG cjMax;

    if (pBuffer->bFailed || !cj)
        return;

    if (pBuffer->cj + cj > pBuffer->cjMax)
    {
        cjMax = max(pBuffer->cjMax * 2, pBuffer->cj + cj + 1024);
        if (pBuffer->pj)
            pjNew = HeapReAlloc(GetProcessHeap(), 0, pBuffer->pj, cjMax);
        else
            pjNew = HeapAlloc(GetProcessHeap(), 0, cjMax);

        if (!pjNew)
        {
            pBuffer->bFailed = TRUE;
            return;
        }
        pBuffer->pj = pjNew;
        pBuffer->cjMax = cjMax;
    }

    CopyMemory(pBuffer->pj + pBuffer->cj, pv, cj);
    pBuffer->cj += cj;
}

VOID
BufferFree(PBUFFER pBuffer)
{
    if (pBuffer->pj)
        HeapFree(GetProcessHeap(), 0, pBuffer->pj);
    ZeroMemory(pBuffer, sizeof(*pBuffer));
}

static BOOL
IsCanceled(PCANCELED pfnCanceled, PVOID pContext)
{
    return pfnCanceled && pfnCanceled(pContext);
}

/* PLAIN CONNECTIONS *********************************************************/

/** Waits until the socket can be read or written, but not longer than it takes to notice a canceled job. */
static DWORD
WaitSocket(SOCKET s, BOOL bWrite, DWORD dwTimeout, PCANCELED pfnCanceled, PVOID pContext)
{
    DWORD dwStart = GetTickCount();
    fd_set Ready, Error;
    int iResult;
    struct timeval tv;

    do
    {
        FD_ZERO(&Ready);
        FD_ZERO(&Error);
        FD_SET(s, &Ready);
        FD_SET(s, &Error);
        tv.tv_sec = 1;
        tv.tv_usec = 0;
        iResult = select(0, bWrite ? NULL : &Ready, bWrite ? &Ready : NULL, &Error, &tv);
        if (iResult < 0)
            return WSAGetLastError();
        if (iResult > 0)
            return FD_ISSET(s, &Ready) ? ERROR_SUCCESS : ERROR_CONNECTION_REFUSED;
        if (IsCanceled(pfnCanceled, pContext))
            return ERROR_CANCELLED;
    }
    while (GetTickCount() - dwStart < dwTimeout);

    return ERROR_TIMEOUT;
}

static DWORD
Connect(const ENDPOINT *pEndpoint, SOCKET *ps, PCANCELED pfnCanceled, PVOID pContext)
{
    CHAR szHost[128];
    DWORD dwError;
    int iError, cb;
    SOCKET s;
    struct hostent *pHost;
    struct sockaddr_in Address;
    u_long ulNonBlocking = 1;

    if (!WideCharToMultiByte(CP_ACP, 0, pEndpoint->wszHost, -1, szHost, sizeof(szHost), NULL, NULL))
        return ERROR_INVALID_NAME;

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_port = htons(pEndpoint->wPort);
    Address.sin_addr.s_addr = inet_addr(szHost);
    if (Address.sin_addr.s_addr == INADDR_NONE)
    {
        pHost = gethostbyname(szHost);
        if (!pHost || pHost->h_addrtype != AF_INET)
            return ERROR_HOST_UNREACHABLE;
        CopyMemory(&Address.sin_addr, pHost->h_addr_list[0], 4);
    }

    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return WSAGetLastError();

    ioctlsocket(s, FIONBIO, &ulNonBlocking);
    if (connect(s, (struct sockaddr*)&Address, sizeof(Address)) == SOCKET_ERROR)
    {
        dwError = WSAGetLastError();
        if (dwError == WSAEWOULDBLOCK)
            dwError = WaitSocket(s, TRUE, CONNECT_TIMEOUT, pfnCanceled, pContext);

        if (dwError == ERROR_SUCCESS)
        {
            iError = 0;
            cb = sizeof(iError);
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&iError, &cb);
            dwError = iError;
        }

        if (dwError != ERROR_SUCCESS)
        {
            closesocket(s);
            return dwError;
        }
    }

    *ps = s;
    return ERROR_SUCCESS;
}

static DWORD
Send(SOCKET s, const BYTE *pj, ULONG cj, PCANCELED pfnCanceled, PVOID pContext)
{
    DWORD dwError;
    int iSent;

    while (cj)
    {
        /* A printer takes the next piece when it has room for it, which can take a page */
        dwError = WaitSocket(s, TRUE, 10 * 60 * 1000, pfnCanceled, pContext);
        if (dwError != ERROR_SUCCESS)
            return dwError;

        iSent = send(s, (const char*)pj, cj, 0);
        if (iSent == SOCKET_ERROR)
        {
            dwError = WSAGetLastError();
            if (dwError == WSAEWOULDBLOCK)
            {
                Sleep(20);
                continue;
            }
            return dwError;
        }
        pj += iSent;
        cj -= iSent;
    }

    return ERROR_SUCCESS;
}

typedef struct _READER
{
    SOCKET s;
    PCANCELED pfnCanceled;
    PVOID pContext;
    DWORD dwError;
    int cj;
    int off;
    ULONG cjMax;
    BYTE aj[16384];
} READER, *PREADER;

/** FALSE at the end of the connection or if something is wrong. */
static BOOL
ReadSome(PREADER pReader)
{
    pReader->off = pReader->cj = 0;
    for (;;)
    {
        pReader->dwError = WaitSocket(pReader->s, FALSE, RESPONSE_TIMEOUT, pReader->pfnCanceled, pReader->pContext);
        if (pReader->dwError != ERROR_SUCCESS)
            return FALSE;

        pReader->cj = recv(pReader->s, (char*)pReader->aj, sizeof(pReader->aj), 0);
        if (pReader->cj > 0)
            return TRUE;

        if (pReader->cj < 0)
        {
            pReader->cj = 0;
            pReader->dwError = WSAGetLastError();
            if (pReader->dwError == WSAEWOULDBLOCK)
            {
                Sleep(20);
                continue;
            }
        }
        return FALSE;
    }
}

static BOOL
ReadTextLine(PREADER pReader, PSTR psz, ULONG cch)
{
    ULONG i = 0;
    CHAR ch;

    for (;;)
    {
        if (pReader->off >= pReader->cj && !ReadSome(pReader))
            return FALSE;
        ch = pReader->aj[pReader->off++];
        if (ch == '\n')
            break;
        if (ch != '\r' && i + 1 < cch)
            psz[i++] = ch;
    }
    psz[i] = 0;
    return TRUE;
}

static BOOL
ReadBody(PREADER pReader, PBUFFER pResponse, ULONG cj)
{
    ULONG cjNow;

    if (cj > pReader->cjMax - pResponse->cj)
    {
        pReader->dwError = ERROR_INVALID_DATA;
        return FALSE;
    }

    while (cj)
    {
        if (pReader->off >= pReader->cj && !ReadSome(pReader))
            return FALSE;
        cjNow = min(cj, (ULONG)(pReader->cj - pReader->off));
        BufferPut(pResponse, pReader->aj + pReader->off, cjNow);
        pReader->off += cjNow;
        cj -= cjNow;
    }
    return TRUE;
}

static DWORD
ReadResponse(PREADER pReader, PDWORD pdwStatus, PSTR pszLocation, ULONG cbLocation, PBUFFER pResponse)
{
    BOOL bChunked, bLength;
    CHAR szLine[512];
    PSTR p;
    ULONG cj;

    do
    {
        bChunked = bLength = FALSE;
        cj = 0;

        if (!ReadTextLine(pReader, szLine, sizeof(szLine)))
            goto Failure;
        p = strchr(szLine, ' ');
        if (strncmp(szLine, "HTTP/", 5) || !p)
            return ERROR_INVALID_DATA;
        *pdwStatus = atoi(p + 1);

        for (;;)
        {
            if (!ReadTextLine(pReader, szLine, sizeof(szLine)))
                goto Failure;
            if (!szLine[0])
                break;

            if (!_strnicmp(szLine, "Content-Length:", 15))
            {
                bLength = TRUE;
                cj = strtoul(szLine + 15, NULL, 10);
            }
            else if (!_strnicmp(szLine, "Transfer-Encoding:", 18) && strstr(szLine + 18, "hunked"))
            {
                bChunked = TRUE;
            }
            else if (!_strnicmp(szLine, "Location:", 9))
            {
                for (p = szLine + 9; *p == ' '; p++);
                StringCbCopyA(pszLocation, cbLocation, p);
            }
        }
    }
    while (*pdwStatus == 100);

    if (*pdwStatus == 204 || *pdwStatus == 304)
        return ERROR_SUCCESS;

    if (bChunked)
    {
        for (;;)
        {
            if (!ReadTextLine(pReader, szLine, sizeof(szLine)))
                goto Failure;
            cj = strtoul(szLine, NULL, 16);
            if (!cj)
                return ERROR_SUCCESS;
            if (!ReadBody(pReader, pResponse, cj) || !ReadTextLine(pReader, szLine, sizeof(szLine)))
                goto Failure;
        }
    }

    if (bLength)
    {
        if (!ReadBody(pReader, pResponse, cj))
            goto Failure;
        return ERROR_SUCCESS;
    }

    /* Everything up to the end of the connection */
    for (;;)
    {
        if (pResponse->cj > pReader->cjMax)
            return ERROR_INVALID_DATA;
        BufferPut(pResponse, pReader->aj + pReader->off, pReader->cj - pReader->off);
        if (!ReadSome(pReader))
            return ERROR_SUCCESS;
    }

Failure:
    return pReader->dwError ? pReader->dwError : ERROR_CONNECTION_ABORTED;
}

static DWORD
PlainExchange(const ENDPOINT *pEndpoint, PHTTP_EXCHANGE pExchange, DWORD cbFile)
{
    PCANCELED pfnCanceled = pExchange->pfnCanceled;
    PVOID pContext = pExchange->pContext;
    ULONG cjHead = pExchange->pHead ? pExchange->pHead->cj : 0;
    CHAR szHead[1024], szType[160] = "";
    DWORD cbRead, dwError;
    PBYTE pjChunk = NULL;
    PREADER pReader = NULL;
    SOCKET s;
    fd_set Ready;
    struct timeval tv = { 0, 0 };

    dwError = Connect(pEndpoint, &s, pfnCanceled, pContext);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    pReader = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pReader));
    pjChunk = HeapAlloc(GetProcessHeap(), 0, CHUNK_SIZE);
    if (!pReader || !pjChunk)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto Cleanup;
    }

    pReader->s = s;
    pReader->pfnCanceled = pfnCanceled;
    pReader->pContext = pContext;

    pReader->cjMax = pExchange->cjMax;

    if (pExchange->pszType)
        StringCbPrintfA(szType, sizeof(szType), "Content-Type: %s\r\n", pExchange->pszType);
    StringCbPrintfA(szHead, sizeof(szHead),
                    "%S %S HTTP/1.1\r\nHost: %S:%u\r\nUser-Agent: PawOS\r\n%sAccept: */*\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
                    pExchange->pwszMethod, pExchange->pwszPath, pEndpoint->wszHost, pEndpoint->wPort, szType, cjHead + cbFile);

    dwError = Send(s, (PBYTE)szHead, strlen(szHead), pfnCanceled, pContext);
    if (dwError == ERROR_SUCCESS && cjHead)
        dwError = Send(s, pExchange->pHead->pj, cjHead, pfnCanceled, pContext);

    while (cbFile && dwError == ERROR_SUCCESS)
    {
        if (!ReadFile(pExchange->hFile, pjChunk, min(cbFile, CHUNK_SIZE), &cbRead, NULL) || !cbRead)
        {
            dwError = ERROR_READ_FAULT;
            goto Cleanup;
        }
        cbFile -= cbRead;
        dwError = Send(s, pjChunk, cbRead, pfnCanceled, pContext);

        /* A printer that doesn't want the document answers before it has all of it */
        FD_ZERO(&Ready);
        FD_SET(s, &Ready);
        if (cbFile && select(0, &Ready, NULL, NULL, &tv) > 0)
            break;
    }

    /* It may also have hung up after its answer */
    if (dwError != ERROR_CANCELLED && dwError != ERROR_TIMEOUT)
    {
        DWORD dwReadError = ReadResponse(pReader, &pExchange->dwStatus, pExchange->szLocation, sizeof(pExchange->szLocation), &pExchange->Answer);
        if (dwReadError == ERROR_SUCCESS || dwError == ERROR_SUCCESS)
            dwError = dwReadError;
    }

Cleanup:
    if (pReader)
        HeapFree(GetProcessHeap(), 0, pReader);
    if (pjChunk)
        HeapFree(GetProcessHeap(), 0, pjChunk);
    closesocket(s);
    return dwError;
}

/* ENCRYPTED CONNECTIONS *****************************************************/

static DWORD
SecureExchange(const ENDPOINT *pEndpoint, PHTTP_EXCHANGE pExchange, DWORD cbFile)
{
    ULONG cjHead = pExchange->pHead ? pExchange->pHead->cj : 0;
    WCHAR wszHeaders[256] = L"Accept: */*\r\n", wszLocation[512];

    /* Printers make up their own certificates, there's nobody who could vouch for them */
    DWORD dwFlags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                    SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
    DWORD cb, cbRead, dwError = ERROR_SUCCESS;
    HINTERNET hSession, hConnect = NULL, hRequest = NULL;
    PBYTE pjChunk = NULL;

    hSession = WinHttpOpen(L"PawOS", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, 0);
    if (!hSession)
        return GetLastError();

    WinHttpSetTimeouts(hSession, CONNECT_TIMEOUT, CONNECT_TIMEOUT, RESPONSE_TIMEOUT, RESPONSE_TIMEOUT);

    if (pExchange->pszType)
        StringCchPrintfW(wszHeaders, _countof(wszHeaders), L"Accept: */*\r\nContent-Type: %S\r\n", pExchange->pszType);

    pjChunk = HeapAlloc(GetProcessHeap(), 0, CHUNK_SIZE);
    if (!pjChunk)
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);

    if (!pjChunk ||
        !(hConnect = WinHttpConnect(hSession, pEndpoint->wszHost, pEndpoint->wPort, 0)) ||
        !(hRequest = WinHttpOpenRequest(hConnect, pExchange->pwszMethod, pExchange->pwszPath, NULL, NULL, NULL, WINHTTP_FLAG_SECURE)) ||
        !WinHttpSetOption(hRequest, WINHTTP_OPTION_SECURITY_FLAGS, &dwFlags, sizeof(dwFlags)) ||
        !WinHttpSendRequest(hRequest, wszHeaders, (DWORD)-1, NULL, 0, cjHead + cbFile, 0) ||
        (cjHead && !WinHttpWriteData(hRequest, pExchange->pHead->pj, cjHead, &cb)))
    {
        dwError = GetLastError();
        goto Cleanup;
    }

    while (cbFile)
    {
        if (IsCanceled(pExchange->pfnCanceled, pExchange->pContext))
        {
            dwError = ERROR_CANCELLED;
            goto Cleanup;
        }
        if (!ReadFile(pExchange->hFile, pjChunk, min(cbFile, CHUNK_SIZE), &cbRead, NULL) || !cbRead)
        {
            dwError = ERROR_READ_FAULT;
            goto Cleanup;
        }
        cbFile -= cbRead;
        if (!WinHttpWriteData(hRequest, pjChunk, cbRead, &cb))
        {
            dwError = GetLastError();
            goto Cleanup;
        }
    }

    cb = sizeof(pExchange->dwStatus);
    if (!WinHttpReceiveResponse(hRequest, NULL) ||
        !WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &pExchange->dwStatus, &cb, NULL))
    {
        dwError = GetLastError();
        goto Cleanup;
    }

    cb = sizeof(wszLocation);
    if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_LOCATION, NULL, wszLocation, &cb, NULL))
        StringCbPrintfA(pExchange->szLocation, sizeof(pExchange->szLocation), "%S", wszLocation);

    while (pExchange->Answer.cj < pExchange->cjMax)
    {
        if (!WinHttpReadData(hRequest, pjChunk, CHUNK_SIZE, &cbRead))
        {
            dwError = GetLastError();
            break;
        }
        if (!cbRead)
            break;
        BufferPut(&pExchange->Answer, pjChunk, cbRead);
    }

Cleanup:
    if (hRequest)
        WinHttpCloseHandle(hRequest);
    if (hConnect)
        WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    if (pjChunk)
        HeapFree(GetProcessHeap(), 0, pjChunk);
    return dwError;
}

DWORD
HttpExchange(const ENDPOINT *pEndpoint, PHTTP_EXCHANGE pExchange)
{
    BOOL bTls = pEndpoint->bTls;
    DWORD cbFile, dwError;

    ZeroMemory(&pExchange->Answer, sizeof(pExchange->Answer));
    if (pExchange->pHead && pExchange->pHead->bFailed)
        return ERROR_NOT_ENOUGH_MEMORY;
    if (!pExchange->pwszPath)
        pExchange->pwszPath = pEndpoint->wszPath;

    for (;;)
    {
        cbFile = 0;
        pExchange->dwStatus = 0;
        pExchange->szLocation[0] = 0;
        if (pExchange->hFile)
        {
            cbFile = GetFileSize(pExchange->hFile, NULL);
            SetFilePointer(pExchange->hFile, 0, NULL, FILE_BEGIN);
        }

        dwError = (bTls ? SecureExchange : PlainExchange)(pEndpoint, pExchange, cbFile);
        if (dwError == ERROR_SUCCESS && pExchange->Answer.bFailed)
            dwError = ERROR_NOT_ENOUGH_MEMORY;
        if (dwError == ERROR_SUCCESS && pExchange->dwStatus == 426 && !bTls)
        {
            /* It only talks behind closed doors */
            BufferFree(&pExchange->Answer);
            bTls = TRUE;
            continue;
        }
        break;
    }

    if (dwError != ERROR_SUCCESS)
        BufferFree(&pExchange->Answer);
    return dwError;
}

DWORD
HttpPost(const ENDPOINT *pEndpoint, const BUFFER *pHead, HANDLE hFile, PCANCELED pfnCanceled, PVOID pContext, PBUFFER pResponse)
{
    DWORD dwError;
    HTTP_EXCHANGE Exchange;

    ZeroMemory(&Exchange, sizeof(Exchange));
    Exchange.pwszMethod = L"POST";
    Exchange.pszType = "application/ipp";
    Exchange.pHead = pHead;
    Exchange.hFile = hFile;
    Exchange.pfnCanceled = pfnCanceled;
    Exchange.pContext = pContext;
    Exchange.cjMax = MAX_RESPONSE;

    dwError = HttpExchange(pEndpoint, &Exchange);
    if (dwError == ERROR_SUCCESS && Exchange.dwStatus != 200)
    {
        WARN("HTTP status %lu\n", Exchange.dwStatus);
        dwError = (Exchange.dwStatus == 401 || Exchange.dwStatus == 403) ? ERROR_ACCESS_DENIED :
                  (Exchange.dwStatus == 404) ? ERROR_PATH_NOT_FOUND :
                  (Exchange.dwStatus == 503) ? ERROR_BUSY : ERROR_BAD_NET_RESP;
        BufferFree(&Exchange.Answer);
    }

    *pResponse = Exchange.Answer;
    return dwError;
}
