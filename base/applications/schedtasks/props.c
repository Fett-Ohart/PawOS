/*
 * PROJECT:     PawOS Scheduled Tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Properties of a task: Task, Schedule, Settings
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * All pages work on one tree, the task as it is stored. Only what somebody changed gets written into it, so
 * that things this window doesn't show, set up by some program, stay as they are.
 */

#include "precomp.h"

typedef struct _ENTRY
{
    PTASKNODE Node;             /* what was there, NULL for a new one */
    TASKTRIGGER Trigger;
    BOOL Changed;
    BOOL Unknown;               /* a kind we can't show */
} ENTRY, *PENTRY;

typedef struct _SHEET
{
    WCHAR Path[MAX_TASK_PATH];
    PTASKNODE Root;
    BOOL Saved;                 /* something was stored */
    BOOL Filling;

    /* Task */
    BOOL TaskChanged;
    BOOL CommandChanged;
    BOOL UserChanged;
    HICON hIcon;
    WCHAR Password[256];
    BOOL HasPassword;

    /* Schedule */
    HWND hWhen;
    PENTRY Entries;
    ULONG Count;
    ULONG Current;
    BOOL ListChanged;
    BOOL IdleChanged;

    /* Settings */
    BOOL SettingsChanged;
} SHEET, *PSHEET;

static const struct { TASKWHEN When; PCWSTR Name; } g_Types[] =
{
    { TaskWhenDaily, L"Daily" },
    { TaskWhenWeekly, L"Weekly" },
    { TaskWhenMonthly, L"Monthly" },
    { TaskWhenOnce, L"Once" },
    { TaskWhenBoot, L"At System Startup" },
    { TaskWhenLogon, L"At Logon" },
    { TaskWhenIdle, L"When Idle" },
};

static ULONG
Minutes(PTASKNODE Root, PCWSTR Path, ULONG Default)
{
    PCWSTR Text = TaskNode_Get(Root, Path);
    ULONG Seconds;

    return Text && TaskSpan_Parse(Text, &Seconds) ? (Seconds + 59) / 60 : Default;
}

static void
SetMinutes(PTASKNODE Root, PCWSTR Path, ULONG Value)
{
    WCHAR Span[32];

    TaskSpan_Format(Value * 60, Span);
    TaskNode_Set(Root, Path, Span);
}

static void
Changed(HWND hDlg)
{
    PropSheet_Changed(GetParent(hDlg), hDlg);
}

static BOOL
Refuse(HWND hDlg, PCWSTR Text)
{
    Ask(hDlg, MB_OK | MB_ICONWARNING, L"%s", Text);
    return FALSE;
}

/* A task that goes away by itself needs an end for that */
static BOOL
FixEnds(HWND hDlg, PSHEET Sheet)
{
    PTASKNODE Triggers = TaskNode_Find(Sheet->Root, L"Triggers"), Node;
    WCHAR Text[32];
    TASKTRIGGER Trigger;

    if (!TaskNode_Get(Sheet->Root, L"Settings/DeleteExpiredTaskAfter"))
        return TRUE;
    for (Node = Triggers ? Triggers->Child : NULL; Node; Node = Node->Next)
    {
        if (FAILED(TaskTrigger_Read(Node, &Trigger)) || Trigger.End != TASK_NEVER)
            continue;
        if (Trigger.When != TaskWhenOnce || (Trigger.RepeatEvery && !Trigger.RepeatFor))
        {
            return Refuse(hDlg, L"This task never ends, so PawOS can't tell when to delete it. Set an end date first "
                                L"(Schedule, Advanced), or uncheck \"Delete the task\" on the Settings page.");
        }
        TaskTime_Format(Trigger.Start + max(Trigger.RepeatFor, 60) * TASK_SECOND, Text);
        TaskNode_Set(Node, L"EndBoundary", Text);
    }
    if (!Triggers || !Triggers->Child)
        TaskNode_Set(Sheet->Root, L"Settings/DeleteExpiredTaskAfter", NULL);
    return TRUE;
}

static BOOL
Save(HWND hDlg, PSHEET Sheet, DWORD LogonType, PCWSTR User)
{
    PWSTR Xml, Actual;
    HRESULT hr;

    if (!FixEnds(hDlg, Sheet))
        return FALSE;
    Xml = TaskXml_Write(Sheet->Root);
    hr = Xml ? TaskCall_Register(Sheet->Path, Xml, TS_UPDATE | TS_IGNORE_REGISTERED, LogonType, User,
                                 Sheet->HasPassword ? Sheet->Password : NULL, &Actual, NULL, NULL) : E_OUTOFMEMORY;
    TaskMem_Free(Xml);
    if (FAILED(hr))
    {
        ShowError(hDlg, L"The changes couldn't be saved.", hr);
        return FALSE;
    }
    TaskCall_Free(Actual);
    SecureZeroMemory(Sheet->Password, sizeof(Sheet->Password));
    Sheet->HasPassword = FALSE;
    Sheet->Saved = TRUE;
    return TRUE;
}

