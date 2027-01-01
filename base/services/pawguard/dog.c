/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The guard dog: watches what programs do, and barks when it looks like trouble
 *
 * It never stops anything by itself, it only asks. Promises to the user, keep them:
 * - Nothing it notes leaves this PC. There is no network code in this program.
 * - It learns habits only if the user has turned that on. Then it notes which programs run on which
 *   days, and which of them open command tools. Never what is in a file, a window or on the network.
 * - The user can see all of its notes and erase them.
 */

#include "pawguard.h"
#include <psapi.h>

#define MAX_NOTES       2000
#define MAX_PAIRS       1000
#define MAX_BARKS       32
#define KNOWN_DAYS      3           /* a program that ran on this many days is an old friend */
#define TICKS_PER_DAY   864000000000ULL

/* A program that was started, and on how many days */
typedef struct _NOTE
{
    ULONG Days;
    ULONG LastDay;                  /* since 1601 */
    WCHAR Path[PAWGUARD_MAX_PATH];
} NOTE, *PNOTE;

/* A program that has opened this command tool before */
typedef struct _PAIR
{
    WCHAR Tool[32];
    WCHAR Path[PAWGUARD_MAX_PATH];
} PAIR, *PPAIR;

typedef struct _BARK
{
    PAWGUARD_ITEM Item;
    BOOL bTold;                     /* the window knows */
    DWORD dwTold;                   /* since when */
    ULONG ProcessId;
    ULONGLONG ProcessTime;
    WCHAR NtPath[PAWGUARD_MAX_PATH];
    WCHAR Parent[PAWGUARD_MAX_PATH];
    PG_FINDING Finding;             /* what the scanner said about it */
    HKEY hRoot;                     /* and where it starts with PawOS */
    WCHAR RunKey[256];
    WCHAR RunValue[256];
    PAWGUARD_HELD Held;             /* PAWGUARD_BARK_SCRAMBLE */
} BARK, *PBARK;

static CRITICAL_SECTION DogLock;    /* for all of the below */
static BOOL bLearn;
static BOOL bChanged;               /* the notes on the disk are old */
static PNOTE Notes;
static ULONG NoteCount;
static PPAIR Pairs;
static ULONG PairCount;
static BARK Barks[MAX_BARKS];
static ULONG BarkCount;
static ULONGLONG NextId;
static WCHAR szNotes[MAX_PATH], szNewNotes[MAX_PATH];

static CRITICAL_SECTION DogSwitch;
static HANDLE hDog;
static volatile LONG bDog;

/* Programs that show documents. They have hardly ever a good reason to open a command tool,
   but a document that breaks into them does. */
static const PCWSTR DocumentPrograms[] =
{
    L"winword.exe", L"excel.exe", L"powerpnt.exe", L"outlook.exe", L"wordpad.exe", L"soffice.bin",
    L"acrord32.exe", L"acrobat.exe", L"foxitreader.exe", L"foxitpdfreader.exe", L"sumatrapdf.exe", NULL
};

static const PCWSTR CommandTools[] =
{
    L"cmd.exe", L"powershell.exe", L"pwsh.exe", L"wscript.exe", L"cscript.exe", L"mshta.exe",
    L"regsvr32.exe", L"bitsadmin.exe", L"certutil.exe", L"schtasks.exe", NULL
};

static
PCWSTR
FileName(PCWSTR Path)
{
    PCWSTR Slash = wcsrchr(Path, L'\\');
    return Slash ? Slash + 1 : Path;
}

static
ULONGLONG
Now(VOID)
{
    FILETIME ft;

    GetSystemTimeAsFileTime(&ft);
    return ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

static
ULONG
Today(VOID)
{
    FILETIME ft, ftLocal;

    /* The user's day, not the one in Greenwich */
    GetSystemTimeAsFileTime(&ft);
    FileTimeToLocalFileTime(&ft, &ftLocal);
    return (ULONG)((((ULONGLONG)ftLocal.dwHighDateTime << 32) | ftLocal.dwLowDateTime) / TICKS_PER_DAY);
}

static
BOOL
IsPartOfPawOS(PCWSTR Path)
{
    WCHAR szWindows[MAX_PATH];
    UINT cch = GetWindowsDirectoryW(szWindows, _countof(szWindows));

    return !_wcsnicmp(Path, szWindows, cch) && Path[cch] == L'\\';
}

/* WHAT THE USER SAID IS FINE *************************************************/

static
BOOL
IsFine(PCWSTR Path)
{
    BOOL bFine = FALSE;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PG_KEY L"\\Fine", 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        bFine = RegQueryValueExW(hKey, Path, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
        RegCloseKey(hKey);
    }
    return bFine;
}

VOID
PgItsFine(PCWSTR Path)
{
    DWORD dwOne = 1;
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, PG_KEY L"\\Fine", 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hKey, Path, 0, REG_DWORD, (PBYTE)&dwOne, sizeof(dwOne));
        RegCloseKey(hKey);
    }
}

static
DWORD
ForgetWhatsFine(VOID)
{
    LONG lError = RegDeleteKeyW(HKEY_LOCAL_MACHINE, PG_KEY L"\\Fine");
    return lError == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : lError;
}

static
ULONG
CountWhatsFine(VOID)
{
    DWORD Count = 0;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PG_KEY L"\\Fine", 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryInfoKeyW(hKey, NULL, NULL, NULL, NULL, NULL, NULL, &Count, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            Count = 0;
        RegCloseKey(hKey);
    }
    return Count;
}

/* NOTES **********************************************************************/

/* The file is plain text, in words that anybody can read, because the window opens it for them.
   These lines are read back in, all others are only for people:
   "3 days, last on 2026-12-31: C:\..." and "opened cmd.exe: C:\..."
   Before 1.0 they were "3 155543 C:\..." and "> cmd.exe C:\...". */
