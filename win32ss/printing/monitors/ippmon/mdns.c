/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Asking the home network for printers (RFC 6762 and 6763)
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * The questions come from an ordinary port, so the printers answer directly
 * to us ("legacy unicast") and nobody else on this PC gets in the way.
 */

#include "precomp.h"

#define DNS_A       1
#define DNS_PTR     12
#define DNS_TXT     16
#define DNS_SRV     33

#define MDNS_PORT   5353
#define MAX_RECORDS 256
#define MAX_SOCKETS 8

/* Labels may contain dots, so they are kept apart with this */
#define LABEL_END   '\x1F'

typedef CHAR DNS_NAME[256];

typedef struct _RECORD
{
    WORD wType;
    DNS_NAME szName;
    DNS_NAME szTarget;          /* PTR, SRV */
    WORD wPort;                 /* SRV */
    ULONG ulAddress;            /* A */
    CHAR szPath[128];           /* TXT: rp, or rs for scanners */
    CHAR szUuid[64];            /* TXT: UUID */
} RECORD, *PRECORD;

typedef struct _BROWSER
{
    SOCKET as[MAX_SOCKETS];
    ULONG cSockets;
    ULONG cRecords;
    RECORD aRecords[MAX_RECORDS];
} BROWSER, *PBROWSER;

static const DNS_NAME szIpp = "_ipp\x1F_tcp\x1Flocal\x1F";
static const DNS_NAME szIpps = "_ipps\x1F_tcp\x1Flocal\x1F";
static const DNS_NAME szScan = "_uscan\x1F_tcp\x1Flocal\x1F";
static const DNS_NAME szScans = "_uscans\x1F_tcp\x1Flocal\x1F";

/** Reads a name, which may continue somewhere else in the packet. Returns the offset behind it, or 0. */
static ULONG
ReadName(const BYTE *pj, ULONG cj, ULONG off, PSTR pszOut)
{
    ULONG cJumps = 0, i = 0, offNext = 0, c;

    for (;;)
    {
        if (off >= cj)
            return 0;
        c = pj[off++];
        if (!c)
            break;

        if ((c & 0xC0) == 0xC0)
        {
            if (off >= cj || ++cJumps > 32)
                return 0;
            if (!offNext)
                offNext = off + 1;
            off = ((c & 0x3F) << 8) | pj[off];
            continue;
        }

        if ((c & 0xC0) || off + c > cj || i + c + 2 > sizeof(DNS_NAME))
            return 0;
        CopyMemory(pszOut + i, pj + off, c);
        i += c;
        pszOut[i++] = LABEL_END;
        off += c;
    }

    pszOut[i] = 0;
    return offNext ? offNext : off;
}

static ULONG
Get16(const BYTE *pj)
{
    return (pj[0] << 8) | pj[1];
}

static VOID
ReadText(const BYTE *pj, ULONG cj, PRECORD pRecord)
{
    CHAR szItem[256];
    ULONG c;

    while (cj)
    {
        c = *pj++;
        cj--;
        if (c > cj)
            return;
        CopyMemory(szItem, pj, c);
        szItem[c] = 0;
        pj += c;
        cj -= c;

        if (!_strnicmp(szItem, "rp=", 3))
            StringCbCopyA(pRecord->szPath, sizeof(pRecord->szPath), szItem + 3);
        else if (!_strnicmp(szItem, "rs=", 3) && !pRecord->szPath[0])
            StringCbCopyA(pRecord->szPath, sizeof(pRecord->szPath), szItem + 3);
        else if (!_strnicmp(szItem, "UUID=", 5))
            StringCbCopyA(pRecord->szUuid, sizeof(pRecord->szUuid), szItem + 5);
    }
}

static PRECORD
FindRecord(PBROWSER pBrowser, WORD wType, PCSTR pszName)
{
    ULONG i;

    for (i = 0; i < pBrowser->cRecords; i++)
    {
        if (pBrowser->aRecords[i].wType == wType && !_stricmp(pBrowser->aRecords[i].szName, pszName))
            return &pBrowser->aRecords[i];
    }
    return NULL;
}

