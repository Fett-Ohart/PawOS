/*
 * PROJECT:     PawOS Scheduled Tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Add Scheduled Task, step by step
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

typedef struct _PROGRAM
{
    WCHAR File[MAX_PATH];
} PROGRAM, *PPROGRAM;

typedef struct _WIZARD
{
    WCHAR Program[MAX_PATH];
    WCHAR Arguments[1024];
    WCHAR StartIn[MAX_PATH];
    WCHAR Name[128];
    WCHAR User[600];
    WCHAR Password[256];
    BOOL Always;                /* also while nobody is signed in */
    BOOL Browsed;
    TASKTRIGGER Trigger;
    HWND hWhen;
    HIMAGELIST hImages;
    WCHAR Path[MAX_TASK_PATH];  /* once it's there */
    BOOL Open;
} WIZARD, *PWIZARD;

/* In the order of the buttons */
static const TASKWHEN g_Kinds[] =
    { TaskWhenDaily, TaskWhenWeekly, TaskWhenMonthly, TaskWhenOnce, TaskWhenBoot, TaskWhenLogon };

static BOOL
HasClock(TASKWHEN When)
{
    return When <= TaskWhenMonthlyWeekday;
}

/* The programs of the Start menu *********************************************/

static BOOL
ReadShortcut(PCWSTR File, PWSTR Target, PWSTR Arguments, ULONG ArgumentSize, PWSTR Folder)
{
    IPersistFile *Persist;
    IShellLinkW *Link;
    BOOL Good = FALSE;

    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&Link)))
        return FALSE;
    if (SUCCEEDED(IShellLinkW_QueryInterface(Link, &IID_IPersistFile, (void **)&Persist)))
    {
        *Target = *Arguments = *Folder = 0;
        if (SUCCEEDED(IPersistFile_Load(Persist, File, STGM_READ)) &&
            SUCCEEDED(IShellLinkW_GetPath(Link, Target, MAX_PATH, NULL, 0)) && *Target)
        {
            IShellLinkW_GetArguments(Link, Arguments, ArgumentSize);
            IShellLinkW_GetWorkingDirectory(Link, Folder, MAX_PATH);
            Good = !_wcsicmp(PathFindExtensionW(Target), L".exe");
        }
        IPersistFile_Release(Persist);
    }
    IShellLinkW_Release(Link);
    return Good;
}

static void
AddProgram(HWND hList, PCWSTR File, PCWSTR Name)
{
    LVFINDINFOW Find = { LVFI_STRING, Name };
    SHFILEINFOW Info;
    LVITEMW Item = { 0 };
    PPROGRAM Program;

    if (ListView_FindItem(hList, -1, &Find) != -1)
        return;
    Program = TaskMem_Alloc(sizeof(*Program));
    if (!Program)
        return;
    StringCchCopyW(Program->File, _countof(Program->File), File);
    Info.iIcon = 0;
    SHGetFileInfoW(File, 0, &Info, sizeof(Info), SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
    Item.mask = LVIF_TEXT | LVIF_PARAM | LVIF_IMAGE;
    Item.pszText = (PWSTR)Name;
    Item.lParam = (LPARAM)Program;
    Item.iImage = Info.iIcon;
    if (ListView_InsertItem(hList, &Item) == -1)
        TaskMem_Free(Program);
}

static void
AddFolder(HWND hList, PCWSTR Folder, ULONG Depth)
{
    WCHAR Path[MAX_PATH], Target[MAX_PATH], Start[MAX_PATH], Arguments[1024];
    WIN32_FIND_DATAW Data;
    HANDLE hFind;

    if (FAILED(StringCchPrintfW(Path, _countof(Path), L"%s\\*", Folder)))
        return;
    hFind = FindFirstFileW(Path, &Data);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (*Data.cFileName == L'.' || FAILED(StringCchPrintfW(Path, _countof(Path), L"%s\\%s", Folder, Data.cFileName)))
            continue;
        if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (Depth < 6)
                AddFolder(hList, Path, Depth + 1);
        }
        else if (!_wcsicmp(PathFindExtensionW(Data.cFileName), L".lnk") &&
                 ReadShortcut(Path, Target, Arguments, _countof(Arguments), Start))
        {
            PathRemoveExtensionW(Data.cFileName);
            AddProgram(hList, Path, Data.cFileName);
        }
    } while (FindNextFileW(hFind, &Data));
    FindClose(hFind);
}

