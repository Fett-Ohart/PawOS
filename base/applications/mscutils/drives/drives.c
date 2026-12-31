/*
 * PROJECT:     PawOS Drives
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shows the drives of the computer and makes teams out of them
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <btrfsioctl.h>
#include <driveteam/teamdlg.h>

#include "resource.h"

#define MAX_DISKS       64
#define WM_REFRESH      (WM_APP + 100)
#define TIMER_REFRESH   1
#define TIMER_PROGRESS  2

/* Kinds of data areas, from the Btrfs disk format */
#define DATA_AREA       0x001
#define DATA_FAST       0x008
#define DATA_SAFE       0x010

typedef enum _TEAM_TYPE { TeamUnknown, TeamFast, TeamSafe, TeamBig } TEAM_TYPE;

static HINSTANCE hInst;

/* The team that lacks a drive, and the one whose new drive is being filled */
static WCHAR HurtTeam[DRIVETEAM_NAME_LENGTH];
static WCHAR HurtLabel[128];
static WCHAR BusyTeam[DRIVETEAM_NAME_LENGTH];

/* Who lives on which disk */
typedef struct _DISK_USERS
{
    WCHAR Text[128];
} DISK_USERS, *PDISK_USERS;

static VOID
AddUser(
    _Inout_ PDISK_USERS User,
    _In_ PCWSTR Text)
{
    if (*User->Text)
        StringCchCatW(User->Text, _countof(User->Text), L", ");
    StringCchCatW(User->Text, _countof(User->Text), Text);
}

static VOID
GetDeviceName(
    _In_ WCHAR Letter,
    _Out_writes_(Size) PWSTR Name,
    _In_ ULONG Size)
{
    WCHAR Drive[] = { Letter, L':', UNICODE_NULL };

    if (!QueryDosDeviceW(Drive, Name, Size))
        *Name = UNICODE_NULL;
}

/* The way a team works is written on its data areas */
static TEAM_TYPE
GetTeamType(
    _In_ PCWSTR TeamName)
{
    WCHAR Path[DRIVETEAM_NAME_LENGTH + 1];
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    TEAM_TYPE Type = TeamUnknown;
    btrfs_usage *Usage, *Entry;
    const ULONG Size = 64 * 1024;

    StringCchPrintfW(Path, _countof(Path), L"%s\\", TeamName);
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(NtOpenFile(&Handle, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &ObjectAttributes, &Iosb,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT)))
    {
        return TeamUnknown;
    }

    Usage = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    if (Usage && NT_SUCCESS(NtFsControlFile(Handle, NULL, NULL, NULL, &Iosb, FSCTL_BTRFS_GET_USAGE,
                                            NULL, 0, Usage, Size)))
    {
        for (Entry = Usage; ; Entry = (btrfs_usage*)((PUCHAR)Entry + Entry->next_entry))
        {
            if (Entry->type & DATA_AREA)
            {
                Type = (Entry->type & DATA_SAFE) ? TeamSafe :
                       (Entry->type & DATA_FAST) ? TeamFast : TeamBig;
                break;
            }
            if (Entry->next_entry == 0)
                break;
        }
    }

    if (Usage)
        HeapFree(GetProcessHeap(), 0, Usage);
    NtClose(Handle);
    return Type;
}

static int
AddRow(
    _In_ HWND hList,
    _In_ int Image,
    _In_ PCWSTR Name,
    _In_ PCWSTR Size,
    _In_ PCWSTR Room,
    _In_ PCWSTR State)
{
    LVITEMW Item = { 0 };
    int Row;

    Item.mask = LVIF_TEXT | LVIF_IMAGE;
    Item.iItem = ListView_GetItemCount(hList);
    Item.pszText = (PWSTR)Name;
    Item.iImage = Image;
    Row = ListView_InsertItem(hList, &Item);
    if (Row >= 0)
    {
        ListView_SetItemText(hList, Row, 1, (PWSTR)Size);
        ListView_SetItemText(hList, Row, 2, (PWSTR)Room);
        ListView_SetItemText(hList, Row, 3, (PWSTR)State);
    }
    return Row;
}