static
BOOL
ReadProgram(PWSTR Line, PNOTE Note)
{
    SYSTEMTIME st = { 0 };
    ULONGLONG Time;
    PWSTR p;

    Note->Days = wcstoul(Line, &p, 10);
    if (!Note->Days)
        return FALSE;
    if (!wcsncmp(p, L" day, last on ", 14) || !wcsncmp(p, L" days, last on ", 15))
    {
        p = wcsstr(p, L" on ") + 4;
        st.wYear = (WORD)wcstoul(p, &p, 10);
        if (*p != L'-')
            return FALSE;
        st.wMonth = (WORD)wcstoul(p + 1, &p, 10);
        if (*p != L'-')
            return FALSE;
        st.wDay = (WORD)wcstoul(p + 1, &p, 10);
        if (*p++ != L':' || !SystemTimeToFileTime(&st, (PFILETIME)&Time))
            return FALSE;
        Note->LastDay = (ULONG)(Time / TICKS_PER_DAY);
    }
    else
    {
        Note->LastDay = wcstoul(p, &p, 10);
    }
    return Note->LastDay && *p == L' ' && SUCCEEDED(StringCchCopyW(Note->Path, _countof(Note->Path), p + 1));
}

static
BOOL
ReadOpened(PWSTR Line, PPAIR Pair)
{
    PWSTR Blank;
    size_t cch;

    if (!wcsncmp(Line, L"opened ", 7))
        Line += 7;
    else if (!wcsncmp(Line, L"> ", 2))
        Line += 2;
    else
        return FALSE;
    Blank = wcschr(Line, L' ');
    if (!Blank)
        return FALSE;
    cch = Blank - Line;
    if (cch && Line[cch - 1] == L':')
        cch--;
    return cch && SUCCEEDED(StringCchCopyNW(Pair->Tool, _countof(Pair->Tool), Line, cch)) &&
           SUCCEEDED(StringCchCopyW(Pair->Path, _countof(Pair->Path), Blank + 1));
}