static void
FillPrograms(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_PROGRAMS);
    LVCOLUMNW Column = { LVCF_WIDTH };
    WCHAR Folder[MAX_PATH];
    SHFILEINFOW Info;
    HIMAGELIST hImages;
    HCURSOR hOld = SetCursor(LoadCursorW(NULL, (PCWSTR)IDC_WAIT));

    ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    hImages = (HIMAGELIST)SHGetFileInfoW(L".exe", FILE_ATTRIBUTE_NORMAL, &Info, sizeof(Info),
                                         SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
    SetWindowLongPtrW(hList, GWL_STYLE, GetWindowLongPtrW(hList, GWL_STYLE) | LVS_SHAREIMAGELISTS);
    ListView_SetImageList(hList, hImages, LVSIL_SMALL);
    ListView_InsertColumn(hList, 0, &Column);
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_COMMON_PROGRAMS, NULL, 0, Folder)))
        AddFolder(hList, Folder, 0);
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, Folder)))
        AddFolder(hList, Folder, 0);
    ListView_SetColumnWidth(hList, 0, LVSCW_AUTOSIZE_USEHEADER);
    SetCursor(hOld);
}

/* The pages ******************************************************************/

static PWIZARD
Begin(HWND hDlg, LPARAM lParam)
{
    PWIZARD Wizard = (PWIZARD)((PROPSHEETPAGEW *)lParam)->lParam;

    SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)Wizard);
    return Wizard;
}

static INT_PTR
Answer(HWND hDlg, LONG_PTR Result)
{
    SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, Result);
    return TRUE;
}

static INT_PTR CALLBACK
HelloProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_INITDIALOG)
    {
        Begin(hDlg, lParam);
        return TRUE;
    }
    if (Msg == WM_NOTIFY && ((NMHDR *)lParam)->code == PSN_SETACTIVE)
    {
        PropSheet_SetWizButtons(GetParent(hDlg), PSWIZB_NEXT);
        return TRUE;
    }
    return FALSE;
}

static void
SuggestName(PWIZARD Wizard, PCWSTR Name)
{
    WCHAR Path[MAX_TASK_PATH];
    TS_INFO Info;
    ULONG i;

    StringCchCopyW(Wizard->Name, _countof(Wizard->Name) - 6, Name);
    for (i = 2; i < 100; ++i)
    {
        StringCchPrintfW(Path, _countof(Path), L"\\%s", Wizard->Name);
        if (FAILED(TaskCall_GetInfo(Path, &Info)))
            break;
        TaskCall_Free(Info.Owner);
        StringCchCopyW(Wizard->Name, _countof(Wizard->Name) - 6, Name);
        StringCchPrintfW(Wizard->Name + wcslen(Wizard->Name), 6, L" %lu", i);
    }
}

static BOOL
TakeProgram(HWND hDlg, PWIZARD Wizard)
{
    HWND hList = GetDlgItem(hDlg, IDC_PROGRAMS);
    INT Item = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
    LVITEMW Info = { LVIF_PARAM };
    WCHAR Name[MAX_PATH];

    if (Item == -1)
        return FALSE;
    Info.iItem = Item;
    if (!ListView_GetItem(hList, &Info) ||
        !ReadShortcut(((PPROGRAM)Info.lParam)->File, Wizard->Program, Wizard->Arguments, _countof(Wizard->Arguments),
                      Wizard->StartIn))
    {
        return FALSE;
    }
    ListView_GetItemText(hList, Item, 0, Name, _countof(Name));
    SuggestName(Wizard, Name);
    return TRUE;
}

