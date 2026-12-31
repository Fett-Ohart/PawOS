/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start: the window, the service, or one command
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * pawbackup                                the window
 * pawbackup /now [title]                   back up now
 * pawbackup /before "name"                 the same as a quick track, before something is installed, if that is switched on
 * pawbackup /list                          the days, into the log
 * pawbackup /setup X: [/lock [code]]       begin a backup on drive X. The code is shown in the console and never in the log.
 * pawbackup /use folder [code]             go on with one that is there
 * pawbackup /goback id [/newkeys [code]] [/stay]  go back to a day, and restart (or not)
 * pawbackup /get id path folder            one file or folder of a day on the backup disk
 * pawbackup /check                         read the whole backup disk
 * pawbackup /verify id folder              compare a folder with a day
 * pawbackup /delete id, /tidy, /service
 *
 * id can also be "first" or "last"
 */

#include "win.h"
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>

int Window_Run(HINSTANCE hInstance, int show);

static void Print(LPCWSTR format, ...)
{
    WCHAR line[1024];
    DWORD done;
    va_list args;
    va_start(args, format);
    StringCchVPrintfW(line, _countof(line) - 2, format, args);
    va_end(args);
    StringCchCatW(line, _countof(line), L"\r\n");
    /* cmd gives programs with windows no output of their own */
    static HANDLE out;
    if (!out)
    {
        out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!out || out == INVALID_HANDLE_VALUE)
            out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    }
    if (!WriteConsoleW(out, line, (DWORD)wcslen(line), &done, NULL))
    {
        char utf8[3072];
        int size = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), NULL, NULL);
        WriteFile(out, utf8, size ? size - 1 : 0, &done, NULL);
    }
}

static int CheckProgress(void *, uint64_t, uint64_t) { return 1; }

static PB_STATUS Verify(const char *id, LPCWSTR folder, JOB *job)
{
    PB_REPO *repo;
    PB_DAY day;
    UINT different = 0;
    PB_STATUS status = Plan_OpenDisk(&repo);
    if (status)
        return status;
    status = pb_day_read(repo, id, &day);
    if (!status)
    {
        status = CompareTree(repo, &day, folder, &different, job);
        Say(L"Compared %I64u files and folders of %S with %s: %u differences (%d)", job->Done, id, folder, different, status);
        Print(L"%u differences", different);
        if (!status && different)
            status = PB_DAMAGED;
        pb_day_free(&day);
    }
    pb_close(repo);
    return status;
}

/* One that was made before, or a new one */
static BOOL GetCode(LPCWSTR given, char code[PB_CODE_TEXT])
{
    char typed[100];
    if (!given)
        return pb_code_make(code);
    return WideCharToMultiByte(CP_ACP, 0, given, -1, typed, sizeof(typed), NULL, NULL) && pb_code_read(typed, code);
}