/* Task ***********************************************************************/

static PTASKNODE
FirstProgram(PTASKNODE Root)
{
    PTASKNODE Node = TaskNode_Find(Root, L"Actions");

    for (Node = Node ? Node->Child : NULL; Node && wcscmp(Node->Name, L"Exec"); Node = Node->Next);
    return Node;
}

static BOOL
IsService(PSHEET Sheet)
{
    PCWSTR Sid = TaskNode_Get(Sheet->Root, L"Principals/Principal/UserId");

    return Sid && (!wcscmp(Sid, L"S-1-5-18") || !wcscmp(Sid, L"S-1-5-19") || !wcscmp(Sid, L"S-1-5-20"));
}

static void
FillTask(HWND hDlg, PSHEET Sheet)
{
    PTASKNODE Program = FirstProgram(Sheet->Root), Actions = TaskNode_Find(Sheet->Root, L"Actions");
    PCWSTR Command = NULL, Arguments = NULL, Text;
    WCHAR Line[2048], User[600];
    SIZE_T Length;

    Sheet->Filling = TRUE;
    if (Program)
    {
        Command = TaskNode_Get(Program, L"Command");
        Arguments = TaskNode_Get(Program, L"Arguments");
        Length = Command ? wcslen(Command) : 0;
        StringCchPrintfW(Line, _countof(Line), Length && *Command != L'"' && wcschr(Command, L' ') ?
                         L"\"%s\"%s%s" : L"%s%s%s", Command ? Command : L"",
                         Arguments && *Arguments ? L" " : L"", Arguments ? Arguments : L"");
        SetDlgItemTextW(hDlg, IDC_COMMAND, Line);
        Text = TaskNode_Get(Program, L"WorkingDirectory");
        SetDlgItemTextW(hDlg, IDC_START_IN, Text ? Text : L"");
    }
    else
    {
        SetDlgItemTextW(hDlg, IDC_COMMAND, Actions && Actions->Child ? L"(a part of a program, not a program)" : L"");
        EnableWindow(GetDlgItem(hDlg, IDC_COMMAND), FALSE);
        EnableWindow(GetDlgItem(hDlg, IDC_START_IN), FALSE);
        EnableWindow(GetDlgItem(hDlg, IDC_BROWSE), FALSE);
    }
    Text = TaskNode_Get(Sheet->Root, L"RegistrationInfo/Description");
    SetDlgItemTextW(hDlg, IDC_COMMENTS, Text ? Text : L"");
    Text = TaskNode_Get(Sheet->Root, L"Principals/Principal/UserId");
    if (!Text)
        Text = TaskNode_Get(Sheet->Root, L"Principals/Principal/GroupId");
    UserName(Text, User, _countof(User));
    SetDlgItemTextW(hDlg, IDC_USER, User);
    Text = TaskNode_Get(Sheet->Root, L"Principals/Principal/LogonType");
    CheckDlgButton(hDlg, IDC_SIGNED_IN, !IsService(Sheet) && (!Text || !wcscmp(Text, L"InteractiveToken")));
    EnableWindow(GetDlgItem(hDlg, IDC_SIGNED_IN), !IsService(Sheet));
    EnableWindow(GetDlgItem(hDlg, IDC_SET_PASSWORD),
                 !IsService(Sheet) && !IsDlgButtonChecked(hDlg, IDC_SIGNED_IN));
    CheckDlgButton(hDlg, IDC_ENABLED, TaskNode_GetBool(Sheet->Root, L"Settings/Enabled", TRUE));

    if (Sheet->hIcon)
        DestroyIcon(Sheet->hIcon);
    Sheet->hIcon = NULL;
    if (Program)
    {
        SplitCommand(Line, User, MAX_PATH, &Arguments);
        Sheet->hIcon = ProgramIcon(User, FALSE);
    }
    SendDlgItemMessageW(hDlg, IDC_ICON, STM_SETICON, (WPARAM)(Sheet->hIcon ? Sheet->hIcon :
                        LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_TASKS))), 0);
    Sheet->TaskChanged = Sheet->CommandChanged = Sheet->UserChanged = FALSE;
    Sheet->Filling = FALSE;
}

