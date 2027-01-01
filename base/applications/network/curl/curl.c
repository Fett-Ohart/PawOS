/*
 * PROJECT:     PawOS curl command
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Fetches a file from the internet, with the switches that install commands on web pages use
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Not the real curl (https://curl.se) and none of its code: only its name, its most used switches and
 * its exit codes, so that commands written for Windows 10 work. An unknown switch is refused, never ignored.
 */

#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <wininet.h>
#include <io.h>
#include <fcntl.h>

enum { DONE = 0, UNSUPPORTED_PROTOCOL = 1, BAD_SWITCH = 2, BAD_ADDRESS = 3, NO_HOST = 6, NO_CONNECTION = 7, CUT_OFF = 18,
       HTTP_ERROR = 22, WRITE_ERROR = 23, TIMED_OUT = 28, NO_SECURITY = 35, BAD_CERTIFICATE = 60 };

static BOOL g_Fail, g_Silent, g_ShowError, g_Follow, g_HeadersToo, g_OnlyHeaders, g_OwnName;
static PCWSTR g_File, g_Address, g_Agent = L"curl/8.0"; /* GitHub sends one endless line to any other name */
static WCHAR g_More[4096];      /* -H lines */

static int
Error(int Code, PCWSTR Format, ...)
{
    va_list Args;

    if (g_Silent && !g_ShowError)
        return Code;
    fwprintf(stderr, L"curl: (%d) ", Code);
    va_start(Args, Format);
    vfwprintf(stderr, Format, Args);
    va_end(Args);
    fputws(L"\n", stderr);
    return Code;
}

static int
FromLastError(void)
{
    DWORD Last = GetLastError();

    switch (Last)
    {
        case ERROR_INTERNET_INVALID_URL:
            return Error(BAD_ADDRESS, L"That's not a web address: %ls", g_Address);
        case ERROR_INTERNET_UNRECOGNIZED_SCHEME:
            return Error(UNSUPPORTED_PROTOCOL, L"Only http and https work here");
        case ERROR_INTERNET_NAME_NOT_RESOLVED:
            return Error(NO_HOST, L"Could not find that server. Is the internet connected?");
        case ERROR_INTERNET_CANNOT_CONNECT:
            return Error(NO_CONNECTION, L"The server can't be reached");
        case ERROR_INTERNET_TIMEOUT:
            return Error(TIMED_OUT, L"The server took too long");
        case ERROR_INTERNET_SEC_CERT_DATE_INVALID:
            return Error(BAD_CERTIFICATE, L"The server's certificate is out of date. Is the PC's clock right?");
        case ERROR_INTERNET_SEC_CERT_CN_INVALID:
        case ERROR_INTERNET_INVALID_CA:
        case ERROR_INTERNET_SEC_INVALID_CERT:
        case ERROR_INTERNET_SEC_CERT_REVOKED:
        case ERROR_INTERNET_SEC_CERT_ERRORS:
            return Error(BAD_CERTIFICATE, L"The server can't prove who it is, so nothing was fetched");
        case ERROR_INTERNET_SECURITY_CHANNEL_ERROR:
            return Error(NO_SECURITY, L"No secure connection with that server");
    }
    return Error(NO_CONNECTION, L"The connection failed (error %lu)", Last);
}

static void
Usage(void)
{
    fputws(L"Fetches a file from the internet.\n\n"
           L"  curl [switches] ADDRESS\n\n"
           L"  -o FILE  save it as FILE           -O  save it under its own name\n"
           L"  -L       follow when it moved      -f  fail when the server says no\n"
           L"  -s       say nothing               -S  but do say what went wrong\n"
           L"  -i       show the headers too      -I  only the headers\n"
           L"  -A NAME  say who is asking         -H LINE  one more header\n\n"
           L"This is PawOS's own small curl. The big one is at https://curl.se\n", stdout);
}

static BOOL
Same(PCWSTR Long, PCWSTR Name)
{
    return !wcscmp(Long, Name);
}

