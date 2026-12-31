/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Packs: programs and folders that open together, each where it was
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A pack remembers what a program was started with, and all tabs of a folder window. What is open already is only put back
 * into its place, so opening a pack twice doesn't open everything twice.
 */

#include "precomp.h"
#include <algorithm>
#include <string>
#include <vector>
using std::min;
using std::max;
#include <reactos/pawkit.h>
#include <reactos/pawtabcmd.h>
#include "pack.h"

/* newer than the Windows version these headers are set to */
extern "C" WINBASEAPI BOOL WINAPI QueryFullProcessImageNameW(HANDLE, DWORD, LPWSTR, PDWORD);

#define STEP_MS         250
#define SIBLING_MS      10000   /* a second window of the same program waits this long for the first one */
#define PLACE_MS        60000

typedef std::vector<std::wstring> CStrings;

struct CPlace
{
    RECT Rc, Work;          /* where it was, and the work area of that screen */
    INT Show;               /* SW_SHOWNORMAL, SW_SHOWMAXIMIZED or SW_SHOWMINIMIZED */
    DWORD Active;           /* the tab in front */
};

struct CPackItem
{
    std::wstring Exe, Args, Dir, Title;
    CStrings Tabs;          /* a folder window has these, and nothing in Args */
    CPlace Place;
    HWND hwnd;
    BOOL Launched, Seen, Done, Failed;
    DWORD At;
    CPackItem() : hwnd(NULL), Launched(FALSE), Seen(FALSE), Done(FALSE), Failed(FALSE), At(0) { ZeroMemory(&Place, sizeof(Place)); }
};

typedef std::vector<CPackItem> CPack;

static const WCHAR s_szKey[] = L"Software\\Rune Paw\\PawOS\\Kit\\Packs";

static std::wstring Str(UINT id)
{
    WCHAR text[256] = L"";
    LoadStringW(g_hInstance, id, text, _countof(text));
    return text;
}

static std::wstring Str(UINT id, LPCWSTR with)
{
    WCHAR text[1200];
    StringCchPrintfW(text, _countof(text), Str(id).c_str(), with);
    return text;
}

static BOOL Same(const std::wstring &a, const std::wstring &b)
{
    return !lstrcmpiW(a.c_str(), b.c_str());
}

/***** what is open *****/

/* A string of another process, which starts out as a UNICODE_STRING at this address */
static std::wstring ReadString(HANDLE hProcess, ULONG_PTR address)
{
    struct { USHORT Length, MaximumLength; ULONG_PTR Buffer; } str;
    SIZE_T done;
    if (!ReadProcessMemory(hProcess, (LPCVOID)address, &str, sizeof(str), &done) || !str.Buffer || str.Length < sizeof(WCHAR))
        return L"";
    std::wstring text(str.Length / sizeof(WCHAR), 0);
    if (!ReadProcessMemory(hProcess, (LPCVOID)str.Buffer, &text[0], text.size() * sizeof(WCHAR), &done))
        return L"";
    return text.c_str();
}

/* The command line and the folder a program was started with */
static void ReadStart(HANDLE hProcess, std::wstring &commandLine, std::wstring &dir)
{
    typedef LONG (NTAPI *PFNQUERY)(HANDLE, INT, PVOID, ULONG, PULONG);
    struct { ULONG_PTR Reserved, Peb, Rest[4]; } info;
#ifdef _WIN64
    enum { PARAMETERS = 0x20, DIRECTORY = 0x38, COMMANDLINE = 0x70 };
#else
    enum { PARAMETERS = 0x10, DIRECTORY = 0x24, COMMANDLINE = 0x40 };
#endif
    PFNQUERY query = (PFNQUERY)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    ULONG_PTR parameters;
    SIZE_T done;
    if (!query || query(hProcess, 0, &info, sizeof(info), NULL) < 0 || !info.Peb ||
        !ReadProcessMemory(hProcess, (LPCVOID)(info.Peb + PARAMETERS), &parameters, sizeof(parameters), &done) || !parameters)
    {
        return;
    }
    commandLine = ReadString(hProcess, parameters + COMMANDLINE);
    dir = ReadString(hProcess, parameters + DIRECTORY);
}