static VOID
ListTeams(
    _In_ HWND hList,
    _Inout_updates_(MAX_DISKS) PDISK_USERS Users,
    _Out_ PULONG Hurt)
{
    static const PCWSTR Types[] = { L"Drive team", L"Fast team", L"Safe team", L"One big drive" };
    WCHAR Root[] = L"?:\\", Device[MAX_PATH], Label[64], Name[128], Size[32], Room[48], State[160];
    ULARGE_INTEGER Total, Free;
    DRIVETEAM_INFO Team;
    TEAM_TYPE Type;
    WCHAR Letter;
    ULONG i, j;

    for (i = 0; DriveTeamEnum(i, &Team); i++)
    {
        for (Letter = L'A'; Letter <= L'Z'; Letter++)
        {
            GetDeviceName(Letter, Device, _countof(Device));
            if (_wcsicmp(Device, Team.Name) == 0)
                break;
        }

        *Label = *Size = *Room = UNICODE_NULL;
        if (Letter <= L'Z')
        {
            Root[0] = Letter;
            if (!GetVolumeInformationW(Root, Label, _countof(Label), NULL, NULL, NULL, NULL, 0))
                *Label = UNICODE_NULL;
            if (GetDiskFreeSpaceExW(Root, NULL, &Total, &Free))
            {
                StrFormatByteSizeW(Total.QuadPart, Size, _countof(Size));
                StrFormatByteSizeW(Free.QuadPart, Room, _countof(Room));
            }
        }

        Type = GetTeamType(Team.Name);
        if (!*Label)
            StringCchCopyW(Label, _countof(Label), Types[Type]);
        if (Letter <= L'Z')
            StringCchPrintfW(Name, _countof(Name), L"%s (%c:)", Label, Letter);
        else
            StringCchCopyW(Name, _countof(Name), Label);

        if (Team.Missing == 0)
        {
            StringCchPrintfW(State, _countof(State), L"%s of %lu drives, all well", Types[Type], Team.Members);
        }
        else
        {
            StringCchPrintfW(State, _countof(State), L"%s: %lu of %lu drives missing!",
                             Types[Type], Team.Missing, Team.Members);
            ++*Hurt;
            if (Type == TeamSafe && !*HurtTeam)
            {
                StringCchCopyW(HurtTeam, _countof(HurtTeam), Team.Name);
                StringCchCopyW(HurtLabel, _countof(HurtLabel), Name);
            }
        }
        if (_wcsicmp(Team.Name, BusyTeam) == 0)
            StringCchPrintfW(State, _countof(State), L"%s, filling the new drive", Types[Type]);
        AddRow(hList, 0, Name, Size, Room, State);

        StringCchPrintfW(State, _countof(State), L"In the team %s", Name);
        for (j = 0; j < min(Team.Members - Team.Missing, _countof(Team.Disks)); j++)
        {
            if (Team.Disks[j] < MAX_DISKS)
                AddUser(&Users[Team.Disks[j]], State);
        }
    }
}

/* The letters of the partitions that are not in a team */
static VOID
FindLetters(
    _Inout_updates_(MAX_DISKS) PDISK_USERS Users)
{
    WCHAR Root[] = L"?:\\", Path[] = L"\\\\.\\?:", Text[] = L"?:";
    STORAGE_DEVICE_NUMBER Number;
    HANDLE Handle;
    WCHAR Letter;
    DWORD Bytes;

    for (Letter = L'A'; Letter <= L'Z'; Letter++)
    {
        Root[0] = Path[4] = Text[0] = Letter;
        if (GetDriveTypeW(Root) != DRIVE_FIXED)
            continue;

        Handle = CreateFileW(Path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_EXISTING, 0, NULL);
        if (Handle == INVALID_HANDLE_VALUE)
            continue;
        if (DeviceIoControl(Handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &Number, sizeof(Number), &Bytes, NULL) &&
            Number.DeviceType == FILE_DEVICE_DISK && Number.DeviceNumber < MAX_DISKS)
        {
            WCHAR Device[MAX_PATH];

            GetDeviceName(Letter, Device, _countof(Device));
            if (_wcsnicmp(Device, L"\\Device\\Btrfs{", 14) != 0)
                AddUser(&Users[Number.DeviceNumber], Text);
        }
        CloseHandle(Handle);
    }
}

static VOID
ShowProgress(
    _In_ HWND hDlg)
{
    WCHAR Text[160];

    StringCchPrintfW(Text, _countof(Text),
                     L"Putting the second copies on the new drive: %lu%% done. You can keep using PawOS, "
                     L"and close this window if you like.", DriveTeamRepairProgress(BusyTeam));
    SetDlgItemTextW(hDlg, IDC_STATE, Text);
}