/* Returns 0, or the exit code plus one */
static int
ReadSwitches(int argc, WCHAR *argv[])
{
    BOOL NoMore = FALSE;
    int i;

    for (i = 1; i < argc; ++i)
    {
        PCWSTR Arg = argv[i], Value;

        if (NoMore || Arg[0] != L'-' || !Arg[1])
        {
            if (g_Address)
                return 1 + Error(BAD_SWITCH, L"One address at a time, please");
            g_Address = Arg;
            continue;
        }
        if (Arg[1] == L'-')
        {
            Arg += 2;
            if (!*Arg) NoMore = TRUE;
            else if (Same(Arg, L"version"))
            {
                fputws(L"curl 8.0 (PawOS) small built-in version\nProtocols: http https\n", stdout);
                return 1;
            }
            else if (Same(Arg, L"help")) { Usage(); return 1; }
            else if (Same(Arg, L"fail")) g_Fail = TRUE;
            else if (Same(Arg, L"silent")) g_Silent = TRUE;
            else if (Same(Arg, L"show-error")) g_ShowError = TRUE;
            else if (Same(Arg, L"location")) g_Follow = TRUE;
            else if (Same(Arg, L"include")) g_HeadersToo = TRUE;
            else if (Same(Arg, L"head")) g_OnlyHeaders = TRUE;
            else if (Same(Arg, L"remote-name")) g_OwnName = TRUE;
            /* PawOS never asks revocation servers, and never shows a progress bar */
            else if (Same(Arg, L"ssl-revoke-best-effort") || Same(Arg, L"ssl-no-revoke") || Same(Arg, L"no-progress-meter") ||
                     Same(Arg, L"progress-bar")) ;
            else if ((Same(Arg, L"output") || Same(Arg, L"user-agent") || Same(Arg, L"url")) && i + 1 < argc)
            {
                Value = argv[++i];
                if (Same(Arg, L"output")) g_File = Value;
                else if (Same(Arg, L"user-agent")) g_Agent = Value;
                else g_Address = Value;
            }
            else
                return 1 + Error(BAD_SWITCH, L"PawOS's small curl doesn't know --%ls", Arg);
            continue;
        }
        /* -fsSL, and -ofile or -o file */
        for (++Arg; *Arg; ++Arg)
        {
            if (wcschr(L"oAH", *Arg))
            {
                Value = Arg[1] ? Arg + 1 : i + 1 < argc ? argv[++i] : NULL;
                if (!Value)
                    return 1 + Error(BAD_SWITCH, L"-%lc needs something behind it", *Arg);
                if (*Arg == L'o') g_File = Value;
                else if (*Arg == L'A') g_Agent = Value;
                else if (wcslen(g_More) + wcslen(Value) + 3 < _countof(g_More))
                    wcscat(wcscat(g_More, Value), L"\r\n");
                else
                    return 1 + Error(BAD_SWITCH, L"Too many headers");
                break;
            }
            switch (*Arg)
            {
                case L'f': g_Fail = TRUE; break;
                case L's': g_Silent = TRUE; break;
                case L'S': g_ShowError = TRUE; break;
                case L'L': g_Follow = TRUE; break;
                case L'i': g_HeadersToo = TRUE; break;
                case L'I': g_OnlyHeaders = TRUE; break;
                case L'O': g_OwnName = TRUE; break;
                case L'#': break;
                case L'V':
                    fputws(L"curl 8.0 (PawOS) small built-in version\nProtocols: http https\n", stdout);
                    return 1;
                case L'h': Usage(); return 1;
                default:
                    return 1 + Error(BAD_SWITCH, L"PawOS's small curl doesn't know -%lc", *Arg);
            }
        }
    }
    if (!g_Address)
    {
        Usage();
        return 1 + BAD_SWITCH;
    }
    return 0;
}

/* The last part of the address, and only if it's a plain file name */
static PCWSTR
OwnName(PCWSTR Address)
{
    static WCHAR Name[MAX_PATH];
    PCWSTR Start = wcsstr(Address, L"://"), End, Slash;

    Start = Start ? Start + 3 : Address;
    End = Start + wcscspn(Start, L"?#");
    for (Slash = End; Slash > Start && Slash[-1] != L'/'; --Slash)
        ;
    if (Slash == Start || Slash == End || End - Slash >= _countof(Name))
        return NULL;
    wcsncpy(Name, Slash, End - Slash);
    return wcspbrk(Name, L"\\:*?\"<>|%") || Name[0] == L'.' ? NULL : Name;
}

