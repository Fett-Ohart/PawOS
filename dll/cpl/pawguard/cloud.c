/*
 * PROJECT:     Paw Guard window
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Asks two free services on the internet whether they know a file
 *
 * Promises to the user, keep them:
 * - Only the file's fingerprint (SHA-1 or SHA-256) is sent, never the file, its name or its folder.
 * - Nothing is sent before the user has read who gets asked, and has pressed the button.
 *
 * The services:
 * - CIRCL hashlookup (https://www.circl.lu/services/hashlookup) knows files of Windows, Linux and
 *   other big programs. Free for all uses, CC-BY, so the window has to name it.
 * - Team Cymru's Malware Hash Registry (https://hash.cymru.com) knows bad ones. Free for
 *   non-commercial use. It answers without an account only on port 43 and over DNS, unencrypted.
 */

#include "guard.h"
#include <winhttp.h>
#include <wincrypt.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#define PATIENCE    8000        /* ms for each answer */

typedef struct _CLOUD_START
{
    HWND hwnd;
    PCLOUD Cloud;
} CLOUD_START, *PCLOUD_START;

static
VOID
HashText(const BYTE *Hash, DWORD cb, PWSTR Out, SIZE_T cchOut)
{
    DWORD i;

    for (i = 0; i < cb; i++)
        StringCchPrintfW(Out + 2 * i, cchOut - 2 * i, L"%02x", Hash[i]);
}

/* Both fingerprints in one go */
static
BOOL
Fingerprints(PCLOUD Cloud)
{
    HCRYPTPROV hProv = 0;
    HCRYPTHASH hSha1 = 0, hSha256 = 0;
    BYTE Sha1[20], Sha256[32];
    DWORD cbRead, cb1 = sizeof(Sha1), cb256 = sizeof(Sha256);
    const DWORD cbBuffer = 256 * 1024;
    PBYTE Buffer;
    HANDLE hFile;
    BOOL bOk = FALSE;

    hFile = CreateFileW(Cloud->Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    Buffer = HeapAlloc(GetProcessHeap(), 0, cbBuffer);
    if (Buffer &&
        CryptAcquireContextW(&hProv, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
        CryptCreateHash(hProv, CALG_SHA1, 0, 0, &hSha1) &&
        CryptCreateHash(hProv, CALG_SHA_256, 0, 0, &hSha256))
    {
        while (!Cloud->bStop && (bOk = ReadFile(hFile, Buffer, cbBuffer, &cbRead, NULL)) && cbRead)
        {
            bOk = CryptHashData(hSha1, Buffer, cbRead, 0) && CryptHashData(hSha256, Buffer, cbRead, 0);
            if (!bOk)
                break;
        }
        bOk = bOk && !Cloud->bStop &&
              CryptGetHashParam(hSha1, HP_HASHVAL, Sha1, &cb1, 0) &&
              CryptGetHashParam(hSha256, HP_HASHVAL, Sha256, &cb256, 0);
    }
    if (bOk)
    {
        HashText(Sha1, sizeof(Sha1), Cloud->Sha1, _countof(Cloud->Sha1));
        HashText(Sha256, sizeof(Sha256), Cloud->Sha256, _countof(Cloud->Sha256));
    }
    if (hSha1)
        CryptDestroyHash(hSha1);
    if (hSha256)
        CryptDestroyHash(hSha256);
    if (hProv)
        CryptReleaseContext(hProv, 0);
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
    CloseHandle(hFile);
    return bOk;
}

/* CIRCL **********************************************************************/

/* The start of a value in CIRCL's answer, or NULL. Name comes with its quotation marks. */
static
PCSTR
FindValue(PCSTR Json, PCSTR Name)
{
    PCSTR Found = strstr(Json, Name);

    if (!Found)
        return NULL;
    Found += strlen(Name);
    while (*Found == ' ' || *Found == ':' || *Found == '\t' || *Found == '\r' || *Found == '\n')
        Found++;
    return Found;
}

/* A piece of text from the internet: only what can be shown on one line */
static
VOID
CopyText(PCSTR Json, PCSTR Name, PWSTR Out, int cchOut)
{
    PCSTR From = FindValue(Json, Name);
    CHAR szText[200];
    int i = 0;
    PWSTR p;

    Out[0] = 0;
    if (!From || *From != '"')
        return;
    for (From++; *From && *From != '"' && i < (int)sizeof(szText) - 1; From++)
    {
        if (*From == '\\')
        {
            /* Names with other escapes than these aren't worth the trouble */
            if (From[1] != '\\' && From[1] != '"' && From[1] != '/')
                return;
            From++;
        }
        szText[i++] = *From;
    }
    szText[i] = 0;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, szText, -1, Out, cchOut))
        Out[0] = 0;
    Out[cchOut - 1] = 0;
    for (p = Out; *p; p++)
    {
        /* No line breaks, and nothing that turns the direction of the text around */
        if (*p < L' ' || (*p >= 0x200B && *p <= 0x200F) || (*p >= 0x2028 && *p <= 0x202E) ||
            (*p >= 0x2060 && *p <= 0x206F))
        {
            *p = L' ';
        }
    }
}

