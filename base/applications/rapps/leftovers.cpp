/*
 * PROJECT:     PawOS Applications Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Full uninstalls: finds what a program left behind and offers to clean it up
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Nothing goes without a yes. Files go to the Recycle Bin, registry keys are saved to a .reg file first. Settings and saves
 * are shown but not ticked. Which names and folders count is in include/leftrules.h, with a test.
 */

#include "rapps.h"
#include "leftrules.h"
#include "leftovers.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <atlpath.h>

using namespace LeftRules;

#define UNINSTALL_SUBKEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"
#define PLACED_SUBKEY L"Software\\Rune Paw\\PawOS\\Placed"
#define MAX_FILES_COUNTED 50000

/***** running it *****/

static void
WaitAndPump(HANDLE hProcess)
{
    for (;;)
    {
        DWORD wait = MsgWaitForMultipleObjects(1, &hProcess, FALSE, INFINITE, QS_ALLEVENTS);
        if (wait != WAIT_OBJECT_0 + 1)
            break;
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

BOOL
RunUninstaller(HWND hwndOwner, const CStringW &Command)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    CStringW line = Command;
    BOOL started = CreateProcessW(NULL, line.GetBuffer(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    line.ReleaseBuffer();
    if (!started)
        return FALSE;
    CloseHandle(pi.hThread);
    EnableWindow(hwndOwner, FALSE);

    /* The handles stay open until the end, so that the numbers aren't given to other programs */
    CAtlArray<HANDLE> handles;
    CAtlArray<DWORD> pids;
    handles.Add(pi.hProcess);
    pids.Add(pi.dwProcessId);
    for (SIZE_T i = 0; i < handles.GetCount(); i++)
    {
        WaitAndPump(handles[i]);
        HANDLE hList = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32W entry = { sizeof(entry) };
        for (BOOL more = hList != INVALID_HANDLE_VALUE && Process32FirstW(hList, &entry); more; more = Process32NextW(hList, &entry))
        {
            BOOL ours = FALSE;
            for (SIZE_T j = 0; j < pids.GetCount(); j++)
            {
                if (entry.th32ProcessID == pids[j])
                {
                    ours = FALSE;       /* known already */
                    break;
                }
                ours |= entry.th32ParentProcessID == pids[j];
            }
            /* a page in the browser that says goodbye isn't worth waiting for */
            if (!ours || !StrCmpIW(entry.szExeFile, L"iexplore.exe") || !StrCmpIW(entry.szExeFile, L"explorer.exe"))
                continue;
            HANDLE hProcess = OpenProcess(SYNCHRONIZE, FALSE, entry.th32ProcessID);
            if (!hProcess)
                continue;
            handles.Add(hProcess);
            pids.Add(entry.th32ProcessID);
        }
        if (hList != INVALID_HANDLE_VALUE)
            CloseHandle(hList);
    }
    for (SIZE_T i = 0; i < handles.GetCount(); i++)
        CloseHandle(handles[i]);

    EnableWindow(hwndOwner, TRUE);
    SetForegroundWindow(hwndOwner);
    SetFocus(hwndOwner);
    return TRUE;
}

/***** what to look for *****/

static CStringW
ReadText(HKEY hKey, LPCWSTR Value)
{
    WCHAR text[1024], full[1024];
    DWORD cb = sizeof(text) - sizeof(WCHAR), type;
    ZeroMemory(text, sizeof(text));
    if (RegQueryValueExW(hKey, Value, NULL, &type, (LPBYTE)text, &cb) || (type != REG_SZ && type != REG_EXPAND_SZ))
        return CStringW();
    DWORD length = ExpandEnvironmentStringsW(text, full, _countof(full));
    return length && length <= _countof(full) ? full : text;
}

/* A folder out of the registry: with quotes, slashes or a backslash at the end, or nonsense */
static CStringW
CleanFolder(CStringW Path)
{
    WCHAR full[MAX_PATH], name[MAX_PATH];
    Path.Trim(L" \"");
    Path.Replace(L'/', L'\\');
    if (Path.GetLength() < 4 || Path[1] != L':' || Path[2] != L'\\' || !GetFullPathNameW(Path, _countof(full), full, NULL))
        return CStringW();
    if (GetLongPathNameW(full, name, _countof(name)) && lstrlenW(name) < (INT)_countof(name))
        lstrcpynW(full, name, _countof(full));
    PathRemoveBackslashW(full);
    return full;
}

/* "C:\Program Files\Foo\foo.exe",0 -> C:\Program Files\Foo */
static CStringW
FolderOfFile(CStringW File)
{
    INT end = File.GetLength();
    if (end && File[0] == L'"')
    {
        File = File.Mid(1);
        end = File.Find(L'"');
    }
    else
    {
        CStringW lower = File;
        lower.MakeLower();
        end = lower.Find(L".exe");
        end = end < 0 ? File.ReverseFind(L',') : end + 4;
    }
    if (end > 0)
        File = File.Left(end);
    WCHAR path[MAX_PATH];
    lstrcpynW(path, File, _countof(path));
    if (!PathRemoveFileSpecW(path))
        return CStringW();
    return CleanFolder(path);
}

static HKEY
RootOf(UINT KeyInfo, REGSAM &Sam)
{
    Sam = KeyInfo == 1 ? KEY_WOW64_32KEY : KeyInfo == 2 ? KEY_WOW64_64KEY : 0;
    return KeyInfo ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
}

void
ReadPlaced(LPCWSTR Key, CAtlArray<CStringW> &Placed)
{
    CRegKey key;
    ULONG cch = 0;
    if (key.Open(HKEY_CURRENT_USER, CStringW(PLACED_SUBKEY L"\\") + Key, KEY_READ) ||
        key.QueryMultiStringValue(L"Files", NULL, &cch) || !cch)
    {
        return;
    }
    CAtlArray<WCHAR> text;
    text.SetCount(cch + 2);
    ZeroMemory(text.GetData(), (cch + 2) * sizeof(WCHAR));
    if (key.QueryMultiStringValue(L"Files", text.GetData(), &cch))
        return;
    for (LPCWSTR p = text.GetData(); *p; p += lstrlenW(p) + 1)
        Placed.Add(p);
}

void
CLeftovers::AddName(LPCWSTR Name)
{
    WCHAR clean[LEFT_MAX_NAME];
    CleanName(Name, clean);
    if (!IsUsable(clean))
        return;
    for (SIZE_T i = 0; i < m_Names.GetCount(); i++)
    {
        if (Same(m_Names[i], clean))
            return;
    }
    m_Names.Add(clean);
}

CLeftovers::CLeftovers(CInstalledApplicationInfo &Info, UINT KeyInfo)
    : m_Title(Info.szDisplayName), m_Key(Info.szIdentifier), m_KeyInfo(KeyInfo)
{
    HKEY hKey = Info.GetRegKey();
    WCHAR clean[LEFT_MAX_NAME];
    CleanName(ReadText(hKey, L"Publisher"), clean);
    if (IsUsable(clean))
        m_Publisher = clean;

    ReadPlaced(m_Key, m_Placed);
    AddName(m_Title);
    AddName(m_Key);
    m_Folder = CleanFolder(ReadText(hKey, L"InstallLocation"));
    /* not said? Then where its files are, but only if that place carries its name */
    LPCWSTR others[] = { L"DisplayIcon", L"UninstallString" };
    for (UINT i = 0; i < _countof(others) && m_Folder.IsEmpty(); i++)
    {
        CStringW folder = FolderOfFile(ReadText(hKey, others[i]));
        for (SIZE_T j = 0; j < m_Names.GetCount(); j++)
        {
            CleanName(PathFindFileNameW(folder), clean);
            if (Same(clean, m_Names[j]))
                m_Folder = folder;
        }
    }
    if (!m_Folder.IsEmpty())
        AddName(PathFindFileNameW(m_Folder));
}

/* Everything that belongs to other programs or to PawOS stays. Returns FALSE if this one is still installed */
BOOL
CLeftovers::ReadOthers()
{
    static const INT folders[] =
    {
        CSIDL_WINDOWS, CSIDL_SYSTEM, CSIDL_SYSTEMX86, CSIDL_PROGRAM_FILES, CSIDL_PROGRAM_FILESX86, CSIDL_PROGRAM_FILES_COMMON,
        CSIDL_PROGRAM_FILES_COMMONX86, CSIDL_APPDATA, CSIDL_LOCAL_APPDATA, CSIDL_COMMON_APPDATA, CSIDL_PROFILE, CSIDL_PERSONAL,
        CSIDL_MYMUSIC, CSIDL_MYPICTURES, CSIDL_MYVIDEO, CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_DESKTOPDIRECTORY,
        CSIDL_COMMON_DOCUMENTS, CSIDL_PROGRAMS, CSIDL_COMMON_PROGRAMS, CSIDL_STARTMENU, CSIDL_COMMON_STARTMENU, CSIDL_STARTUP,
        CSIDL_COMMON_STARTUP, CSIDL_FAVORITES, CSIDL_FONTS, CSIDL_SENDTO, CSIDL_TEMPLATES, CSIDL_RECENT
    };
    WCHAR path[MAX_PATH];
    for (UINT i = 0; i < _countof(folders); i++)
    {
        if (SUCCEEDED(SHGetFolderPathW(NULL, folders[i] | CSIDL_FLAG_DONT_VERIFY, NULL, SHGFP_TYPE_CURRENT, path)) && path[0])
            m_Kept.Add(path);
    }
    if (GetTempPathW(_countof(path), path))
        m_Kept.Add(CleanFolder(path));

    BOOL gone = TRUE;
    for (UINT info = 0; info < 3; info++)
    {
        REGSAM sam;
        HKEY hRoot = RootOf(info, sam), hList, hKey;
        if (RegOpenKeyExW(hRoot, UNINSTALL_SUBKEY, 0, KEY_READ | sam, &hList))
            continue;
        WCHAR name[MAX_PATH];
        DWORD cch = _countof(name);
        for (DWORD i = 0; !RegEnumKeyExW(hList, i, name, &cch, NULL, NULL, NULL, NULL); i++, cch = _countof(name))
        {
            /* both views of the 64 bit registry can be the same one, so any key of that name counts */
            if (!StrCmpIW(name, m_Key))
            {
                gone = FALSE;
                break;
            }
            if (RegOpenKeyExW(hList, name, 0, KEY_READ, &hKey))
                continue;
            CStringW folder = CleanFolder(ReadText(hKey, L"InstallLocation"));
            if (folder.IsEmpty())
                folder = FolderOfFile(ReadText(hKey, L"DisplayIcon"));
            if (!folder.IsEmpty())
                m_Kept.Add(folder);
            CAtlArray<CStringW> placed;
            ReadPlaced(name, placed);
            for (SIZE_T j = 0; j < placed.GetCount(); j++)
                m_Kept.Add(placed[j].TrimRight(L'\\'));
            /* another version or edition of the same program is still there: its files have the same name */
            WCHAR clean[LEFT_MAX_NAME], cleanKey[LEFT_MAX_NAME];
            CleanName(ReadText(hKey, L"DisplayName"), clean);
            CleanName(name, cleanKey);
            for (SIZE_T j = m_Names.GetCount(); j > 0; j--)
            {
                if (Same(m_Names[j - 1], clean) || Same(m_Names[j - 1], cleanKey) ||
                    (!folder.IsEmpty() && Same(m_Names[j - 1], PathFindFileNameW(folder))))
                {
                    m_Names[j - 1].Empty();      /* counts no more */
                }
            }
            RegCloseKey(hKey);
        }
        RegCloseKey(hList);
    }
    return gone;
}

static ULONGLONG
SizeOf(const CStringW &Folder, DWORD &cFiles)
{
    WIN32_FIND_DATAW data;
    ULONGLONG size = 0;
    HANDLE hFind = FindFirstFileW(Folder + L"\\*", &data);
    if (hFind == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L".."))
            continue;
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            size += ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
        else if (!(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            size += SizeOf(Folder + L"\\" + data.cFileName, cFiles);
    } while (++cFiles < MAX_FILES_COUNTED && FindNextFileW(hFind, &data));
    FindClose(hFind);
    return size;
}

void
CLeftovers::AddFolder(CStringW Path, CItem::KIND Kind)
{
    DWORD attributes = GetFileAttributesW(Path);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return;
    CAtlArray<LPCWSTR> kept;
    for (SIZE_T i = 0; i < m_Kept.GetCount(); i++)
        kept.Add(m_Kept[i]);
    if (!MayGo(Path, kept.GetData(), kept.GetCount()))
        return;
    for (SIZE_T i = 0; i < m_Items.GetCount(); i++)
    {
        if (m_Items[i].Kind != CItem::REGISTRY && IsInside(Path, m_Items[i].Path))
            return;
    }
    DWORD count = 0;
    CItem item = { Path, Kind, NULL, 0, SizeOf(Path, count) };
    m_Items.Add(item);
}

void
CLeftovers::AddFile(CStringW Path, CItem::KIND Kind)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(Path, GetFileExInfoStandard, &data) || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return;
    CAtlArray<LPCWSTR> kept;
    for (SIZE_T i = 0; i < m_Kept.GetCount(); i++)
        kept.Add(m_Kept[i]);
    if (!MayGo(Path, kept.GetData(), kept.GetCount()))
        return;
    for (SIZE_T i = 0; i < m_Items.GetCount(); i++)
    {
        if (m_Items[i].Kind != CItem::REGISTRY && IsInside(Path, m_Items[i].Path))
            return;
    }
    CItem item = { Path, Kind, NULL, 0, ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow };
    m_Items.Add(item);
}

/* What the installer placed and the uninstaller forgot */
void
CLeftovers::AddPlaced()
{
    static const INT nothing[] =
    {
        CSIDL_WINDOWS, CSIDL_PROGRAM_FILES_COMMON, CSIDL_PROGRAM_FILES_COMMONX86, CSIDL_PERSONAL, CSIDL_MYMUSIC,
        CSIDL_MYPICTURES, CSIDL_MYVIDEO, CSIDL_COMMON_DOCUMENTS
    };
    static const struct { INT Folder; CItem::KIND Kind; } kinds[] =
    {
        { CSIDL_PROGRAM_FILES, CItem::PROGRAM }, { CSIDL_PROGRAM_FILESX86, CItem::PROGRAM },
        { CSIDL_STARTMENU, CItem::SHORTCUT }, { CSIDL_COMMON_STARTMENU, CItem::SHORTCUT }
    };
    WCHAR path[MAX_PATH], desktop[MAX_PATH] = L"", home[MAX_PATH];
    CAtlArray<CStringW> texts;
    CAtlArray<LPCWSTR> never;
    for (UINT i = 0; i < _countof(nothing); i++)
    {
        if (SUCCEEDED(SHGetFolderPathW(NULL, nothing[i] | CSIDL_FLAG_DONT_VERIFY, NULL, SHGFP_TYPE_CURRENT, path)) && path[0])
            texts.Add(path);
    }
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROFILE | CSIDL_FLAG_DONT_VERIFY, NULL, SHGFP_TYPE_CURRENT, home)))
        return;
    texts.Add(CStringW(home) + L"\\Saved Games");
    texts.Add(CStringW(home) + L"\\Downloads");
    for (SIZE_T i = 0; i < texts.GetCount(); i++)
        never.Add(texts[i]);
    SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY | CSIDL_FLAG_DONT_VERIFY, NULL, SHGFP_TYPE_CURRENT, desktop);

    for (SIZE_T i = 0; i < m_Placed.GetCount(); i++)
    {
        CStringW item = m_Placed[i];
        BOOL folder = item.Right(1) == L"\\";
        item.TrimRight(L'\\');
        if (!MayOffer(item, desktop, never.GetData(), never.GetCount()))
            continue;
        CItem::KIND kind = CItem::SETTINGS;
        for (UINT j = 0; j < _countof(kinds); j++)
        {
            if (SUCCEEDED(SHGetFolderPathW(NULL, kinds[j].Folder | CSIDL_FLAG_DONT_VERIFY, NULL, SHGFP_TYPE_CURRENT, path)) &&
                path[0] && IsInside(item, path))
            {
                kind = kinds[j].Kind;
            }
        }
        if (!m_Folder.IsEmpty() && IsInside(item, m_Folder))
            kind = CItem::PROGRAM;
        else if (!StrCmpIW(PathFindExtensionW(item), L".lnk"))
            kind = CItem::SHORTCUT;
        if (folder)
            AddFolder(item, kind);
        else
            AddFile(item, kind);
    }
}

