/*
 * PROJECT:     PawOS Community
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Talks to the forum (Flarum's JSON:API). Says nothing about this PC, not even its version
 * COPYRIGHT:   Copyright 2027 Rune Paw
 */

#include "pawforum.h"
#include <wininet.h>
#include <stdlib.h>

#define MOST    (8 * 1024 * 1024)       /* an answer longer than that isn't one */

static void Address(WCHAR address[300])
{
    DWORD size = 300 * sizeof(WCHAR), type = 0;
    HKEY key;
    BOOL good = FALSE;
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\PawOS\\Forum", 0, KEY_READ, &key))
    {
        good = !RegQueryValueExW(key, L"Address", NULL, &type, (BYTE *)address, &size) && type == REG_SZ && size > 20 && size < 300 * sizeof(WCHAR);
        if (good)
            address[size / sizeof(WCHAR)] = 0;
        RegCloseKey(key);
    }
    if (!good)
        StringCchCopyW(address, 300, FORUM_ADDRESS);
}

static BOOL Header(HINTERNET request, DWORD which, const char *name, char *value, DWORD size)
{
    DWORD index = 0;
    if (name)
        StringCbCopyA(value, size, name);
    return HttpQueryInfoA(request, which, value, &size, &index);
}

/* extra: more header lines. csrf, cookie: take these two along from the answer, if not NULL */
static void Talk(const char *verb, const char *path, const char *body, const char *extra, NET_ANSWER *answer, char csrf[200], char cookie[600])
{
    WCHAR address[300], host[200], front[100] = L"", where[2000], wideVerb[12];
    URL_COMPONENTSW url = { sizeof(url) };
    HINTERNET net = NULL, connection = NULL, request = NULL;
    DWORD timeout = 30000, status = 0, size = sizeof(status), got, flags, error = 0;
    TEXTBUF data = { 0 };
    char headers[1600], piece[8192];

    answer->Status = NET_CLOSED;
    answer->Answer = NULL;
    Address(address);
    url.lpszHostName = host;
    url.dwHostNameLength = _countof(host);
    url.lpszUrlPath = front;
    url.dwUrlPathLength = _countof(front);
    if (!InternetCrackUrlW(address, 0, 0, &url) || (url.nScheme != INTERNET_SCHEME_HTTPS && url.nScheme != INTERNET_SCHEME_HTTP))
        return;
    if (*front && front[lstrlenW(front) - 1] == '/')
        front[lstrlenW(front) - 1] = 0;
    if (FAILED(StringCchPrintfW(where, _countof(where), L"%s%S", front, path)))
        return;
    StringCchPrintfW(wideVerb, _countof(wideVerb), L"%S", verb);
    if (FAILED(StringCbPrintfA(headers, sizeof(headers), "Accept: application/vnd.api+json\r\n%s%s",
                               body ? "Content-Type: application/json\r\n" : "", extra ? extra : "")))
        return;

    /* No going on to another address by itself: the account's key would go along */
    flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_AUTH |
            INTERNET_FLAG_NO_AUTO_REDIRECT | (url.nScheme == INTERNET_SCHEME_HTTPS ? INTERNET_FLAG_SECURE : 0);

    if ((net = InternetOpenW(L"PawOS", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0)))
    {
        InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
        InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
        connection = InternetConnectW(net, host, url.nPort, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0);
    }
    if (connection)
        request = HttpOpenRequestW(connection, wideVerb, where, NULL, NULL, NULL, flags, 0);
    if (request && HttpSendRequestA(request, headers, (DWORD)-1, (void *)body, body ? lstrlenA(body) : 0) &&
        HttpQueryInfoW(request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &size, NULL) && status >= 100)
    {
        answer->Status = status;
        if (csrf && !Header(request, HTTP_QUERY_CUSTOM, "X-CSRF-Token", csrf, 200))
            csrf[0] = 0;
        if (cookie)
        {
            char *end;
            if (!Header(request, HTTP_QUERY_SET_COOKIE, NULL, cookie, 600))
                cookie[0] = 0;
            if ((end = strchr(cookie, ';')))
                *end = 0;
        }
        while (data.Size < MOST && !data.Failed && InternetReadFile(request, piece, sizeof(piece), &got) && got)
            Buf_Add(&data, piece, got);
        if (data.Size && data.Size < MOST && !data.Failed)
            answer->Answer = Js_Read(data.Data, data.Size);
    }
    else
    {
        DWORD state;
        error = GetLastError();
        /* No network at all is something else than a forum that isn't there */
        if (!InternetGetConnectedState(&state, 0))
            answer->Status = NET_OFFLINE;
        (void)error;
    }
    free(data.Data);
    if (request)
        InternetCloseHandle(request);
    if (connection)
        InternetCloseHandle(connection);
    if (net)
        InternetCloseHandle(net);
}

/* A key is letters and digits. Anything else must not get into a header line. */
static BOOL IsKey(const char *key)
{
    if (!*key)
        return FALSE;
    for (; *key; key++)
    {
        if (!((*key >= '0' && *key <= '9') || (*key >= 'A' && *key <= 'Z') || (*key >= 'a' && *key <= 'z')))
            return FALSE;
    }
    return TRUE;
}

void Net_Ask(const char *verb, const char *path, const char *body, const char *token, NET_ANSWER *answer)
{
    char extra[300] = "";
    if (token && IsKey(token))
        StringCbPrintfA(extra, sizeof(extra), "Authorization: Token %s\r\n", token);
    Talk(verb, path, body, extra, answer, NULL, NULL);
}

void Net_Join(const char *body, NET_ANSWER *answer)
{
    char csrf[200], cookie[600], extra[900];
    Talk("GET", "/api", NULL, NULL, answer, csrf, cookie);
    if (answer->Status != 200)
        return;
    Js_Free(answer->Answer);
    answer->Answer = NULL;
    if (!IsKey(csrf) || strpbrk(cookie, "\r\n"))
    {
        answer->Status = NET_CLOSED;
        return;
    }
    StringCbPrintfA(extra, sizeof(extra), "X-CSRF-Token: %s\r\nCookie: %s\r\n", csrf, cookie);
    Talk("POST", "/api/users", body, extra, answer, NULL, NULL);
}