int
wmain(int argc, WCHAR *argv[])
{
    HINTERNET hNet, hConnection, hRequest;
    URL_COMPONENTSW Parts = { sizeof(Parts) };
    WCHAR Host[256], Path[4096], Extra[4096], Full[4200], Headers[8192];
    HANDLE hOut;
    ULONGLONG Total = 0, Expected = 0;
    DWORD Status = 0, Size, Got, Written, Flags, Read;
    BOOL HasLength;
    PCWSTR Proxy;
    static BYTE Buffer[65536];
    int Code;

    Code = ReadSwitches(argc, argv);
    if (Code)
        return Code - 1;
    if (g_OwnName && !g_File && !(g_File = OwnName(g_Address)))
        return Error(WRITE_ERROR, L"The address doesn't end in a file name, use -o");

    /* "example.com/file" means http, as it does everywhere */
    _snwprintf(Full, _countof(Full) - 1, L"%ls%ls", wcsstr(g_Address, L"://") ? L"" : L"http://", g_Address);
    Full[_countof(Full) - 1] = 0;
    g_Address = Full;
    Parts.lpszHostName = Host;
    Parts.dwHostNameLength = _countof(Host);
    Parts.lpszUrlPath = Path;
    Parts.dwUrlPathLength = _countof(Path);
    Parts.lpszExtraInfo = Extra;
    Parts.dwExtraInfoLength = _countof(Extra);
    if (!InternetCrackUrlW(Full, 0, 0, &Parts))
        return FromLastError();
    if (Parts.nScheme != INTERNET_SCHEME_HTTP && Parts.nScheme != INTERNET_SCHEME_HTTPS)
        return Error(UNSUPPORTED_PROTOCOL, L"Only http and https work here");
    if (wcslen(Path) + wcslen(Extra) >= _countof(Path))
        return Error(BAD_ADDRESS, L"The address is too long");
    wcscat(Path, Extra);
    if (wcschr(Path, L'#'))
        *wcschr(Path, L'#') = 0;

    Flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_PRAGMA_NOCACHE | INTERNET_FLAG_NO_UI |
            INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_KEEP_CONNECTION;
    if (Parts.nScheme == INTERNET_SCHEME_HTTPS)
        Flags |= INTERNET_FLAG_SECURE;
    if (!g_Follow)
        Flags |= INTERNET_FLAG_NO_AUTO_REDIRECT;

    /* https_proxy=http://10.0.0.1:3128 wins over the setting in the Control Panel, as with the real one */
    Proxy = _wgetenv(Parts.nScheme == INTERNET_SCHEME_HTTPS ? L"https_proxy" : L"http_proxy");
    if (Proxy && *Proxy)
    {
        _snwprintf(Headers, _countof(Headers) - 1, L"%ls", wcsstr(Proxy, L"://") ? wcsstr(Proxy, L"://") + 3 : Proxy);
        Headers[wcscspn(Headers, L"/")] = 0;
        hNet = InternetOpenW(g_Agent, INTERNET_OPEN_TYPE_PROXY, Headers, NULL, 0);
    }
    else
    {
        hNet = InternetOpenW(g_Agent, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    }
    hConnection = hNet ? InternetConnectW(hNet, Host, Parts.nPort, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0) : NULL;
    hRequest = hConnection ? HttpOpenRequestW(hConnection, g_OnlyHeaders ? L"HEAD" : L"GET", Path, NULL, NULL, NULL, Flags, 0) : NULL;
    if (!hRequest || !HttpSendRequestW(hRequest, g_More[0] ? g_More : NULL, g_More[0] ? (DWORD)-1 : 0, NULL, 0))
        return FromLastError();

    Size = sizeof(Status);
    HttpQueryInfoW(hRequest, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL);
    if (g_Fail && Status >= 400)
        return Error(HTTP_ERROR, L"The server said no: %lu", Status);
    Size = sizeof(Headers) - sizeof(WCHAR);
    ZeroMemory(Headers, sizeof(Headers));
    HasLength = HttpQueryInfoW(hRequest, HTTP_QUERY_CONTENT_LENGTH, Headers, &Size, NULL);
    if (HasLength)
        Expected = _wcstoui64(Headers, NULL, 10);

    if (g_File && wcscmp(g_File, L"-"))
        hOut = CreateFileW(g_File, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    else
        hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut == INVALID_HANDLE_VALUE || !hOut)
        return Error(WRITE_ERROR, L"Can't write to %ls (error %lu)", g_File ? g_File : L"the screen", GetLastError());

    if (g_HeadersToo || g_OnlyHeaders)
    {
        Size = sizeof(Headers) - sizeof(WCHAR);
        ZeroMemory(Headers, sizeof(Headers));
        if (HttpQueryInfoW(hRequest, HTTP_QUERY_RAW_HEADERS_CRLF, Headers, &Size, NULL))
        {
            Got = WideCharToMultiByte(CP_UTF8, 0, Headers, -1, (char *)Buffer, sizeof(Buffer), NULL, NULL);
            if (Got)
                WriteFile(hOut, Buffer, Got - 1, &Written, NULL);
        }
        if (g_OnlyHeaders)
            return DONE;
    }
    for (;;)
    {
        if (!InternetReadFile(hRequest, Buffer, sizeof(Buffer), &Read))
            return Error(CUT_OFF, L"The connection broke after %I64u bytes", Total);
        if (!Read)
            break;
        if (!WriteFile(hOut, Buffer, Read, &Written, NULL) || Written != Read)
            return Error(WRITE_ERROR, L"Can't write any more, is the drive full? (error %lu)", GetLastError());
        Total += Read;
    }
    if (HasLength && Total < Expected)
        return Error(CUT_OFF, L"Only %I64u of %I64u bytes came", Total, Expected);
    if (g_File && wcscmp(g_File, L"-") && !CloseHandle(hOut))
        return Error(WRITE_ERROR, L"Can't finish the file");
    return DONE;
}