void
CLeftovers::AddKey(HKEY hRoot, REGSAM Sam, CStringW Path)
{
    HKEY hKey;
    if (RegOpenKeyExW(hRoot, Path, 0, KEY_READ | Sam, &hKey))
        return;
    RegCloseKey(hKey);
    for (SIZE_T i = 0; i < m_Items.GetCount(); i++)
    {
        if (m_Items[i].Kind == CItem::REGISTRY && m_Items[i].hRoot == hRoot && Same(m_Items[i].Path, Path))
            return;
    }
    CItem item = { Path, CItem::REGISTRY, hRoot, Sam, 0 };
    m_Items.Add(item);
}

void
CLeftovers::Search()
{
    static const struct { INT Folder; CItem::KIND Kind; } places[] =
    {
        { CSIDL_PROGRAM_FILES, CItem::PROGRAM }, { CSIDL_PROGRAM_FILESX86, CItem::PROGRAM },
        { CSIDL_PROGRAMS, CItem::SHORTCUT }, { CSIDL_COMMON_PROGRAMS, CItem::SHORTCUT },
        { CSIDL_APPDATA, CItem::SETTINGS }, { CSIDL_LOCAL_APPDATA, CItem::SETTINGS }, { CSIDL_COMMON_APPDATA, CItem::SETTINGS }
    };
    static const INT shortcuts[] = { CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_DESKTOPDIRECTORY, CSIDL_PROGRAMS, CSIDL_COMMON_PROGRAMS };
    WCHAR base[MAX_PATH];

    if (!m_Folder.IsEmpty())
    {
        /* a folder with a name that says nothing, such as D:\Games, may hold other things too */
        WCHAR clean[LEFT_MAX_NAME];
        CleanName(PathFindFileNameW(m_Folder), clean);
        if (IsUsable(clean) && (m_Publisher.IsEmpty() || !Same(clean, m_Publisher)))
            AddFolder(m_Folder, CItem::PROGRAM);
    }
    for (UINT i = 0; i < _countof(places); i++)
    {
        if (FAILED(SHGetFolderPathW(NULL, places[i].Folder | CSIDL_FLAG_DONT_VERIFY, NULL, SHGFP_TYPE_CURRENT, base)) || !base[0])
            continue;
        for (SIZE_T j = 0; j < m_Names.GetCount(); j++)
        {
            if (m_Names[j].IsEmpty())
                continue;
            /* a folder with the maker's name can belong to all its programs */
            if (m_Publisher.IsEmpty() || !Same(m_Names[j], m_Publisher))
                AddFolder(CStringW(base) + L"\\" + m_Names[j], places[i].Kind);
            if (!m_Publisher.IsEmpty())
                AddFolder(CStringW(base) + L"\\" + m_Publisher + L"\\" + m_Names[j], places[i].Kind);
        }
    }
    for (UINT i = 0; i < _countof(shortcuts); i++)
    {
        if (FAILED(SHGetFolderPathW(NULL, shortcuts[i] | CSIDL_FLAG_DONT_VERIFY, NULL, SHGFP_TYPE_CURRENT, base)) || !base[0])
            continue;
        for (SIZE_T j = 0; j < m_Names.GetCount(); j++)
            if (!m_Names[j].IsEmpty())
                AddFile(CStringW(base) + L"\\" + m_Names[j] + L".lnk", CItem::SHORTCUT);
    }
    AddPlaced();
    for (SIZE_T j = 0; j < m_Names.GetCount(); j++)
    {
        for (UINT info = 0; info < 3 && !m_Names[j].IsEmpty(); info++)
        {
            REGSAM sam;
            HKEY hRoot = RootOf(info, sam);
            if (m_Publisher.IsEmpty() || !Same(m_Names[j], m_Publisher))
                AddKey(hRoot, sam, CStringW(L"Software\\") + m_Names[j]);
            if (!m_Publisher.IsEmpty())
                AddKey(hRoot, sam, CStringW(L"Software\\") + m_Publisher + L"\\" + m_Names[j]);
        }
    }
}

