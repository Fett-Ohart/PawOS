/*
 * PROJECT:     Paw Guard window
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sends a driver in for the free check, and remembers how it went
 *
 * Promises to the user, keep them:
 * - Nothing is sent before the user has seen the list of files and has pressed "Send it".
 * - Only the driver's own files go out: what its .inf names, or the one download that was picked. Not where
 *   they were, not what a picked download is called, nothing about the user or this PC.
 * - The mail address is optional. It goes along with this one driver and isn't kept on this PC.
 * - The list of what was sent stays on this PC, and each line of it can be forgotten.
 *
 * The server's half, and the words it answers with, are in the driver review's server/receive.py. Only those
 * words are believed: the sentences are all in here, so nobody can talk to people through the server.
 *
 * Without an address (cmake -DPAWOS_REVIEW_HOME=https://...) there is no page and no link to it.
 */

#include "guard.h"
#include <winhttp.h>
#include <wincrypt.h>
#include <setupapi.h>
#include <commdlg.h>

#define SENT_KEY        L"Software\\PawOS\\Paw Guard\\Sent"
#define MAX_SEND        (200 * 1024 * 1024)     /* the server takes no more than that in one piece */
#define PATIENCE        20000
#define BUFFER_SIZE     (128 * 1024)

typedef struct _SEND_START
{
    HWND hwnd;
    PSEND Send;
} SEND_START, *PSEND_START;

static LONG Refreshing;

BOOL
SendEnabled(VOID)
{
    return PAWOS_REVIEW_HOME[0] != 0;
}

/* WHAT GOES OUT **************************************************************/

static
BOOL
HasEnding(PCWSTR Path, PCWSTR Ending)
{
    SIZE_T cch = wcslen(Path), cchEnding = wcslen(Ending);

    return cch > cchEnding && !_wcsicmp(Path + cch - cchEnding, Ending);
}