static VOID
ReadAnswer(PBROWSER pBrowser, const BYTE *pj, ULONG cj)
{
    DNS_NAME szName;
    PRECORD pRecord;
    ULONG c, cjData, i, off = 12;

    if (cj < 12 || !(pj[2] & 0x80))
        return;

    for (c = Get16(pj + 4); c; c--)
    {
        off = ReadName(pj, cj, off, szName);
        if (!off)
            return;
        off += 4;
    }

    for (c = Get16(pj + 6) + Get16(pj + 8) + Get16(pj + 10); c && pBrowser->cRecords < MAX_RECORDS; c--)
    {
        pRecord = &pBrowser->aRecords[pBrowser->cRecords];
        ZeroMemory(pRecord, sizeof(*pRecord));

        off = ReadName(pj, cj, off, pRecord->szName);
        if (!off || off + 10 > cj)
            return;
        pRecord->wType = (WORD)Get16(pj + off);
        cjData = Get16(pj + off + 8);
        off += 10;
        if (off + cjData > cj)
            return;

        switch (pRecord->wType)
        {
            case DNS_PTR:
                if (!ReadName(pj, cj, off, pRecord->szTarget))
                    pRecord->wType = 0;
                break;

            case DNS_SRV:
                if (cjData < 7 || !ReadName(pj, cj, off + 6, pRecord->szTarget))
                    pRecord->wType = 0;
                else
                    pRecord->wPort = (WORD)Get16(pj + off + 4);
                break;

            case DNS_TXT:
                ReadText(pj + off, cjData, pRecord);
                break;

            case DNS_A:
                if (cjData == 4)
                    CopyMemory(&pRecord->ulAddress, pj + off, 4);
                else
                    pRecord->wType = 0;
                break;

            default:
                pRecord->wType = 0;
        }
        off += cjData;

        /* The same answer may come several times */
        for (i = 0; i < pBrowser->cRecords && pRecord->wType; i++)
        {
            if (pBrowser->aRecords[i].wType == pRecord->wType &&
                !_stricmp(pBrowser->aRecords[i].szName, pRecord->szName) &&
                (pRecord->wType != DNS_PTR || !_stricmp(pBrowser->aRecords[i].szTarget, pRecord->szTarget)))
            {
                pRecord->wType = 0;
            }
        }
        if (pRecord->wType)
            pBrowser->cRecords++;
    }
}

static ULONG
WriteQuestion(PBYTE pj, PCSTR pszName, WORD wType)
{
    PCSTR pszEnd;
    ULONG off = 0;

    while (*pszName)
    {
        pszEnd = strchr(pszName, LABEL_END);
        pj[off++] = (BYTE)(pszEnd - pszName);
        CopyMemory(pj + off, pszName, pszEnd - pszName);
        off += (ULONG)(pszEnd - pszName);
        pszName = pszEnd + 1;
    }
    pj[off++] = 0;
    pj[off++] = (BYTE)(wType >> 8);
    pj[off++] = (BYTE)wType;
    pj[off++] = 0;
    pj[off++] = 1;      /* The internet */
    return off;
}

static VOID
Ask(PBROWSER pBrowser, PCSTR pszName, WORD wType)
{
    BYTE aj[300];
    struct sockaddr_in Group;
    ULONG cj, i;

    ZeroMemory(aj, 12);
    aj[5] = 1;          /* One question */
    cj = 12 + WriteQuestion(aj + 12, pszName, wType);

    ZeroMemory(&Group, sizeof(Group));
    Group.sin_family = AF_INET;
    Group.sin_port = htons(MDNS_PORT);
    Group.sin_addr.s_addr = inet_addr("224.0.0.251");
    for (i = 0; i < pBrowser->cSockets; i++)
    {
        if (sendto(pBrowser->as[i], (const char*)aj, cj, 0, (struct sockaddr*)&Group, sizeof(Group)) == SOCKET_ERROR)
            TRACE("sendto failed with error %d\n", WSAGetLastError());
    }
}