/***** cleaning up *****/

/* Saves the key to My Documents\Removed programs first. FALSE: not saved, so it has to stay */
static BOOL
SaveKey(HWND hwnd, const CStringW &Title, HKEY hRoot, const CStringW &Path)
{
    WCHAR file[MAX_PATH], exe[MAX_PATH], name[64];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PERSONAL | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, file)))
        return FALSE;
    PathAppendW(file, L"Removed programs");
    CreateDirectoryW(file, NULL);
    lstrcpynW(name, Title, _countof(name) - 8);
    PathCleanupSpec(NULL, name);
    CStringW base = CStringW(file) + L"\\" + name, target;
    INT i = 1;
    do
        target.Format(L"%s (%d).reg", base.GetString(), i++);
    while (PathFileExistsW(target) && i < 1000);

    GetWindowsDirectoryW(exe, _countof(exe));
    PathAppendW(exe, L"regedit.exe");
    CStringW line;
    line.Format(L"\"%s\" /e \"%s\" \"%s\\%s\"", exe, target.GetString(),
                hRoot == HKEY_CURRENT_USER ? L"HKEY_CURRENT_USER" : L"HKEY_LOCAL_MACHINE", Path.GetString());
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    BOOL started = CreateProcessW(exe, line.GetBuffer(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    line.ReleaseBuffer();
    if (!started)
        return FALSE;
    CloseHandle(pi.hThread);
    WaitAndPump(pi.hProcess);
    CloseHandle(pi.hProcess);
    WIN32_FILE_ATTRIBUTE_DATA data;
    /* more than its first line and the name of the key */
    return GetFileAttributesExW(target, GetFileExInfoStandard, &data) && data.nFileSizeLow > 60;
}

void
CLeftovers::Remove(HWND hwnd, const CItem &Item, CStringW &Failed)
{
    BOOL good;
    if (Item.Kind == CItem::REGISTRY)
    {
        CStringW parent = Item.Path.Left(Item.Path.ReverseFind(L'\\')), child = Item.Path.Mid(parent.GetLength() + 1);
        HKEY hParent = NULL;
        good = SaveKey(hwnd, m_Title, Item.hRoot, Item.Path) &&
               !RegOpenKeyExW(Item.hRoot, parent, 0, KEY_READ | KEY_WRITE | Item.Sam, &hParent) && !SHDeleteKeyW(hParent, child);
        if (hParent)
            RegCloseKey(hParent);
    }
    else
    {
        WCHAR from[MAX_PATH + 1] = L"";
        if (Item.Path.GetLength() >= MAX_PATH)
            return;
        lstrcpynW(from, Item.Path, MAX_PATH);
        from[Item.Path.GetLength() + 1] = 0;
        /* asks by itself where there is no Recycle Bin */
        SHFILEOPSTRUCTW op = { hwnd, FO_DELETE, from, NULL, FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING };
        SHFileOperationW(&op);
        good = GetFileAttributesW(Item.Path) == INVALID_FILE_ATTRIBUTES;
        /* the maker's folder, if that was the last thing in it */
        if (good && !m_Publisher.IsEmpty())
        {
            CStringW parent = Item.Path.Left(Item.Path.ReverseFind(L'\\'));
            if (Same(PathFindFileNameW(parent), m_Publisher) && RemoveDirectoryW(parent))
                SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW, parent, NULL);
        }
    }
    if (!good)
        Failed += L"\n" + Item.Path;
}