/* The command line without the program's own name */
static std::wstring OnlyArgs(const std::wstring &commandLine, const std::wstring &exe)
{
    LPCWSTR args = commandLine.c_str();
    if (!StrCmpNIW(args, exe.c_str(), (INT)exe.size()))
        args += exe.size();             /* not in quotes, but maybe with spaces */
    else
        args = PathGetArgsW(args);
    while (*args == L' ')
        args++;
    return args;
}

/* A folder window answers here with its tabs */
static LRESULT CALLBACK AnswerProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_COPYDATA)
    {
        const COPYDATASTRUCT *data = (const COPYDATASTRUCT *)lParam;
        CPackItem *item = (CPackItem *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        LPCWSTR text = (LPCWSTR)data->lpData;
        SIZE_T length = data->cbData / sizeof(WCHAR);
        if (data->dwData != PAWTAB_LIST || !item || length < 4 || text[length - 1] || text[length - 2])
            return FALSE;
        CopyMemory(&item->Place.Active, text, sizeof(DWORD));
        for (LPCWSTR p = text + 2; *p; p += lstrlenW(p) + 1)
            item->Tabs.push_back(p);
        return TRUE;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void ReadTabs(HWND hwnd, CPackItem &item)
{
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = AnswerProc;
    wc.hInstance = g_hInstance;
    wc.lpszClassName = L"PawKitPack";
    RegisterClassExW(&wc);
    HWND hwndAnswer = CreateWindowExW(0, wc.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, g_hInstance, NULL);
    COPYDATASTRUCT data = { PAWTAB_ASK, 0, NULL };
    DWORD_PTR result;
    SetWindowLongPtrW(hwndAnswer, GWLP_USERDATA, (LONG_PTR)&item);
    SendMessageTimeoutW(hwnd, WM_COPYDATA, (WPARAM)hwndAnswer, (LPARAM)&data, SMTO_NORMAL, 2000, &result);
    DestroyWindow(hwndAnswer);
}

static BOOL IsProgramWindow(HWND hwnd)
{
    return IsWindowVisible(hwnd) && (GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION &&
           !(GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) && !GetWindow(hwnd, GW_OWNER) && GetWindowTextLengthW(hwnd);
}

static BOOL IsFolderWindow(HWND hwnd)
{
    WCHAR name[32];
    return GetClassNameW(hwnd, name, _countof(name)) && !lstrcmpiW(name, PAWTAB_WINDOW_CLASS);
}

static RECT WorkOf(HMONITOR hMonitor)
{
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(hMonitor, &mi);
    return mi.rcWork;
}

static BOOL ReadExe(HWND hwnd, CPackItem &item, BOOL all)
{
    WCHAR text[MAX_PATH * 2];
    DWORD pid = 0, size = _countof(text);
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId())
        return FALSE;
    HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hProcess)
        return FALSE;
    BOOL good = QueryFullProcessImageNameW(hProcess, 0, text, &size);
    if (good)
    {
        item.Exe = text;
        if (all)
        {
            std::wstring commandLine;
            ReadStart(hProcess, commandLine, item.Dir);
            item.Args = OnlyArgs(commandLine, item.Exe);
        }
    }
    CloseHandle(hProcess);
    return good && !Same(PathFindFileNameW(text), PAWPEEK_EXE);
}

static BOOL ReadWindow(HWND hwnd, CPackItem &item)
{
    WCHAR title[256];
    if (!IsProgramWindow(hwnd) || !ReadExe(hwnd, item, TRUE))
        return FALSE;
    item.hwnd = hwnd;
    GetWindowTextW(hwnd, title, _countof(title));
    item.Title = title;
    if (IsFolderWindow(hwnd))
    {
        ReadTabs(hwnd, item);
        if (item.Tabs.empty())
            return FALSE;
        item.Args.clear();
        item.Dir.clear();
    }

    WINDOWPLACEMENT wp = { sizeof(wp) };
    GetWindowPlacement(hwnd, &wp);
    item.Place.Work = WorkOf(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
    item.Place.Show = IsIconic(hwnd) ? SW_SHOWMINIMIZED : IsZoomed(hwnd) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    if (item.Place.Show == SW_SHOWNORMAL)
        GetWindowRect(hwnd, &item.Place.Rc);        /* a window that snapped to an edge has another one in its placement */
    else
        item.Place.Rc = wp.rcNormalPosition;
    return TRUE;
}

struct CCollected
{
    CPack Pack;
    std::vector<DWORD> Processes;
};

static BOOL CALLBACK Collect(HWND hwnd, LPARAM lParam)
{
    CCollected *all = (CCollected *)lParam;
    CPackItem item;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    /* one program with several windows starts once. Folders are all one program */
    BOOL twice = std::find(all->Processes.begin(), all->Processes.end(), pid) != all->Processes.end();
    if ((!twice || IsFolderWindow(hwnd)) && ReadWindow(hwnd, item))
    {
        all->Pack.push_back(item);
        if (item.Tabs.empty())
            all->Processes.push_back(pid);
    }
    return TRUE;
}

/* The window in front comes last, so it is in front again when the pack opens */
static CPack ReadOpen()
{
    CCollected all;
    EnumWindows(Collect, (LPARAM)&all);
    std::reverse(all.Pack.begin(), all.Pack.end());
    return all.Pack;
}

/***** keeping them *****/

static std::wstring KeyOf(LPCWSTR name)
{
    return std::wstring(s_szKey) + L"\\" + name;
}

static BOOL WriteText(LPCWSTR key, LPCWSTR value, const std::wstring &text)
{
    return SHSetValueW(HKEY_CURRENT_USER, key, value, REG_SZ, text.c_str(), (DWORD)((text.size() + 1) * sizeof(WCHAR))) == ERROR_SUCCESS;
}

/* Any length. Always ends with two zeros */
static std::vector<WCHAR> ReadText(LPCWSTR key, LPCWSTR value)
{
    DWORD size = 0, type;
    std::vector<WCHAR> text(2, 0);
    if (SHGetValueW(HKEY_CURRENT_USER, key, value, &type, NULL, &size) == ERROR_SUCCESS && (type == REG_SZ || type == REG_MULTI_SZ))
    {
        text.assign(size / sizeof(WCHAR) + 2, 0);
        if (SHGetValueW(HKEY_CURRENT_USER, key, value, &type, &text[0], &size) != ERROR_SUCCESS)
            text.assign(2, 0);
    }
    return text;
}

static BOOL WritePack(LPCWSTR name, const CPack &pack)
{
    BOOL good = TRUE;
    SHDeleteKeyW(HKEY_CURRENT_USER, KeyOf(name).c_str());
    for (size_t i = 0; i < pack.size() && good; i++)
    {
        WCHAR number[16];
        const CPackItem &item = pack[i];
        StringCchPrintfW(number, _countof(number), L"\\%03u", (UINT)i);
        std::wstring key = KeyOf(name) + number, tabs;
        for (size_t j = 0; j < item.Tabs.size(); j++)
            tabs += item.Tabs[j] + std::wstring(1, 0);
        tabs += std::wstring(1, 0);
        good = WriteText(key.c_str(), L"Exe", item.Exe) && WriteText(key.c_str(), L"Args", item.Args) &&
               WriteText(key.c_str(), L"Dir", item.Dir) && WriteText(key.c_str(), L"Title", item.Title) &&
               SHSetValueW(HKEY_CURRENT_USER, key.c_str(), L"Place", REG_BINARY, &item.Place, sizeof(item.Place)) == ERROR_SUCCESS &&
               (item.Tabs.empty() || SHSetValueW(HKEY_CURRENT_USER, key.c_str(), L"Tabs", REG_MULTI_SZ, tabs.c_str(),
                                                 (DWORD)(tabs.size() * sizeof(WCHAR))) == ERROR_SUCCESS);
    }
    return good;
}

static CPack ReadPack(LPCWSTR name)
{
    CPack pack;
    HKEY hKey;
    WCHAR sub[16];
    if (!*name || RegOpenKeyExW(HKEY_CURRENT_USER, KeyOf(name).c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return pack;
    for (DWORD i = 0, size = _countof(sub); RegEnumKeyExW(hKey, i, sub, &size, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
         i++, size = _countof(sub))
    {
        CPackItem item;
        std::wstring key = KeyOf(name) + L"\\" + sub;
        DWORD type, cb = sizeof(item.Place);
        item.Exe = &ReadText(key.c_str(), L"Exe")[0];
        item.Args = &ReadText(key.c_str(), L"Args")[0];
        item.Dir = &ReadText(key.c_str(), L"Dir")[0];
        item.Title = &ReadText(key.c_str(), L"Title")[0];
        std::vector<WCHAR> tabs = ReadText(key.c_str(), L"Tabs");
        for (LPCWSTR p = &tabs[0]; *p; p += lstrlenW(p) + 1)
            item.Tabs.push_back(p);
        if (SHGetValueW(HKEY_CURRENT_USER, key.c_str(), L"Place", &type, &item.Place, &cb) != ERROR_SUCCESS || cb != sizeof(item.Place))
            ZeroMemory(&item.Place, sizeof(item.Place));
        if (!item.Exe.empty())
            pack.push_back(item);
    }
    RegCloseKey(hKey);
    return pack;
}

BOOL Pack_Get(DWORD index, LPWSTR name, DWORD *count)
{
    HKEY hKey, hSub;
    DWORD size = MAX_PACKNAME;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, s_szKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    BOOL good = RegEnumKeyExW(hKey, index, name, &size, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
    *count = 0;
    if (good && RegOpenKeyExW(hKey, name, 0, KEY_READ, &hSub) == ERROR_SUCCESS)
    {
        RegQueryInfoKeyW(hSub, NULL, NULL, NULL, count, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        RegCloseKey(hSub);
    }
    RegCloseKey(hKey);
    return good;
}

/***** opening one *****/

static BOOL Launch(CPackItem &item)
{
    SHELLEXECUTEINFOW info = { sizeof(info) };
    std::wstring args = item.Tabs.empty() ? item.Args : L"\"" + item.Tabs[0] + L"\"";
    info.fMask = SEE_MASK_FLAG_NO_UI;
    info.lpFile = item.Exe.c_str();
    info.lpParameters = args.c_str();
    info.lpDirectory = !item.Dir.empty() && PathIsDirectoryW(item.Dir.c_str()) ? item.Dir.c_str() : NULL;
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info);
}

/* On another screen than back then, everything keeps its share of it */
static RECT Fit(const CPlace &place)
{
    RECT work = WorkOf(MonitorFromRect(&place.Work, MONITOR_DEFAULTTOPRIMARY)), rc = place.Rc;
    INT w = place.Work.right - place.Work.left, h = place.Work.bottom - place.Work.top;
    if (EqualRect(&work, &place.Work) || w <= 0 || h <= 0)
        return rc;
    INT cx = work.right - work.left, cy = work.bottom - work.top;
    rc.left = work.left + MulDiv(place.Rc.left - place.Work.left, cx, w);
    rc.right = work.left + MulDiv(place.Rc.right - place.Work.left, cx, w);
    rc.top = work.top + MulDiv(place.Rc.top - place.Work.top, cy, h);
    rc.bottom = work.top + MulDiv(place.Rc.bottom - place.Work.top, cy, h);
    return rc;
}

static void Put(HWND hwnd, const CPlace &place)
{
    DWORD_PTR result;
    RECT rc = Fit(place);
    if (IsRectEmpty(&rc) || (IsIconic(hwnd) && place.Show == SW_SHOWMINIMIZED) || (IsZoomed(hwnd) && place.Show == SW_SHOWMAXIMIZED))
        return;
    /* the calls below wait for the other program, so only when it answers. Many are busy for a while after the start */
    if (!SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_NORMAL, 15000, &result))
        return;
    if (place.Show != SW_SHOWNORMAL)
    {
        WINDOWPLACEMENT wp = { sizeof(wp) };
        GetWindowPlacement(hwnd, &wp);
        wp.flags = 0;
        wp.showCmd = place.Show == SW_SHOWMAXIMIZED ? SW_SHOWMAXIMIZED : SW_SHOWMINNOACTIVE;
        wp.rcNormalPosition = rc;
        SetWindowPlacement(hwnd, &wp);
        return;
    }
    if (IsIconic(hwnd) || IsZoomed(hwnd))
        ShowWindow(hwnd, SW_RESTORE);
    if (IsZoomed(hwnd))
        ShowWindow(hwnd, SW_RESTORE);       /* it was minimized from its full size */
    SetWindowPos(hwnd, HWND_TOP, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOACTIVATE | (GetWindowLongW(hwnd, GWL_STYLE) & WS_THICKFRAME ? 0 : SWP_NOSIZE));
}

static void SendTabs(HWND hwnd, const CPackItem &item)
{
    if (item.Tabs.size() < 2)
        return;
    std::wstring text((LPCWSTR)&item.Place.Active, sizeof(DWORD) / sizeof(WCHAR));
    for (size_t i = 0; i < item.Tabs.size(); i++)
        text += item.Tabs[i] + std::wstring(1, 0);
    text += std::wstring(1, 0);
    COPYDATASTRUCT data = { PAWTAB_LIST, (DWORD)(text.size() * sizeof(WCHAR)), &text[0] };
    DWORD_PTR result;
    SendMessageTimeoutW(hwnd, WM_COPYDATA, 0, (LPARAM)&data, SMTO_NORMAL, 10000, &result);
}

static BOOL SameTabs(const CStrings &a, const CStrings &b)
{
    if (a.size() != b.size())
        return FALSE;
    for (size_t i = 0; i < a.size(); i++)
    {
        if (!Same(a[i], b[i]))
            return FALSE;
    }
    return TRUE;
}

static BOOL CALLBACK ListWindows(HWND hwnd, LPARAM lParam)
{
    if (IsProgramWindow(hwnd))
        ((std::vector<HWND> *)lParam)->push_back(hwnd);
    return TRUE;
}

static void Open(CPack &pack)
{
    CPack open = ReadOpen();
    std::vector<HWND> known;
    EnumWindows(ListWindows, (LPARAM)&known);

    for (size_t i = 0; i < pack.size(); i++)
    {
        for (size_t j = 0; j < open.size() && !pack[i].Done; j++)
        {
            if (!open[j].Done && Same(pack[i].Exe, open[j].Exe) && Same(pack[i].Args, open[j].Args) && SameTabs(pack[i].Tabs, open[j].Tabs))
            {
                open[j].Done = pack[i].Done = TRUE;
                pack[i].hwnd = open[j].hwnd;
                Put(open[j].hwnd, pack[i].Place);
            }
        }
    }

    for (;;)
    {
        BOOL waiting = FALSE;
        DWORD now = GetTickCount();
        for (size_t i = 0; i < pack.size(); i++)
        {
            CPackItem &item = pack[i];
            if (item.Done)
                continue;
            if (!item.Launched)
            {
                /* one at a time, or their windows can't be told apart */
                BOOL first = TRUE;
                for (size_t j = 0; j < i; j++)
                    first = first && (pack[j].Done || !Same(pack[j].Exe, item.Exe) || (pack[j].Launched && now - pack[j].At > SIBLING_MS));
                if (first)
                {
                    item.Launched = TRUE;
                    item.At = now;
                    item.Done = item.Failed = !Launch(item);
                }
            }
            else if (now - item.At > PLACE_MS)
                item.Done = TRUE;       /* open, or it only woke up another window */
            waiting = waiting || !item.Done;
        }
        if (!waiting)
            break;
        Sleep(STEP_MS);

        std::vector<HWND> windows;
        EnumWindows(ListWindows, (LPARAM)&windows);
        for (size_t w = 0; w < windows.size(); w++)
        {
            CPackItem found;
            if (std::find(known.begin(), known.end(), windows[w]) != known.end() || !ReadExe(windows[w], found, FALSE))
                continue;
            for (size_t i = 0; i < pack.size(); i++)
            {
                CPackItem &item = pack[i];
                if (item.Done || !item.Launched || !Same(item.Exe, found.Exe) || (!item.Tabs.empty()) != IsFolderWindow(windows[w]))
                    continue;
                /* the second time it is seen, so it has had a moment to find its own place */
                if (item.Seen && item.hwnd == windows[w])
                {
                    SendTabs(windows[w], item);
                    Put(windows[w], item.Place);
                    item.Done = TRUE;
                    known.push_back(windows[w]);
                }
                item.Seen = TRUE;
                item.hwnd = windows[w];
                break;
            }
        }
    }

    /* the order they lay in, and the last one gets the keyboard */
    HWND front = NULL;
    for (size_t i = 0; i < pack.size(); i++)
    {
        if (!IsWindow(pack[i].hwnd) || pack[i].Place.Show == SW_SHOWMINIMIZED)
            continue;
        front = pack[i].hwnd;
        SetWindowPos(front, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (front)
        SetForegroundWindow(front);
}

static DWORD WINAPI OpenThread(LPVOID param)
{
    LPWSTR name = (LPWSTR)param;
    std::wstring failed;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    CPack pack = ReadPack(name);
    if (pack.empty())
        MessageBoxW(NULL, Str(IDS_PACK_GONE, name).c_str(), Str(IDS_PACK_TITLE).c_str(), MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    else
        Open(pack);
    for (size_t i = 0; i < pack.size(); i++)
    {
        if (pack[i].Failed)
            failed += pack[i].Title + L"\n";
    }
    if (!failed.empty())
        MessageBoxW(NULL, Str(IDS_PACK_FAILED, failed.c_str()).c_str(), name, MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
    CoUninitialize();
    LocalFree(name);
    return 0;
}

void Pack_Open(LPCWSTR name)
{
    DWORD id;
    LPWSTR copy = StrDupW(name);
    HANDLE hThread = copy ? CreateThread(NULL, 0, OpenThread, copy, 0, &id) : NULL;
    if (hThread)
        CloseHandle(hThread);
    else
        LocalFree(copy);
}

/***** the windows *****/

static void AddColumn(HWND hwndList, INT index, UINT text, INT width)
{
    std::wstring title = text ? Str(text) : L"";
    LVCOLUMNW column = { LVCF_TEXT | LVCF_WIDTH };
    column.pszText = &title[0];
    column.cx = width;
    ListView_InsertColumn(hwndList, index, &column);
}

static INT AddItem(HWND hwndList, INT index, std::wstring name, std::wstring second)
{
    LVITEMW item = { LVIF_TEXT };
    item.iItem = index;
    item.pszText = &name[0];
    index = (INT)SendMessageW(hwndList, LVM_INSERTITEMW, 0, (LPARAM)&item);
    item.iSubItem = 1;
    item.pszText = &second[0];
    SendMessageW(hwndList, LVM_SETITEMTEXTW, index, (LPARAM)&item);
    return index;
}

static BOOL SavePack(HWND hwnd, CPack *open)
{
    WCHAR name[MAX_PACKNAME];
    HWND hwndList = GetDlgItem(hwnd, IDC_PACK_LIST);
    std::wstring title = Str(IDS_PACK_TITLE);
    CPack pack;
    GetDlgItemTextW(hwnd, IDC_PACK_NAME, name, _countof(name));
    StrTrimW(name, L" .");
    if (!name[0] || StrPBrkW(name, L"\\/:*?\"<>|"))
    {
        if (name[0])
            MessageBoxW(hwnd, Str(IDS_PACK_BADNAME).c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION);
        SetFocus(GetDlgItem(hwnd, IDC_PACK_NAME));
        return FALSE;
    }
    for (size_t i = 0; i < open->size(); i++)
    {
        if (ListView_GetCheckState(hwndList, (INT)i))
            pack.push_back((*open)[i]);
    }
    if (pack.empty())
        return FALSE;
    if (!ReadPack(name).empty() &&
        MessageBoxW(hwnd, Str(IDS_PACK_REPLACE, name).c_str(), title.c_str(), MB_YESNO | MB_ICONQUESTION) != IDYES)
    {
        return FALSE;
    }
    if (!WritePack(name, pack))
    {
        MessageBoxW(hwnd, Str(IDS_PACK_NOTSAVED).c_str(), title.c_str(), MB_OK | MB_ICONWARNING);
        return FALSE;
    }
    return TRUE;
}

static INT_PTR CALLBACK SaveProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    CPack *open = (CPack *)GetWindowLongPtrW(hwnd, DWLP_USER);
    if (message == WM_INITDIALOG)
    {
        HWND hwndList = GetDlgItem(hwnd, IDC_PACK_LIST);
        RECT rc;
        SetWindowLongPtrW(hwnd, DWLP_USER, lParam);
        open = (CPack *)lParam;
        ListView_SetExtendedListViewStyle(hwndList, LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES | LVS_EX_DOUBLEBUFFER);
        GetClientRect(hwndList, &rc);
        INT width = rc.right - GetSystemMetrics(SM_CXVSCROLL);
        AddColumn(hwndList, 0, IDS_PACK_PROGRAM, width / 2);
        AddColumn(hwndList, 1, IDS_PACK_OPENS, width - width / 2);
        for (size_t i = 0; i < open->size(); i++)
        {
            const CPackItem &item = (*open)[i];
            std::wstring what = item.Args;
            for (size_t j = 0; j < item.Tabs.size(); j++)
                what += (j ? L", " : L"") + item.Tabs[j];
            INT index = AddItem(hwndList, (INT)i, item.Title, what);
            ListView_SetCheckState(hwndList, index, TRUE);
        }
        SendDlgItemMessageW(hwnd, IDC_PACK_NAME, EM_LIMITTEXT, MAX_PACKNAME - 1, 0);
        SetDlgItemTextW(hwnd, IDC_PACK_NAME, Str(IDS_PACK_NAME).c_str());
        SendDlgItemMessageW(hwnd, IDC_PACK_NAME, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(hwnd, IDC_PACK_NAME));
        return FALSE;
    }
    if (message == WM_COMMAND && (LOWORD(wParam) == IDCANCEL || (LOWORD(wParam) == IDOK && open && SavePack(hwnd, open))))
    {
        EndDialog(hwnd, LOWORD(wParam));
        return TRUE;
    }
    return FALSE;
}

static BOOL PutOnDesktop(LPCWSTR name)
{
    WCHAR path[MAX_PATH], exe[MAX_PATH], args[MAX_PACKNAME + 16];
    IShellLinkW *link;
    IPersistFile *file;
    if (!SHGetSpecialFolderPathW(NULL, path, CSIDL_DESKTOPDIRECTORY, TRUE) || !PathAppendW(path, name) ||
        lstrlenW(path) > MAX_PATH - 5 || FAILED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void **)&link)))
    {
        return FALSE;
    }
    lstrcatW(path, L".lnk");
    GetModuleFileNameW(NULL, exe, _countof(exe));
    StringCchPrintfW(args, _countof(args), L"/pack %s", name);
    link->SetPath(exe);
    link->SetArguments(args);
    link->SetIconLocation(exe, 0);
    HRESULT hr = link->QueryInterface(IID_IPersistFile, (void **)&file);
    if (SUCCEEDED(hr))
    {
        hr = file->Save(path, TRUE);
        file->Release();
    }
    link->Release();
    if (SUCCEEDED(hr))
        SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, path, NULL);
    return SUCCEEDED(hr);
}

static BOOL Selected(HWND hwnd, LPWSTR name)
{
    HWND hwndList = GetDlgItem(hwnd, IDC_PACK_LIST);
    LVITEMW item = { 0 };
    INT index = ListView_GetNextItem(hwndList, -1, LVNI_SELECTED);
    item.pszText = name;
    item.cchTextMax = MAX_PACKNAME;
    name[0] = 0;
    return index >= 0 && SendMessageW(hwndList, LVM_GETITEMTEXTW, index, (LPARAM)&item) > 0;
}

static void Fill(HWND hwnd)
{
    HWND hwndList = GetDlgItem(hwnd, IDC_PACK_LIST);
    WCHAR name[MAX_PACKNAME], text[100];
    DWORD count;
    ListView_DeleteAllItems(hwndList);
    for (DWORD i = 0; Pack_Get(i, name, &count); i++)
    {
        StringCchPrintfW(text, _countof(text), Str(IDS_PACK_COUNT).c_str(), count);
        AddItem(hwndList, (INT)i, name, text);
    }
    ListView_SetItemState(hwndList, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

static void Enable(HWND hwnd)
{
    static const INT ids[] = { IDC_PACK_OPEN, IDC_PACK_DESK, IDC_PACK_DELETE };
    WCHAR name[MAX_PACKNAME];
    for (UINT i = 0; i < _countof(ids); i++)
        EnableWindow(GetDlgItem(hwnd, ids[i]), Selected(hwnd, name));
}

/* This thread began while Win, Shift and Z were down. If they were let go before the window was there, somebody else got to
 * hear of it, and here they would stay down */
static void ReleaseKeys()
{
    static const BYTE keys[] = { VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_LWIN, VK_RWIN, 'Z' };
    BYTE state[256];
    if (!GetKeyboardState(state))
        return;
    for (UINT i = 0; i < _countof(keys); i++)
    {
        if (!(GetAsyncKeyState(keys[i]) & 0x8000))
            state[keys[i]] &= ~0x80;
    }
    SetKeyboardState(state);
}

static INT_PTR CALLBACK PacksProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    WCHAR name[MAX_PACKNAME];
    switch (message)
    {
        case WM_INITDIALOG:
        {
            HWND hwndList = GetDlgItem(hwnd, IDC_PACK_LIST);
            RECT rc;
            ListView_SetExtendedListViewStyle(hwndList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            GetClientRect(hwndList, &rc);
            INT width = rc.right - GetSystemMetrics(SM_CXVSCROLL);
            AddColumn(hwndList, 0, 0, width * 6 / 10);
            AddColumn(hwndList, 1, 0, width * 4 / 10);
            Fill(hwnd);
            Enable(hwnd);
            SetForegroundWindow(hwnd);
            ReleaseKeys();
            if (!ListView_GetItemCount(hwndList))
                SendMessageW(hwnd, DM_SETDEFID, IDC_PACK_NEW, 0);       /* "Open" is off, and Enter would do nothing */
            SetFocus(GetDlgItem(hwnd, ListView_GetItemCount(hwndList) ? IDC_PACK_LIST : IDC_PACK_NEW));
            return FALSE;
        }

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->idFrom == IDC_PACK_LIST && ((NMHDR *)lParam)->code == LVN_ITEMCHANGED)
            {
                SetDlgItemTextW(hwnd, IDC_PACK_STATUS, L"");
                Enable(hwnd);
            }
            else if (((NMHDR *)lParam)->idFrom == IDC_PACK_LIST && ((NMHDR *)lParam)->code == NM_DBLCLK)
                PostMessageW(hwnd, WM_COMMAND, IDC_PACK_OPEN, 0);
            return FALSE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_PACK_OPEN:
                    if (Selected(hwnd, name))
                    {
                        EndDialog(hwnd, 0);
                        Pack_Open(name);
                    }
                    return TRUE;

                case IDC_PACK_NEW:
                {
                    CPack open = ReadOpen();
                    if (open.empty())
                        MessageBoxW(hwnd, Str(IDS_PACK_NOTHING).c_str(), Str(IDS_PACK_TITLE).c_str(), MB_OK | MB_ICONINFORMATION);
                    else if (DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_PACKSAVE), hwnd, SaveProc, (LPARAM)&open) == IDOK)
                    {
                        Fill(hwnd);
                        SendMessageW(hwnd, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(hwnd, IDC_PACK_LIST), TRUE);
                    }
                    Enable(hwnd);
                    return TRUE;
                }

                case IDC_PACK_DESK:
                    if (Selected(hwnd, name))
                        SetDlgItemTextW(hwnd, IDC_PACK_STATUS, Str(PutOnDesktop(name) ? IDS_PACK_ONDESK : IDS_PACK_NODESK).c_str());
                    return TRUE;

                case IDC_PACK_DELETE:
                    if (Selected(hwnd, name) &&
                        MessageBoxW(hwnd, Str(IDS_PACK_DELETE, name).c_str(), Str(IDS_PACK_TITLE).c_str(), MB_YESNO | MB_ICONQUESTION) == IDYES)
                    {
                        SHDeleteKeyW(HKEY_CURRENT_USER, KeyOf(name).c_str());
                        Fill(hwnd);
                        Enable(hwnd);
                    }
                    return TRUE;

                case IDCANCEL:
                    EndDialog(hwnd, 0);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

static LONG s_WindowOpen;

static DWORD WINAPI WindowThread(LPVOID)
{
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_PACKS), NULL, PacksProc, 0);
    CoUninitialize();
    InterlockedExchange(&s_WindowOpen, 0);
    return 0;
}

void Pack_Window()
{
    DWORD id;
    if (InterlockedExchange(&s_WindowOpen, 1))
        return;
    HANDLE hThread = CreateThread(NULL, 0, WindowThread, NULL, 0, &id);
    if (hThread)
        CloseHandle(hThread);
    else
        InterlockedExchange(&s_WindowOpen, 0);
}