static
CLOUD_ANSWER
AskCircl(PCLOUD Cloud)
{
    HINTERNET hSession, hConnect = NULL, hRequest = NULL;
    CLOUD_ANSWER Answer = CloudSilent;
    DWORD dwStatus, cb = sizeof(dwStatus), cbTotal = 0, dwNever = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WCHAR szObject[80];
    static CHAR Json[64 * 1024];
    PCSTR Trust;

    StringCchPrintfW(szObject, _countof(szObject), L"/lookup/sha1/%s", Cloud->Sha1);
    hSession = WinHttpOpen(L"Paw Guard", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (hSession)
    {
        WinHttpSetTimeouts(hSession, PATIENCE, PATIENCE, PATIENCE, PATIENCE);
        hConnect = WinHttpConnect(hSession, L"hashlookup.circl.lu", INTERNET_DEFAULT_HTTPS_PORT, 0);
    }
    if (hConnect)
        hRequest = WinHttpOpenRequest(hConnect, L"GET", szObject, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (hRequest)
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &dwNever, sizeof(dwNever));

    if (hRequest &&
        WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, NULL) &&
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &dwStatus, &cb, WINHTTP_NO_HEADER_INDEX))
    {
        if (dwStatus == HTTP_STATUS_NOT_FOUND)
        {
            Answer = CloudUnknown;
        }
        else if (dwStatus == HTTP_STATUS_OK)
        {
            while (cbTotal < sizeof(Json) - 1 && !Cloud->bStop &&
                   WinHttpReadData(hRequest, Json + cbTotal, sizeof(Json) - 1 - cbTotal, &cb) && cb)
            {
                cbTotal += cb;
            }
            Json[cbTotal] = 0;
            Trust = FindValue(Json, "\"hashlookup:trust\"");
            if (Trust && *Trust >= '0' && *Trust <= '9')
            {
                /*
                 * 50 is where CIRCL starts, and more means that trusted sources have the file.
                 * KnownMalicious only means that somebody once added it to a collection of malware.
                 * That happened to the text of the GPL too, which came with one, so it takes both.
                 */
                BOOL bMarked = FindValue(Json, "\"KnownMalicious\"") != NULL;
                BOOL bTrusted = atoi(Trust) >= 50;

                Answer = bMarked && !bTrusted ? CloudBad : bMarked || !bTrusted ? CloudDoubt : CloudKnown;
                CopyText(Json, "\"ProductName\"", Cloud->Product, _countof(Cloud->Product));
            }
        }
    }
    if (hRequest)
        WinHttpCloseHandle(hRequest);
    if (hConnect)
        WinHttpCloseHandle(hConnect);
    if (hSession)
        WinHttpCloseHandle(hSession);
    return Answer;
}

/* TEAM CYMRU *****************************************************************/

/* Waits until the socket can be read or written, but not forever */
static
BOOL
WaitSocket(SOCKET s, BOOL bWrite)
{
    struct timeval Patience = { PATIENCE / 1000, 0 };
    fd_set Set, Failed;

    FD_ZERO(&Set);
    FD_SET(s, &Set);
    FD_ZERO(&Failed);
    FD_SET(s, &Failed);
    return select(0, bWrite ? NULL : &Set, bWrite ? &Set : NULL, &Failed, &Patience) > 0 && FD_ISSET(s, &Set);
}