static VOID
Listen(PBROWSER pBrowser, DWORD dwMilliseconds)
{
    BYTE aj[9000];
    DWORD dwNow, dwStart = GetTickCount();
    fd_set Ready;
    int cj;
    struct timeval tv;
    ULONG i;

    while ((dwNow = GetTickCount() - dwStart) < dwMilliseconds)
    {
        FD_ZERO(&Ready);
        for (i = 0; i < pBrowser->cSockets; i++)
            FD_SET(pBrowser->as[i], &Ready);
        tv.tv_sec = (dwMilliseconds - dwNow) / 1000;
        tv.tv_usec = (dwMilliseconds - dwNow) % 1000 * 1000;
        if (select(0, &Ready, NULL, NULL, &tv) <= 0)
            return;

        for (i = 0; i < pBrowser->cSockets; i++)
        {
            if (!FD_ISSET(pBrowser->as[i], &Ready))
                continue;
            cj = recv(pBrowser->as[i], (char*)aj, sizeof(aj), 0);
            if (cj > 0)
                ReadAnswer(pBrowser, aj, cj);
            else
                Sleep(10);
        }
    }
}

static VOID
OpenSockets(PBROWSER pBrowser)
{
    BYTE ttl = 255;
    PMIB_IPADDRTABLE pTable;
    SOCKET s;
    struct sockaddr_in Address;
    ULONG cb = 0, i;

    if (GetIpAddrTable(NULL, &cb, FALSE) != ERROR_INSUFFICIENT_BUFFER)
        return;
    pTable = HeapAlloc(GetProcessHeap(), 0, cb);
    if (!pTable)
        return;

    if (GetIpAddrTable(pTable, &cb, FALSE) == NO_ERROR)
    {
        for (i = 0; i < pTable->dwNumEntries && pBrowser->cSockets < MAX_SOCKETS; i++)
        {
            ZeroMemory(&Address, sizeof(Address));
            Address.sin_family = AF_INET;
            Address.sin_addr.s_addr = pTable->table[i].dwAddr;
            if (!pTable->table[i].dwAddr || Address.sin_addr.s_addr == htonl(INADDR_LOOPBACK))
                continue;

            s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (s == INVALID_SOCKET)
                continue;

            /* Bound to the address of a network card, the question goes out there */
            if (bind(s, (struct sockaddr*)&Address, sizeof(Address)) == SOCKET_ERROR)
            {
                closesocket(s);
                continue;
            }
            setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (const char*)&Address.sin_addr, sizeof(Address.sin_addr));
            setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, (const char*)&ttl, sizeof(ttl));
            pBrowser->as[pBrowser->cSockets++] = s;
        }
    }

    HeapFree(GetProcessHeap(), 0, pTable);
}

static VOID
CollectPrinters(PBROWSER pBrowser, PCSTR pszService, BOOL bTls, PLIST_ENTRY pList)
{
    BOOL bKnown;
    CHAR szHost[32];
    PCSTR pszEnd, pszPath;
    PFOUND_PRINTER pFound, pOther;
    PLIST_ENTRY pEntry;
    PRECORD pA, pPtr, pSrv, pTxt;
    ULONG i;
    int cch;

    for (i = 0; i < pBrowser->cRecords; i++)
    {
        pPtr = &pBrowser->aRecords[i];
        if (pPtr->wType != DNS_PTR || _stricmp(pPtr->szName, pszService))
            continue;

        pSrv = FindRecord(pBrowser, DNS_SRV, pPtr->szTarget);
        pTxt = FindRecord(pBrowser, DNS_TXT, pPtr->szTarget);
        pA = pSrv ? FindRecord(pBrowser, DNS_A, pSrv->szTarget) : NULL;
        if (!pA || !pTxt || !pSrv->wPort)
            continue;

        pFound = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pFound));
        if (!pFound)
            return;

        StringCbPrintfA(szHost, sizeof(szHost), "%u.%u.%u.%u", ((PBYTE)&pA->ulAddress)[0], ((PBYTE)&pA->ulAddress)[1],
                        ((PBYTE)&pA->ulAddress)[2], ((PBYTE)&pA->ulAddress)[3]);
        StringCchPrintfW(pFound->Endpoint.wszHost, _countof(pFound->Endpoint.wszHost), L"%S", szHost);
        pszPath = pTxt->szPath;
        while (*pszPath == '/')
            pszPath++;
        StringCchPrintfW(pFound->Endpoint.wszPath, _countof(pFound->Endpoint.wszPath), L"/%S", pszPath);
        pFound->Endpoint.wPort = pSrv->wPort;
        pFound->Endpoint.bTls = bTls;
        StringCchPrintfW(pFound->wszUuid, _countof(pFound->wszUuid), L"%S", pTxt->szUuid);

        /* The first label is what the printer calls itself */
        pszEnd = strchr(pPtr->szTarget, LABEL_END);
        if (pszEnd)
        {
            cch = MultiByteToWideChar(CP_UTF8, 0, pPtr->szTarget, (int)(pszEnd - pPtr->szTarget),
                                      pFound->wszName, _countof(pFound->wszName) - 1);
            pFound->wszName[max(cch, 0)] = 0;
        }

        /* Many offer the plain and the encrypted way. We take the plain one, it comes first */
        bKnown = FALSE;
        for (pEntry = pList->Flink; pEntry != pList; pEntry = pEntry->Flink)
        {
            pOther = CONTAINING_RECORD(pEntry, FOUND_PRINTER, Entry);
            if ((pFound->wszUuid[0] && !_wcsicmp(pOther->wszUuid, pFound->wszUuid)) ||
                (!wcscmp(pOther->Endpoint.wszHost, pFound->Endpoint.wszHost) && !_wcsicmp(pOther->wszName, pFound->wszName)))
            {
                bKnown = TRUE;
            }
        }

        if (bKnown)
            HeapFree(GetProcessHeap(), 0, pFound);
        else
            InsertTailList(pList, &pFound->Entry);
    }
}