static BOOL
StoreTask(HWND hDlg, PSHEET Sheet)
{
    WCHAR Line[2048], Program[MAX_PATH], User[600];
    PTASKNODE Node = FirstProgram(Sheet->Root);
    PCWSTR Arguments, Name = NULL;
    DWORD LogonType = LOGON_NONE;
    BOOL SignedIn;

    if (Sheet->CommandChanged)
    {
        GetDlgItemTextW(hDlg, IDC_COMMAND, Line, _countof(Line));
        SplitCommand(Line, Program, _countof(Program), &Arguments);
        if (!*Program)
            return Refuse(hDlg, L"Type the program to run, or pick one with Browse.");
        if (Node)
        {
            TaskNode_Set(Node, L"Command", Program);
            TaskNode_Set(Node, L"Arguments", *Arguments ? Arguments : NULL);
        }
    }
    if (Node && IsWindowEnabled(GetDlgItem(hDlg, IDC_START_IN)))
    {
        GetDlgItemTextW(hDlg, IDC_START_IN, Line, _countof(Line));
        TaskNode_Set(Node, L"WorkingDirectory", *Line ? Line : NULL);
    }
    GetDlgItemTextW(hDlg, IDC_COMMENTS, Line, _countof(Line));
    TaskNode_Set(Sheet->Root, L"RegistrationInfo/Description", *Line ? Line : NULL);
    TaskNode_SetBool(Sheet->Root, L"Settings/Enabled", IsDlgButtonChecked(hDlg, IDC_ENABLED) == BST_CHECKED);

    if (Sheet->UserChanged)
    {
        GetDlgItemTextW(hDlg, IDC_USER, User, _countof(User));
        if (!*User)
            return Refuse(hDlg, L"Type the name of the user the task runs as.");
        Name = User;
        SignedIn = IsDlgButtonChecked(hDlg, IDC_SIGNED_IN) == BST_CHECKED;
        if (!_wcsicmp(User, L"SYSTEM") || !_wcsicmp(User, L"NT AUTHORITY\\SYSTEM"))
        {
            LogonType = LOGON_SERVICE;
            Name = L"S-1-5-18";
        }
        else if (SignedIn)
        {
            LogonType = LOGON_INTERACTIVE;
        }
        else
        {
            LogonType = LOGON_PASSWORD;
            if (!Sheet->HasPassword)
                Sheet->HasPassword = AskPassword(hDlg, Sheet->Password, _countof(Sheet->Password));
            if (!Sheet->HasPassword)
                return FALSE;
            if (!*Sheet->Password)
            {
                Sheet->HasPassword = FALSE;
                return Refuse(hDlg, L"An account without a password can only run tasks while that person is signed "
                                    L"in. Check \"Run only if logged on\", or give the account a password.");
            }
        }
    }
    if (!Save(hDlg, Sheet, LogonType, Name))
    {
        /* A wrong password shouldn't stick */
        SecureZeroMemory(Sheet->Password, sizeof(Sheet->Password));
        Sheet->HasPassword = FALSE;
        return FALSE;
    }
    if (Name)
    {
        /* The service has turned the name into the number it keeps */
        PTASKNODE Fresh;
        PCWSTR Sid, Type;

        if (SUCCEEDED(LoadTask(Sheet->Path, &Fresh)))
        {
            Sid = TaskNode_Get(Fresh, L"Principals/Principal/UserId");
            Type = TaskNode_Get(Fresh, L"Principals/Principal/LogonType");
            TaskNode_Set(Sheet->Root, L"Principals/Principal/GroupId",
                         TaskNode_Get(Fresh, L"Principals/Principal/GroupId"));
            TaskNode_Set(Sheet->Root, L"Principals/Principal/UserId", Sid);
            TaskNode_Set(Sheet->Root, L"Principals/Principal/LogonType", Type);
            TaskNode_Release(Fresh);
        }
    }
    FillTask(hDlg, Sheet);
    return TRUE;
}

