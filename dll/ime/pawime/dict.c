/*
 * PROJECT:     PawOS typing helper (IME)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The dictionary files, and the words that the user picked
 *
 * The user's words stay on this PC, in %APPDATA%\PawOS\Ime, one small file for each language.
 */

#include "pawime.h"

#define MAX_USER_WORDS 500

typedef struct _DICTIONARY
{
    WORD Language;
    const WCHAR *Name;
    BOOL Tried;
    const void *View;
    ENGINE Engine;
    FILETIME UserTime;
} DICTIONARY;

static DICTIONARY s_Dictionaries[] =
{
    { LANG_JAPANESE, L"ja" },
    { LANG_CHINESE, L"zh" },    /* the mainland's */
    { LANG_CHINESE, L"tw" },
    { LANG_KOREAN, L"ko" },
};

static CRITICAL_SECTION s_Lock;

typedef struct _USERFILE
{
    DWORD Magic, Size; /* of one word */
} USERFILE;
#define USERFILE_MAGIC 0x31575750 /* PWW1 */

static DICTIONARY *Find(LANGID Language)
{
    BOOL Simplified = SUBLANGID(Language) == SUBLANG_CHINESE_SIMPLIFIED ||
                      SUBLANGID(Language) == SUBLANG_CHINESE_SINGAPORE;

    switch (PRIMARYLANGID(Language))
    {
        case LANG_JAPANESE: return &s_Dictionaries[0];
        case LANG_CHINESE:  return &s_Dictionaries[Simplified ? 1 : 2];
        case LANG_KOREAN:   return &s_Dictionaries[3];
    }
    return NULL;
}

static BOOL UserPath(const DICTIONARY *Dictionary, WCHAR *Path, BOOL Create)
{
    WCHAR Name[32];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", Path, MAX_PATH);

    if (!n || n > MAX_PATH - 40)
        return FALSE;
    StringCchCatW(Path, MAX_PATH, L"\\PawOS");
    if (Create)
        CreateDirectoryW(Path, NULL);
    StringCchCatW(Path, MAX_PATH, L"\\Ime");
    if (Create)
        CreateDirectoryW(Path, NULL);
    StringCchPrintfW(Name, _countof(Name), L"\\words_%s.dat", Dictionary->Name);
    return SUCCEEDED(StringCchCatW(Path, MAX_PATH, Name));
}

