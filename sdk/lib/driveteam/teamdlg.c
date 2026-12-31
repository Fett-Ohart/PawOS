/*
 * PROJECT:     PawOS drive teams
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The "Team up drives" window that Setup and Drives share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#define UNICODE
#define WIN32_NO_STATUS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <commctrl.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <ndk/rtlfuncs.h>
#include <driveteam/teamdlg.h>

#define MAX_DRIVES  64
#define WM_TEAMDONE (WM_APP + 1)
#define TEAM_LABEL  32

typedef struct _TEAM_CONTEXT
{
    PDRIVETEAM_DIALOG Team;
    HWND hDlg;
    BOOL Filling;
    BOOL Busy;
    BTRFS_TEAM_KIND Kind;
    WCHAR Label[TEAM_LABEL];
    ULONG DriveCount;
    DRIVETEAM_DISK Drives[MAX_DRIVES];
} TEAM_CONTEXT, *PTEAM_CONTEXT;

static VOID
FillDrives(
    _Inout_ PTEAM_CONTEXT Context,
    _In_ HWND hList)
{
    LVCOLUMNW Column;
    LVITEMW Item;
    RECT Rect;
    ULONG i;
    int Row;
    WCHAR Text[128];
    static const struct { PCWSTR Name; int Percent; } Columns[] =
        {{ L"Drive", 52 }, { L"Size", 18 }, { L"Good to know", 30 }};

    ListView_SetExtendedListViewStyle(hList, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
    GetClientRect(hList, &Rect);
    Rect.right -= GetSystemMetrics(SM_CXVSCROLL);

    for (i = 0; i < _countof(Columns); i++)
    {
        Column.mask = LVCF_TEXT | LVCF_WIDTH;
        Column.pszText = (PWSTR)Columns[i].Name;
        Column.cx = Rect.right * Columns[i].Percent / 100;
        ListView_InsertColumn(hList, i, &Column);
    }

    for (i = 0; i < MAX_DRIVES; i++)
    {
        PDRIVETEAM_DISK Drive = &Context->Drives[Context->DriveCount];

        if (!NT_SUCCESS(DriveTeamQueryDisk(i, Drive)))
            continue;

        /* No sticks, no cards, and not the ground we stand on */
        if (Drive->Removable || Drive->HasSystem || Drive->Size == 0)
            continue;

        StringCchPrintfW(Text, _countof(Text), L"%lu: %s", Drive->Number,
                         *Drive->Model ? Drive->Model : L"Drive");
        Item.mask = LVIF_TEXT | LVIF_PARAM;
        Item.iItem = Context->DriveCount;
        Item.iSubItem = 0;
        Item.pszText = Text;
        Item.lParam = Context->DriveCount;
        Row = ListView_InsertItem(hList, &Item);
        if (Row < 0)
            continue;

        StrFormatByteSizeW(Drive->Size, Text, _countof(Text));
        ListView_SetItemText(hList, Row, 1, Text);
        if (Drive->External)
            ListView_SetItemText(hList, Row, 2, L"On USB, don't unplug it");
        Context->DriveCount++;
    }
}

static ULONG
GetChosen(
    _In_ PTEAM_CONTEXT Context,
    _Out_writes_(BTRFS_TEAM_MAX) PULONG Chosen,
    _Out_writes_(BTRFS_TEAM_MAX) PULONGLONG Sizes)
{
    HWND hList = GetDlgItem(Context->hDlg, IDC_TEAM_DRIVES);
    ULONG Count = 0, i;

    for (i = 0; i < Context->DriveCount; i++)
    {
        if (!ListView_GetCheckState(hList, i))
            continue;
        if (Count < BTRFS_TEAM_MAX)
        {
            Chosen[Count] = i;
            Sizes[Count] = Context->Drives[i].Size;
        }
        Count++;
    }
    return Count;
}

static BTRFS_TEAM_KIND
GetKind(
    _In_ HWND hDlg)
{
    if (IsDlgButtonChecked(hDlg, IDC_TEAM_FAST))
        return BtrfsTeamFast;
    if (IsDlgButtonChecked(hDlg, IDC_TEAM_BIG))
        return BtrfsTeamBig;
    return BtrfsTeamSafe;
}