static INT_PTR CALLBACK
TaskProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PSHEET Sheet = (PSHEET)GetWindowLongPtrW(hDlg, DWLP_USER);
    WCHAR Path[MAX_PATH], Quoted[MAX_PATH + 3];

    switch (Msg)
    {
        case WM_INITDIALOG:
            Sheet = (PSHEET)((PROPSHEETPAGEW *)lParam)->lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)Sheet);
            SetDlgItemTextW(hDlg, IDC_NAME, Sheet->Path);
            SendDlgItemMessageW(hDlg, IDC_COMMAND, EM_LIMITTEXT, 2000, 0);
            SendDlgItemMessageW(hDlg, IDC_COMMENTS, EM_LIMITTEXT, 2000, 0);
            SendDlgItemMessageW(hDlg, IDC_USER, EM_LIMITTEXT, 500, 0);
            FillTask(hDlg, Sheet);
            return TRUE;

        case WM_COMMAND:
            if (!Sheet || Sheet->Filling)
                return FALSE;
            switch (LOWORD(wParam))
            {
                case IDC_BROWSE:
                    if (BrowseProgram(hDlg, Path, _countof(Path)))
                    {
                        StringCchPrintfW(Quoted, _countof(Quoted), wcschr(Path, L' ') ? L"\"%s\"" : L"%s", Path);
                        SetDlgItemTextW(hDlg, IDC_COMMAND, Quoted);
                    }
                    return TRUE;
                case IDC_SET_PASSWORD:
                    if (AskPassword(hDlg, Sheet->Password, _countof(Sheet->Password)))
                    {
                        Sheet->HasPassword = Sheet->UserChanged = Sheet->TaskChanged = TRUE;
                        Changed(hDlg);
                    }
                    return TRUE;
                case IDC_USER:
                case IDC_SIGNED_IN:
                    if (HIWORD(wParam) == EN_CHANGE || HIWORD(wParam) == BN_CLICKED)
                    {
                        Sheet->UserChanged = Sheet->TaskChanged = TRUE;
                        EnableWindow(GetDlgItem(hDlg, IDC_SIGNED_IN), TRUE);
                        EnableWindow(GetDlgItem(hDlg, IDC_SET_PASSWORD), !IsDlgButtonChecked(hDlg, IDC_SIGNED_IN));
                        Changed(hDlg);
                    }
                    return TRUE;
                case IDC_COMMAND:
                    if (HIWORD(wParam) == EN_CHANGE)
                        Sheet->CommandChanged = TRUE;
                    /* fall through */
                case IDC_START_IN:
                case IDC_COMMENTS:
                case IDC_ENABLED:
                    if (HIWORD(wParam) == EN_CHANGE || HIWORD(wParam) == BN_CLICKED)
                    {
                        Sheet->TaskChanged = TRUE;
                        Changed(hDlg);
                    }
                    return TRUE;
            }
            return FALSE;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->code == PSN_APPLY)
            {
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, !Sheet->TaskChanged || StoreTask(hDlg, Sheet) ?
                                  PSNRET_NOERROR : PSNRET_INVALID);
                return TRUE;
            }
            return FALSE;

        case WM_DESTROY:
            if (Sheet && Sheet->hIcon)
                DestroyIcon(Sheet->hIcon);
            if (Sheet)
                Sheet->hIcon = NULL;
            return FALSE;
    }
    return FALSE;
}

/* Schedule *******************************************************************/

static BOOL
AddEntry(PSHEET Sheet, PTASKNODE Node)
{
    PENTRY More = TaskMem_Alloc((Sheet->Count + 1) * sizeof(ENTRY));

    if (!More)
        return FALSE;
    if (Sheet->Count)
        CopyMemory(More, Sheet->Entries, Sheet->Count * sizeof(ENTRY));
    TaskMem_Free(Sheet->Entries);
    Sheet->Entries = More;
    More += Sheet->Count;
    ZeroMemory(More, sizeof(*More));
    if (Node)
    {
        More->Node = TaskNode_AddRef(Node);
        More->Unknown = FAILED(TaskTrigger_Read(Node, &More->Trigger)) || More->Trigger.When >= TaskWhenRegistered;
    }
    else
    {
        When_Default(&More->Trigger, TaskWhenDaily);
        More->Changed = TRUE;
    }
    ++Sheet->Count;
    return TRUE;
}

static void
FreeEntries(PSHEET Sheet)
{
    ULONG i;

    for (i = 0; i < Sheet->Count; ++i)
    {
        if (Sheet->Entries[i].Node)
            TaskNode_Release(Sheet->Entries[i].Node);
    }
    TaskMem_Free(Sheet->Entries);
    Sheet->Entries = NULL;
    Sheet->Count = Sheet->Current = 0;
}

static void
ShowWords(HWND hDlg, PSHEET Sheet)
{
    WCHAR Text[512], Line[540];
    BOOL Filling = Sheet->Filling;
    ULONG i;

    Sheet->Filling = TRUE;
    if (!Sheet->Count)
    {
        SetDlgItemTextW(hDlg, IDC_TEXT, L"The task has no schedule yet. It runs when you start it.");
        SendDlgItemMessageW(hDlg, IDC_LIST, CB_RESETCONTENT, 0, 0);
    }
    else
    {
        SendDlgItemMessageW(hDlg, IDC_LIST, CB_RESETCONTENT, 0, 0);
        for (i = 0; i < Sheet->Count; ++i)
        {
            TaskTrigger_Describe(&Sheet->Entries[i].Trigger, Text, _countof(Text));
            if (i == Sheet->Current)
                SetDlgItemTextW(hDlg, IDC_TEXT, Text);
            StringCchPrintfW(Line, _countof(Line), L"%lu. %s", i + 1, Text);
            SendDlgItemMessageW(hDlg, IDC_LIST, CB_ADDSTRING, 0, (LPARAM)Line);
        }
        SendDlgItemMessageW(hDlg, IDC_LIST, CB_SETCURSEL, Sheet->Current, 0);
    }
    Sheet->Filling = Filling;
}