INT_PTR CALLBACK
CLeftovers::DialogProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    CLeftovers *This = (CLeftovers *)GetWindowLongPtrW(hwnd, DWLP_USER);
    HWND hwndList = GetDlgItem(hwnd, IDC_LEFT_LIST);
    switch (Message)
    {
        case WM_INITDIALOG:
        {
            This = (CLeftovers *)lParam;
            SetWindowLongPtrW(hwnd, DWLP_USER, lParam);
            CStringW text;
            text.Format(IDS_LEFT_TEXT, This->m_Title.GetString());
            SetDlgItemTextW(hwnd, IDC_LEFT_TEXT, text);
            ListView_SetExtendedListViewStyle(hwndList, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_INFOTIP);
            RECT rc;
            GetClientRect(hwndList, &rc);
            INT width = rc.right - GetSystemMetrics(SM_CXVSCROLL);
            for (INT i = 0; i < 3; i++)
            {
                CStringW title(MAKEINTRESOURCEW(IDS_LEFT_WHAT + i));
                LVCOLUMNW column = { LVCF_TEXT | LVCF_WIDTH | LVCF_FMT };
                column.fmt = i == 2 ? LVCFMT_RIGHT : LVCFMT_LEFT;
                column.cx = i == 0 ? width * 28 / 100 : i == 1 ? width * 57 / 100 : width * 15 / 100;
                column.pszText = const_cast<LPWSTR>(title.GetString());
                ListView_InsertColumn(hwndList, i, &column);
            }
            for (SIZE_T i = 0; i < This->m_Items.GetCount(); i++)
            {
                const CItem &item = This->m_Items[i];
                CStringW kind(MAKEINTRESOURCEW(IDS_LEFT_PROGRAM + item.Kind)), path = item.Path;
                if (item.Kind == CItem::REGISTRY)
                    path = (item.hRoot == HKEY_CURRENT_USER ? L"HKCU\\" : L"HKLM\\") + path;
                LVITEMW row = { LVIF_TEXT | LVIF_PARAM, (INT)i };
                row.pszText = const_cast<LPWSTR>(kind.GetString());
                row.lParam = i;
                INT at = ListView_InsertItem(hwndList, &row);
                ListView_SetItemText(hwndList, at, 1, const_cast<LPWSTR>(path.GetString()));
                if (item.Kind == CItem::PROGRAM || item.Kind == CItem::SETTINGS)
                {
                    WCHAR size[32];
                    StrFormatByteSizeW(item.Size, size, _countof(size));
                    ListView_SetItemText(hwndList, at, 2, size);
                }
                ListView_SetCheckState(hwndList, at, item.Kind == CItem::PROGRAM || item.Kind == CItem::SHORTCUT);
            }
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK)
            {
                CStringW failed;
                EnableWindow(GetDlgItem(hwnd, IDOK), FALSE);
                HCURSOR hOld = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
                for (INT i = 0; i < ListView_GetItemCount(hwndList); i++)
                {
                    if (ListView_GetCheckState(hwndList, i))
                        This->Remove(hwnd, This->m_Items[i], failed);
                }
                SetCursor(hOld);
                if (!failed.IsEmpty())
                {
                    CStringW text(MAKEINTRESOURCEW(IDS_LEFT_FAILED));
                    MessageBoxW(hwnd, text + failed, This->m_Title, MB_OK | MB_ICONINFORMATION);
                }
                EndDialog(hwnd, IDOK);
            }
            else if (LOWORD(wParam) == IDCANCEL)
                EndDialog(hwnd, IDCANCEL);
            return TRUE;
    }
    return FALSE;
}

void
CLeftovers::Offer(HWND hwndOwner)
{
    if (!ReadOthers())
        return;         /* the user said no to the uninstaller */
    Search();
    if (m_Items.GetCount())
        DialogBoxParamW(hInst, MAKEINTRESOURCEW(IDD_LEFTOVERS), hwndOwner, DialogProc, (LPARAM)this);
}