static PB_STATUS Command(int argc, LPWSTR *argv, JOB *job)
{
    LPCWSTR what = argv[1];
    LPCWSTR one = argc > 2 ? argv[2] : L"", two = argc > 3 ? argv[3] : L"";
    char id[40] = "", code[PB_CODE_TEXT];
    PB_STATUS status = PB_OK;
    BOOL ondisk;
    PB_REPO *repo;

    WideCharToMultiByte(CP_ACP, 0, one, -1, id, sizeof(id) - 1, NULL, NULL);
    /* for scripts */
    if (!_wcsicmp(one, L"first") || !_wcsicmp(one, L"last"))
    {
        TRACK *list;
        UINT count;
        if (!Plan_List(&list, &count) && count)
            StringCchCopyA(id, sizeof(id), list[!_wcsicmp(one, L"first") ? 0 : count - 1].Id);
        free(list);
    }
    if (!_wcsicmp(what, L"/now"))
    {
        status = Plan_BackUp(one[0] ? one : L"Made by hand", FALSE, job, &ondisk);
        if (!status)
            Print(ondisk ? L"Saved on this drive and on the backup disk." : L"Saved on this drive. No backup disk is plugged in.");
    }
    else if (!_wcsicmp(what, L"/before"))
    {
        WCHAR title[200];
        PLAN plan;
        Plan_Read(&plan);
        StringCchPrintfW(title, _countof(title), L"Before %s", one);
        if (plan.BeforeInstall)
            status = Tracks_Make(title, TRUE, id);
    }
    else if (!_wcsicmp(what, L"/list"))
    {
        TRACK *list;
        UINT count;
        status = Plan_List(&list, &count);
        for (UINT i = 0; !status && i < count; i++)
        {
            Print(L"%S  %-10s  %8lu files  %s", list[i].Id, list[i].Here ? list[i].OnDisk ? L"here+disk" : L"here" : L"disk", list[i].Files, list[i].Title);
            Say(L"%S  %-10s  %8lu files  %s", list[i].Id, list[i].Here ? list[i].OnDisk ? L"here+disk" : L"here" : L"disk", list[i].Files, list[i].Title);
        }
        free(list);
    }
    else if (!_wcsicmp(what, L"/setup") && one[0] && one[1] == L':')
    {
        BOOL lock = !_wcsicmp(two, L"/lock");
        if (lock && !GetCode(argc > 4 ? argv[4] : NULL, code))
            return PB_WRONG_KEY;
        status = Plan_CreateDisk(one[0], lock ? code : NULL);
        if (!status && lock)
            Print(L"Write this down, it opens the backup on any PC: %S", code);
    }
    else if (!_wcsicmp(what, L"/use"))
    {
        char typed[100] = "";
        WideCharToMultiByte(CP_ACP, 0, two, -1, typed, sizeof(typed) - 1, NULL, NULL);
        if (typed[0] && !pb_code_read(typed, code))
            return PB_WRONG_KEY;
        status = Plan_UseDisk(one, typed[0] ? code : NULL);
    }
    else if (!_wcsicmp(what, L"/goback"))
    {
        BOOL newkeys = FALSE, stay = FALSE;
        for (int i = 3; i < argc; i++)
        {
            if (!_wcsicmp(argv[i], L"/newkeys"))
            {
                newkeys = TRUE;
                if (!GetCode(i + 1 < argc && argv[i + 1][0] != L'/' ? argv[i + 1] : NULL, code))
                    return PB_WRONG_KEY;
            }
            stay |= !_wcsicmp(argv[i], L"/stay");
        }
        if (newkeys)
            Print(L"The new code. Write it down now, the old one stops working: %S", code);
        status = Plan_GoBack(id, newkeys ? code : NULL, job);
        if (!status && !stay)
            status = Plan_Restart();
    }
    else if (!_wcsicmp(what, L"/get") && argc > 4)
    {
        PB_DAY day;
        status = Plan_OpenDisk(&repo);
        if (status)
            return status;
        status = pb_day_read(repo, id, &day);
        if (!status)
        {
            status = PutBackOne(repo, &day, two, argv[4], job);
            pb_day_free(&day);
        }
        pb_close(repo);
    }
    else if (!_wcsicmp(what, L"/check"))
    {
        uint32_t bad = 0;
        status = Plan_OpenDisk(&repo);
        if (status)
            return status;
        status = pb_check(repo, 0, 1, &bad, CheckProgress, NULL);
        Say(L"The whole backup disk was read: %lu bad packs (%d)", bad, status);
        Print(L"%lu bad packs", bad);
        if (!status && bad)
            status = PB_DAMAGED;
        pb_close(repo);
    }
    else if (!_wcsicmp(what, L"/verify") && argc > 3)
        status = Verify(id, two, job);
    else if (!_wcsicmp(what, L"/delete"))
        status = Tracks_Delete(id);
    else if (!_wcsicmp(what, L"/tidy"))
        Tracks_Tidy();
    else
        status = PB_NOT_FOUND;
    return status;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int show)
{
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    static JOB s_Job;

    if (argv && argc > 1 && !_wcsicmp(argv[1], L"/service"))
        return Plan_Service();
    Tracks_Init();
    if (!argv || argc < 2)
        return Window_Run(hInstance, show);

    AttachConsole(ATTACH_PARENT_PROCESS);
    HANDLE lock = Plan_Lock(10 * 60 * 1000);
    PB_STATUS status = lock ? Command(argc, argv, &s_Job) : PB_BUSY;
    Plan_Unlock(lock);
    if (s_Job.Skipped)
        Print(L"%lu files had trouble, the first was %s", s_Job.Skipped, s_Job.FirstSkipped);
    Print(L"%s", Plan_Text(status));
    Say(L"%s ended with %d", argv[1], status);
    return status;
}