static void
ShowEntry(HWND hDlg, PSHEET Sheet)
{
    PENTRY Entry = Sheet->Count ? &Sheet->Entries[Sheet->Current] : NULL;
    BOOL Multiple = IsDlgButtonChecked(hDlg, IDC_MULTIPLE) == BST_CHECKED;
    TASKWHEN When;
    LONG i;

    Sheet->Filling = TRUE;
    ShowWindow(GetDlgItem(hDlg, IDC_TEXT), !Multiple || !Entry ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hDlg, IDC_LIST), Multiple && Entry ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hDlg, IDC_NEW), Multiple || !Entry ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hDlg, IDC_DELETE), Multiple ? SW_SHOW : SW_HIDE);
    EnableWindow(GetDlgItem(hDlg, IDC_DELETE), Entry != NULL);
    EnableWindow(GetDlgItem(hDlg, IDC_MULTIPLE), Sheet->Count < 2);
    EnableWindow(GetDlgItem(hDlg, IDC_TYPE), Entry && !Entry->Unknown);
    EnableWindow(GetDlgItem(hDlg, IDC_ADVANCED), Entry && !Entry->Unknown);
    ShowWindow(Sheet->hWhen, Entry ? SW_SHOW : SW_HIDE);
    SendDlgItemMessageW(hDlg, IDC_TYPE, CB_SETCURSEL, -1, 0);
    if (Entry)
    {
        When = Entry->Trigger.When == TaskWhenMonthlyWeekday ? TaskWhenMonthly : Entry->Trigger.When;
        for (i = 0; i < _countof(g_Types); ++i)
        {
            if (g_Types[i].When == When)
                SendDlgItemMessageW(hDlg, IDC_TYPE, CB_SETCURSEL, i, 0);
        }
        When_Show(Sheet->hWhen, &Entry->Trigger, Minutes(Sheet->Root, L"Settings/IdleSettings/Duration", 10));
    }
    ShowWords(hDlg, Sheet);
    Sheet->Filling = FALSE;
}

static void
LoadSchedule(HWND hDlg, PSHEET Sheet)
{
    PTASKNODE Node = TaskNode_Find(Sheet->Root, L"Triggers");
    ULONG Current = Sheet->Current;

    FreeEntries(Sheet);
    for (Node = Node ? Node->Child : NULL; Node; Node = Node->Next)
        AddEntry(Sheet, Node);
    Sheet->Current = Current < Sheet->Count ? Current : 0;
    if (Sheet->Count > 1)
        CheckDlgButton(hDlg, IDC_MULTIPLE, BST_CHECKED);
    Sheet->ListChanged = Sheet->IdleChanged = FALSE;
    ShowEntry(hDlg, Sheet);
}

/* What's on the page into the entry it belongs to */
static BOOL
ReadEntry(PSHEET Sheet)
{
    PENTRY Entry = Sheet->Count ? &Sheet->Entries[Sheet->Current] : NULL;
    ULONG Idle = 0;

    if (!Entry || !Entry->Changed || Entry->Unknown)
        return TRUE;
    if (!When_Read(Sheet->hWhen, &Entry->Trigger, &Idle))
        return FALSE;
    if (Idle && Idle != Minutes(Sheet->Root, L"Settings/IdleSettings/Duration", 10))
        SetMinutes(Sheet->Root, L"Settings/IdleSettings/Duration", Idle);
    return TRUE;
}

static BOOL
StoreSchedule(HWND hDlg, PSHEET Sheet)
{
    PTASKNODE Triggers = TaskNode_Make(Sheet->Root, L"Triggers"), Node;
    PENTRY Entry;
    PCWSTR Id;
    ULONG i;

    if (!Triggers || !ReadEntry(Sheet))
        return FALSE;
    TaskNode_Clear(Triggers);
    for (i = 0; i < Sheet->Count; ++i)
    {
        Entry = &Sheet->Entries[i];
        if (Entry->Changed)
        {
            Node = TaskTrigger_Write(&Entry->Trigger);
            if (!Node)
                continue;
            Id = Entry->Node ? TaskNode_GetAttr(Entry->Node, L"id") : NULL;
            if (Id)
                TaskNode_SetAttr(Node, L"id", Id);
            if (Entry->Node)
                TaskNode_Release(Entry->Node);
            Entry->Node = Node;
            Entry->Changed = FALSE;
        }
        TaskNode_Append(Triggers, Entry->Node);
    }
    if (!Save(hDlg, Sheet, LOGON_NONE, NULL))
        return FALSE;
    LoadSchedule(hDlg, Sheet);
    return TRUE;
}

static void
EntryChanged(HWND hDlg, PSHEET Sheet)
{
    if (Sheet->Count)
        Sheet->Entries[Sheet->Current].Changed = TRUE;
    Sheet->ListChanged = TRUE;
    Changed(hDlg);
}