/* One line each way: the fingerprint, and "fingerprint time percent" or "fingerprint NO_DATA" */
static
CLOUD_ANSWER
AskCymru(PCLOUD Cloud)
{
    CLOUD_ANSWER Answer = CloudSilent;
    ADDRINFOA Hints, *Info = NULL;
    CHAR szHash[65], szLine[70], szReply[256];
    PSTR Rest;
    WSADATA Data;
    u_long ulOn = 1;
    int cb, cbTotal = 0, Seen;
    SOCKET s;

    if (WSAStartup(MAKEWORD(2, 2), &Data))
        return CloudSilent;
    StringCchPrintfA(szHash, _countof(szHash), "%ls", Cloud->Sha256);
    StringCchPrintfA(szLine, _countof(szLine), "%s\r\n", szHash);

    ZeroMemory(&Hints, sizeof(Hints));
    Hints.ai_family = AF_INET;
    Hints.ai_socktype = SOCK_STREAM;
    Hints.ai_protocol = IPPROTO_TCP;
    if (!getaddrinfo("hash.cymru.com", "43", &Hints, &Info) && Info)
    {
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s != INVALID_SOCKET)
        {
            ioctlsocket(s, FIONBIO, &ulOn);
            if ((!connect(s, Info->ai_addr, (int)Info->ai_addrlen) || WSAGetLastError() == WSAEWOULDBLOCK) &&
                WaitSocket(s, TRUE) &&
                send(s, szLine, (int)strlen(szLine), 0) == (int)strlen(szLine))
            {
                while (cbTotal < (int)sizeof(szReply) - 1 && !Cloud->bStop && WaitSocket(s, FALSE) &&
                       (cb = recv(s, szReply + cbTotal, sizeof(szReply) - 1 - cbTotal, 0)) > 0)
                {
                    cbTotal += cb;
                    if (memchr(szReply, '\n', cbTotal))
                        break;
                }
                szReply[cbTotal] = 0;
                if (!_strnicmp(szReply, szHash, strlen(szHash)) && strchr(szReply, '\n'))
                {
                    Rest = szReply + strlen(szHash);
                    while (*Rest == ' ')
                        Rest++;
                    if (!strncmp(Rest, "NO_DATA", 7))
                    {
                        Answer = CloudUnknown;
                    }
                    else if (*Rest >= '0' && *Rest <= '9' && (Rest = strchr(Rest, ' ')) != NULL)
                    {
                        Seen = atoi(Rest);
                        if (Seen > 0 && Seen <= 100)
                        {
                            Cloud->Percent = Seen;
                            Answer = CloudBad;
                        }
                    }
                }
            }
            closesocket(s);
        }
        freeaddrinfo(Info);
    }
    WSACleanup();
    return Answer;
}

/* THE QUESTION ***************************************************************/

static
DWORD
WINAPI
CloudThread(PVOID Parameter)
{
    CLOUD_START Start = *(PCLOUD_START)Parameter;
    PCLOUD Cloud = Start.Cloud;
    PAWGUARD_REPLY Reply;

    HeapFree(GetProcessHeap(), 0, Parameter);
    if (!Fingerprints(Cloud))
    {
        Cloud->Step = CloudUnreadable;
    }
    else
    {
        /* Our own scanner first. It locks a bad file up, so the fingerprints had to come before it. */
        if (GuardCall(PawGuardCheckFile, 0, 0, Cloud->Path, &Reply) == ERROR_SUCCESS)
            Cloud->Here = Reply.Value ? CloudBad : CloudUnknown;
        if (!Cloud->bStop)
            Cloud->Circl = AskCircl(Cloud);
        if (!Cloud->bStop)
            Cloud->Cymru = AskCymru(Cloud);
        Cloud->Step = CloudAnswered;
    }
    PostMessageW(Start.hwnd, WM_CLOUD, 0, 0);
    return 0;
}

BOOL
StartCloud(HWND hwnd, PCLOUD Cloud)
{
    PCLOUD_START Start;

    EndCloud(Cloud);
    Start = HeapAlloc(GetProcessHeap(), 0, sizeof(*Start));
    if (!Start)
        return FALSE;
    Start->hwnd = hwnd;
    Start->Cloud = Cloud;
    Cloud->bStop = FALSE;
    Cloud->Here = Cloud->Circl = Cloud->Cymru = CloudSilent;
    Cloud->Percent = 0;
    Cloud->Product[0] = Cloud->Sha256[0] = 0;
    Cloud->Step = CloudAsking;
    Cloud->hThread = CreateThread(NULL, 0, CloudThread, Start, 0, NULL);
    if (!Cloud->hThread)
    {
        HeapFree(GetProcessHeap(), 0, Start);
        Cloud->Step = CloudQuestion;
    }
    return Cloud->hThread != NULL;
}

VOID
EndCloud(PCLOUD Cloud)
{
    if (Cloud->hThread)
    {
        /* Not for long: it looks at this between any two steps, and none of them waits forever */
        Cloud->bStop = TRUE;
        WaitForSingleObject(Cloud->hThread, INFINITE);
        CloseHandle(Cloud->hThread);
        Cloud->hThread = NULL;
    }
}