static VOID
UpdateRoom(
    _In_ PTEAM_CONTEXT Context)
{
    ULONG Chosen[BTRFS_TEAM_MAX], Count, i;
    ULONGLONG Sizes[BTRFS_TEAM_MAX], Room = 0;
    PCWSTR Hint = L"";
    WCHAR Text[96], Size[32];

    Count = GetChosen(Context, Chosen, Sizes);
    if (Count >= 2 && Count <= BTRFS_TEAM_MAX)
    {
        /* Each drive gives up its first part to the boot loader */
        for (i = 0; i < Count; i++)
            Sizes[i] -= min(Sizes[i], Context->Team->BootSize);
        Room = DriveTeamCapacity(Sizes, Count, GetKind(Context->hDlg));
    }

    if (Room)
    {
        StrFormatByteSizeW(Room, Size, _countof(Size));
        StringCchPrintfW(Text, _countof(Text), L"Room for your files: about %s", Size);
    }
    else
    {
        *Text = UNICODE_NULL;
    }
    SetDlgItemTextW(Context->hDlg, IDC_TEAM_ROOM, Text);

    if (Context->DriveCount < 2)
        Hint = L"A team needs at least two drives. PawOS found fewer that it can use.";
    else if (Count < 2)
        Hint = L"Pick at least two drives.";
    else if (Count > BTRFS_TEAM_MAX)
        Hint = L"That's too many. A team can have up to eight drives.";
    else if (!Room)
        Hint = L"One of these drives is too small for a team.";
    SetDlgItemTextW(Context->hDlg, IDC_TEAM_HINT, Hint);

    EnableWindow(GetDlgItem(Context->hDlg, IDOK), Room != 0);
}

static DWORD WINAPI
TeamThread(
    _In_ LPVOID Parameter)
{
    PTEAM_CONTEXT Context = Parameter;
    PDRIVETEAM_DIALOG Team = Context->Team;
    NTSTATUS Status;
    GUID Id;

    Status = DriveTeamCreate(Team->Disks, Team->Count, Context->Kind,
                             *Context->Label ? Context->Label : NULL,
                             Team->Gpt, Team->BootSize, &Id);
    if (NT_SUCCESS(Status))
        Status = DriveTeamGetName(&Id, Team->Name, 60);
    if (NT_SUCCESS(Status) && Team->Finish)
        Status = Team->Finish(Team->Disks, Team->Count);

    PostMessageW(Context->hDlg, WM_TEAMDONE, (WPARAM)Status, 0);
    return 0;
}

static VOID
SetBusy(
    _Inout_ PTEAM_CONTEXT Context,
    _In_ BOOL Busy)
{
    static const USHORT Controls[] = { IDC_TEAM_DRIVES, IDC_TEAM_SAFE, IDC_TEAM_FAST,
                                       IDC_TEAM_BIG, IDC_TEAM_NAME, IDOK, IDCANCEL };
    ULONG i;

    Context->Busy = Busy;
    for (i = 0; i < _countof(Controls); i++)
        EnableWindow(GetDlgItem(Context->hDlg, Controls[i]), !Busy);
    SetCursor(LoadCursorW(NULL, (PCWSTR)(Busy ? IDC_WAIT : IDC_ARROW)));
}