static INT_PTR CALLBACK
ProgramProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PWIZARD Wizard = (PWIZARD)GetWindowLongPtrW(hDlg, DWLP_USER);
    WCHAR Path[MAX_PATH], *Name;
    NMHDR *Notify = (NMHDR *)lParam;

    switch (Msg)
    {
        case WM_INITDIALOG:
            Begin(hDlg, lParam);
            FillPrograms(hDlg);
            /* With nothing picked, Next is off and Enter would go back */
            ListView_SetItemState(GetDlgItem(hDlg, IDC_PROGRAMS), 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            return TRUE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_BROWSE && BrowseProgram(hDlg, Path, _countof(Path)))
            {
                StringCchCopyW(Wizard->Program, _countof(Wizard->Program), Path);
                *Wizard->Arguments = 0;
                Name = PathFindFileNameW(Path);
                StringCchCopyNW(Wizard->StartIn, _countof(Wizard->StartIn), Path, Name - Path);
                PathRemoveBackslashW(Wizard->StartIn);
                PathRemoveExtensionW(Name);
                SuggestName(Wizard, Name);
                Wizard->Browsed = TRUE;
                PropSheet_SetWizButtons(GetParent(hDlg), PSWIZB_BACK | PSWIZB_NEXT);
                PropSheet_PressButton(GetParent(hDlg), PSBTN_NEXT);
            }
            return TRUE;

        case WM_NOTIFY:
            if (Notify->idFrom == IDC_PROGRAMS)
            {
                if (Notify->code == LVN_DELETEITEM)
                {
                    TaskMem_Free((void *)((NMLISTVIEW *)lParam)->lParam);
                }
                else if (Notify->code == LVN_ITEMCHANGED)
                {
                    if (((NMLISTVIEW *)lParam)->uNewState & LVIS_SELECTED)
                        Wizard->Browsed = FALSE;
                    PropSheet_SetWizButtons(GetParent(hDlg), PSWIZB_BACK |
                                            (Wizard->Browsed || ListView_GetSelectedCount(Notify->hwndFrom) ? PSWIZB_NEXT : 0));
                }
                else if (Notify->code == NM_DBLCLK && ListView_GetSelectedCount(Notify->hwndFrom))
                {
                    PropSheet_PressButton(GetParent(hDlg), PSBTN_NEXT);
                }
                return FALSE;
            }
            switch (Notify->code)
            {
                case PSN_SETACTIVE:
                    PropSheet_SetWizButtons(GetParent(hDlg), PSWIZB_BACK |
                        (Wizard->Browsed || ListView_GetSelectedCount(GetDlgItem(hDlg, IDC_PROGRAMS)) ? PSWIZB_NEXT : 0));
                    return TRUE;
                case PSN_WIZNEXT:
                    return Answer(hDlg, Wizard->Browsed || TakeProgram(hDlg, Wizard) ? 0 : -1);
            }
            return FALSE;
    }
    return FALSE;
}

static INT_PTR CALLBACK
NameProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PWIZARD Wizard = (PWIZARD)GetWindowLongPtrW(hDlg, DWLP_USER);
    WCHAR Path[MAX_TASK_PATH];
    TS_INFO Info;
    ULONG i;

    switch (Msg)
    {
        case WM_INITDIALOG:
            Begin(hDlg, lParam);
            SendDlgItemMessageW(hDlg, IDC_NAME, EM_LIMITTEXT, _countof(Wizard->Name) - 1, 0);
            CheckRadioButton(hDlg, IDC_DAILY, IDC_DAILY + _countof(g_Kinds) - 1, IDC_DAILY);
            return TRUE;

        case WM_NOTIFY:
            switch (((NMHDR *)lParam)->code)
            {
                case PSN_SETACTIVE:
                    SetDlgItemTextW(hDlg, IDC_NAME, Wizard->Name);
                    SendDlgItemMessageW(hDlg, IDC_NAME, EM_SETSEL, 0, -1);
                    PropSheet_SetWizButtons(GetParent(hDlg), PSWIZB_BACK | PSWIZB_NEXT);
                    return TRUE;

                case PSN_WIZBACK:
                    GetDlgItemTextW(hDlg, IDC_NAME, Wizard->Name, _countof(Wizard->Name));
                    return FALSE;

                case PSN_WIZNEXT:
                    GetDlgItemTextW(hDlg, IDC_NAME, Wizard->Name, _countof(Wizard->Name));
                    StrTrimW(Wizard->Name, L" .");
                    if (!*Wizard->Name)
                    {
                        Ask(hDlg, MB_OK | MB_ICONWARNING, L"Type a name for the task.");
                        return Answer(hDlg, -1);
                    }
                    if (wcspbrk(Wizard->Name, L"\\/:*?\"<>|"))
                    {
                        ShowError(hDlg, L"Pick another name.", HRESULT_FROM_WIN32(ERROR_INVALID_NAME));
                        return Answer(hDlg, -1);
                    }
                    StringCchPrintfW(Path, _countof(Path), L"\\%s", Wizard->Name);
                    if (SUCCEEDED(TaskCall_GetInfo(Path, &Info)))
                    {
                        TaskCall_Free(Info.Owner);
                        ShowError(hDlg, L"Pick another name.", HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
                        return Answer(hDlg, -1);
                    }
                    for (i = 0; i < _countof(g_Kinds) - 1; ++i)
                    {
                        if (IsDlgButtonChecked(hDlg, IDC_DAILY + i) == BST_CHECKED)
                            break;
                    }
                    if (Wizard->Trigger.When != g_Kinds[i] &&
                        !(g_Kinds[i] == TaskWhenMonthly && Wizard->Trigger.When == TaskWhenMonthlyWeekday))
                    {
                        When_Default(&Wizard->Trigger, g_Kinds[i]);
                    }
                    return Answer(hDlg, HasClock(g_Kinds[i]) ? 0 : IDD_WIZ_USER);
            }
            return FALSE;
    }
    return FALSE;
}