/* Lets the user pick a drive from a small menu, and puts it in the place of the lost one */
static VOID
ReplaceLost(
    _In_ HWND hDlg)
{
    WCHAR Text[256], Size[32];
    DRIVETEAM_DISK Disk;
    DRIVETEAM_INFO Team;
    HMENU hMenu;
    RECT Rect;
    ULONG i, j, Choice, Found = 0;
    BOOL Member;
    HCURSOR hOldCursor;
    NTSTATUS Status;

    for (i = 0; ; i++)
    {
        if (!DriveTeamEnum(i, &Team))
            return;
        if (_wcsicmp(Team.Name, HurtTeam) == 0)
            break;
    }

    hMenu = CreatePopupMenu();
    if (!hMenu)
        return;
    for (i = 0; i < MAX_DISKS; i++)
    {
        if (!NT_SUCCESS(DriveTeamQueryDisk(i, &Disk)) || Disk.Removable || Disk.HasSystem || !Disk.Size)
            continue;
        for (Member = FALSE, j = 0; j < min(Team.Members - Team.Missing, _countof(Team.Disks)); j++)
            Member |= (Team.Disks[j] == i);
        if (Member)
            continue;

        StrFormatByteSizeW(Disk.Size, Size, _countof(Size));
        StringCchPrintfW(Text, _countof(Text), L"%lu: %s (%s)", i, *Disk.Model ? Disk.Model : L"Drive", Size);
        AppendMenuW(hMenu, MF_STRING, IDM_FIRST_DISK + i, Text);
        Found++;
    }
    if (!Found)
        AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, L"No other drive found. Put a new one in the computer first.");

    GetWindowRect(GetDlgItem(hDlg, IDC_REPLACE), &Rect);
    Choice = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_BOTTOMALIGN, Rect.left, Rect.top, 0, hDlg, NULL);
    DestroyMenu(hMenu);
    if (Choice < IDM_FIRST_DISK || !NT_SUCCESS(DriveTeamQueryDisk(Choice - IDM_FIRST_DISK, &Disk)))
        return;

    StrFormatByteSizeW(Disk.Size, Size, _countof(Size));
    StringCchPrintfW(Text, _countof(Text),
                     L"EVERYTHING on this drive will be erased, right now:\n\n      %lu: %s (%s)\n\n"
                     L"Then it takes the place of the lost drive in %s.\n\nGo ahead?",
                     Disk.Number, *Disk.Model ? Disk.Model : L"Drive", Size, HurtLabel);
    if (MessageBoxW(hDlg, Text, L"Erase this drive?", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
        return;

    hOldCursor = SetCursor(LoadCursorW(NULL, (PCWSTR)IDC_WAIT));
    Status = DriveTeamReplaceMissing(HurtTeam, Disk.Number);
    SetCursor(hOldCursor);
    if (!NT_SUCCESS(Status))
    {
        StringCchPrintfW(Text, _countof(Text),
                         Status == STATUS_DISK_FULL ? L"This drive is too small for the team."
                             : L"That didn't work, the team is as it was before.\n\nError 0x%08lx", Status);
        MessageBoxW(hDlg, Text, L"Drives", MB_ICONERROR | MB_OK);
    }
    else
    {
        StringCchCopyW(BusyTeam, _countof(BusyTeam), HurtTeam);
        SetTimer(hDlg, TIMER_PROGRESS, 1000, NULL);
    }
}

static VOID
Refresh(
    _In_ HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_LIST);
    HCURSOR hOldCursor = SetCursor(LoadCursorW(NULL, (PCWSTR)IDC_WAIT));
    DISK_USERS Users[MAX_DISKS];
    DRIVETEAM_DISK Disk;
    WCHAR Name[128], Size[32];
    ULONG i, Hurt = 0, Usable = 0;

    ZeroMemory(Users, sizeof(Users));
    SendMessageW(hList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(hList);

    *HurtTeam = UNICODE_NULL;
    ListTeams(hList, Users, &Hurt);
    FindLetters(Users);

    for (i = 0; i < MAX_DISKS; i++)
    {
        if (!NT_SUCCESS(DriveTeamQueryDisk(i, &Disk)) || Disk.Size == 0)
            continue;

        if (!Disk.Removable && !Disk.HasSystem)
            Usable++;
        StringCchPrintfW(Name, _countof(Name), L"%lu: %s", Disk.Number, *Disk.Model ? Disk.Model : L"Drive");
        StrFormatByteSizeW(Disk.Size, Size, _countof(Size));
        AddRow(hList, 0, Name, Size, L"", *Users[i].Text ? Users[i].Text : L"No files that PawOS can open");
    }

    SendMessageW(hList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hList, NULL, TRUE);

    if (*BusyTeam)
    {
        ShowProgress(hDlg);
    }
    else if (Hurt)
    {
        SetDlgItemTextW(hDlg, IDC_STATE,
                        L"A drive is missing from a team. A safe team keeps all your files, but the next drive must not "
                        L"fail too. Check its cables, or put a new drive in its place.");
    }
    else
    {
        SetDlgItemTextW(hDlg, IDC_STATE,
                        Usable >= 2 ? L"Got several drives? They can work as one: safe, fast, or simply big."
                                    : L"A team needs two drives besides the one PawOS runs from.");
    }
    EnableWindow(GetDlgItem(hDlg, IDC_TEAMUP), Usable >= 2);
    ShowWindow(GetDlgItem(hDlg, IDC_REPLACE), (*HurtTeam && !*BusyTeam) ? SW_SHOW : SW_HIDE);
    SetCursor(hOldCursor);
}

static VOID
InitList(
    _In_ HWND hDlg)
{
    static const struct { PCWSTR Name; int Percent; } Columns[] =
        {{ L"Name", 36 }, { L"Size", 13 }, { L"Free", 13 }, { L"How it's doing", 38 }};
    HWND hList = GetDlgItem(hDlg, IDC_LIST);
    HIMAGELIST hImages;
    LVCOLUMNW Column;
    RECT Rect;
    ULONG i;

    ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
    hImages = ImageList_Create(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                               ILC_COLOR32 | ILC_MASK, 1, 1);
    ImageList_AddIcon(hImages, LoadIconW(hInst, MAKEINTRESOURCEW(IDI_DRIVES)));
    ListView_SetImageList(hList, hImages, LVSIL_SMALL);

    GetClientRect(hList, &Rect);
    Rect.right -= GetSystemMetrics(SM_CXVSCROLL);
    for (i = 0; i < _countof(Columns); i++)
    {
        Column.mask = LVCF_TEXT | LVCF_WIDTH;
        Column.pszText = (PWSTR)Columns[i].Name;
        Column.cx = Rect.right * Columns[i].Percent / 100;
        ListView_InsertColumn(hList, i, &Column);
    }
}

static INT_PTR CALLBACK
DrivesDlgProc(
    _In_ HWND hDlg,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)LoadIconW(hInst, MAKEINTRESOURCEW(IDI_DRIVES)));
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)LoadIconW(hInst, MAKEINTRESOURCEW(IDI_DRIVES)));
            InitList(hDlg);
            PostMessageW(hDlg, WM_REFRESH, 0, 0);
            return TRUE;

        case WM_REFRESH:
            Refresh(hDlg);
            return TRUE;

        /* A drive came or went. Give the drivers a moment, and take a burst of these as one. */
        case WM_DEVICECHANGE:
            SetTimer(hDlg, TIMER_REFRESH, 1500, NULL);
            return TRUE;

        case WM_TIMER:
            if (wParam == TIMER_PROGRESS)
            {
                if (DriveTeamRepairProgress(BusyTeam) < 100)
                {
                    ShowProgress(hDlg);
                    return TRUE;
                }
                KillTimer(hDlg, TIMER_PROGRESS);
                *BusyTeam = UNICODE_NULL;
                Refresh(hDlg);
                return TRUE;
            }
            KillTimer(hDlg, TIMER_REFRESH);
            Refresh(hDlg);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_REPLACE:
                    ReplaceLost(hDlg);
                    Refresh(hDlg);
                    return TRUE;

                case IDC_REFRESH:
                    Refresh(hDlg);
                    return TRUE;

                case IDC_TEAMUP:
                {
                    /* These teams hold files, not PawOS itself, so there's no need for a boot loader */
                    DRIVETEAM_DIALOG Team = { 0 };

                    Team.Gpt = TRUE;
                    Team.Label = L"Team";
                    if (DriveTeamDialog(hDlg, hInst, &Team) == IDOK)
                        MessageBoxW(hDlg, L"The drives are a team now, and ready to use.", L"Drives", MB_ICONINFORMATION | MB_OK);
                    Refresh(hDlg);
                    return TRUE;
                }

                case IDCANCEL:
                    EndDialog(hDlg, 0);
                    return TRUE;
            }
            break;
    }

    return FALSE;
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    INITCOMMONCONTROLSEX Controls = { sizeof(Controls), ICC_LISTVIEW_CLASSES };

    hInst = hInstance;
    InitCommonControlsEx(&Controls);
    DialogBoxParamW(hInstance, MAKEINTRESOURCEW(IDD_DRIVES), NULL, DrivesDlgProc, 0);
    return 0;
}