static
BOOL
FileSize(PCWSTR Path, PULONGLONG Size)
{
    WIN32_FILE_ATTRIBUTE_DATA Data;

    if (!GetFileAttributesExW(Path, GetFileExInfoStandard, &Data) ||
        (Data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
    {
        return FALSE;
    }
    *Size = ((ULONGLONG)Data.nFileSizeHigh << 32) | Data.nFileSizeLow;
    return TRUE;
}

/* An .inf could name anything on this PC, so it only gets what is beside it or below */
static
BOOL
GoodName(PCWSTR Name)
{
    return Name[0] && Name[0] != L'\\' && Name[0] != L'/' && !wcsstr(Name, L"..") && !wcspbrk(Name, L":*?\"<>|");
}

static
BOOL
AddFile(PSEND Send, PCWSTR Path, PCWSTR Name)
{
    PSEND_FILE File = &Send->Files[Send->Count];
    ULONG i;

    for (i = 0; i < Send->Count; i++)
    {
        if (!_wcsicmp(Send->Files[i].Name, Name))
            return TRUE;
    }
    if (Send->Count == MAX_SEND_FILES || !FileSize(Path, &File->Size) ||
        FAILED(StringCchCopyW(File->Path, _countof(File->Path), Path)) ||
        FAILED(StringCchCopyW(File->Name, _countof(File->Name), Name)))
    {
        return FALSE;
    }
    Send->Total += File->Size;
    Send->Count++;
    return TRUE;
}

/* Installed drivers don't lie beside their .inf any more */
static
VOID
FindFile(PSEND Send, PCWSTR InfFolder, PCWSTR Folder, PCWSTR Name, BOOL bInstalled)
{
    WCHAR szPath[MAX_PATH], szName[MAX_PATH], szSystem[MAX_PATH];

    if (!GoodName(Name) || (Folder[0] && !GoodName(Folder)) ||
        FAILED(StringCchPrintfW(szName, _countof(szName), Folder[0] ? L"%s\\%s" : L"%s%s", Folder, Name)) ||
        FAILED(StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", InfFolder, szName)))
    {
        return;
    }
    if (!bInstalled)
    {
        AddFile(Send, szPath, szName);
        return;
    }
    GetSystemDirectoryW(szSystem, _countof(szSystem));
    if (SUCCEEDED(StringCchPrintfW(szPath, _countof(szPath), L"%s\\drivers\\%s", szSystem, Name)) && AddFile(Send, szPath, szName))
        return;
    /* Only parts of a driver. PawOS's own files with the same name are of no use to anybody. */
    if (HasEnding(Name, L".sys") && SUCCEEDED(StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", szSystem, Name)))
        AddFile(Send, szPath, szName);
}

static
BOOL
CollectInf(PSEND Send, PCWSTR Inf, BOOL bInstalled)
{
    static const PCWSTR Lists[] = { L"SourceDisksFiles.amd64", L"SourceDisksFiles" };
    static const PCWSTR Disks[] = { L"SourceDisksNames.amd64", L"SourceDisksNames" };
    static const PCWSTR Catalogs[] = { L"CatalogFile.NTamd64", L"CatalogFile.NT", L"CatalogFile" };
    WCHAR szFolder[MAX_PATH], szName[MAX_PATH], szSub[MAX_PATH], szDisk[32], szRoot[MAX_PATH], szFrom[MAX_PATH];
    INFCONTEXT Line, Disk;
    PCWSTR From;
    PWSTR End;
    ULONG i, k, Drivers = 0;
    HINF hInf;

    StringCchCopyW(szFolder, _countof(szFolder), Inf);
    End = wcsrchr(szFolder, L'\\');
    if (!End)
        return FALSE;
    *End = 0;
    hInf = SetupOpenInfFileW(Inf, NULL, INF_STYLE_WIN4, NULL);
    if (hInf == INVALID_HANDLE_VALUE)
        return FALSE;

    AddFile(Send, Inf, bInstalled ? L"driver.inf" : FileName(Inf));
    for (i = 0; i < _countof(Lists); i++)
    {
        if (!SetupFindFirstLineW(hInf, Lists[i], NULL, &Line))
            continue;
        do
        {
            szSub[0] = szRoot[0] = 0;
            if (!SetupGetStringFieldW(&Line, 0, szName, _countof(szName), NULL))
                continue;
            SetupGetStringFieldW(&Line, 2, szSub, _countof(szSub), NULL);
            if (SetupGetStringFieldW(&Line, 1, szDisk, _countof(szDisk), NULL))
            {
                for (k = 0; k < _countof(Disks); k++)
                {
                    if (SetupFindFirstLineW(hInf, Disks[k], szDisk, &Disk))
                    {
                        SetupGetStringFieldW(&Disk, 4, szRoot, _countof(szRoot), NULL);
                        break;
                    }
                }
            }
            /* Both may begin or end with a backslash */
            for (End = szRoot + wcslen(szRoot); End > szRoot && End[-1] == L'\\'; )
                *--End = 0;
            for (End = szSub + wcslen(szSub); End > szSub && End[-1] == L'\\'; )
                *--End = 0;
            From = szRoot[0] == L'.' && szRoot[1] == L'\\' ? szRoot + 2 : szRoot + wcsspn(szRoot, L"\\");
            if (!wcscmp(From, L"."))
                From = L"";
            StringCchCopyW(szFrom, _countof(szFrom), From);
            From = szSub + (szSub[0] == L'.' && szSub[1] == L'\\' ? 2 : wcsspn(szSub, L"\\"));
            if (From[0] && wcscmp(From, L"."))
            {
                if (szFrom[0])
                    StringCchCatW(szFrom, _countof(szFrom), L"\\");
                StringCchCatW(szFrom, _countof(szFrom), From);
            }
            FindFile(Send, szFolder, szFrom, szName, bInstalled);
        } while (SetupFindNextLine(&Line, &Line));
    }
    for (i = 0; i < _countof(Catalogs) && !bInstalled; i++)
    {
        if (SetupFindFirstLineW(hInf, L"Version", Catalogs[i], &Line) && SetupGetStringFieldW(&Line, 1, szName, _countof(szName), NULL))
            FindFile(Send, szFolder, L"", szName, FALSE);
    }
    SetupCloseInfFile(hInf);

    for (i = 0; i < Send->Count; i++)
        Drivers += HasEnding(Send->Files[i].Name, L".sys");
    return Drivers != 0;
}

/* Does this .inf bring that driver? */
static
BOOL
InfNames(PCWSTR Inf, PCWSTR Driver)
{
    static const PCWSTR Lists[] = { L"SourceDisksFiles.amd64", L"SourceDisksFiles" };
    INFCONTEXT Line;
    BOOL bFound = FALSE;
    HINF hInf;
    ULONG i;

    hInf = SetupOpenInfFileW(Inf, NULL, INF_STYLE_WIN4, NULL);
    if (hInf == INVALID_HANDLE_VALUE)
        return FALSE;
    for (i = 0; i < _countof(Lists) && !bFound; i++)
        bFound = SetupFindFirstLineW(hInf, Lists[i], Driver, &Line);
    SetupCloseInfFile(hInf);
    return bFound;
}

static
BOOL
SearchInf(PCWSTR Folder, PCWSTR Pattern, PCWSTR Driver, PWSTR Out, SIZE_T cchOut)
{
    WCHAR szPath[MAX_PATH];
    WIN32_FIND_DATAW Found;
    BOOL bOk = FALSE;
    HANDLE hFind;

    if (FAILED(StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", Folder, Pattern)))
        return FALSE;
    hFind = FindFirstFileW(szPath, &Found);
    if (hFind == INVALID_HANDLE_VALUE)
        return FALSE;
    do
    {
        bOk = SUCCEEDED(StringCchPrintfW(Out, cchOut, L"%s\\%s", Folder, Found.cFileName)) && InfNames(Out, Driver);
    } while (!bOk && FindNextFileW(hFind, &Found));
    FindClose(hFind);
    return bOk;
}

/* Makes the list for the question. Sends nothing. */
BOOL
SendPick(PSEND Send, PCWSTR Path)
{
    static const PCWSTR Downloads[] = { L".zip", L".exe", L".msi", L".cab", L".7z", L".rar" };
    WCHAR szFolder[MAX_PATH], szInf[MAX_PATH];
    BOOL bOk = FALSE;
    PWSTR End;
    ULONG i;

    if (Send->hThread)
        return FALSE;
    Send->Step = SendChoose;
    Send->Count = 0;
    Send->Total = 0;
    Send->Link[0] = Send->Id[0] = 0;
    Send->bPack = TRUE;
    Send->idProblem = IDS_SEND_NO_DRIVER;
    StringCchCopyW(Send->Label, _countof(Send->Label), FileName(Path));

    for (i = 0; i < _countof(Downloads); i++)
    {
        if (HasEnding(Path, Downloads[i]))
        {
            Send->bPack = FALSE;
            bOk = AddFile(Send, Path, FileName(Path));
        }
    }
    if (HasEnding(Path, L".inf"))
    {
        bOk = CollectInf(Send, Path, FALSE);
    }
    else if (HasEnding(Path, L".sys") && SUCCEEDED(StringCchCopyW(szFolder, _countof(szFolder), Path)) &&
             (End = wcsrchr(szFolder, L'\\')) != NULL)
    {
        *End = 0;
        if (SearchInf(szFolder, L"*.inf", FileName(Path), szInf, _countof(szInf)))
        {
            bOk = CollectInf(Send, szInf, FALSE);
        }
        else if (GetWindowsDirectoryW(szFolder, _countof(szFolder)) && SUCCEEDED(StringCchCatW(szFolder, _countof(szFolder), L"\\inf")) &&
                 SearchInf(szFolder, L"oem*.inf", FileName(Path), szInf, _countof(szInf)))
        {
            bOk = CollectInf(Send, szInf, TRUE);
        }
        else
        {
            /* Alone it could only be scanned, and "checked" has to mean that it was tried out too */
            Send->idProblem = IDS_SEND_ALONE;
        }
    }
    if (bOk && Send->Total > MAX_SEND)
    {
        Send->idProblem = IDS_SEND_TOO_BIG;
        bOk = FALSE;
    }
    if (bOk)
    {
        Send->Step = SendReady;
        Send->idProblem = 0;
    }
    return bOk;
}

static
BOOL
PickLink(PSEND Send)
{
    PWSTR From = Send->Link, End;

    GetWindowTextW(Send->hLink, Send->Link, _countof(Send->Link));
    while (*From == L' ')
        From++;
    MoveMemory(Send->Link, From, (wcslen(From) + 1) * sizeof(WCHAR));
    for (End = Send->Link + wcslen(Send->Link); End > Send->Link && End[-1] == L' '; )
        *--End = 0;
    for (End = Send->Link; *End > L' ' && *End < 0x7F; End++);
    if (_wcsnicmp(Send->Link, L"https://", 8) || *End || !wcschr(Send->Link + 8, L'/'))
    {
        Send->Link[0] = 0;
        Send->idProblem = IDS_SEND_BAD_LINK;
        return FALSE;
    }
    Send->Count = 0;
    Send->Total = 0;
    Send->Id[0] = 0;
    StringCchCopyW(Send->Label, _countof(Send->Label), Send->Link + 8);
    Send->Step = SendReady;
    Send->idProblem = 0;
    return TRUE;
}

/* PACKING ********************************************************************/

/* A plain .zip without squeezing. The same driver gives the same file on every PC, so it's known again. */
#include <pshpack1.h>
typedef struct _ZIP_ENTRY
{
    USHORT Version, Flags, Method, Time, Date;
    ULONG Crc, Packed, Size;
    USHORT NameLength, ExtraLength;
} ZIP_ENTRY;

typedef struct _ZIP_LOCAL
{
    ULONG Magic;
    ZIP_ENTRY Entry;
} ZIP_LOCAL;

typedef struct _ZIP_CENTRAL
{
    ULONG Magic;
    USHORT MadeBy;
    ZIP_ENTRY Entry;
    USHORT CommentLength, Disk, Internal;
    ULONG External, Offset;
} ZIP_CENTRAL;

typedef struct _ZIP_END
{
    ULONG Magic;
    USHORT Disk, StartDisk, CountHere, Count;
    ULONG Size, Offset;
    USHORT CommentLength;
} ZIP_END;
#include <poppack.h>

static
ULONG
Crc(ULONG Value, const BYTE *Data, DWORD cb)
{
    int i;

    Value = ~Value;
    while (cb--)
    {
        Value ^= *Data++;
        for (i = 0; i < 8; i++)
            Value = (Value >> 1) ^ (Value & 1 ? 0xEDB88320 : 0);
    }
    return ~Value;
}

static
BOOL
Put(HANDLE hFile, const VOID *Data, DWORD cb)
{
    DWORD cbWritten;

    return WriteFile(hFile, Data, cb, &cbWritten, NULL) && cbWritten == cb;
}

static
HANDLE
OpenToRead(PCWSTR Path)
{
    return CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
}

/* Which order the .inf has them in doesn't matter either */
static
int
__cdecl
CompareFiles(const void *a, const void *b)
{
    return _wcsicmp(((const SEND_FILE*)a)->Name, ((const SEND_FILE*)b)->Name);
}

static
BOOL
Pack(PSEND Send, HANDLE hOut, PBYTE Buffer)
{
    ZIP_CENTRAL *Central;
    CHAR (*Names)[MAX_PATH * 3];
    ZIP_LOCAL Local;
    ZIP_END End;
    PSTR p;
    DWORD cbRead;
    HANDLE hFile;
    BOOL bOk;
    ULONG i;

    qsort(Send->Files, Send->Count, sizeof(Send->Files[0]), CompareFiles);
    Central = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Send->Count * sizeof(*Central));
    Names = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Send->Count * sizeof(*Names));
    bOk = Central && Names;
    for (i = 0; i < Send->Count && bOk && !Send->bStop; i++)
    {
        ZIP_ENTRY *Entry = &Central[i].Entry;

        WideCharToMultiByte(CP_UTF8, 0, Send->Files[i].Name, -1, Names[i], sizeof(Names[i]), NULL, NULL);
        for (p = Names[i]; *p; p++)
        {
            if (*p == '\\')
                *p = '/';
        }
        Central[i].Magic = 0x02014B50;
        Central[i].MadeBy = 20;
        Central[i].Offset = SetFilePointer(hOut, 0, NULL, FILE_CURRENT);
        Entry->Version = 20;
        Entry->Flags = 0x800;           /* names in UTF-8 */
        Entry->Date = 0x21;             /* 1980-01-01, always */
        Entry->NameLength = (USHORT)strlen(Names[i]);
        Local.Magic = 0x04034B50;
        Local.Entry = *Entry;
        hFile = OpenToRead(Send->Files[i].Path);
        bOk = hFile != INVALID_HANDLE_VALUE && Put(hOut, &Local, sizeof(Local)) && Put(hOut, Names[i], Entry->NameLength);
        while (bOk && !Send->bStop && (bOk = ReadFile(hFile, Buffer, BUFFER_SIZE, &cbRead, NULL)) && cbRead)
        {
            Entry->Crc = Crc(Entry->Crc, Buffer, cbRead);
            Entry->Size += cbRead;
            bOk = Entry->Size <= MAX_SEND && Put(hOut, Buffer, cbRead);
        }
        if (hFile != INVALID_HANDLE_VALUE)
            CloseHandle(hFile);
        Entry->Packed = Entry->Size;
        Local.Entry = *Entry;
        bOk = bOk && SetFilePointer(hOut, Central[i].Offset, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
              Put(hOut, &Local, sizeof(Local)) &&
              SetFilePointer(hOut, 0, NULL, FILE_END) != INVALID_SET_FILE_POINTER;
    }
    if (bOk && !Send->bStop)
    {
        ZeroMemory(&End, sizeof(End));
        End.Magic = 0x06054B50;
        End.Count = End.CountHere = (USHORT)Send->Count;
        End.Offset = SetFilePointer(hOut, 0, NULL, FILE_CURRENT);
        for (i = 0; i < Send->Count && bOk; i++)
            bOk = Put(hOut, &Central[i], sizeof(Central[i])) && Put(hOut, Names[i], Central[i].Entry.NameLength);
        End.Size = SetFilePointer(hOut, 0, NULL, FILE_CURRENT) - End.Offset;
        bOk = bOk && Put(hOut, &End, sizeof(End));
    }
    if (Central)
        HeapFree(GetProcessHeap(), 0, Central);
    if (Names)
        HeapFree(GetProcessHeap(), 0, Names);
    return bOk && !Send->bStop;
}

/* The SHA-256 of a file from its start, or of the link if there is no file */
static
BOOL
Fingerprint(PSEND Send, HANDLE hFile, PCSTR Link, PBYTE Buffer)
{
    HCRYPTPROV hProv = 0;
    HCRYPTHASH hHash = 0;
    BYTE Hash[32];
    DWORD cbRead, i, cb = sizeof(Hash);
    BOOL bOk;

    bOk = CryptAcquireContextW(&hProv, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
          CryptCreateHash(hProv, CALG_SHA_256, 0, 0, &hHash);
    if (bOk && hFile == INVALID_HANDLE_VALUE)
    {
        bOk = CryptHashData(hHash, (const BYTE*)Link, (DWORD)strlen(Link), 0);
    }
    else if (bOk)
    {
        SetFilePointer(hFile, 0, NULL, FILE_BEGIN);
        while (!Send->bStop && (bOk = ReadFile(hFile, Buffer, BUFFER_SIZE, &cbRead, NULL)) && cbRead)
        {
            bOk = CryptHashData(hHash, Buffer, cbRead, 0);
            if (!bOk)
                break;
        }
    }
    bOk = bOk && !Send->bStop && CryptGetHashParam(hHash, HP_HASHVAL, Hash, &cb, 0);
    for (i = 0; i < sizeof(Hash) && bOk; i++)
        StringCchPrintfW(Send->Id + 2 * i, 3, L"%02x", Hash[i]);
    if (hHash)
        CryptDestroyHash(hHash);
    if (hProv)
        CryptReleaseContext(hProv, 0);
    return bOk;
}

/* TALKING TO THE SERVER ******************************************************/

static
SEND_STATE
ReadState(HINTERNET hRequest)
{
    static const struct { PCSTR Word; SEND_STATE State; } Known[] =
    {
        { "unknown", StateUnknown }, { "waiting", StateWaiting }, { "person", StatePerson }, { "checked", StateChecked },
        { "refused crash", StateCrash }, { "refused guard", StateGuard }, { "refused scan", StateScan },
        { "refused nodriver", StateNoDriver }, { "refused", StateRefused }, { "gone", StateGone }, { "busy", StateBusy },
        { "later", StateLater }, { "toobig", StateTooBig }, { "notdriver", StateNoDriver }, { "bad", StateBad },
    };
    static const CHAR szStart[] = "PAWOS REVIEW 1\nstate: ";
    CHAR szText[128];
    DWORD cb, cbTotal = 0;
    ULONG i;

    if (!WinHttpReceiveResponse(hRequest, NULL))
        return StateSilent;
    while (cbTotal < sizeof(szText) - 1 && WinHttpReadData(hRequest, szText + cbTotal, sizeof(szText) - 1 - cbTotal, &cb) && cb)
        cbTotal += cb;
    szText[cbTotal] = 0;
    if (strncmp(szText, szStart, sizeof(szStart) - 1))
        return StateSilent;
    for (i = 0; i < _countof(Known); i++)
    {
        if (!strncmp(szText + sizeof(szStart) - 1, Known[i].Word, strlen(Known[i].Word)))
            return Known[i].State;
    }
    return StateSilent;
}

/* Kind NULL only asks. Else hFile goes along, or Link, or nothing but the mail address. */
static
SEND_STATE
Talk(PSEND Send, PCWSTR Id, PCWSTR Kind, HANDLE hFile, PCSTR Link, PBYTE Buffer)
{
    static const WCHAR szHome[] = PAWOS_REVIEW_HOME;
    HINTERNET hSession, hConnect = NULL, hRequest = NULL;
    SEND_STATE State = StateSilent;
    DWORD dwNever = WINHTTP_OPTION_REDIRECT_POLICY_NEVER, cbRead, cbWritten, cbTotal = 0, cbSent = 0;
    WCHAR szHost[128], szText[400];
    URL_COMPONENTS Url;
    BOOL bOk;

    ZeroMemory(&Url, sizeof(Url));
    Url.dwStructSize = sizeof(Url);
    Url.lpszHostName = szHost;
    Url.dwHostNameLength = _countof(szHost);
    if (!WinHttpCrackUrl(szHome, 0, 0, &Url))
        return StateSilent;
    hSession = WinHttpOpen(L"PawOS", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (hSession)
    {
        WinHttpSetTimeouts(hSession, PATIENCE, PATIENCE, PATIENCE, PATIENCE);
        hConnect = WinHttpConnect(hSession, szHost, Url.nPort, 0);
    }
    StringCchPrintfW(szText, _countof(szText), Kind ? L"/send/1" : L"/send/1/%s", Id);
    if (hConnect)
        hRequest = WinHttpOpenRequest(hConnect, Kind ? L"POST" : L"GET", szText, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      Url.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (hRequest)
    {
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &dwNever, sizeof(dwNever));
        szText[0] = 0;
        if (Kind)
        {
            StringCchPrintfW(szText, _countof(szText), L"Content-Type: application/octet-stream\r\nPaw-Kind: %s\r\nPaw-Id: %s\r\n", Kind, Id);
            if (Send->Mail[0])
            {
                StringCchCatW(szText, _countof(szText), L"Paw-Mail: ");
                StringCchCatW(szText, _countof(szText), Send->Mail);
                StringCchCatW(szText, _countof(szText), L"\r\n");
            }
        }
        if (hFile != INVALID_HANDLE_VALUE)
        {
            cbTotal = GetFileSize(hFile, NULL);
            SetFilePointer(hFile, 0, NULL, FILE_BEGIN);
        }
        else if (Link)
        {
            cbTotal = (DWORD)strlen(Link);
        }
        bOk = WinHttpSendRequest(hRequest, szText[0] ? szText : WINHTTP_NO_ADDITIONAL_HEADERS, szText[0] ? (DWORD)-1 : 0,
                                 WINHTTP_NO_REQUEST_DATA, 0, cbTotal, 0);
        if (bOk && Link)
            bOk = WinHttpWriteData(hRequest, Link, cbTotal, &cbWritten);
        while (bOk && hFile != INVALID_HANDLE_VALUE && cbSent < cbTotal && !Send->bStop)
        {
            /* If the server says no in the middle, its answer is there to read */
            if (!ReadFile(hFile, Buffer, BUFFER_SIZE, &cbRead, NULL) || !cbRead ||
                !WinHttpWriteData(hRequest, Buffer, min(cbRead, cbTotal - cbSent), &cbWritten))
            {
                break;
            }
            cbSent += cbWritten;
            Send->Percent = (LONG)((ULONGLONG)cbSent * 100 / cbTotal);
        }
        if (bOk && !Send->bStop)
            State = ReadState(hRequest);
        WinHttpCloseHandle(hRequest);
    }
    if (hConnect)
        WinHttpCloseHandle(hConnect);
    if (hSession)
        WinHttpCloseHandle(hSession);
    return State;
}

/* WHAT THIS PC REMEMBERS *****************************************************/

/* One value for each: its name is the fingerprint, in it are when, how it stands, and what the user calls it */
static
VOID
Remember(PCWSTR Id, ULONGLONG Time, SEND_STATE State, PCWSTR Label)
{
    WCHAR szText[200];
    HKEY hKey;

    StringCchPrintfW(szText, _countof(szText), L"%016I64x %02d %s", Time, State, Label);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, SENT_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hKey, Id, 0, REG_SZ, (PBYTE)szText, (DWORD)(wcslen(szText) + 1) * sizeof(WCHAR));
        RegCloseKey(hKey);
    }
}

/* Newest first */
VOID
SendLoad(PSEND Send)
{
    WCHAR szId[80], szText[200];
    SENT_ITEM Item;
    DWORD cchId, cb, dwType, Index;
    PWSTR End;
    ULONG i;
    HKEY hKey;

    Send->SentCount = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SENT_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return;
    for (Index = 0; Index < 1000; Index++)
    {
        cchId = _countof(szId);
        cb = sizeof(szText) - sizeof(WCHAR);
        ZeroMemory(szText, sizeof(szText));
        if (RegEnumValueW(hKey, Index, szId, &cchId, NULL, &dwType, (PBYTE)szText, &cb) != ERROR_SUCCESS)
            break;
        if (dwType != REG_SZ || cchId != 64 || wcslen(szText) < 20)
            continue;
        StringCchCopyW(Item.Id, _countof(Item.Id), szId);
        Item.Time = _wcstoui64(szText, &End, 16);
        Item.State = min((ULONG)wcstoul(szText + 17, NULL, 10), StateCount - 1);
        StringCchCopyW(Item.Label, _countof(Item.Label), szText + 20);
        for (i = Send->SentCount; i > 0 && Send->Sent[i - 1].Time < Item.Time; i--)
        {
            if (i < MAX_SENT)
                Send->Sent[i] = Send->Sent[i - 1];
        }
        if (i < MAX_SENT)
            Send->Sent[i] = Item;
        Send->SentCount = min(Send->SentCount + 1, MAX_SENT);
    }
    RegCloseKey(hKey);
}

BOOL
SendForget(PSEND Send, ULONG Index)
{
    HKEY hKey;
    LONG lError;

    if (Index >= Send->SentCount)
        return FALSE;
    lError = RegOpenKeyExW(HKEY_CURRENT_USER, SENT_KEY, 0, KEY_SET_VALUE, &hKey);
    if (lError == ERROR_SUCCESS)
    {
        lError = RegDeleteValueW(hKey, Send->Sent[Index].Id);
        RegCloseKey(hKey);
    }
    SendLoad(Send);
    return lError == ERROR_SUCCESS;
}

/* THE WORK *******************************************************************/

static
BOOL
IsHere(SEND_STATE State)
{
    return State >= StateWaiting && State <= StateRefused;
}

static
SEND_STATE
SendNow(PSEND Send)
{
    WCHAR szFolder[MAX_PATH], szTemp[MAX_PATH];
    CHAR szLink[_countof(Send->Link)];
    HANDLE hFile = INVALID_HANDLE_VALUE;
    SEND_STATE State = StateUnreadable;
    PBYTE Buffer = HeapAlloc(GetProcessHeap(), 0, BUFFER_SIZE);
    FILETIME Now;

    if (!Buffer)
        return StateUnreadable;
    if (Send->Link[0])
    {
        StringCchPrintfA(szLink, _countof(szLink), "%ls", Send->Link);
    }
    else if (!Send->bPack)
    {
        hFile = OpenToRead(Send->Files[0].Path);
    }
    else if (GetTempPathW(_countof(szFolder), szFolder) && GetTempFileNameW(szFolder, L"drv", 0, szTemp))
    {
        hFile = CreateFileW(szTemp, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_DELETE, NULL, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
        if (hFile != INVALID_HANDLE_VALUE && !Pack(Send, hFile, Buffer))
        {
            CloseHandle(hFile);
            hFile = INVALID_HANDLE_VALUE;
        }
        if (hFile == INVALID_HANDLE_VALUE)
            DeleteFileW(szTemp);
    }
    if ((Send->Link[0] || hFile != INVALID_HANDLE_VALUE) && Fingerprint(Send, hFile, szLink, Buffer))
    {
        /* Somebody else may have sent the same one already. Then it needn't travel again. */
        State = Talk(Send, Send->Id, NULL, INVALID_HANDLE_VALUE, NULL, Buffer);
        if (State == StateUnknown || State == StateGone)
            State = Talk(Send, Send->Id, Send->Link[0] ? L"link" : L"file", hFile, Send->Link[0] ? szLink : NULL, Buffer);
        else if (IsHere(State) && Send->Mail[0])
            State = Talk(Send, Send->Id, L"mail", INVALID_HANDLE_VALUE, NULL, Buffer);
        if (IsHere(State))
        {
            GetSystemTimeAsFileTime(&Now);
            Remember(Send->Id, ((ULONGLONG)Now.dwHighDateTime << 32) | Now.dwLowDateTime, State, Send->Label);
        }
    }
    if (hFile != INVALID_HANDLE_VALUE)
        CloseHandle(hFile);
    HeapFree(GetProcessHeap(), 0, Buffer);
    return State;
}

static
DWORD
WINAPI
SendThread(PVOID Parameter)
{
    SEND_START Start = *(PSEND_START)Parameter;
    PSEND Send = Start.Send;

    HeapFree(GetProcessHeap(), 0, Parameter);
    Send->State = SendNow(Send);
    SecureZeroMemory(Send->Mail, sizeof(Send->Mail));
    PostMessageW(Start.hwnd, WM_SEND, 0, 0);
    return 0;
}

/* How do the ones on the page stand? Even a checked one can be taken back later. This works on a copy of its own,
   so nobody has to wait for it, however slow the server is. */
static
DWORD
WINAPI
RefreshThread(PVOID Parameter)
{
    SEND_START Start = *(PSEND_START)Parameter;
    PSEND Send = Start.Send;
    SEND_STATE State;
    HKEY hKey;
    ULONG i;

    HeapFree(GetProcessHeap(), 0, Parameter);
    for (i = 0; i < Send->SentCount && IsWindow(Start.hwnd); i++)
    {
        State = Talk(Send, Send->Sent[i].Id, NULL, INVALID_HANDLE_VALUE, NULL, NULL);
        if (State == StateSilent)
            break;
        if (!IsHere(State) && State != StateGone)
            continue;
        /* Not if it was forgotten meanwhile */
        if (RegOpenKeyExW(HKEY_CURRENT_USER, SENT_KEY, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
        {
            if (RegQueryValueExW(hKey, Send->Sent[i].Id, NULL, NULL, NULL, NULL) == ERROR_SUCCESS)
                Remember(Send->Sent[i].Id, Send->Sent[i].Time, State, Send->Sent[i].Label);
            RegCloseKey(hKey);
        }
    }
    HeapFree(GetProcessHeap(), 0, Send);
    InterlockedExchange(&Refreshing, 0);
    PostMessageW(Start.hwnd, WM_SEND, 1, 0);
    return 0;
}

static
HANDLE
StartThread(HWND hwnd, PSEND Send, LPTHREAD_START_ROUTINE Routine)
{
    PSEND_START Start = HeapAlloc(GetProcessHeap(), 0, sizeof(*Start));
    HANDLE hThread;

    if (!Start)
        return NULL;
    Start->hwnd = hwnd;
    Start->Send = Send;
    hThread = CreateThread(NULL, 0, Routine, Start, 0, NULL);
    if (!hThread)
        HeapFree(GetProcessHeap(), 0, Start);
    return hThread;
}

/* Asks how the old ones stand */
VOID
SendRefresh(HWND hwnd, PSEND Send)
{
    HMODULE hModule;
    HANDLE hThread;
    PSEND Copy;

    SendLoad(Send);
    if (!Send->SentCount || InterlockedExchange(&Refreshing, 1))
        return;
    /* It may live longer than the window */
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)RefreshThread, &hModule);
    Copy = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Copy));
    hThread = NULL;
    if (Copy)
    {
        CopyMemory(Copy->Sent, Send->Sent, sizeof(Copy->Sent));
        Copy->SentCount = Send->SentCount;
        hThread = StartThread(hwnd, Copy, RefreshThread);
    }
    if (hThread)
    {
        CloseHandle(hThread);
        return;
    }
    if (Copy)
        HeapFree(GetProcessHeap(), 0, Copy);
    InterlockedExchange(&Refreshing, 0);
}

/* Roughly an address. The server looks again. */
static
BOOL
GoodMail(PCWSTR Mail)
{
    PCWSTR At = wcschr(Mail, L'@'), Dot = wcsrchr(Mail, L'.'), p;

    for (p = Mail; *p; p++)
    {
        if (*p <= L' ' || *p >= 0x7F || wcschr(L",;:<>()[]\\\"", *p))
            return FALSE;
    }
    return At && At > Mail && !wcschr(At + 1, L'@') && Dot && Dot > At + 1 && wcslen(Dot) > 2;
}

BOOL
SendStart(HWND hwnd, PSEND Send)
{
    PWSTR End;

    if (Send->hThread)
        return TRUE;
    GetWindowTextW(Send->hMail, Send->Mail, _countof(Send->Mail));
    for (End = Send->Mail + wcslen(Send->Mail); End > Send->Mail && End[-1] == L' '; )
        *--End = 0;
    if (Send->Mail[0] && !GoodMail(Send->Mail))
    {
        Send->idProblem = IDS_SEND_BAD_MAIL;
        return TRUE;
    }
    Send->idProblem = 0;
    Send->Step = SendBusy;
    Send->bStop = FALSE;
    Send->Percent = 0;
    Send->hThread = StartThread(hwnd, Send, SendThread);
    if (!Send->hThread)
    {
        Send->Step = SendReady;
        return FALSE;
    }
    return TRUE;
}

/* The thread is through: WM_SEND */
VOID
SendDone(PSEND Send)
{
    BOOL bStopped = Send->bStop;

    EndSend(Send);
    if (Send->Step == SendBusy)
    {
        Send->Step = bStopped ? SendReady : SendOver;
        /* What is through needs no address any more. After a failure it may be used again. */
        if (!bStopped && IsHere(Send->State))
        {
            SetWindowTextW(Send->hMail, L"");
            SetWindowTextW(Send->hLink, L"");
        }
    }
    SendLoad(Send);
}

VOID
EndSend(PSEND Send)
{
    if (Send->hThread)
    {
        Send->bStop = TRUE;
        WaitForSingleObject(Send->hThread, INFINITE);
        CloseHandle(Send->hThread);
        Send->hThread = NULL;
    }
}

/* THE WINDOW'S PART **********************************************************/

/* The window turns Tab, Enter and Esc into what they mean there */
static
LRESULT
CALLBACK
FieldProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_KEYDOWN && (wParam == VK_TAB || wParam == VK_ESCAPE || wParam == VK_RETURN))
    {
        SetFocus(GetParent(hwnd));
        SendMessageW(GetParent(hwnd), WM_FIELDKEY, wParam, GetKeyState(VK_SHIFT) < 0);
        return 0;
    }
    if (uMsg == WM_CHAR && (wParam == L'\t' || wParam == L'\r' || wParam == 27))
        return 0;
    return CallWindowProcW((WNDPROC)GetWindowLongPtrW(hwnd, GWLP_USERDATA), hwnd, uMsg, wParam, lParam);
}

static
HWND
MakeField(HWND hwnd, const RECT *rc, int Most)
{
    HWND hField = CreateWindowExW(0, L"EDIT", NULL, WS_CHILD | ES_AUTOHSCROLL, rc->left, rc->top, rc->right - rc->left,
                                  rc->bottom - rc->top, hwnd, NULL, hApplet, NULL);

    if (hField)
    {
        SendMessageW(hField, WM_SETFONT, (WPARAM)GetFont(FontText), FALSE);
        SendMessageW(hField, EM_LIMITTEXT, Most - 1, 0);
        SetWindowLongPtrW(hField, GWLP_USERDATA, SetWindowLongPtrW(hField, GWLP_WNDPROC, (LONG_PTR)FieldProc));
    }
    return hField;
}

/* Shows the field that belongs to this step, and only that one */
VOID
SendFields(HWND hwnd, PSEND Send, BOOL bPage)
{
    static const RECT rcLink = SEND_LINK_FIELD, rcMail = SEND_MAIL_FIELD;
    HWND hWant, hFields[2];
    int i;

    if (!SendEnabled())
        return;
    if (bPage && !Send->hLink)
    {
        Send->hLink = MakeField(hwnd, &rcLink, _countof(Send->Link));
        Send->hMail = MakeField(hwnd, &rcMail, _countof(Send->Mail));
    }
    hWant = SendField(Send, bPage);
    hFields[0] = Send->hLink;
    hFields[1] = Send->hMail;
    for (i = 0; i < 2; i++)
    {
        if (hFields[i] && hFields[i] != hWant && IsWindowVisible(hFields[i]))
        {
            if (GetFocus() == hFields[i])
                SetFocus(hwnd);
            ShowWindow(hFields[i], SW_HIDE);
        }
    }
    if (hWant && !IsWindowVisible(hWant))
        ShowWindow(hWant, SW_SHOWNA);
}

HWND
SendField(PSEND Send, BOOL bPage)
{
    return !bPage ? NULL : Send->Step == SendChoose ? Send->hLink : Send->Step == SendReady ? Send->hMail : NULL;
}

BOOL
SendChooseFile(HWND hwnd, PSEND Send)
{
    WCHAR szFile[PAWGUARD_MAX_PATH] = L"", szFilter[200];
    OPENFILENAMEW Open;
    PWSTR p;

    StringCchCopyW(szFilter, _countof(szFilter) - 1, Words(IDS_SEND_FILTER, NULL, NULL));
    szFilter[wcslen(szFilter) + 1] = 0;
    for (p = szFilter; *p; p++)
    {
        if (*p == L'|')
            *p = 0;
    }
    ZeroMemory(&Open, sizeof(Open));
    Open.lStructSize = sizeof(Open);
    Open.hwndOwner = hwnd;
    Open.lpstrFilter = szFilter;
    Open.lpstrFile = szFile;
    Open.nMaxFile = _countof(szFile);
    Open.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&Open))
        return TRUE;
    SendPick(Send, szFile);
    return TRUE;
}

VOID
SendTakeLink(PSEND Send)
{
    if (!Send->hThread)
        PickLink(Send);
}