static INT_PTR CALLBACK
WhenPageProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PWIZARD Wizard = (PWIZARD)GetWindowLongPtrW(hDlg, DWLP_USER);
    ULONG Idle;

    switch (Msg)
    {
        case WM_INITDIALOG:
            Wizard = Begin(hDlg, lParam);
            Wizard->hWhen = When_Create(hDlg, IDC_PLACE);
            return TRUE;

        case WM_NOTIFY:
            switch (((NMHDR *)lParam)->code)
            {
                case PSN_SETACTIVE:
                    When_Show(Wizard->hWhen, &Wizard->Trigger, 0);
                    PropSheet_SetWizButtons(GetParent(hDlg), PSWIZB_BACK | PSWIZB_NEXT);
                    return TRUE;

                case PSN_WIZNEXT:
                    if (!When_Read(Wizard->hWhen, &Wizard->Trigger, &Idle))
                        return Answer(hDlg, -1);
                    if (Wizard->Trigger.When == TaskWhenOnce && Wizard->Trigger.Start <= TaskTime_Now())
                    {
                        Ask(hDlg, MB_OK | MB_ICONWARNING, L"That moment has already passed. Pick a later one.");
                        return Answer(hDlg, -1);
                    }
                    return Answer(hDlg, 0);
            }
            return FALSE;
    }
    return FALSE;
}

static void
EnableUser(HWND hDlg)
{
    BOOL Always = IsDlgButtonChecked(hDlg, IDC_ALWAYS) == BST_CHECKED;

    EnableWindow(GetDlgItem(hDlg, IDC_USER), Always);
    EnableWindow(GetDlgItem(hDlg, IDC_PASSWORD), Always);
    EnableWindow(GetDlgItem(hDlg, IDC_CONFIRM), Always);
    EnableWindow(GetDlgItem(hDlg, IDC_USER_LABEL), Always);
    EnableWindow(GetDlgItem(hDlg, IDC_PASSWORD_LABEL), Always);
    EnableWindow(GetDlgItem(hDlg, IDC_CONFIRM_LABEL), Always);
}

static HRESULT
Create(PWIZARD Wizard)
{
    PTASKNODE Root = TaskXml_New(), Node = TaskTrigger_Write(&Wizard->Trigger), Exec;
    WCHAR Author[256] = L"";
    DWORD Size = _countof(Author);
    PWSTR Xml = NULL, Actual = NULL;
    HRESULT hr = E_OUTOFMEMORY;

    if (Root && Node)
    {
        TaskNode_Append(TaskNode_Make(Root, L"Triggers"), Node);
        Exec = TaskNode_Make(Root, L"Actions/Exec");
        TaskNode_Set(Exec, L"Command", Wizard->Program);
        TaskNode_Set(Exec, L"Arguments", *Wizard->Arguments ? Wizard->Arguments : NULL);
        TaskNode_Set(Exec, L"WorkingDirectory", *Wizard->StartIn ? Wizard->StartIn : NULL);
        if (GetUserNameW(Author, &Size))
            TaskNode_Set(Root, L"RegistrationInfo/Author", Author);
        /* As in Windows XP: a laptop on battery does it too, unless somebody says otherwise */
        TaskNode_SetBool(Root, L"Settings/DisallowStartIfOnBatteries", FALSE);
        TaskNode_SetBool(Root, L"Settings/StopIfGoingOnBatteries", FALSE);
        TaskNode_SetBool(Root, L"Settings/IdleSettings/StopOnIdleEnd", FALSE);
        Xml = TaskXml_Write(Root);
    }
    if (Xml)
    {
        StringCchPrintfW(Wizard->Path, _countof(Wizard->Path), L"\\%s", Wizard->Name);
        hr = TaskCall_Register(Wizard->Path, Xml, TS_CREATE | TS_IGNORE_REGISTERED,
                               Wizard->Always ? LOGON_PASSWORD : LOGON_INTERACTIVE,
                               Wizard->Always ? Wizard->User : NULL, Wizard->Always ? Wizard->Password : NULL,
                               &Actual, NULL, NULL);
        if (SUCCEEDED(hr))
            TaskCall_Free(Actual);
        else
            *Wizard->Path = 0;
    }
    TaskMem_Free(Xml);
    if (Node)
        TaskNode_Release(Node);
    if (Root)
        TaskNode_Release(Root);
    return hr;
}