static VOID
Browse(PLIST_ENTRY pList, DWORD dwMilliseconds, PCSTR pszPlain, PCSTR pszSecure)
{
    PBROWSER pBrowser;
    PRECORD pRecord, pSrv;
    ULONG cRecords, i, iRound;

    InitializeListHead(pList);

    pBrowser = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pBrowser));
    if (!pBrowser)
        return;

    OpenSockets(pBrowser);
    if (pBrowser->cSockets)
    {
        for (iRound = 0; iRound < 3; iRound++)
        {
            Ask(pBrowser, pszPlain, DNS_PTR);
            Ask(pBrowser, pszSecure, DNS_PTR);

            /* Most printers tell everything at once. Ask the others for the rest */
            cRecords = pBrowser->cRecords;
            for (i = 0; i < cRecords; i++)
            {
                pRecord = &pBrowser->aRecords[i];
                if (pRecord->wType != DNS_PTR || (_stricmp(pRecord->szName, pszPlain) && _stricmp(pRecord->szName, pszSecure)))
                    continue;

                pSrv = FindRecord(pBrowser, DNS_SRV, pRecord->szTarget);
                if (!pSrv)
                    Ask(pBrowser, pRecord->szTarget, DNS_SRV);
                else if (!FindRecord(pBrowser, DNS_A, pSrv->szTarget))
                    Ask(pBrowser, pSrv->szTarget, DNS_A);
                if (!FindRecord(pBrowser, DNS_TXT, pRecord->szTarget))
                    Ask(pBrowser, pRecord->szTarget, DNS_TXT);
            }

            Listen(pBrowser, dwMilliseconds / 3);
        }

        CollectPrinters(pBrowser, pszPlain, FALSE, pList);
        CollectPrinters(pBrowser, pszSecure, TRUE, pList);
        TRACE("%lu records on %lu networks\n", pBrowser->cRecords, pBrowser->cSockets);
    }

    for (i = 0; i < pBrowser->cSockets; i++)
        closesocket(pBrowser->as[i]);
    HeapFree(GetProcessHeap(), 0, pBrowser);
}

VOID
BrowsePrinters(PLIST_ENTRY pList, DWORD dwMilliseconds)
{
    Browse(pList, dwMilliseconds, szIpp, szIpps);
}

/** The same for scanners that speak eSCL. The path of the endpoint is where their documents begin. */
VOID
BrowseScanners(PLIST_ENTRY pList, DWORD dwMilliseconds)
{
    Browse(pList, dwMilliseconds, szScan, szScans);
}