static
VOID
LoadNotes(VOID)
{
    HANDLE hFile;
    DWORD cbFile, cb;
    PWSTR Text, Line, End;
    size_t cch;

    hFile = CreateFileW(szNotes, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    cbFile = GetFileSize(hFile, NULL);
    Text = cbFile < 16 * 1024 * 1024 ? HeapAlloc(GetProcessHeap(), 0, cbFile + sizeof(WCHAR)) : NULL;
    if (Text && ReadFile(hFile, Text, cbFile, &cb, NULL))
    {
        Text[cb / sizeof(WCHAR)] = 0;
        for (Line = Text; *Line; Line = End)
        {
            End = wcschr(Line, L'\n');
            if (End)
                *End++ = 0;
            else
                End = Line + wcslen(Line);
            if (*Line == 0xFEFF)
                Line++;

            cch = wcslen(Line);
            if (cch && Line[cch - 1] == L'\r')
                Line[cch - 1] = 0;

            if (NoteCount < MAX_NOTES && ReadProgram(Line, &Notes[NoteCount]))
                NoteCount++;
            else if (PairCount < MAX_PAIRS && ReadOpened(Line, &Pairs[PairCount]))
                PairCount++;
        }
    }
    if (Text)
        HeapFree(GetProcessHeap(), 0, Text);
    CloseHandle(hFile);
}

static
BOOL
WriteLine(HANDLE hFile, PCWSTR Line)
{
    DWORD cb = (DWORD)(wcslen(Line) * sizeof(WCHAR)), cbWritten;
    return WriteFile(hFile, Line, cb, &cbWritten, NULL) && cbWritten == cb;
}

/* What the user called fine is kept with the service's settings. Here it is only for people to read. */
static
BOOL
WriteWhatsFine(HANDLE hFile)
{
    WCHAR szPath[PAWGUARD_MAX_PATH], szLine[PAWGUARD_MAX_PATH + 64];
    BOOL bOk = TRUE;
    DWORD i, cch;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PG_KEY L"\\Fine", 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return WriteLine(hFile, L"(none)\r\n");
    for (i = 0; bOk; i++)
    {
        cch = _countof(szPath);
        if (RegEnumValueW(hKey, i, szPath, &cch, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        StringCchPrintfW(szLine, _countof(szLine), L"fine: %s\r\n", szPath);
        bOk = WriteLine(hFile, szLine);
    }
    RegCloseKey(hKey);
    return bOk && (i || WriteLine(hFile, L"(none)\r\n"));
}

/* Writes a new file and then puts it in the place of the old one, so a crash can't leave half of it */
static
DWORD
SaveNotes(VOID)
{
    WCHAR szLine[PAWGUARD_MAX_PATH + 64];
    DWORD dwError = ERROR_SUCCESS;
    HANDLE hFile;
    BOOL bOk;
    ULONG i;

    if (!bChanged)
        return ERROR_SUCCESS;
    hFile = CreateFileW(szNewNotes, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return GetLastError();

    bOk = WriteLine(hFile, L"\xFEFF"
                    L"Paw Guard's guard dog: everything he has noted on this PC\r\n\r\n"
                    L"This is his own file. It stays on this PC, the dog never goes online.\r\n"
                    L"A folder can contain your user name, so think before you show this to others.\r\n"
                    L"To make him forget something, press \"Forget\" or \"Scrub\" in Paw Guard.\r\n\r\n") &&
          WriteLine(hFile, bDog ?
                    L"The guard dog is ON. He sees which programs start and who started them, and which programs set\r\n"
                    L"themselves to start with PawOS.\r\n" :
                    L"The guard dog is OFF. He watches nothing.\r\n") &&
          WriteLine(hFile, bLearn ?
                    L"Learning habits is ON, so he writes down what you see below.\r\n" :
                    L"Learning habits is OFF, so he writes down nothing new.\r\n") &&
          WriteLine(hFile, L"\r\nPROGRAMS THAT RAN, AND ON HOW MANY DAYS\r\n");
    for (i = 0; bOk && i < NoteCount; i++)
    {
        ULONGLONG Time = Notes[i].LastDay * TICKS_PER_DAY;
        SYSTEMTIME st = { 0 };

        FileTimeToSystemTime((PFILETIME)&Time, &st);
        StringCchPrintfW(szLine, _countof(szLine), L"%lu day%s, last on %04u-%02u-%02u: %s\r\n", Notes[i].Days,
                         Notes[i].Days == 1 ? L"" : L"s", st.wYear, st.wMonth, st.wDay, Notes[i].Path);
        bOk = WriteLine(hFile, szLine);
    }
    bOk = bOk && (NoteCount || WriteLine(hFile, L"(none)\r\n")) &&
          WriteLine(hFile, L"\r\nPROGRAMS THAT OPENED A COMMAND TOOL\r\n");
    for (i = 0; bOk && i < PairCount; i++)
    {
        StringCchPrintfW(szLine, _countof(szLine), L"opened %s: %s\r\n", Pairs[i].Tool, Pairs[i].Path);
        bOk = WriteLine(hFile, szLine);
    }
    bOk = bOk && (PairCount || WriteLine(hFile, L"(none)\r\n")) &&
          WriteLine(hFile, L"\r\nWHAT YOU SAID IS FINE\r\n") && WriteWhatsFine(hFile);
    bOk = bOk && FlushFileBuffers(hFile);
    if (!bOk)
        dwError = GetLastError();
    CloseHandle(hFile);
    if (bOk && !MoveFileExW(szNewNotes, szNotes, MOVEFILE_REPLACE_EXISTING))
    {
        dwError = GetLastError();
        bOk = FALSE;
    }
    if (bOk)
        bChanged = FALSE;
    else
        DeleteFileW(szNewNotes);
    return dwError;
}

/* Zeros over the old text first, so that it doesn't stay readable on the drive. A file system that
   always writes to a new place (Btrfs) and an SSD may keep the old blocks until they are needed. */
static
DWORD
ScrubFile(PCWSTR Path)
{
    static const BYTE Zeros[4096];
    DWORD cbLeft, cb, dwError = ERROR_SUCCESS;
    HANDLE hFile;

    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        cbLeft = GetFileSize(hFile, NULL);
        while (cbLeft && cbLeft != INVALID_FILE_SIZE &&
               WriteFile(hFile, Zeros, min(cbLeft, sizeof(Zeros)), &cb, NULL) && cb)
        {
            cbLeft -= cb;
        }
        FlushFileBuffers(hFile);
        CloseHandle(hFile);
    }
    if (!DeleteFileW(Path))
        dwError = GetLastError();
    return dwError == ERROR_FILE_NOT_FOUND || dwError == ERROR_PATH_NOT_FOUND ? ERROR_SUCCESS : dwError;
}

static
PNOTE
FindNote(PCWSTR Path)
{
    ULONG i;

    for (i = 0; i < NoteCount; i++)
    {
        if (!_wcsicmp(Notes[i].Path, Path))
            return &Notes[i];
    }
    return NULL;
}

static
VOID
NoteProgram(PCWSTR Path)
{
    ULONG i, Oldest = 0, Day = Today();
    PNOTE Note = FindNote(Path);

    if (!Note)
    {
        if (NoteCount < MAX_NOTES)
        {
            Note = &Notes[NoteCount++];
        }
        else
        {
            /* Forget the one that wasn't used for the longest time */
            for (i = 1; i < NoteCount; i++)
            {
                if (Notes[i].LastDay < Notes[Oldest].LastDay)
                    Oldest = i;
            }
            Note = &Notes[Oldest];
        }
        Note->Days = Note->LastDay = 0;
        StringCchCopyW(Note->Path, _countof(Note->Path), Path);
    }
    if (Note->LastDay != Day)
    {
        Note->Days++;
        Note->LastDay = Day;
        bChanged = TRUE;
    }
}

static
ULONG
FindPair(PCWSTR Path, PCWSTR Tool)
{
    ULONG i;

    for (i = 0; i < PairCount; i++)
    {
        if (!_wcsicmp(Pairs[i].Path, Path) && !_wcsicmp(Pairs[i].Tool, Tool))
            break;
    }
    return i;
}

static
VOID
ForgetPair(ULONG i)
{
    Pairs[i] = Pairs[--PairCount];
    bChanged = TRUE;
}

static
ULONG
LearnDaysLeft(VOID)
{
    ULONG Since = PgReadValue(L"LearnSince", 0), Day = Today();

    /* Also when the clock was set back */
    if (!Since || Since > Day)
    {
        Since = Day;
        PgWriteValue(L"LearnSince", Since);
    }
    return Day - Since >= PAWGUARD_LEARN_DAYS ? 0 : PAWGUARD_LEARN_DAYS - (Day - Since);
}

/* BARKING ********************************************************************/

static
PBARK
AddBark(ULONG Reason, PCWSTR Path, PCWSTR Parent)
{
    PBARK Bark;
    ULONG i;

    /* Once is enough, until there is an answer */
    for (i = 0; i < BarkCount; i++)
    {
        if (Barks[i].Item.Level == Reason && !_wcsicmp(Barks[i].Item.Path, Path) && !_wcsicmp(Barks[i].Parent, Parent))
            return NULL;
    }
    if (BarkCount == MAX_BARKS)
        MoveMemory(Barks, Barks + 1, --BarkCount * sizeof(Barks[0]));

    Bark = &Barks[BarkCount++];
    ZeroMemory(Bark, sizeof(*Bark));
    Bark->Item.Id = ++NextId;
    Bark->Item.Time = Now();
    Bark->Item.Level = Reason;
    StringCchCopyW(Bark->Item.Path, _countof(Bark->Item.Path), Path);
    StringCchCopyW(Bark->Item.Name, _countof(Bark->Item.Name), FileName(Parent));
    StringCchCopyW(Bark->Parent, _countof(Bark->Parent), Parent);
    return Bark;
}

static
PBARK
NewBark(ULONG Reason, PCWSTR Path, PCWSTR Parent)
{
    return IsFine(Path) ? NULL : AddBark(Reason, Path, Parent);
}

/* This one isn't the dog's: the scanner isn't sure. But it is the same kind of question. */
VOID
PgDoubt(PCWSTR NtPath, const PG_FINDING *Finding)
{
    WCHAR szPath[PAWGUARD_MAX_PATH];
    PBARK Bark;

    PgFriendlyPath(NtPath, szPath, _countof(szPath));
    EnterCriticalSection(&DogLock);
    Bark = AddBark(PAWGUARD_BARK_SIGNED, szPath, L"");
    if (Bark)
    {
        StringCchCopyW(Bark->Item.Name, _countof(Bark->Item.Name), Finding->Maker);
        StringCchCopyW(Bark->NtPath, _countof(Bark->NtPath), NtPath);
        Bark->Finding = *Finding;
    }
    LeaveCriticalSection(&DogLock);
}

static
VOID
ProgramStarted(const PAWGUARD_START *Start)
{
    WCHAR szPath[PAWGUARD_MAX_PATH], szParent[PAWGUARD_MAX_PATH];
    PBARK Bark = NULL;
    BOOL bTool;
    ULONG Odd;
    PNOTE Note;
    PCWSTR Tool;

    PgFriendlyPath(Start->Path, szPath, _countof(szPath));
    PgFriendlyPath(Start->Parent, szParent, _countof(szParent));
    Tool = FileName(szPath);
    bTool = PgIsOneOf(Tool, CommandTools);
    Odd = PgWhyOdd(szPath);

    EnterCriticalSection(&DogLock);
    if (Odd == PG_ODD_DISGUISE || Odd == PG_ODD_SYSTEM)
    {
        Bark = NewBark(Odd == PG_ODD_DISGUISE ? PAWGUARD_BARK_DISGUISE : PAWGUARD_BARK_SYSTEM, szPath, L"");
    }
    else if (bTool && szParent[0] && PgIsOneOf(FileName(szParent), DocumentPrograms) && !IsFine(szParent))
    {
        Bark = NewBark(PAWGUARD_BARK_DOCUMENT, szPath, szParent);
    }
    else if (bLearn && bTool && szParent[0] && !IsPartOfPawOS(szParent) &&
             FindPair(szParent, Tool) == PairCount && wcslen(Tool) < _countof(Pairs[0].Tool))
    {
        Note = FindNote(szParent);
        if (Note && Note->Days >= KNOWN_DAYS && !LearnDaysLeft() && !IsFine(szParent))
            Bark = NewBark(PAWGUARD_BARK_HABIT, szPath, szParent);
        if (PairCount < MAX_PAIRS)
        {
            StringCchCopyW(Pairs[PairCount].Tool, _countof(Pairs[0].Tool), Tool);
            StringCchCopyW(Pairs[PairCount++].Path, _countof(Pairs[0].Path), szParent);
            bChanged = TRUE;
        }
    }
    if (Bark)
    {
        Bark->ProcessId = Start->ProcessId;
        Bark->ProcessTime = Start->Time;
        StringCchCopyW(Bark->NtPath, _countof(Bark->NtPath), Start->Path);
    }
    if (bLearn && !IsPartOfPawOS(szPath))
        NoteProgram(szPath);
    LeaveCriticalSection(&DogLock);
}

/* PROGRAMS THAT START WITH PAWOS *********************************************/

/* "C:\Some Folder\a.exe" -x, or the same without quotation marks */
static
BOOL
ProgramOfCommand(PCWSTR Command, PWSTR Out, DWORD cchOut)
{
    WCHAR szWork[1024];
    PWSTR End;
    DWORD dwAttributes;

    if (!ExpandEnvironmentStringsW(Command, szWork, _countof(szWork)))
        return FALSE;
    szWork[_countof(szWork) - 1] = 0;

    /* Not on other computers: only looking there would go online, and sign in there */
    End = szWork[0] == L'"' ? szWork + 1 : szWork;
    if ((End[0] == L'\\' || End[0] == L'/') && (End[1] == L'\\' || End[1] == L'/') &&
        (End[2] != L'?' || !_wcsnicmp(End + 4, L"UNC", 3)))
    {
        return FALSE;
    }

    if (szWork[0] == L'"')
    {
        End = wcschr(szWork + 1, L'"');
        if (End)
            *End = 0;
        return SUCCEEDED(StringCchCopyW(Out, cchOut, szWork + 1)) &&
               GetFileAttributesW(Out) != INVALID_FILE_ATTRIBUTES;
    }

    /* Without them the name ends at one of the blanks */
    for (End = szWork; ; End++)
    {
        if (*End == L' ' || !*End)
        {
            WCHAR Old = *End;

            *End = 0;
            dwAttributes = wcschr(szWork, L'\\') ? GetFileAttributesW(szWork) : INVALID_FILE_ATTRIBUTES;
            if (dwAttributes != INVALID_FILE_ATTRIBUTES && !(dwAttributes & FILE_ATTRIBUTE_DIRECTORY))
                return SUCCEEDED(StringCchCopyW(Out, cchOut, szWork));
            *End = Old;
            if (!Old)
                return FALSE;
        }
    }
}

static
VOID
LookAtRunKey(HKEY hRoot, PCWSTR KeyName)
{
    WCHAR szName[256], szCommand[1024], szPath[PAWGUARD_MAX_PATH];
    DWORD i, cchName, cb, dwType;
    PBARK Bark;
    HKEY hKey;
    LONG lError;

    if (RegOpenKeyExW(hRoot, KeyName, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return;
    for (i = 0; i < 500; i++)
    {
        cchName = _countof(szName);
        cb = sizeof(szCommand) - sizeof(WCHAR);
        lError = RegEnumValueW(hKey, i, szName, &cchName, NULL, &dwType, (PBYTE)szCommand, &cb);
        if (lError == ERROR_NO_MORE_ITEMS)
            break;
        if (lError != ERROR_SUCCESS || (dwType != REG_SZ && dwType != REG_EXPAND_SZ))
            continue;
        szCommand[cb / sizeof(WCHAR)] = 0;
        if (!ProgramOfCommand(szCommand, szPath, _countof(szPath)) || !PgWhyOdd(szPath))
            continue;

        EnterCriticalSection(&DogLock);
        Bark = NewBark(PAWGUARD_BARK_AUTOSTART, szPath, L"");
        if (Bark)
        {
            Bark->hRoot = hRoot;
            StringCchCopyW(Bark->RunKey, _countof(Bark->RunKey), KeyName);
            StringCchCopyW(Bark->RunValue, _countof(Bark->RunValue), szName);
        }
        LeaveCriticalSection(&DogLock);
    }
    RegCloseKey(hKey);
}

static
VOID
LookAtAutostart(VOID)
{
    static const WCHAR szRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    WCHAR szUser[128], szKey[256];
    DWORD i;

    LookAtRunKey(HKEY_LOCAL_MACHINE, szRun);
    LookAtRunKey(HKEY_LOCAL_MACHINE, L"Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Run");
    for (i = 0; i < 200 && RegEnumKeyW(HKEY_USERS, i, szUser, _countof(szUser)) == ERROR_SUCCESS; i++)
    {
        if (SUCCEEDED(StringCchPrintfW(szKey, _countof(szKey), L"%s\\%s", szUser, szRun)))
            LookAtRunKey(HKEY_USERS, szKey);
    }
}

/* Takes it out of the list, and keeps a copy under PG_KEY\TakenOut */
static
DWORD
TakeOutOfAutostart(const BARK *Bark)
{
    WCHAR szCommand[1024], szName[512];
    DWORD cb = sizeof(szCommand), dwType;
    HKEY hKey, hKept;
    LONG lError;

    lError = RegOpenKeyExW(Bark->hRoot, Bark->RunKey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hKey);
    if (lError != ERROR_SUCCESS)
        return lError;
    lError = RegQueryValueExW(hKey, Bark->RunValue, NULL, &dwType, (PBYTE)szCommand, &cb);
    if (lError == ERROR_FILE_NOT_FOUND)
    {
        RegCloseKey(hKey);
        return ERROR_SUCCESS;       /* gone already */
    }
    if (lError == ERROR_SUCCESS)
    {
        lError = RegCreateKeyExW(HKEY_LOCAL_MACHINE, PG_KEY L"\\TakenOut", 0, NULL, 0, KEY_SET_VALUE, NULL, &hKept, NULL);
        if (lError == ERROR_SUCCESS)
        {
            StringCchPrintfW(szName, _countof(szName), L"%s\\%s", Bark->RunKey, Bark->RunValue);
            lError = RegSetValueExW(hKept, szName, 0, dwType, (PBYTE)szCommand, cb);
            RegCloseKey(hKept);
        }
    }
    if (lError == ERROR_SUCCESS)
        lError = RegDeleteValueW(hKey, Bark->RunValue);
    RegCloseKey(hKey);
    return lError;
}

/* WHAT THE USER WANTS ********************************************************/

/* The id could belong to another process by now, the time can't */
static
DWORD
StopProcess(ULONG ProcessId, ULONGLONG ProcessTime)
{
    FILETIME ftCreated, ft;
    DWORD dwError = ERROR_SUCCESS;
    HANDLE hProcess;

    hProcess = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_INFORMATION | SYNCHRONIZE, FALSE, ProcessId);
    if (!hProcess)
        return GetLastError() == ERROR_INVALID_PARAMETER ? ERROR_SUCCESS : GetLastError();
    if (GetProcessTimes(hProcess, &ftCreated, &ft, &ft, &ft) &&
        (((ULONGLONG)ftCreated.dwHighDateTime << 32) | ftCreated.dwLowDateTime) == ProcessTime &&
        WaitForSingleObject(hProcess, 0) == WAIT_TIMEOUT)
    {
        if (TerminateProcess(hProcess, STATUS_VIRUS_INFECTED))
            WaitForSingleObject(hProcess, 5000);
        else
            dwError = GetLastError();
    }
    CloseHandle(hProcess);
    return dwError;
}

/* All that run from this file, else it can't be locked up */
static
VOID
StopProgram(PCWSTR NtPath)
{
    static DWORD Ids[4096];
    WCHAR szPath[PAWGUARD_MAX_PATH];
    HANDLE hProcess;
    DWORD cb, i;

    if (!EnumProcesses(Ids, sizeof(Ids), &cb))
        return;
    for (i = 0; i < cb / sizeof(DWORD); i++)
    {
        if (Ids[i] == GetCurrentProcessId())
            continue;
        hProcess = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_INFORMATION | SYNCHRONIZE, FALSE, Ids[i]);
        if (!hProcess)
            continue;
        if (GetProcessImageFileNameW(hProcess, szPath, _countof(szPath)) && !_wcsicmp(szPath, NtPath) &&
            TerminateProcess(hProcess, STATUS_VIRUS_INFECTED))
        {
            WaitForSingleObject(hProcess, 5000);
        }
        CloseHandle(hProcess);
    }
}

static
DWORD
LockUpProgram(const BARK *Bark, PPAWGUARD_ITEM Item)
{
    PG_SOURCE Source = { NULL };
    PG_FINDING Finding;
    ULONG Verdict;

    StopProgram(Bark->NtPath);
    Source.hFile = PgOpenNtPath(Bark->NtPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, FILE_OPEN);
    if (Source.hFile == INVALID_HANDLE_VALUE)
        return GetLastError();
    Verdict = PgScan(&Source, TRUE, &Finding);
    CloseHandle(Source.hFile);
    if (Verdict == PAWGUARD_VERDICT_UNREADABLE || Verdict == PAWGUARD_VERDICT_LOCKED)
        return ERROR_READ_FAULT;

    if (Verdict == PAWGUARD_VERDICT_CLEAN)
    {
        Finding.Level = PAWGUARD_LEVEL_MEDIUM;
        StringCchCopyW(Finding.Name, _countof(Finding.Name),
                       Bark->Item.Level == PAWGUARD_BARK_SCRAMBLE ? L"Scrambled documents" :
                       Bark->Item.Level == PAWGUARD_BARK_DISGUISE ? L"Pretended to be a document" : L"Pretended to be a part of PawOS");
        if (Bark->Item.Level == PAWGUARD_BARK_SCRAMBLE)
            Finding.Level = PAWGUARD_LEVEL_SEVERE;
    }
    Finding.bByHand = TRUE;
    return PgLockUp(Bark->NtPath, &Finding, Item) ? ERROR_SUCCESS : ERROR_SHARING_VIOLATION;
}

/* PROGRAMS THAT SCRAMBLE DOCUMENTS ********************************************/

/* This isn't the dog's work but the scanner's, so it is also there without the dog. The driver counts
   and holds the program, and nothing is noted down. Only the question goes the dog's way. */
static HANDLE hScramble;
static volatile LONG bScramble;

static
HANDLE
OpenDriver(VOID)
{
    return CreateFileW(PAWGUARD_WIN32_NAME, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
}

static
DWORD
WINAPI
ScrambleThread(PVOID Parameter)
{
    static PAWGUARD_HELD Held;
    WCHAR szPath[PAWGUARD_MAX_PATH], szDocument[PAWGUARD_MAX_PATH];
    HANDLE hDevice = OpenDriver();
    PBARK Bark;
    DWORD cb;
    ULONG i;

    if (hDevice == INVALID_HANDLE_VALUE)
        return GetLastError();
    while (bScramble && DeviceIoControl(hDevice, IOCTL_PAWGUARD_NEXT_HELD, NULL, 0, &Held, sizeof(Held), &cb, NULL))
    {
        if (cb != sizeof(Held))
            continue;
        Held.Path[PAWGUARD_MAX_PATH - 1] = Held.Document[PAWGUARD_MAX_PATH - 1] = 0;
        PgFriendlyPath(Held.Path, szPath, _countof(szPath));
        PgFriendlyPath(Held.Document, szDocument, _countof(szDocument));

        EnterCriticalSection(&DogLock);
        /* An old question about it has lost its meaning */
        for (i = 0; i < BarkCount; i++)
        {
            if (Barks[i].Item.Level == PAWGUARD_BARK_SCRAMBLE && !_wcsicmp(Barks[i].NtPath, Held.Path))
            {
                MoveMemory(Barks + i, Barks + i + 1, (--BarkCount - i) * sizeof(Barks[0]));
                break;
            }
        }
        /* Nobody can know that it's fine for all times to scramble documents, so that isn't looked up */
        Bark = AddBark(PAWGUARD_BARK_SCRAMBLE, szPath, L"");
        if (Bark)
        {
            Bark->Held = Held;
            Bark->Item.Done = Held.Files;
            StringCchCopyNW(Bark->Item.Name, _countof(Bark->Item.Name), FileName(szDocument), _countof(Bark->Item.Name) - 1);
            StringCchCopyW(Bark->NtPath, _countof(Bark->NtPath), Held.Path);
        }
        LeaveCriticalSection(&DogLock);
    }

    /* This lets everybody go on who still waits for an answer */
    CloseHandle(hDevice);
    return 0;
}

VOID
PgWatchDocuments(BOOL bOn)
{
    if (bOn && !hScramble && PgReadValue(L"Scramble", 1))
    {
        bScramble = TRUE;
        hScramble = CreateThread(NULL, 0, ScrambleThread, NULL, 0, NULL);
    }
    else if (!bOn && hScramble)
    {
        bScramble = FALSE;
        WaitForSingleObject(hScramble, 10000);
        CloseHandle(hScramble);
        hScramble = NULL;
    }
}

static
DWORD
AnswerHeld(ULONGLONG Id, ULONG Answer)
{
    PAWGUARD_ANSWER Out = { Id, Answer, 0 };
    HANDLE hDevice = OpenDriver();
    DWORD cb, dwError = ERROR_SUCCESS;

    if (hDevice == INVALID_HANDLE_VALUE)
        return GetLastError();
    /* If the driver doesn't know it any more, there is nothing left to answer */
    if (!DeviceIoControl(hDevice, IOCTL_PAWGUARD_ANSWER_HELD, &Out, sizeof(Out), NULL, 0, &cb, NULL) &&
        GetLastError() != ERROR_NOT_FOUND)
    {
        dwError = GetLastError();
    }
    CloseHandle(hDevice);
    return dwError;
}

static
DWORD
StopScrambling(const BARK *Bark, PPAWGUARD_ITEM Item)
{
    DWORD dwError = AnswerHeld(Bark->Held.Id, PAWGUARD_HELD_STOP), dwStop;
    ULONG i;

    for (i = 0; i < Bark->Held.ProcessCount && i < PAWGUARD_MAX_HELD_IDS; i++)
    {
        dwStop = StopProcess(Bark->Held.Processes[i].Id, Bark->Held.Processes[i].Time);
        if (dwStop != ERROR_SUCCESS)
            dwError = dwStop;
    }

    /* A part of PawOS only did what somebody told it, such as a command tool with a script. Closing it is enough.
       If another program can't be locked up, it's closed all the same, and its next try is noticed again. */
    if (!IsPartOfPawOS(Bark->Item.Path))
        LockUpProgram(Bark, Item);

    /* If it still runs, it stays held */
    return dwError == ERROR_SUCCESS ? AnswerHeld(Bark->Held.Id, PAWGUARD_HELD_DONE) : dwError;
}

DWORD
PgAnswerBark(ULONGLONG Id, BOOL bStopIt, PPAWGUARD_ITEM Item)
{
    static BARK Bark;               /* the pipe answers one call at a time */
    DWORD dwError = ERROR_SUCCESS;
    ULONG i;

    EnterCriticalSection(&DogLock);
    for (i = 0; i < BarkCount && Barks[i].Item.Id != Id; i++);
    if (i == BarkCount)
    {
        LeaveCriticalSection(&DogLock);
        return ERROR_NOT_FOUND;
    }
    Bark = Barks[i];
    LeaveCriticalSection(&DogLock);

    if (Bark.Item.Level == PAWGUARD_BARK_SIGNED)
    {
        if (!bStopIt)
            dwError = PgTrustMaker(&Bark.Finding) ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
        else
            dwError = PgDistrust(Bark.Finding.Hash) ? LockUpProgram(&Bark, Item) : ERROR_ACCESS_DENIED;
    }
    else if (!bStopIt)
    {
        if (Bark.Item.Level == PAWGUARD_BARK_SCRAMBLE)
            dwError = AnswerHeld(Bark.Held.Id, PAWGUARD_HELD_MINE);
        /* For a command tool it's the one who opened it, the tool itself is a part of PawOS */
        else if (Bark.Item.Level != PAWGUARD_BARK_HABIT)
            PgItsFine(Bark.Parent[0] ? Bark.Parent : Bark.Item.Path);
    }
    else switch (Bark.Item.Level)
    {
        case PAWGUARD_BARK_DISGUISE:
        case PAWGUARD_BARK_SYSTEM:
            dwError = LockUpProgram(&Bark, Item);
            break;

        case PAWGUARD_BARK_DOCUMENT:
        case PAWGUARD_BARK_HABIT:
            dwError = StopProcess(Bark.ProcessId, Bark.ProcessTime);
            break;

        case PAWGUARD_BARK_AUTOSTART:
            dwError = TakeOutOfAutostart(&Bark);
            break;

        case PAWGUARD_BARK_SCRAMBLE:
            dwError = StopScrambling(&Bark, Item);
            break;
    }
    if (dwError != ERROR_SUCCESS)
        return dwError;

    EnterCriticalSection(&DogLock);
    /* It wasn't a good habit, so ask again the next time */
    if (bStopIt && Bark.Item.Level == PAWGUARD_BARK_HABIT &&
        (i = FindPair(Bark.Parent, FileName(Bark.Item.Path))) < PairCount)
    {
        ForgetPair(i);
    }
    for (i = 0; i < BarkCount; i++)
    {
        if (Barks[i].Item.Id == Id)
        {
            MoveMemory(Barks + i, Barks + i + 1, (--BarkCount - i) * sizeof(Barks[0]));
            break;
        }
    }
    LeaveCriticalSection(&DogLock);
    return ERROR_SUCCESS;
}

DWORD
PgNextBark(PPAWGUARD_ITEM Item)
{
    DWORD dwError = ERROR_NO_MORE_ITEMS;
    ULONG i;

    EnterCriticalSection(&DogLock);
    for (i = 0; i < BarkCount; i++)
    {
        /* Nobody may have been there to see it, and that program is held until there is an answer */
        if (!Barks[i].bTold ||
            (Barks[i].Item.Level == PAWGUARD_BARK_SCRAMBLE && GetTickCount() - Barks[i].dwTold > 5 * 60 * 1000))
        {
            Barks[i].bTold = TRUE;
            Barks[i].dwTold = GetTickCount();
            *Item = Barks[i].Item;
            dwError = ERROR_SUCCESS;
            break;
        }
    }
    LeaveCriticalSection(&DogLock);
    return dwError;
}

DWORD
PgGetNote(ULONG Index, PPAWGUARD_ITEM Item)
{
    DWORD dwError = ERROR_NO_MORE_ITEMS;
    PNOTE Note;

    EnterCriticalSection(&DogLock);
    if (Index < NoteCount)
    {
        /* Newest first */
        Note = &Notes[NoteCount - 1 - Index];
        Item->Level = Note->Days;
        Item->Time = Note->LastDay * TICKS_PER_DAY;
        StringCchCopyW(Item->Path, _countof(Item->Path), Note->Path);
        dwError = ERROR_SUCCESS;
    }
    LeaveCriticalSection(&DogLock);
    return dwError;
}

DWORD
PgForgetNotes(PCWSTR Path)
{
    DWORD dwError, dwFine;
    PNOTE Note;
    ULONG i;

    EnterCriticalSection(&DogLock);
    if (!Path[0])
    {
        /* A whole scrub: from memory, from the disk, and what the user said is fine. Learning
           starts over, so that it doesn't bark at everything. */
        if (Notes)
            SecureZeroMemory(Notes, NoteCount * sizeof(*Notes));
        if (Pairs)
            SecureZeroMemory(Pairs, PairCount * sizeof(*Pairs));
        NoteCount = PairCount = 0;
        bChanged = FALSE;
        PgWriteValue(L"LearnSince", Today());
        dwError = szNotes[0] ? ScrubFile(szNotes) : ERROR_SUCCESS;
        if (szNewNotes[0])
            ScrubFile(szNewNotes);
        dwFine = ForgetWhatsFine();
        LeaveCriticalSection(&DogLock);
        return dwError != ERROR_SUCCESS ? dwError : dwFine;
    }
    else
    {
        if ((Note = FindNote(Path)) != NULL)
        {
            NoteCount--;
            MoveMemory(Note, Note + 1, (Notes + NoteCount - Note) * sizeof(*Note));
        }
        for (i = PairCount; i-- > 0; )
        {
            if (!_wcsicmp(Pairs[i].Path, Path))
                ForgetPair(i);
        }
    }
    bChanged = TRUE;
    dwError = SaveNotes();          /* gone from the disk too, right now */
    LeaveCriticalSection(&DogLock);
    return dwError;
}

/* Brings the file up to date, so that the window can open it */
DWORD
PgNotesFile(PWSTR Path, SIZE_T cchPath)
{
    DWORD dwError;

    if (!szNotes[0])
        return ERROR_PATH_NOT_FOUND;
    StringCchCopyW(Path, cchPath, szNotes);
    EnterCriticalSection(&DogLock);
    bChanged = TRUE;
    dwError = SaveNotes();
    LeaveCriticalSection(&DogLock);
    return dwError;
}

/* ON AND OFF *****************************************************************/

static
DWORD
WINAPI
DogThread(PVOID Parameter)
{
    static PAWGUARD_START Start;
    DWORD cb, dwLook = GetTickCount() - 10000, dwSave = GetTickCount();
    HANDLE hDevice;

    hDevice = CreateFileW(PAWGUARD_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    while (bDog)
    {
        if (hDevice == INVALID_HANDLE_VALUE)
        {
            Sleep(1000);
        }
        else if (!DeviceIoControl(hDevice, IOCTL_PAWGUARD_NEXT_START, NULL, 0, &Start, sizeof(Start), &cb, NULL))
        {
            CloseHandle(hDevice);
            hDevice = INVALID_HANDLE_VALUE;
        }
        else if (cb == sizeof(Start))
        {
            Start.Path[PAWGUARD_MAX_PATH - 1] = Start.Parent[PAWGUARD_MAX_PATH - 1] = 0;
            ProgramStarted(&Start);
            continue;
        }

        if (GetTickCount() - dwLook >= 15000)
        {
            LookAtAutostart();
            dwLook = GetTickCount();
        }
        if (GetTickCount() - dwSave >= 60000)
        {
            EnterCriticalSection(&DogLock);
            SaveNotes();
            LeaveCriticalSection(&DogLock);
            dwSave = GetTickCount();
        }
    }
    if (hDevice != INVALID_HANDLE_VALUE)
        CloseHandle(hDevice);

    EnterCriticalSection(&DogLock);
    SaveNotes();
    BarkCount = 0;
    LeaveCriticalSection(&DogLock);
    return 0;
}

VOID
PgSetDog(BOOL bOn)
{
    EnterCriticalSection(&DogSwitch);
    if (bOn && !hDog)
    {
        bDog = TRUE;
        hDog = CreateThread(NULL, 0, DogThread, NULL, 0, NULL);
    }
    else if (!bOn && hDog)
    {
        bDog = FALSE;
        WaitForSingleObject(hDog, 10000);
        CloseHandle(hDog);
        hDog = NULL;
    }
    LeaveCriticalSection(&DogSwitch);
}

VOID
PgSetLearn(BOOL bNew)
{
    EnterCriticalSection(&DogLock);
    if (Notes && Pairs)
    {
        if (bNew && !bLearn && !NoteCount)
            PgWriteValue(L"LearnSince", Today());
        bLearn = bNew;
    }
    LeaveCriticalSection(&DogLock);
}

VOID
PgDogStatus(PPAWGUARD_REPLY Reply)
{
    Reply->Status.Dog = hDog != NULL;
    Reply->Status.Learn = bLearn;
    Reply->Status.LearnDays = bLearn ? LearnDaysLeft() : 0;
    Reply->Status.Learned = NoteCount + PairCount + CountWhatsFine();
}

VOID
PgInitDog(VOID)
{
    WCHAR szFolder[MAX_PATH];

    InitializeCriticalSection(&DogLock);
    InitializeCriticalSection(&DogSwitch);

    /* Reserved whole, but Windows only gives real memory to the part that is used */
    Notes = VirtualAlloc(NULL, MAX_NOTES * sizeof(*Notes), MEM_COMMIT, PAGE_READWRITE);
    Pairs = VirtualAlloc(NULL, MAX_PAIRS * sizeof(*Pairs), MEM_COMMIT, PAGE_READWRITE);
    if (PgPrivateFolder(L"Dog", szFolder, _countof(szFolder)) && Notes && Pairs)
    {
        StringCchPrintfW(szNotes, _countof(szNotes), L"%s\\notes.txt", szFolder);
        StringCchPrintfW(szNewNotes, _countof(szNewNotes), L"%s\\notes.new", szFolder);
        LoadNotes();
        bLearn = PgReadValue(L"Learn", 0) != 0;
    }
    /* It watches nothing until somebody said yes: in Setup or in the window */
    if (PgReadValue(L"Dog", 0))
        PgSetDog(TRUE);
}