static BOOL
TakeUser(HWND hDlg, PWIZARD Wizard)
{
    WCHAR Again[256];
    BOOL Same;

    Wizard->Always = IsDlgButtonChecked(hDlg, IDC_ALWAYS) == BST_CHECKED;
    if (!Wizard->Always)
        return TRUE;
    GetDlgItemTextW(hDlg, IDC_USER, Wizard->User, _countof(Wizard->User));
    GetDlgItemTextW(hDlg, IDC_PASSWORD, Wizard->Password, _countof(Wizard->Password));
    GetDlgItemTextW(hDlg, IDC_CONFIRM, Again, _countof(Again));
    Same = !wcscmp(Wizard->Password, Again);
    SecureZeroMemory(Again, sizeof(Again));
    if (!Same)
        Ask(hDlg, MB_OK | MB_ICONWARNING, L"The two passwords aren't the same. Type them again.");
    else if (!*Wizard->Password)
        Ask(hDlg, MB_OK | MB_ICONWARNING, L"An account without a password can only run tasks while that person is "
                                          L"signed in. %s, or give the account a password.",
            Wizard->Trigger.When == TaskWhenBoot ? L"Go back and pick \"When I log on\"" : L"Pick the first choice");
    return Same && *Wizard->Password;
}

static INT_PTR CALLBACK
UserProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PWIZARD Wizard = (PWIZARD)GetWindowLongPtrW(hDlg, DWLP_USER);
    WCHAR Name[256];
    DWORD Size = _countof(Name);
    HRESULT hr;

    switch (Msg)
    {
        case WM_INITDIALOG:
            Begin(hDlg, lParam);
            SendDlgItemMessageW(hDlg, IDC_PASSWORD, EM_LIMITTEXT, 255, 0);
            SendDlgItemMessageW(hDlg, IDC_CONFIRM, EM_LIMITTEXT, 255, 0);
            if (GetUserNameW(Name, &Size))
                SetDlgItemTextW(hDlg, IDC_USER, Name);
            CheckRadioButton(hDlg, IDC_ONLY_SIGNED_IN, IDC_ALWAYS, IDC_ONLY_SIGNED_IN);
            EnableUser(hDlg);
            return TRUE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_ONLY_SIGNED_IN || LOWORD(wParam) == IDC_ALWAYS)
                EnableUser(hDlg);
            return TRUE;

        case WM_NOTIFY:
            switch (((NMHDR *)lParam)->code)
            {
                case PSN_SETACTIVE:
                    /* Before anybody has signed in, a task that starts with the PC can't be somebody signed in */
                    EnableWindow(GetDlgItem(hDlg, IDC_ONLY_SIGNED_IN), Wizard->Trigger.When != TaskWhenBoot);
                    if (Wizard->Trigger.When == TaskWhenBoot)
                    {
                        CheckRadioButton(hDlg, IDC_ONLY_SIGNED_IN, IDC_ALWAYS, IDC_ALWAYS);
                        EnableUser(hDlg);
                    }
                    PropSheet_SetWizButtons(GetParent(hDlg), PSWIZB_BACK | PSWIZB_NEXT);
                    return TRUE;

                case PSN_WIZBACK:
                    return Answer(hDlg, HasClock(Wizard->Trigger.When) ? 0 : IDD_WIZ_NAME);

                case PSN_WIZNEXT:
                    if (!TakeUser(hDlg, Wizard))
                        return Answer(hDlg, -1);
                    if (Wizard->Always)
                    {
                        /* Try it here, where a wrong password can still be typed again */
                        hr = Create(Wizard);
                        if (SUCCEEDED(hr))
                            hr = TaskCall_Delete(Wizard->Path, FALSE);
                        if (FAILED(hr))
                        {
                            ShowError(hDlg, L"PawOS can't run the task as that user.", hr);
                            return Answer(hDlg, -1);
                        }
                        *Wizard->Path = 0;
                    }
                    return Answer(hDlg, 0);
            }
            return FALSE;
    }
    return FALSE;
}