static INT_PTR CALLBACK
ScheduleProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PSHEET Sheet = (PSHEET)GetWindowLongPtrW(hDlg, DWLP_USER);
    PENTRY Entry;
    LONG i;

    switch (Msg)
    {
        case WM_INITDIALOG:
            Sheet = (PSHEET)((PROPSHEETPAGEW *)lParam)->lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)Sheet);
            for (i = 0; i < _countof(g_Types); ++i)
                SendDlgItemMessageW(hDlg, IDC_TYPE, CB_ADDSTRING, 0, (LPARAM)g_Types[i].Name);
            Sheet->hWhen = When_Create(hDlg, IDC_PLACE);
            LoadSchedule(hDlg, Sheet);
            return TRUE;

        case WM_WHEN_CHANGED:
            if (Sheet && !Sheet->Filling && Sheet->Count)
            {
                TASKTRIGGER Trigger = Sheet->Entries[Sheet->Current].Trigger;

                EntryChanged(hDlg, Sheet);
                /* The sentence above follows along, unless half a number is typed */
                if (!Sheet->Entries[Sheet->Current].Unknown && When_Read(Sheet->hWhen, &Trigger, NULL))
                {
                    Sheet->Entries[Sheet->Current].Trigger = Trigger;
                    ShowWords(hDlg, Sheet);
                }
            }
            return TRUE;

        case WM_COMMAND:
            if (!Sheet || Sheet->Filling)
                return FALSE;
            Entry = Sheet->Count ? &Sheet->Entries[Sheet->Current] : NULL;
            switch (LOWORD(wParam))
            {
                case IDC_MULTIPLE:
                    ShowEntry(hDlg, Sheet);
                    return TRUE;

                case IDC_LIST:
                    i = (LONG)SendDlgItemMessageW(hDlg, IDC_LIST, CB_GETCURSEL, 0, 0);
                    if (HIWORD(wParam) == CBN_SELCHANGE && i >= 0 && ReadEntry(Sheet))
                        Sheet->Current = i;
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                        ShowEntry(hDlg, Sheet);
                    return TRUE;

                case IDC_NEW:
                    if (ReadEntry(Sheet) && AddEntry(Sheet, NULL))
                    {
                        Sheet->Current = Sheet->Count - 1;
                        EntryChanged(hDlg, Sheet);
                        ShowEntry(hDlg, Sheet);
                        SetFocus(GetDlgItem(hDlg, IDC_TYPE));
                    }
                    return TRUE;

                case IDC_DELETE:
                    if (!Entry)
                        return TRUE;
                    if (Entry->Node)
                        TaskNode_Release(Entry->Node);
                    --Sheet->Count;
                    MoveMemory(Entry, Entry + 1, (Sheet->Count - Sheet->Current) * sizeof(*Entry));
                    if (Sheet->Current && Sheet->Current == Sheet->Count)
                        --Sheet->Current;
                    Sheet->ListChanged = TRUE;
                    Changed(hDlg);
                    ShowEntry(hDlg, Sheet);
                    if (!IsWindowEnabled(GetDlgItem(hDlg, IDC_DELETE)))
                        SetFocus(GetDlgItem(hDlg, IDC_NEW));
                    return TRUE;

                case IDC_TYPE:
                    i = (LONG)SendDlgItemMessageW(hDlg, IDC_TYPE, CB_GETCURSEL, 0, 0);
                    if (HIWORD(wParam) == CBN_SELCHANGE && Entry && i >= 0 && Entry->Trigger.When != g_Types[i].When)
                    {
                        When_Default(&Entry->Trigger, g_Types[i].When);
                        EntryChanged(hDlg, Sheet);
                        ShowEntry(hDlg, Sheet);
                    }
                    return TRUE;

                case IDC_ADVANCED:
                    if (Entry && ReadEntry(Sheet) && When_Advanced(hDlg, &Entry->Trigger))
                    {
                        EntryChanged(hDlg, Sheet);
                        ShowEntry(hDlg, Sheet);
                    }
                    return TRUE;
            }
            return FALSE;

        case WM_NOTIFY:
            switch (((NMHDR *)lParam)->code)
            {
                case PSN_SETACTIVE:
                    if (!Sheet->ListChanged)
                        ShowEntry(hDlg, Sheet);     /* the idle time is on the Settings page too */
                    return FALSE;
                case PSN_KILLACTIVE:
                    SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, !ReadEntry(Sheet));
                    return TRUE;
                case PSN_APPLY:
                    SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, !Sheet->ListChanged || StoreSchedule(hDlg, Sheet) ?
                                      PSNRET_NOERROR : PSNRET_INVALID);
                    return TRUE;
            }
            return FALSE;
    }
    return FALSE;
}

/* Settings *******************************************************************/

