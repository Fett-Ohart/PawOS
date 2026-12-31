/*
 * PROJECT:     PawOS Games folder
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keeps the Games folder up to date, game saves out of My Documents and a list of what installers placed
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * pawshelf.exe         starts with the user's session and sleeps until something is installed or removed
 * pawshelf.exe /once   does its work one time and ends
 */

#include "pawshelf.h"

/* An installer changes many things. Wait until it has been quiet for so long */
#define QUIET_MS    5000
#define LOOK_AGAIN_MS       15000
#define LOOK_AGAIN_TIMES    8

struct Watch
{
    HKEY hKey;          /* one of the two, or neither: then somebody else sets the event */
    HANDLE hChange;
    HANDLE hEvent;
};

static std::vector<Watch> s_Watches;

static void Arm(const Watch &watch)
{
    if (watch.hKey)
        RegNotifyChangeKeyValue(watch.hKey, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, watch.hEvent, TRUE);
    else if (watch.hChange)
        FindNextChangeNotification(watch.hChange);
}

static void WatchKey(HKEY root, LPCWSTR key, REGSAM view)
{
    Watch watch = { NULL, NULL, NULL };
    if (RegOpenKeyExW(root, key, 0, KEY_NOTIFY | view, &watch.hKey) != ERROR_SUCCESS)
        return;
    watch.hEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    Arm(watch);
    s_Watches.push_back(watch);
}

static void WatchFolder(const Text &folder, BOOL deep, DWORD what)
{
    Watch watch = { NULL, NULL, NULL };
    watch.hChange = FindFirstChangeNotificationW(folder.c_str(), deep, what);
    if (watch.hChange == INVALID_HANDLE_VALUE)
        return;
    watch.hEvent = watch.hChange;
    s_Watches.push_back(watch);
}

/* From this one on */
static void StopWatching(size_t from)
{
    for (size_t i = from; i < s_Watches.size(); i++)
    {
        if (s_Watches[i].hKey)
        {
            RegCloseKey(s_Watches[i].hKey);
            CloseHandle(s_Watches[i].hEvent);
        }
        else if (s_Watches[i].hChange)
        {
            FindCloseChangeNotification(s_Watches[i].hChange);
        }
    }
    s_Watches.resize(from);
}

/* False if nothing happened for that long */
static bool WaitForChange(DWORD ms)
{
    HANDLE handles[MAXIMUM_WAIT_OBJECTS - 1];
    DWORD count = 0;
    for (; count < s_Watches.size() && count < _countof(handles); count++)
        handles[count] = s_Watches[count].hEvent;
    for (;;)
    {
        DWORD wait = MsgWaitForMultipleObjects(count, handles, FALSE, ms, QS_ALLINPUT);
        if (wait < WAIT_OBJECT_0 + count)
        {
            Arm(s_Watches[wait - WAIT_OBJECT_0]);
            return true;
        }
        if (wait != WAIT_OBJECT_0 + count)
        {
            if (wait == WAIT_FAILED)
                Sleep(QUIET_MS);
            return false;
        }
        /* COM's own window needs answers, above all when the user logs off */
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR cmdLine, int)
{
    bool once = StrStrIW(cmdLine, L"/once") != NULL;
    HANDLE hMutex = CreateMutexW(NULL, TRUE, L"Local\\PawShelfRunning");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS && !once)
        return 0;

    /* First, before a game can start */
    bool rules = LoadRules();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    HANDLE hInstallers = once ? NULL : WatchInstallers();

    /* so that there is something to watch */
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, TIDY_KEY, 0, NULL, 0, KEY_QUERY_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
        RegCloseKey(hKey);

    bool lookAgain = false;
    if (once)
    {
        SyncShelves(&lookAgain);
        return rules ? 0 : 1;
    }

    for (INT tries = 0;;)
    {
        /* Watch first and look then, so that nothing slips through in between */
        static const WCHAR installed[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
        WatchKey(HKEY_LOCAL_MACHINE, installed, KEY_WOW64_64KEY);
        WatchKey(HKEY_LOCAL_MACHINE, installed, KEY_WOW64_32KEY);
        WatchKey(HKEY_CURRENT_USER, installed, 0);
        WatchKey(HKEY_CURRENT_USER, TIDY_KEY, 0);
        if (hInstallers)
        {
            Watch watch = { NULL, NULL, hInstallers };
            s_Watches.push_back(watch);
        }
        Texts shops = ShopFolders();
        for (size_t i = 0; i < shops.size(); i++)
            WatchFolder(shops[i], FALSE, FILE_NOTIFY_CHANGE_FILE_NAME);
        /* A game makes its folder of saves when it is played for the first time */
        size_t others = s_Watches.size();
        WatchFolder(KnownFolder(FOLDERID_SavedGames), TRUE, FILE_NOTIFY_CHANGE_DIR_NAME);

        LoadRules();
        lookAgain = false;
        bool complete = SyncShelves(&lookAgain);
        SyncPlaced();
        if (complete && s_Watches.size() > others)
            StopWatching(others);

        /* An uninstaller may still be at work: look again a few times, then only when something happens */
        if (lookAgain && tries < LOOK_AGAIN_TIMES)
        {
            tries++;
            WaitForChange(LOOK_AGAIN_MS);
        }
        else
        {
            while (!WaitForChange(INFINITE))
                ;
            tries = 0;
        }
        while (WaitForChange(QUIET_MS))
            ;
        StopWatching(0);
    }
}