static INT_PTR CALLBACK
DoneProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PWIZARD Wizard = (PWIZARD)GetWindowLongPtrW(hDlg, DWLP_USER);
    WCHAR Text[512];
    HRESULT hr;

    switch (Msg)
    {
        case WM_INITDIALOG:
            Begin(hDlg, lParam);
            return TRUE;

        case WM_NOTIFY:
            switch (((NMHDR *)lParam)->code)
            {
                case PSN_SETACTIVE:
                    SetDlgItemTextW(hDlg, IDC_NAME, Wizard->Name);
                    TaskTrigger_Describe(&Wizard->Trigger, Text, _countof(Text));
                    SetDlgItemTextW(hDlg, IDC_DONE_TEXT, Text);
                    PropSheet_SetWizButtons(GetParent(hDlg), PSWIZB_BACK | PSWIZB_FINISH);
                    return TRUE;

                case PSN_WIZFINISH:
                    hr = Create(Wizard);
                    if (FAILED(hr))
                    {
                        ShowError(hDlg, L"The task couldn't be set up.", hr);
                        return Answer(hDlg, TRUE);
                    }
                    Wizard->Open = IsDlgButtonChecked(hDlg, IDC_OPEN) == BST_CHECKED;
                    return Answer(hDlg, FALSE);
            }
            return FALSE;
    }
    return FALSE;
}

BOOL
ShowWizard(HWND Parent)
{
    static const struct { INT Id; DLGPROC Proc; } Pages[] =
    {
        { IDD_WIZ_HELLO, HelloProc },
        { IDD_WIZ_PROGRAM, ProgramProc },
        { IDD_WIZ_NAME, NameProc },
        { IDD_WIZ_WHEN, WhenPageProc },
        { IDD_WIZ_USER, UserProc },
        { IDD_WIZ_DONE, DoneProc },
    };
    PROPSHEETPAGEW Page[_countof(Pages)];
    PROPSHEETHEADERW Header;
    PWIZARD Wizard;
    BOOL Made;
    ULONG i;

    Wizard = TaskMem_Alloc(sizeof(*Wizard));
    if (!Wizard)
        return FALSE;
    ZeroMemory(Wizard, sizeof(*Wizard));
    ZeroMemory(Page, sizeof(Page));
    for (i = 0; i < _countof(Pages); ++i)
    {
        Page[i].dwSize = sizeof(Page[i]);
        Page[i].hInstance = g_hInstance;
        Page[i].pszTemplate = MAKEINTRESOURCEW(Pages[i].Id);
        Page[i].pfnDlgProc = Pages[i].Proc;
        Page[i].lParam = (LPARAM)Wizard;
    }
    ZeroMemory(&Header, sizeof(Header));
    Header.dwSize = sizeof(Header);
    Header.dwFlags = PSH_PROPSHEETPAGE | PSH_WIZARD | PSH_NOCONTEXTHELP | PSH_USEICONID;
    Header.hwndParent = Parent;
    Header.hInstance = g_hInstance;
    Header.pszIcon = MAKEINTRESOURCEW(IDI_TASKS);
    Header.pszCaption = L"Scheduled Task Wizard";
    Header.nPages = _countof(Pages);
    Header.ppsp = Page;
    PropertySheetW(&Header);

    Made = *Wizard->Path != 0;
    if (Made && Wizard->Open)
        ShowProperties(Parent, Wizard->Path);
    SecureZeroMemory(Wizard, sizeof(*Wizard));
    TaskMem_Free(Wizard);
    return Made;
}