static void
EnableSettings(HWND hDlg)
{
    BOOL Limit = IsDlgButtonChecked(hDlg, IDC_LIMIT) == BST_CHECKED;
    BOOL Idle = IsDlgButtonChecked(hDlg, IDC_ONLY_IDLE) == BST_CHECKED;
    INT i;

    for (i = IDC_LIMIT_HOURS; i <= IDC_LIMIT_MINUTES_SPIN; ++i)
        EnableWindow(GetDlgItem(hDlg, i), Limit);
    for (i = IDC_IDLE_WAIT; i <= IDC_IDLE_RETRY_SPIN; ++i)
        EnableWindow(GetDlgItem(hDlg, i), Idle);
}

static void
FillSettings(HWND hDlg, PSHEET Sheet)
{
    PTASKNODE Root = Sheet->Root;
    ULONG Limit = Minutes(Root, L"Settings/ExecutionTimeLimit", 72 * 60);

    Sheet->Filling = TRUE;
    SendDlgItemMessageW(hDlg, IDC_LIMIT_HOURS_SPIN, UDM_SETRANGE32, 0, 999);
    SendDlgItemMessageW(hDlg, IDC_LIMIT_MINUTES_SPIN, UDM_SETRANGE32, 0, 59);
    SendDlgItemMessageW(hDlg, IDC_IDLE_WAIT_SPIN, UDM_SETRANGE32, 1, 999);
    SendDlgItemMessageW(hDlg, IDC_IDLE_RETRY_SPIN, UDM_SETRANGE32, 0, 999);
    CheckDlgButton(hDlg, IDC_DELETE_AFTER, TaskNode_Get(Root, L"Settings/DeleteExpiredTaskAfter") != NULL);
    CheckDlgButton(hDlg, IDC_LIMIT, Limit != 0);
    SetDlgItemInt(hDlg, IDC_LIMIT_HOURS, Limit ? Limit / 60 : 72, FALSE);
    SetDlgItemInt(hDlg, IDC_LIMIT_MINUTES, Limit % 60, FALSE);
    CheckDlgButton(hDlg, IDC_CATCH_UP, TaskNode_GetBool(Root, L"Settings/StartWhenAvailable", FALSE));
    CheckDlgButton(hDlg, IDC_ONLY_IDLE, TaskNode_GetBool(Root, L"Settings/RunOnlyIfIdle", FALSE));
    SetDlgItemInt(hDlg, IDC_IDLE_WAIT, Minutes(Root, L"Settings/IdleSettings/Duration", 10), FALSE);
    SetDlgItemInt(hDlg, IDC_IDLE_RETRY, Minutes(Root, L"Settings/IdleSettings/WaitTimeout", 60), FALSE);
    CheckDlgButton(hDlg, IDC_STOP_IDLE, TaskNode_GetBool(Root, L"Settings/IdleSettings/StopOnIdleEnd", TRUE));
    CheckDlgButton(hDlg, IDC_NO_BATTERY, TaskNode_GetBool(Root, L"Settings/DisallowStartIfOnBatteries", TRUE));
    CheckDlgButton(hDlg, IDC_STOP_BATTERY, TaskNode_GetBool(Root, L"Settings/StopIfGoingOnBatteries", TRUE));
    EnableSettings(hDlg);
    Sheet->SettingsChanged = FALSE;
    Sheet->Filling = FALSE;
}

static BOOL
StoreSettings(HWND hDlg, PSHEET Sheet)
{
#define ON(Id) (IsDlgButtonChecked(hDlg, Id) == BST_CHECKED)
    PTASKNODE Root = Sheet->Root;
    ULONG Limit = 0, Wait;

    if (ON(IDC_LIMIT))
    {
        Limit = GetDlgItemInt(hDlg, IDC_LIMIT_HOURS, NULL, FALSE) * 60 +
                GetDlgItemInt(hDlg, IDC_LIMIT_MINUTES, NULL, FALSE);
        if (!Limit || Limit > 60000)
            return Refuse(hDlg, L"Type how long the task may run, from 1 minute to 999 hours.");
    }
    Wait = GetDlgItemInt(hDlg, IDC_IDLE_WAIT, NULL, FALSE);
    if (ON(IDC_ONLY_IDLE) && (!Wait || Wait > 999))
        return Refuse(hDlg, L"Type a number of minutes from 1 to 999.");

    if (Limit != Minutes(Root, L"Settings/ExecutionTimeLimit", 72 * 60))
        SetMinutes(Root, L"Settings/ExecutionTimeLimit", Limit);
    if (!ON(IDC_DELETE_AFTER))
        TaskNode_Set(Root, L"Settings/DeleteExpiredTaskAfter", NULL);
    else if (!TaskNode_Get(Root, L"Settings/DeleteExpiredTaskAfter"))
        TaskNode_Set(Root, L"Settings/DeleteExpiredTaskAfter", L"PT0S");
    TaskNode_SetBool(Root, L"Settings/StartWhenAvailable", ON(IDC_CATCH_UP));
    TaskNode_SetBool(Root, L"Settings/RunOnlyIfIdle", ON(IDC_ONLY_IDLE));
    if (ON(IDC_ONLY_IDLE))
    {
        SetMinutes(Root, L"Settings/IdleSettings/Duration", Wait);
        SetMinutes(Root, L"Settings/IdleSettings/WaitTimeout",
                   min(GetDlgItemInt(hDlg, IDC_IDLE_RETRY, NULL, FALSE), 999));
    }
    TaskNode_SetBool(Root, L"Settings/IdleSettings/StopOnIdleEnd", ON(IDC_STOP_IDLE));
    TaskNode_SetBool(Root, L"Settings/DisallowStartIfOnBatteries", ON(IDC_NO_BATTERY));
    TaskNode_SetBool(Root, L"Settings/StopIfGoingOnBatteries", ON(IDC_STOP_BATTERY));
    if (!Save(hDlg, Sheet, LOGON_NONE, NULL))
        return FALSE;
    FillSettings(hDlg, Sheet);
    return TRUE;
#undef ON
}