static VOID
StartTeam(
    _Inout_ PTEAM_CONTEXT Context)
{
    PDRIVETEAM_DIALOG Team = Context->Team;
    ULONG Chosen[BTRFS_TEAM_MAX], Count, i;
    ULONGLONG Sizes[BTRFS_TEAM_MAX];
    WCHAR Text[1024], Line[128], Size[32];
    HANDLE hThread;

    Count = GetChosen(Context, Chosen, Sizes);
    if (Count < 2 || Count > BTRFS_TEAM_MAX)
        return;

    StringCchCopyW(Text, _countof(Text), L"EVERYTHING on these drives will be erased, right now:\n\n");
    for (i = 0; i < Count; i++)
    {
        PDRIVETEAM_DISK Drive = &Context->Drives[Chosen[i]];

        Team->Disks[i] = Drive->Number;
        StrFormatByteSizeW(Drive->Size, Size, _countof(Size));
        StringCchPrintfW(Line, _countof(Line), L"      %lu: %s (%s)\n", Drive->Number,
                         *Drive->Model ? Drive->Model : L"Drive", Size);
        StringCchCatW(Text, _countof(Text), Line);
    }
    StringCchCatW(Text, _countof(Text),
                  L"\nThis can't be undone. Is there nothing on them that you still need?\n\n"
                  L"Yes: erase them and make the team.\nNo: leave everything as it is.");
    if (MessageBoxW(Context->hDlg, Text, L"Erase these drives?",
                    MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
    {
        return;
    }

    Team->Count = Count;
    Context->Kind = GetKind(Context->hDlg);
    GetDlgItemTextW(Context->hDlg, IDC_TEAM_NAME, Context->Label, _countof(Context->Label));
    SetDlgItemTextW(Context->hDlg, IDC_TEAM_HINT, L"Teaming up the drives. This takes a moment...");
    SetBusy(Context, TRUE);

    hThread = CreateThread(NULL, 0, TeamThread, Context, 0, NULL);
    if (hThread)
        CloseHandle(hThread);
    else
        PostMessageW(Context->hDlg, WM_TEAMDONE, (WPARAM)STATUS_INSUFFICIENT_RESOURCES, 0);
}

static INT_PTR CALLBACK
TeamDlgProc(
    _In_ HWND hDlg,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    PTEAM_CONTEXT Context = (PTEAM_CONTEXT)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
            Context = (PTEAM_CONTEXT)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
            Context->hDlg = hDlg;
            Context->Filling = TRUE;
            FillDrives(Context, GetDlgItem(hDlg, IDC_TEAM_DRIVES));
            ListView_SetItemState(GetDlgItem(hDlg, IDC_TEAM_DRIVES), 0, LVIS_FOCUSED, LVIS_FOCUSED);
            Context->Filling = FALSE;
            CheckRadioButton(hDlg, IDC_TEAM_SAFE, IDC_TEAM_BIG, IDC_TEAM_SAFE);
            SendDlgItemMessageW(hDlg, IDC_TEAM_NAME, EM_LIMITTEXT, _countof(Context->Label) - 1, 0);
            SetDlgItemTextW(hDlg, IDC_TEAM_NAME, Context->Team->Label ? Context->Team->Label : L"");
            UpdateRoom(Context);
            return TRUE;

        case WM_NOTIFY:
        {
            LPNMLISTVIEW Notify = (LPNMLISTVIEW)lParam;

            if (Notify->hdr.idFrom == IDC_TEAM_DRIVES && Notify->hdr.code == LVN_ITEMCHANGED &&
                (Notify->uChanged & LVIF_STATE) &&
                ((Notify->uNewState ^ Notify->uOldState) & LVIS_STATEIMAGEMASK) &&
                Context && !Context->Filling && !Context->Busy)
            {
                UpdateRoom(Context);
            }
            break;
        }

        case WM_SETCURSOR:
            if (Context && Context->Busy)
            {
                SetCursor(LoadCursorW(NULL, (PCWSTR)IDC_WAIT));
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, TRUE);
                return TRUE;
            }
            break;

        case WM_COMMAND:
            if (!Context || Context->Busy)
                break;
            switch (LOWORD(wParam))
            {
                case IDC_TEAM_SAFE:
                case IDC_TEAM_FAST:
                case IDC_TEAM_BIG:
                    UpdateRoom(Context);
                    return TRUE;

                case IDOK:
                    StartTeam(Context);
                    return TRUE;

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;

        case WM_TEAMDONE:
        {
            NTSTATUS Status = (NTSTATUS)wParam;
            WCHAR Text[256];

            SetBusy(Context, FALSE);
            if (NT_SUCCESS(Status))
            {
                EndDialog(hDlg, IDOK);
                return TRUE;
            }

            if (Status == STATUS_DEVICE_BUSY || Status == STATUS_ACCESS_DENIED || Status == STATUS_SHARING_VIOLATION)
            {
                StringCchCopyW(Text, _countof(Text),
                               L"One of these drives is in use. Close the programs and windows that "
                               L"have something open on it, then try again.");
            }
            else
            {
                StringCchPrintfW(Text, _countof(Text),
                                 L"That didn't work, the drives could not be teamed up.\n\nError 0x%08lx", Status);
            }
            MessageBoxW(hDlg, Text, L"Team Up Drives", MB_ICONERROR | MB_OK);
            UpdateRoom(Context);
            return TRUE;
        }
    }

    return FALSE;
}

INT_PTR
DriveTeamDialog(
    _In_opt_ HWND hParent,
    _In_ HINSTANCE hInstance,
    _Inout_ PDRIVETEAM_DIALOG Team)
{
    INITCOMMONCONTROLSEX Controls = { sizeof(Controls), ICC_LISTVIEW_CLASSES };
    PTEAM_CONTEXT Context;
    INT_PTR Result;

    Context = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Context));
    if (!Context)
        return -1;

    InitCommonControlsEx(&Controls);
    Context->Team = Team;
    Result = DialogBoxParamW(hInstance, MAKEINTRESOURCEW(IDD_DRIVETEAM), hParent,
                             TeamDlgProc, (LPARAM)Context);
    HeapFree(GetProcessHeap(), 0, Context);
    return Result;
}