/* Another program may have learned something */
static void LoadUser(DICTIONARY *Dictionary)
{
    WCHAR Path[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA Info;
    ENGINE *Engine = &Dictionary->Engine;
    USERFILE Head;
    HANDLE hFile;
    DWORD cb;
    int i;

    if (!Engine->User || !UserPath(Dictionary, Path, FALSE))
        return;
    if (!GetFileAttributesExW(Path, GetFileExInfoStandard, &Info))
    {
        if (Dictionary->UserTime.dwLowDateTime || Dictionary->UserTime.dwHighDateTime)
            Engine->cUser = 0; /* forgotten */
        ZeroMemory(&Dictionary->UserTime, sizeof(Dictionary->UserTime));
        return;
    }
    if (!CompareFileTime(&Info.ftLastWriteTime, &Dictionary->UserTime))
        return;

    hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    if (ReadFile(hFile, &Head, sizeof(Head), &cb, NULL) && cb == sizeof(Head) &&
        Head.Magic == USERFILE_MAGIC && Head.Size == sizeof(ENGINE_USERWORD) &&
        ReadFile(hFile, Engine->User, Engine->cMaxUser * sizeof(ENGINE_USERWORD), &cb, NULL))
    {
        Engine->cUser = cb / sizeof(ENGINE_USERWORD);
        for (i = 0; i < Engine->cUser; i++) /* a damaged file must not lead anywhere */
        {
            Engine->User[i].Text[_countof(Engine->User[i].Text) - 1] = 0;
            if (Engine->User[i].cbKey > ENGINE_MAX_KEY)
                Engine->User[i].cbKey = 0;
        }
    }
    CloseHandle(hFile);
    Dictionary->UserTime = Info.ftLastWriteTime;
}

static void SaveUser(DICTIONARY *Dictionary)
{
    WCHAR Path[MAX_PATH], New[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA Info;
    USERFILE Head = { USERFILE_MAGIC, sizeof(ENGINE_USERWORD) };
    DWORD cb, cbWords = Dictionary->Engine.cUser * sizeof(ENGINE_USERWORD);
    HANDLE hFile;
    BOOL Ok;

    if (!UserPath(Dictionary, Path, TRUE))
        return;
    StringCchPrintfW(New, _countof(New), L"%s.%lu", Path, GetCurrentProcessId());
    hFile = CreateFileW(New, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    Ok = WriteFile(hFile, &Head, sizeof(Head), &cb, NULL) &&
         WriteFile(hFile, Dictionary->Engine.User, cbWords, &cb, NULL) && cb == cbWords;
    CloseHandle(hFile);
    if (!Ok || !MoveFileExW(New, Path, MOVEFILE_REPLACE_EXISTING))
        DeleteFileW(New);
    else if (GetFileAttributesExW(Path, GetFileExInfoStandard, &Info))
        Dictionary->UserTime = Info.ftLastWriteTime;
}

static void Open(DICTIONARY *Dictionary)
{
    WCHAR Path[MAX_PATH], Name[32];
    HANDLE hFile, hMap;
    LARGE_INTEGER Size;

    if (!GetWindowsDirectoryW(Path, _countof(Path) - 32))
        return;
    StringCchPrintfW(Name, _countof(Name), L"\\ime\\pawime_%s.dic", Dictionary->Name);
    StringCchCatW(Path, _countof(Path), Name);
    hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    if (GetFileSizeEx(hFile, &Size) && !Size.HighPart)
    {
        hMap = CreateFileMappingW(hFile, NULL, PAGE_READONLY, 0, 0, NULL);
        if (hMap)
        {
            Dictionary->View = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(hMap);
        }
    }
    CloseHandle(hFile);
    if (!Dictionary->View)
        return;
    if (!Engine_Open(&Dictionary->Engine, Dictionary->View, Size.LowPart))
    {
        UnmapViewOfFile(Dictionary->View);
        Dictionary->View = NULL;
        return;
    }
    Dictionary->Engine.User = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                        MAX_USER_WORDS * sizeof(ENGINE_USERWORD));
    Dictionary->Engine.cMaxUser = Dictionary->Engine.User ? MAX_USER_WORDS : 0;
}

static ENGINE *Dict_Get(LANGID Language)
{
    DICTIONARY *Dictionary = Find(Language);

    if (!Dictionary)
        return NULL;
    EnterCriticalSection(&s_Lock);
    if (!Dictionary->Tried)
    {
        Dictionary->Tried = TRUE;
        Open(Dictionary);
    }
    LeaveCriticalSection(&s_Lock);
    return Dictionary->View ? &Dictionary->Engine : NULL;
}

void Dict_Learn(LANGID Language, const WCHAR *Input, int cch, const WCHAR *Text)
{
    DICTIONARY *Dictionary = Find(Language);

    if (!Dict_Get(Language))
        return;
    EnterCriticalSection(&s_Lock);
    LoadUser(Dictionary);
    if (Engine_Learn(&Dictionary->Engine, Input, cch, Text))
        SaveUser(Dictionary);
    LeaveCriticalSection(&s_Lock);
}

int Dict_Convert(LANGID Language, const WCHAR *Input, int cch, ENGINE_CLAUSE *Clauses, int cFixed, int cMax)
{
    ENGINE *Engine = Dict_Get(Language);
    int n;

    if (!Engine || cch < 1)
        return 0;
    EnterCriticalSection(&s_Lock); /* another thread may learn something right now */
    n = Engine_Convert(Engine, Input, cch, Clauses, cFixed, cMax);
    LeaveCriticalSection(&s_Lock);
    return n;
}

int Dict_Candidates(LANGID Language, const WCHAR *Input, int cch, int Start, int Length,
                    ENGINE_CANDIDATE *List, int cMax)
{
    ENGINE *Engine = Dict_Get(Language);
    int n;

    if (!Engine || cch < 1)
        return 0;
    EnterCriticalSection(&s_Lock);
    n = Engine_Candidates(Engine, Input, cch, Start, Length, List, cMax);
    LeaveCriticalSection(&s_Lock);
    return n;
}

int Dict_SpacePinyin(LANGID Language, const WCHAR *Input, int cch, WCHAR *Out, int cchOut)
{
    ENGINE *Engine = Dict_Get(Language);
    return Engine && cch > 0 ? Engine_SpacePinyin(Engine, Input, cch, Out, cchOut) : 0;
}

/* Before a new composition: another program may have learned something */
void Dict_Refresh(LANGID Language)
{
    DICTIONARY *Dictionary = Find(Language);

    if (!Dict_Get(Language))
        return;
    EnterCriticalSection(&s_Lock);
    LoadUser(Dictionary);
    LeaveCriticalSection(&s_Lock);
}

void Dict_Forget(void)
{
    WCHAR Path[MAX_PATH];
    int i;

    EnterCriticalSection(&s_Lock);
    for (i = 0; i < (int)_countof(s_Dictionaries); i++)
    {
        s_Dictionaries[i].Engine.cUser = 0;
        ZeroMemory(&s_Dictionaries[i].UserTime, sizeof(FILETIME));
        if (UserPath(&s_Dictionaries[i], Path, FALSE))
            DeleteFileW(Path);
    }
    LeaveCriticalSection(&s_Lock);
}

void Dict_Init(void)
{
    InitializeCriticalSection(&s_Lock);
}

void Dict_Free(void)
{
    int i;

    for (i = 0; i < (int)_countof(s_Dictionaries); i++)
    {
        if (s_Dictionaries[i].View)
            UnmapViewOfFile(s_Dictionaries[i].View);
        if (s_Dictionaries[i].Engine.User)
            HeapFree(GetProcessHeap(), 0, s_Dictionaries[i].Engine.User);
    }
    DeleteCriticalSection(&s_Lock);
}