static INT_PTR CALLBACK
SettingsProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PSHEET Sheet = (PSHEET)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (Msg)
    {
        case WM_INITDIALOG:
            Sheet = (PSHEET)((PROPSHEETPAGEW *)lParam)->lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)Sheet);
            FillSettings(hDlg, Sheet);
            return TRUE;

        case WM_COMMAND:
            if (!Sheet || Sheet->Filling)
                return FALSE;
            if (HIWORD(wParam) == EN_CHANGE || HIWORD(wParam) == BN_CLICKED)
            {
                EnableSettings(hDlg);
                Sheet->SettingsChanged = TRUE;
                Changed(hDlg);
            }
            return TRUE;

        case WM_NOTIFY:
            switch (((NMHDR *)lParam)->code)
            {
                case PSN_SETACTIVE:
                    if (!Sheet->SettingsChanged)
                        FillSettings(hDlg, Sheet);
                    return FALSE;
                case PSN_APPLY:
                    SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, !Sheet->SettingsChanged || StoreSettings(hDlg, Sheet) ?
                                      PSNRET_NOERROR : PSNRET_INVALID);
                    return TRUE;
            }
            return FALSE;
    }
    return FALSE;
}

BOOL
ShowProperties(HWND Parent, PCWSTR Path)
{
    static const struct { INT Id; DLGPROC Proc; } Pages[] =
    {
        { IDD_TASK, TaskProc },
        { IDD_SCHEDULE, ScheduleProc },
        { IDD_SETTINGS, SettingsProc },
    };
    PROPSHEETPAGEW Page[_countof(Pages)];
    PROPSHEETHEADERW Header;
    PSHEET Sheet;
    BOOL Saved;
    HRESULT hr;
    ULONG i;

    Sheet = TaskMem_Alloc(sizeof(*Sheet));
    if (!Sheet)
        return FALSE;
    ZeroMemory(Sheet, sizeof(*Sheet));
    StringCchCopyW(Sheet->Path, _countof(Sheet->Path), Path);
    hr = LoadTask(Path, &Sheet->Root);
    if (FAILED(hr))
    {
        ShowError(Parent, L"The task couldn't be opened.", hr);
        TaskMem_Free(Sheet);
        return FALSE;
    }

    ZeroMemory(Page, sizeof(Page));
    for (i = 0; i < _countof(Pages); ++i)
    {
        Page[i].dwSize = sizeof(Page[i]);
        Page[i].hInstance = g_hInstance;
        Page[i].pszTemplate = MAKEINTRESOURCEW(Pages[i].Id);
        Page[i].pfnDlgProc = Pages[i].Proc;
        Page[i].lParam = (LPARAM)Sheet;
    }
    ZeroMemory(&Header, sizeof(Header));
    Header.dwSize = sizeof(Header);
    Header.dwFlags = PSH_PROPSHEETPAGE | PSH_PROPTITLE | PSH_NOCONTEXTHELP | PSH_USEICONID;
    Header.hwndParent = Parent;
    Header.hInstance = g_hInstance;
    Header.pszIcon = MAKEINTRESOURCEW(IDI_TASKS);
    Header.pszCaption = wcsrchr(Sheet->Path, L'\\') ? wcsrchr(Sheet->Path, L'\\') + 1 : Sheet->Path;
    Header.nPages = _countof(Pages);
    Header.ppsp = Page;
    PropertySheetW(&Header);

    Saved = Sheet->Saved;
    FreeEntries(Sheet);
    TaskNode_Release(Sheet->Root);
    SecureZeroMemory(Sheet, sizeof(*Sheet));
    TaskMem_Free(Sheet);
    return Saved;
}
