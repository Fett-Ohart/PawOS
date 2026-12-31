/*
 * PROJECT:     PawOS User Accounts
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The simple window: who uses this PC, their names, pictures and passwords
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Tasks and words are those of "User Accounts" in Windows XP. The window with
 * users and groups for experts is still there, see UsrmgrApplet() in usrmgr.c.
 */

#define COBJMACROS
#include "usrmgr.h"
#include <wingdi.h>
#include <winreg.h>
#include <windowsx.h>
#include <commdlg.h>
#include <lmcons.h>
#include <sddl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <userenv.h>
#include <strsafe.h>
#include <objidl.h>
#include <gdiplus.h>
#include <reactos/pawui.h>

/* userenv.dll, privacy.c */
BOOL WINAPI PawSetFolderPrivacy(PCWSTR FolderPath, PSID User, BOOL KeepAdminsOut);

#define MAX_ACCOUNTS    64
#define MAX_ITEMS       128
#define PICTURE_SIZE    160
#define BUILTIN_COUNT   12
#define NAME_LIMIT      20

typedef struct _ACCOUNT
{
    WCHAR Name[UNLEN + 1];
    WCHAR Shown[UNLEN + 1];
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    BOOL Admin, Off, Guest, BuiltIn, HasPassword, Me;
    HBITMAP hPicture;
} ACCOUNT, *PACCOUNT;

enum { PAGE_MAIN, PAGE_ACCOUNT, PAGE_NAME, PAGE_PASSWORD, PAGE_REMOVE, PAGE_PICTURE, PAGE_TYPE, PAGE_CREATE, PAGE_DELETE, PAGE_GUEST };

enum { ITEM_TEXT, ITEM_HEADING, ITEM_LINK, ITEM_ACCOUNT, ITEM_SWITCH, ITEM_RADIO, ITEM_PICTURE, ITEM_BUTTON, ITEM_EDIT };

enum
{
    DO_NOTHING, DO_BACK, DO_CREATE, DO_ACCOUNT, DO_WELCOME, DO_FAST, DO_EXPERT, DO_NAME, DO_PASSWORD, DO_NOPASSWORD,
    DO_PICTURE, DO_TYPE, DO_DELETE, DO_PRIVATE, DO_ADMIN, DO_LIMITED, DO_BUILTIN, DO_BROWSE, DO_SAVE, DO_KEEPFILES,
    DO_DELETEFILES, DO_GUESTSWITCH
};

typedef struct _ITEM
{
    BYTE Kind;
    BYTE Style;         /* PAWUI_PLAIN and so on, for buttons */
    BYTE State;         /* PAWUI_CHOSEN: on. PAWUI_DISABLED: can't be clicked */
    INT Do, Number;
    RECT Rect;
    WCHAR Text[256];
    WCHAR Below[256];
    HWND hEdit;
} ITEM, *PITEM;

static struct
{
    HWND hWnd;
    PAWUI Ui;
    INT Page, Chosen;
    ACCOUNT Accounts[MAX_ACCOUNTS];
    INT Count;
    BOOL IAmAdmin;

    ITEM Items[MAX_ITEMS];
    INT ItemCount, Hot, Focus, Scroll, Height;
    BOOL ShowFocus;
    INT y;                      /* while a page is put together */
    WCHAR Title[128], Message[256];
    HWND hName, hOld, hNew, hAgain;
    BOOL NewAdmin;
    HBITMAP hBuiltIn[BUILTIN_COUNT];
    WNDPROC OldEdit;
} App;

static VOID ShowPage(INT Page);

#define S(Size) PawUi_Scale(&App.Ui, Size)

static PCWSTR
Text(UINT Id, ...)
{
    static WCHAR Buffers[4][256];
    static INT Next = 0;
    WCHAR Format[256] = L"";
    PWSTR Buffer = Buffers[Next++ & 3];
    va_list Arguments;

    LoadStringW(hApplet, Id, Format, _countof(Format));
    va_start(Arguments, Id);
    StringCchVPrintfW(Buffer, _countof(Buffers[0]), Format, Arguments);
    va_end(Arguments);
    return Buffer;
}

static INT
Ask(UINT Id, UINT Flags, PCWSTR Argument)
{
    WCHAR Question[512], Format[512] = L"", Title[64] = L"";

    LoadStringW(hApplet, Id, Format, _countof(Format));
    LoadStringW(hApplet, IDS_CPLNAME, Title, _countof(Title));
    StringCchPrintfW(Question, _countof(Question), Format, Argument ? Argument : L"");
    return MessageBoxW(App.hWnd, Question, Title, Flags);
}

/* WHO THERE IS ***************************************************************/

static BOOL
SidOf(PCWSTR Name, PSID Sid, DWORD Size)
{
    WCHAR Domain[DNLEN + 1], Computer[MAX_COMPUTERNAME_LENGTH + 1], Full[UNLEN + MAX_COMPUTERNAME_LENGTH + 3];
    DWORD Length = _countof(Domain), ComputerLength = _countof(Computer);
    SID_NAME_USE Use;

    /* With the PC's name in front: somebody may be called like the PC */
    if (GetComputerNameW(Computer, &ComputerLength))
    {
        DWORD Size2 = Size;

        StringCchPrintfW(Full, _countof(Full), L"%s\\%s", Computer, Name);
        if (LookupAccountNameW(NULL, Full, Sid, &Size2, Domain, &Length, &Use))
            return TRUE;
        Length = _countof(Domain);
    }
    return LookupAccountNameW(NULL, Name, Sid, &Size, Domain, &Length, &Use);
}

/* The groups have other names in other languages */
static BOOL
GroupName(DWORD Rid, PWSTR Name, DWORD Length)
{
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_NT_AUTHORITY };
    WCHAR Domain[DNLEN + 1];
    DWORD DomainLength = _countof(Domain);
    SID_NAME_USE Use;
    PSID Sid;
    BOOL Result;

    if (!AllocateAndInitializeSid(&Authority, 2, SECURITY_BUILTIN_DOMAIN_RID, Rid, 0, 0, 0, 0, 0, 0, &Sid))
        return FALSE;
    Result = LookupAccountSidW(NULL, Sid, Name, &Length, Domain, &DomainLength, &Use);
    FreeSid(Sid);
    return Result;
}

static VOID
ReadAdmins(VOID)
{
    WCHAR Group[GNLEN + 1];
    LOCALGROUP_MEMBERS_INFO_0 *Members = NULL;
    DWORD Read = 0, Total = 0, i;
    DWORD_PTR Resume = 0;
    NET_API_STATUS Status;
    INT k;

    if (!GroupName(DOMAIN_ALIAS_RID_ADMINS, Group, _countof(Group)))
        return;
    do
    {
        Status = NetLocalGroupGetMembers(NULL, Group, 0, (PBYTE *)&Members, MAX_PREFERRED_LENGTH, &Read, &Total, &Resume);
        if ((Status != NERR_Success && Status != ERROR_MORE_DATA) || !Members)
            break;
        for (i = 0; i < Read; i++)
        {
            for (k = 0; k < App.Count; k++)
            {
                if (EqualSid(Members[i].lgrmi0_sid, App.Accounts[k].Sid))
                    App.Accounts[k].Admin = TRUE;
            }
        }
        NetApiBufferFree(Members);
        Members = NULL;
    } while (Status == ERROR_MORE_DATA && Read);
}

static BOOL
PasswordIsEmpty(PCWSTR Name)
{
    HANDLE hToken;

    if (LogonUserW((PWSTR)Name, L".", L"", LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &hToken))
    {
        CloseHandle(hToken);
        return TRUE;
    }
    /* Right, but the rules don't let it in */
    return GetLastError() == ERROR_ACCOUNT_RESTRICTION;
}

static VOID
FreeAccounts(VOID)
{
    INT i;

    for (i = 0; i < App.Count; i++)
    {
        if (App.Accounts[i].hPicture)
            DeleteObject(App.Accounts[i].hPicture);
    }
    App.Count = 0;
}

static VOID
ReadAccounts(VOID)
{
    WCHAR Chosen[UNLEN + 1] = L"", Me[UNLEN + 1] = L"";
    USER_INFO_20 *Info = NULL;
    DWORD Read = 0, Total = 0, Resume = 0, i, Length = _countof(Me);
    NET_API_STATUS Status;
    INT k, Admins = 0;

    if (App.Chosen >= 0 && App.Chosen < App.Count)
        StringCchCopyW(Chosen, _countof(Chosen), App.Accounts[App.Chosen].Name);
    FreeAccounts();
    GetUserNameW(Me, &Length);

    do
    {
        Status = NetUserEnum(NULL, 20, FILTER_NORMAL_ACCOUNT, (PBYTE *)&Info, MAX_PREFERRED_LENGTH, &Read, &Total, &Resume);
        if ((Status != NERR_Success && Status != ERROR_MORE_DATA) || !Info)
            break;
        for (i = 0; i < Read && App.Count < MAX_ACCOUNTS; i++)
        {
            PACCOUNT Account = &App.Accounts[App.Count];
            PCWSTR FullName = Info[i].usri20_full_name;

            ZeroMemory(Account, sizeof(*Account));
            StringCchCopyW(Account->Name, _countof(Account->Name), Info[i].usri20_name);
            StringCchCopyW(Account->Shown, _countof(Account->Shown), FullName && FullName[0] ? FullName : Info[i].usri20_name);
            Account->Off = !!(Info[i].usri20_flags & UF_ACCOUNTDISABLE);
            Account->Guest = Info[i].usri20_user_id == DOMAIN_USER_RID_GUEST;
            Account->BuiltIn = Info[i].usri20_user_id == DOMAIN_USER_RID_ADMIN;
            Account->Me = _wcsicmp(Account->Name, Me) == 0;
            if (!SidOf(Account->Name, Account->Sid, sizeof(Account->Sid)))
                continue;
            Account->hPicture = PawUi_UserPicture(Account->Name);
            App.Count++;
        }
        NetApiBufferFree(Info);
        Info = NULL;
    } while (Status == ERROR_MORE_DATA && Read);

    ReadAdmins();
    App.IAmAdmin = IsUserAnAdmin();

    for (k = 0; k < App.Count; k++)
    {
        if (App.Accounts[k].Admin && !App.Accounts[k].BuiltIn && !App.Accounts[k].Off)
            Admins++;
    }

    /* Like on the welcome screen: the built-in Administrator shows up only while there's no other one */
    for (k = 0; k < App.Count; k++)
    {
        PACCOUNT Account = &App.Accounts[k];

        if ((Account->BuiltIn && Admins && !Account->Me) || (Account->Off && !Account->Guest))
        {
            if (Account->hPicture)
                DeleteObject(Account->hPicture);
            App.Count--;
            MoveMemory(Account, Account + 1, (App.Count - k) * sizeof(*Account));
            k--;
            continue;
        }
        Account->HasPassword = !Account->Guest && !PasswordIsEmpty(Account->Name);
    }

    App.Chosen = -1;
    for (k = 0; k < App.Count; k++)
    {
        if (Chosen[0] && _wcsicmp(App.Accounts[k].Name, Chosen) == 0)
            App.Chosen = k;
    }
}

static INT
CountAdmins(VOID)
{
    INT i, Admins = 0;

    for (i = 0; i < App.Count; i++)
        Admins += App.Accounts[i].Admin && !App.Accounts[i].Off;
    return Admins;
}

static BOOL
IsSignedIn(PACCOUNT Account)
{
    PWSTR Sid;
    HKEY hKey;
    LONG Error;

    if (!ConvertSidToStringSidW(Account->Sid, &Sid))
        return FALSE;
    Error = RegOpenKeyExW(HKEY_USERS, Sid, 0, KEY_QUERY_VALUE, &hKey);
    LocalFree(Sid);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(hKey);
    return Error == ERROR_SUCCESS || Error == ERROR_ACCESS_DENIED;
}

/* SETTINGS *******************************************************************/

static const WCHAR WinlogonKey[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon";
static const WCHAR PolicyKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";

static DWORD
ReadMachine(PCWSTR Key, PCWSTR Name, DWORD Default)
{
    DWORD Value = Default, Size = sizeof(Value), Type = 0;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Key, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, Name, NULL, &Type, (PBYTE)&Value, &Size) != ERROR_SUCCESS || Type != REG_DWORD)
            Value = Default;
        RegCloseKey(hKey);
    }
    return Value;
}

static VOID
WriteMachine(PCWSTR Key, PCWSTR Name, DWORD Value)
{
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Key, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hKey, Name, 0, REG_DWORD, (PBYTE)&Value, sizeof(Value));
        RegCloseKey(hKey);
    }
}

static BOOL
ProfileFolder(PSID Sid, PWSTR Path, DWORD Length)
{
    WCHAR Key[MAX_PATH], Raw[MAX_PATH] = L"";
    DWORD Size = sizeof(Raw) - sizeof(WCHAR);
    PWSTR SidString;
    HKEY hKey;
    LONG Error;

    if (!ConvertSidToStringSidW(Sid, &SidString))
        return FALSE;
    StringCchPrintfW(Key, _countof(Key), L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\%s", SidString);
    LocalFree(SidString);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Key, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    Error = RegQueryValueExW(hKey, L"ProfileImagePath", NULL, NULL, (PBYTE)Raw, &Size);
    RegCloseKey(hKey);
    return Error == ERROR_SUCCESS && Raw[0] && ExpandEnvironmentStringsW(Raw, Path, Length);
}

/* 0: administrators can open the files. 1: nobody else can. -1: the drive can't keep people apart. */
static INT
ReadPrivate(PACCOUNT Account)
{
    WCHAR Path[MAX_PATH], Root[MAX_PATH];
    BYTE Buffer[1024], Admins[SECURITY_MAX_SID_SIZE];
    DWORD Flags = 0, Length = sizeof(Admins), i;
    BOOL Present = FALSE, Defaulted;
    PACL Acl = NULL;

    if (!ProfileFolder(Account->Sid, Path, _countof(Path)) ||
        !GetVolumePathNameW(Path, Root, _countof(Root)) ||
        !GetVolumeInformationW(Root, NULL, 0, NULL, NULL, &Flags, NULL, 0) || !(Flags & FILE_PERSISTENT_ACLS))
    {
        return -1;
    }
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Admins, &Length) ||
        !GetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Buffer, sizeof(Buffer), &Length) ||
        !GetSecurityDescriptorDacl(Buffer, &Present, &Acl, &Defaulted) || !Present || !Acl)
    {
        return 0;
    }
    for (i = 0; i < Acl->AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *Ace;

        if (GetAce(Acl, i, (PVOID *)&Ace) && Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
            EqualSid(&Ace->SidStart, Admins))
        {
            return 0;
        }
    }
    return 1;
}

/* PICTURES *******************************************************************/

static HBITMAP
BuiltInPicture(INT Number)
{
    if (!App.hBuiltIn[Number])
        App.hBuiltIn[Number] = LoadImageW(hApplet, MAKEINTRESOURCEW(IDB_PICTURE + Number), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
    return App.hBuiltIn[Number];
}

static VOID
DrawPicture(HDC hdc, HBITMAP hBitmap, INT x, INT y, INT Size, INT Round)
{
    HDC hdcMem;
    HGDIOBJ hOld;
    HRGN hRound, hBefore;
    BITMAP bm;
    INT HadClip;

    if (!hBitmap || !GetObjectW(hBitmap, sizeof(bm), &bm))
        return;
    hBefore = CreateRectRgn(0, 0, 0, 0);
    HadClip = GetClipRgn(hdc, hBefore);
    hRound = CreateRoundRectRgn(x, y, x + Size + 1, y + Size + 1, Round, Round);
    ExtSelectClipRgn(hdc, hRound, RGN_AND);
    hdcMem = CreateCompatibleDC(hdc);
    hOld = SelectObject(hdcMem, hBitmap);
    SetStretchBltMode(hdc, HALFTONE);
    SetBrushOrgEx(hdc, 0, 0, NULL);
    StretchBlt(hdc, x, y, Size, Size, hdcMem, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
    SelectObject(hdcMem, hOld);
    DeleteDC(hdcMem);
    SelectClipRgn(hdc, HadClip > 0 ? hBefore : NULL);
    DeleteObject(hBefore);
    DeleteObject(hRound);
}

static BOOL
SavePicture(PCWSTR Name, HBITMAP hBitmap)
{
    WCHAR Path[MAX_PATH];
    BITMAPFILEHEADER File = { 0x4D42 };
    BITMAPINFO Info = { { sizeof(Info.bmiHeader), PICTURE_SIZE, PICTURE_SIZE, 1, 24, BI_RGB } };
    DWORD Size = PICTURE_SIZE * PICTURE_SIZE * 3, Written = 0;
    HDC hdc, hdcFrom;
    HBITMAP hCopy;
    HGDIOBJ hOld, hOldFrom;
    HANDLE hFile;
    BITMAP bm;
    PVOID Bits;
    BOOL Result = FALSE;

    if (!hBitmap || !GetObjectW(hBitmap, sizeof(bm), &bm) || !PawUi_UserPicturePath(NULL, Path, _countof(Path)))
        return FALSE;
    SHCreateDirectoryExW(NULL, Path, NULL);
    if (!PawUi_UserPicturePath(Name, Path, _countof(Path)))
        return FALSE;

    hdc = CreateCompatibleDC(NULL);
    hdcFrom = CreateCompatibleDC(NULL);
    hCopy = CreateDIBSection(hdc, &Info, DIB_RGB_COLORS, &Bits, NULL, 0);
    if (hdc && hdcFrom && hCopy)
    {
        hOld = SelectObject(hdc, hCopy);
        hOldFrom = SelectObject(hdcFrom, hBitmap);
        SetStretchBltMode(hdc, HALFTONE);
        StretchBlt(hdc, 0, 0, PICTURE_SIZE, PICTURE_SIZE, hdcFrom, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
        GdiFlush();

        File.bfOffBits = sizeof(File) + sizeof(Info.bmiHeader);
        File.bfSize = File.bfOffBits + Size;
        hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hFile != INVALID_HANDLE_VALUE)
        {
            Result = WriteFile(hFile, &File, sizeof(File), &Written, NULL) &&
                     WriteFile(hFile, &Info.bmiHeader, sizeof(Info.bmiHeader), &Written, NULL) &&
                     WriteFile(hFile, Bits, Size, &Written, NULL);
            CloseHandle(hFile);
        }
        SelectObject(hdcFrom, hOldFrom);
        SelectObject(hdc, hOld);
    }
    if (hCopy)
        DeleteObject(hCopy);
    DeleteDC(hdcFrom);
    DeleteDC(hdc);
    return Result;
}

/* Any picture that GDI+ can read, the middle of it if it isn't square */
static HBITMAP
LoadAnyPicture(PCWSTR Path)
{
    struct GdiplusStartupInput Input = { 1 };
    ULONG_PTR Token;
    GpBitmap *Bitmap = NULL;
    GpGraphics *Graphics = NULL;
    HBITMAP hBitmap = NULL;
    BITMAPINFO Info = { { sizeof(Info.bmiHeader), PICTURE_SIZE, -PICTURE_SIZE, 1, 32, BI_RGB } };
    UINT cx = 0, cy = 0, Side;
    HGDIOBJ hOld;
    PVOID Bits;
    BOOL Good = FALSE;
    HDC hdc;

    if (GdiplusStartup(&Token, &Input, NULL) != Ok)
        return NULL;
    if (GdipCreateBitmapFromFile(Path, &Bitmap) == Ok &&
        GdipGetImageWidth((GpImage *)Bitmap, &cx) == Ok && GdipGetImageHeight((GpImage *)Bitmap, &cy) == Ok && cx && cy)
    {
        hdc = CreateCompatibleDC(NULL);
        hBitmap = CreateDIBSection(hdc, &Info, DIB_RGB_COLORS, &Bits, NULL, 0);
        if (hBitmap)
        {
            hOld = SelectObject(hdc, hBitmap);
            PatBlt(hdc, 0, 0, PICTURE_SIZE, PICTURE_SIZE, WHITENESS);
            if (GdipCreateFromHDC(hdc, &Graphics) == Ok)
            {
                Side = min(cx, cy);
                GdipSetInterpolationMode(Graphics, InterpolationModeHighQualityBicubic);
                Good = GdipDrawImageRectRectI(Graphics, (GpImage *)Bitmap, 0, 0, PICTURE_SIZE, PICTURE_SIZE,
                                              (cx - Side) / 2, (cy - Side) / 2, Side, Side, UnitPixel, NULL, NULL, NULL) == Ok;
                GdipDeleteGraphics(Graphics);
            }
            SelectObject(hdc, hOld);
            if (!Good)
            {
                DeleteObject(hBitmap);
                hBitmap = NULL;
            }
        }
        DeleteDC(hdc);
    }
    if (Bitmap)
        GdipDisposeImage((GpImage *)Bitmap);
    GdiplusShutdown(Token);
    return hBitmap;
}

static VOID
BrowsePicture(PACCOUNT Account)
{
    WCHAR File[MAX_PATH] = L"", Filter[256] = L"";
    OPENFILENAMEW Open = { sizeof(Open) };
    HBITMAP hBitmap;
    PWSTR p;

    LoadStringW(hApplet, IDS_ACC_FILTER, Filter, _countof(Filter) - 1);
    for (p = Filter; *p; p++)
    {
        if (*p == L'|')
            *p = 0;
    }
    Open.hwndOwner = App.hWnd;
    Open.lpstrFilter = Filter;
    Open.lpstrFile = File;
    Open.nMaxFile = _countof(File);
    Open.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&Open))
        return;

    hBitmap = LoadAnyPicture(File);
    if (!hBitmap)
    {
        Ask(IDS_ACC_BADPICTURE, MB_OK | MB_ICONINFORMATION, NULL);
        return;
    }
    if (!SavePicture(Account->Name, hBitmap))
        Ask(IDS_ACC_FAILED, MB_OK | MB_ICONWARNING, NULL);
    DeleteObject(hBitmap);
}

/* DOING THINGS ***************************************************************/

static VOID
Say(UINT Id)
{
    StringCchCopyW(App.Message, _countof(App.Message), Text(Id));
    InvalidateRect(App.hWnd, NULL, FALSE);
    MessageBeep(MB_ICONASTERISK);
}

static VOID
SayStatus(NET_API_STATUS Status)
{
    switch (Status)
    {
        case NERR_UserExists:
        case NERR_GroupExists:
        case ERROR_ALIAS_EXISTS:
            Say(IDS_ACC_NAMETAKEN);
            break;
        case ERROR_ACCESS_DENIED:
            Say(IDS_ACC_DENIED);
            break;
        case ERROR_INVALID_PASSWORD:
        case ERROR_WRONG_PASSWORD:
            Say(IDS_ACC_WRONGOLD);
            break;
        case NERR_PasswordTooShort:
        case ERROR_PASSWORD_RESTRICTION:
            Say(IDS_ACC_PASSWORDRULES);
            break;
        default:
            StringCchCopyW(App.Message, _countof(App.Message), Text(IDS_ACC_FAILEDCODE, Status));
            InvalidateRect(App.hWnd, NULL, FALSE);
            MessageBeep(MB_ICONASTERISK);
    }
}

static BOOL
ReadName(PWSTR Name)
{
    PWSTR Start = Name, End;

    GetWindowTextW(App.hName, Name, NAME_LIMIT + 1);
    while (*Start == L' ')
        Start++;
    MoveMemory(Name, Start, (wcslen(Start) + 1) * sizeof(WCHAR));
    for (End = Name + wcslen(Name); End > Name && (End[-1] == L' ' || End[-1] == L'.'); End--)
        End[-1] = 0;

    if (!Name[0])
    {
        Say(IDS_ACC_NONAME);
        return FALSE;
    }
    if (wcspbrk(Name, L"\"/\\[]:;|=,+*?<>@"))
    {
        Say(IDS_ACC_BADNAME);
        return FALSE;
    }
    return TRUE;
}

static NET_API_STATUS
SetGroup(PACCOUNT Account, DWORD Rid, BOOL In)
{
    LOCALGROUP_MEMBERS_INFO_0 Member = { Account->Sid };
    WCHAR Group[GNLEN + 1];
    NET_API_STATUS Status;

    if (!GroupName(Rid, Group, _countof(Group)))
        return GetLastError();
    if (In)
        Status = NetLocalGroupAddMembers(NULL, Group, 0, (PBYTE)&Member, 1);
    else
        Status = NetLocalGroupDelMembers(NULL, Group, 0, (PBYTE)&Member, 1);
    if (Status == ERROR_MEMBER_IN_ALIAS || Status == ERROR_MEMBER_NOT_IN_ALIAS)
        Status = NERR_Success;
    return Status;
}

static NET_API_STATUS
SetType(PACCOUNT Account, BOOL Admin)
{
    NET_API_STATUS Status;

    /* Everybody is in Users, it's what lets them use the programs */
    Status = SetGroup(Account, DOMAIN_ALIAS_RID_USERS, TRUE);
    if (Status == NERR_Success)
        Status = SetGroup(Account, DOMAIN_ALIAS_RID_ADMINS, Admin);
    return Status;
}

static VOID
CreateAccount(VOID)
{
    WCHAR Name[NAME_LIMIT + 1], Password[LM20_PWLEN + 256] = L"", Again[LM20_PWLEN + 256] = L"";
    USER_INFO_1 Info = { 0 };
    NET_API_STATUS Status;
    ACCOUNT Account = { { 0 } };
    WCHAR Computer[MAX_COMPUTERNAME_LENGTH + 1] = L"";
    DWORD Length = _countof(Computer);
    INT Picture;

    if (!ReadName(Name))
        return;
    GetComputerNameW(Computer, &Length);
    if (_wcsicmp(Name, Computer) == 0)
    {
        Say(IDS_ACC_NAMEISPC);
        return;
    }
    GetWindowTextW(App.hNew, Password, _countof(Password));
    GetWindowTextW(App.hAgain, Again, _countof(Again));
    if (wcscmp(Password, Again) != 0)
    {
        Say(IDS_ACC_DIFFERENT);
        goto Quit;
    }

    Info.usri1_name = Name;
    Info.usri1_password = Password;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT | UF_DONT_EXPIRE_PASSWD | (Password[0] ? 0 : UF_PASSWD_NOTREQD);
    Status = NetUserAdd(NULL, 1, (PBYTE)&Info, NULL);
    if (Status != NERR_Success)
    {
        SayStatus(Status);
        goto Quit;
    }

    StringCchCopyW(Account.Name, _countof(Account.Name), Name);
    if (SidOf(Name, Account.Sid, sizeof(Account.Sid)))
        Status = SetType(&Account, App.NewAdmin);
    else
        Status = GetLastError();
    if (Status != NERR_Success)
    {
        /* Half an account would be worse than none */
        NetUserDel(NULL, Name);
        SayStatus(Status);
        goto Quit;
    }

    /* Everybody starts with a picture, not always the same one */
    Picture = (App.Count + GetTickCount() / 1000) % BUILTIN_COUNT;
    SavePicture(Name, BuiltInPicture(Picture));

    ReadAccounts();
    ShowPage(PAGE_MAIN);

Quit:
    SecureZeroMemory(Password, sizeof(Password));
    SecureZeroMemory(Again, sizeof(Again));
}

static VOID
ChangeName(PACCOUNT Account)
{
    WCHAR Name[NAME_LIMIT + 1];
    USER_INFO_1011 Info = { Name };
    NET_API_STATUS Status;

    if (!ReadName(Name))
        return;
    Status = NetUserSetInfo(NULL, Account->Name, 1011, (PBYTE)&Info, NULL);
    if (Status != NERR_Success)
    {
        SayStatus(Status);
        return;
    }
    ReadAccounts();
    ShowPage(PAGE_ACCOUNT);
}

static NET_API_STATUS
SetPassword(PACCOUNT Account, PCWSTR Old, PCWSTR New)
{
    USER_INFO_1003 Info = { (PWSTR)New };
    USER_INFO_1008 Flags;
    USER_INFO_1 *Now = NULL;
    NET_API_STATUS Status;

    /* A PC that has rules for passwords would not take an empty one otherwise */
    if (App.IAmAdmin && NetUserGetInfo(NULL, Account->Name, 1, (PBYTE *)&Now) == NERR_Success)
    {
        Flags.usri1008_flags = New[0] ? Now->usri1_flags & ~UF_PASSWD_NOTREQD : Now->usri1_flags | UF_PASSWD_NOTREQD;
        if (Flags.usri1008_flags != Now->usri1_flags)
            NetUserSetInfo(NULL, Account->Name, 1008, (PBYTE)&Flags, NULL);
        NetApiBufferFree(Now);
    }

    if (Account->Me)
        Status = NetUserChangePassword(NULL, Account->Name, Old, New);
    else
        Status = NetUserSetInfo(NULL, Account->Name, 1003, (PBYTE)&Info, NULL);
    return Status;
}

static VOID
ChangePassword(PACCOUNT Account, BOOL Remove)
{
    WCHAR Old[LM20_PWLEN + 256] = L"", New[LM20_PWLEN + 256] = L"", Again[LM20_PWLEN + 256] = L"";
    NET_API_STATUS Status;

    if (App.hOld)
        GetWindowTextW(App.hOld, Old, _countof(Old));
    if (!Remove)
    {
        GetWindowTextW(App.hNew, New, _countof(New));
        GetWindowTextW(App.hAgain, Again, _countof(Again));
        if (wcscmp(New, Again) != 0)
        {
            Say(IDS_ACC_DIFFERENT);
            goto Quit;
        }
        if (!New[0])
        {
            Say(IDS_ACC_NOPASSWORD);
            goto Quit;
        }
    }
    Status = SetPassword(Account, Old, New);
    if (Status == NERR_Success)
    {
        ReadAccounts();
        ShowPage(PAGE_ACCOUNT);
    }
    else
    {
        SayStatus(Status);
    }

Quit:
    SecureZeroMemory(Old, sizeof(Old));
    SecureZeroMemory(New, sizeof(New));
    SecureZeroMemory(Again, sizeof(Again));
}

static BOOL
CopyItem(PCWSTR From, PCWSTR To)
{
    WCHAR Source[MAX_PATH + 1] = L"", Target[MAX_PATH + 1] = L"";
    SHFILEOPSTRUCTW Operation = { App.hWnd, FO_COPY, Source, Target, FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR };

    if (FAILED(StringCchCopyW(Source, _countof(Source) - 1, From)) ||
        FAILED(StringCchCopyW(Target, _countof(Target) - 1, To)))
        return FALSE;
    return SHFileOperationW(&Operation) == 0 && !Operation.fAnyOperationsAborted;
}

/* Copies what somebody can see in their folder: documents, desktop, pictures and what they put there, not the settings */
static BOOL
SaveFiles(PCWSTR Folder, PCWSTR Keep)
{
    WCHAR From[MAX_PATH], To[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE hFind;
    BOOL Good = TRUE;

    if (FAILED(StringCchPrintfW(From, _countof(From), L"%s\\*", Folder)))
        return FALSE;
    hFind = FindFirstFileW(From, &Data);
    if (hFind == INVALID_HANDLE_VALUE)
        return FALSE;
    do
    {
        if (!wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L"..") ||
            (Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !_wcsicmp(Data.cFileName, L"AppData") || !_wcsicmp(Data.cFileName, L"Application Data") ||
            !_wcsicmp(Data.cFileName, L"Local Settings") || !_wcsnicmp(Data.cFileName, L"ntuser", 6))
        {
            continue;
        }
        Good = SUCCEEDED(StringCchPrintfW(From, _countof(From), L"%s\\%s", Folder, Data.cFileName)) &&
               SUCCEEDED(StringCchPrintfW(To, _countof(To), L"%s\\%s", Keep, Data.cFileName)) &&
               CopyItem(From, To) && GetFileAttributesW(To) != INVALID_FILE_ATTRIBUTES;
    } while (Good && FindNextFileW(hFind, &Data));
    if (Good && GetLastError() != ERROR_NO_MORE_FILES)
        Good = FALSE;
    FindClose(hFind);
    return Good;
}

static VOID
DeleteAccount(PACCOUNT Account, BOOL KeepFiles)
{
    WCHAR Folder[MAX_PATH] = L"", Desktop[MAX_PATH], Keep[MAX_PATH], Picture[MAX_PATH];
    INT Number;
    NET_API_STATUS Status;
    PWSTR Sid = NULL;
    BOOL HasFolder;

    if (IsSignedIn(Account))
    {
        Ask(IDS_ACC_SIGNEDIN, MB_OK | MB_ICONINFORMATION, Account->Shown);
        return;
    }

    HasFolder = ProfileFolder(Account->Sid, Folder, _countof(Folder)) &&
                GetFileAttributesW(Folder) != INVALID_FILE_ATTRIBUTES;
    if (HasFolder && KeepFiles)
    {
        /* As in Windows XP: a folder with their name on the desktop of whoever does this */
        if (FAILED(SHGetFolderPathW(App.hWnd, CSIDL_DESKTOPDIRECTORY, NULL, 0, Desktop)))
        {
            Ask(IDS_ACC_FAILED, MB_OK | MB_ICONWARNING, NULL);
            return;
        }
        StringCchPrintfW(Keep, _countof(Keep), L"%s\\%s", Desktop, Account->Name);
        for (Number = 2; !CreateDirectoryW(Keep, NULL); Number++)
        {
            /* Don't mix it with an older one */
            if (GetLastError() != ERROR_ALREADY_EXISTS || Number > 99)
            {
                Ask(IDS_ACC_NOTSAVED, MB_OK | MB_ICONWARNING, Account->Shown);
                return;
            }
            StringCchPrintfW(Keep, _countof(Keep), L"%s\\%s (%d)", Desktop, Account->Name, Number);
        }
        if (!SaveFiles(Folder, Keep))
        {
            /* Nothing gets deleted unless all of it was saved */
            Ask(IDS_ACC_NOTSAVED, MB_OK | MB_ICONWARNING, Account->Shown);
            return;
        }
    }

    ConvertSidToStringSidW(Account->Sid, &Sid);
    if (PawUi_UserPicturePath(Account->Name, Picture, _countof(Picture)))
        DeleteFileW(Picture);

    Status = NetUserDel(NULL, Account->Name);
    if (Status != NERR_Success)
    {
        SayStatus(Status);
    }
    else
    {
        if (HasFolder && Sid && !DeleteProfileW(Sid, Folder, NULL))
            Ask(IDS_ACC_FILESLEFT, MB_OK | MB_ICONINFORMATION, Folder);
        App.Chosen = -1;
        ReadAccounts();
        ShowPage(PAGE_MAIN);
    }
    if (Sid)
        LocalFree(Sid);
}

static VOID
SetPrivate(PACCOUNT Account, BOOL Private)
{
    WCHAR Folder[MAX_PATH];
    HCURSOR hOld;
    BOOL Result;

    if (!ProfileFolder(Account->Sid, Folder, _countof(Folder)))
        return;
    hOld = SetCursor(LoadCursorW(NULL, (PCWSTR)IDC_WAIT));
    Result = PawSetFolderPrivacy(Folder, Account->Sid, Private);
    SetCursor(hOld);
    if (!Result)
        Ask(IDS_ACC_FAILED, MB_OK | MB_ICONWARNING, NULL);
    ShowPage(PAGE_ACCOUNT);
}

static VOID
SetGuest(PACCOUNT Account, BOOL On)
{
    USER_INFO_1 *Now = NULL;
    USER_INFO_1008 Flags;
    NET_API_STATUS Status;

    Status = NetUserGetInfo(NULL, Account->Name, 1, (PBYTE *)&Now);
    if (Status == NERR_Success)
    {
        Flags.usri1008_flags = On ? Now->usri1_flags & ~UF_ACCOUNTDISABLE : Now->usri1_flags | UF_ACCOUNTDISABLE;
        NetApiBufferFree(Now);
        Status = NetUserSetInfo(NULL, Account->Name, 1008, (PBYTE)&Flags, NULL);
    }
    if (Status != NERR_Success)
        SayStatus(Status);
    ReadAccounts();
    ShowPage(PAGE_GUEST);
}

/* PUTTING A PAGE TOGETHER ****************************************************/

#define LEFT    28
#define RIGHT   (LEFT + 520)

static PITEM
Add(INT Kind, INT Do, INT Left, INT Right, INT Height, PCWSTR Words, PCWSTR Below)
{
    PITEM Item = &App.Items[min(App.ItemCount, MAX_ITEMS - 1)];

    ZeroMemory(Item, sizeof(*Item));
    Item->Kind = (BYTE)Kind;
    Item->Do = Do;
    SetRect(&Item->Rect, S(Left), S(App.y), S(Right), S(App.y + Height));
    if (Words)
        StringCchCopyW(Item->Text, _countof(Item->Text), Words);
    if (Below)
        StringCchCopyW(Item->Below, _countof(Item->Below), Below);
    if (App.ItemCount < MAX_ITEMS - 1)
        App.ItemCount++;
    return Item;
}

static VOID
Heading(UINT Id)
{
    App.y += 12;
    Add(ITEM_HEADING, 0, LEFT, RIGHT, 22, Text(Id), NULL);
    App.y += 28;
}

static VOID
Words(PCWSTR Line, INT Lines)
{
    Add(ITEM_TEXT, 0, LEFT, RIGHT, Lines * 19, Line, NULL);
    App.y += Lines * 19 + 6;
}

static VOID
Link(INT Do, UINT Id, UINT Below)
{
    WCHAR Second[256] = L"";

    if (Below)
        StringCchCopyW(Second, _countof(Second), Text(Below));
    Add(ITEM_LINK, Do, LEFT - 10, RIGHT, Below ? 46 : 32, Text(Id), Second);
    App.y += Below ? 48 : 33;
}

static VOID
Switch(INT Do, UINT Id, PCWSTR Below, BOOL On, BOOL Works)
{
    PITEM Item = Add(ITEM_SWITCH, Do, LEFT - 10, RIGHT, 46, Text(Id), Below);

    Item->State = (On ? PAWUI_CHOSEN : 0) | (Works ? 0 : PAWUI_DISABLED);
    App.y += 50;
}

static LRESULT CALLBACK EditProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);

static HWND
Field(UINT Id, BOOL Secret, PCWSTR Content)
{
    PITEM Item;
    HWND hEdit;
    RECT rc;

    Add(ITEM_TEXT, 0, LEFT, RIGHT, 20, Text(Id), NULL);
    App.y += 23;
    Item = Add(ITEM_EDIT, 0, LEFT, LEFT + 300, 32, NULL, NULL);
    App.y += 42;

    rc = Item->Rect;
    InflateRect(&rc, -S(9), -S(6));
    hEdit = CreateWindowExW(0, L"EDIT", Content, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | (Secret ? ES_PASSWORD : 0),
                            rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, App.hWnd, NULL, hApplet, NULL);
    SendMessageW(hEdit, WM_SETFONT, (WPARAM)App.Ui.Font, FALSE);
    SendMessageW(hEdit, EM_LIMITTEXT, Secret ? 127 : NAME_LIMIT, 0);
    if (Secret)
        SendMessageW(hEdit, EM_SETPASSWORDCHAR, 0x2022, 0);
    else
        SendMessageW(hEdit, EM_SETSEL, 0, -1);
    App.OldEdit = (WNDPROC)SetWindowLongPtrW(hEdit, GWLP_WNDPROC, (LONG_PTR)EditProc);
    Item->hEdit = hEdit;
    return hEdit;
}

/* The main button right, as in every window */
static VOID
Buttons(INT Do, UINT Id, INT Style)
{
    App.y += 14;
    Add(ITEM_TEXT, -1, LEFT, RIGHT, 20, NULL, NULL);        /* what went wrong */
    App.y += 26;
    if (Do)
    {
        Add(ITEM_BUTTON, Do, RIGHT - 280, RIGHT - 112, 32, Text(Id), NULL)->Style = (BYTE)Style;
        Add(ITEM_BUTTON, DO_BACK, RIGHT - 100, RIGHT, 32, Text(IDS_ACC_CANCEL), NULL);
    }
    else
    {
        Add(ITEM_BUTTON, DO_BACK, RIGHT - 100, RIGHT, 32, Text(IDS_ACC_BACK), NULL);
    }
    App.y += 32;
}

static VOID
Radio(INT Do, UINT Id, UINT Below, BOOL On)
{
    WCHAR Second[256];

    StringCchCopyW(Second, _countof(Second), Text(Below));
    Add(ITEM_RADIO, Do, LEFT - 10, RIGHT, 46, Text(Id), Second)->State = On ? PAWUI_CHOSEN : 0;
    App.y += 50;
}

static PCWSTR
Describe(PACCOUNT Account)
{
    static WCHAR Line[256];

    if (Account->Guest)
        return Text(Account->Off ? IDS_ACC_GUESTOFF : IDS_ACC_GUESTON);
    StringCchCopyW(Line, _countof(Line), Text(Account->Admin ? IDS_ACC_ADMIN : IDS_ACC_LIMITED));
    if (Account->HasPassword)
        StringCchCatW(Line, _countof(Line), Text(IDS_ACC_PROTECTED));
    if (Account->Me)
        StringCchCatW(Line, _countof(Line), Text(IDS_ACC_THATSYOU));
    return Line;
}

static VOID
BuildMain(VOID)
{
    INT i;

    StringCchCopyW(App.Title, _countof(App.Title), Text(IDS_CPLNAME));
    Words(Text(App.IAmAdmin ? IDS_ACC_INTRO : IDS_ACC_INTROLIMITED), 1);

    Heading(IDS_ACC_PEOPLE);
    for (i = 0; i < App.Count; i++)
    {
        PITEM Item;

        /* A limited account can only change itself */
        if (!App.IAmAdmin && !App.Accounts[i].Me)
            continue;
        Item = Add(ITEM_ACCOUNT, DO_ACCOUNT, LEFT - 10, RIGHT, 60, App.Accounts[i].Shown, Describe(&App.Accounts[i]));
        Item->Number = i;
        App.y += 63;
    }
    if (!App.IAmAdmin)
        return;

    App.y += 4;
    Add(ITEM_BUTTON, DO_CREATE, LEFT, LEFT + 190, 32, Text(IDS_ACC_CREATE), NULL)->Style = PAWUI_DO;
    App.y += 38;

    Heading(IDS_ACC_SIGNINGIN);
    Switch(DO_WELCOME, IDS_ACC_WELCOME, Text(IDS_ACC_WELCOME2), ReadMachine(WinlogonKey, L"LogonType", 0) != 0, TRUE);
    Switch(DO_FAST, IDS_ACC_FAST, Text(IDS_ACC_FAST2), !ReadMachine(PolicyKey, L"HideFastUserSwitching", 0), TRUE);
    Link(DO_EXPERT, IDS_ACC_EXPERT, 0);
}

static VOID
BuildAccount(PACCOUNT Account)
{
    BOOL Me = Account->Me;
    INT Private;

    StringCchCopyW(App.Title, _countof(App.Title), Me ? Text(IDS_ACC_WHATYOURS) : Text(IDS_ACC_WHATTHEIRS, Account->Shown));
    Add(ITEM_ACCOUNT, DO_NOTHING, LEFT - 10, RIGHT, 60, Account->Shown, Describe(Account))->Number = App.Chosen;
    App.y += 72;

    if (App.IAmAdmin)
        Link(DO_NAME, Me ? IDS_ACC_MYNAME : IDS_ACC_THEIRNAME, 0);
    if (Account->HasPassword)
    {
        Link(DO_PASSWORD, Me ? IDS_ACC_MYPASSWORD : IDS_ACC_THEIRPASSWORD, 0);
        Link(DO_NOPASSWORD, Me ? IDS_ACC_MYNOPASSWORD : IDS_ACC_THEIRNOPASSWORD, 0);
    }
    else
    {
        Link(DO_PASSWORD, IDS_ACC_NEWPASSWORD, 0);
    }
    Link(DO_PICTURE, Me ? IDS_ACC_MYPICTURE : IDS_ACC_THEIRPICTURE, 0);
    if (App.IAmAdmin)
    {
        Link(DO_TYPE, Me ? IDS_ACC_MYTYPE : IDS_ACC_THEIRTYPE, 0);
        if (!Me)
            Link(DO_DELETE, IDS_ACC_DELETE, 0);
    }

    if (Me)
    {
        Private = ReadPrivate(Account);
        Heading(IDS_ACC_FILES);
        Switch(DO_PRIVATE, IDS_ACC_PRIVATE,
               Text(Private < 0 ? IDS_ACC_PRIVATENO : Private ? IDS_ACC_PRIVATEON : IDS_ACC_PRIVATEOFF),
               Private > 0, Private >= 0);
    }
    Buttons(0, 0, 0);
}

static VOID
BuildPicture(PACCOUNT Account)
{
    INT i;

    StringCchCopyW(App.Title, _countof(App.Title), Account->Me ? Text(IDS_ACC_PICKMINE) : Text(IDS_ACC_PICKTHEIRS, Account->Shown));
    for (i = 0; i < BUILTIN_COUNT; i++)
    {
        INT x = LEFT + (i % 6) * 88;

        Add(ITEM_PICTURE, DO_BUILTIN, x, x + 76, 76, NULL, NULL)->Number = i;
        if (i % 6 == 5)
            App.y += 88;
    }
    App.y += 6;
    Link(DO_BROWSE, IDS_ACC_BROWSE, IDS_ACC_BROWSE2);
    Buttons(0, 0, 0);
}

static VOID
BuildPage(VOID)
{
    PACCOUNT Account = App.Chosen >= 0 ? &App.Accounts[App.Chosen] : NULL;

    App.y = 62;
    switch (App.Page)
    {
        case PAGE_MAIN:
            BuildMain();
            break;

        case PAGE_ACCOUNT:
            BuildAccount(Account);
            break;

        case PAGE_NAME:
            StringCchCopyW(App.Title, _countof(App.Title), Account->Me ? Text(IDS_ACC_NEWNAMEMINE) : Text(IDS_ACC_NEWNAMETHEIRS, Account->Shown));
            Words(Text(IDS_ACC_NAMEWHERE), 1);
            App.y += 6;
            App.hName = Field(IDS_ACC_NAMEFIELD, FALSE, Account->Shown);
            Buttons(DO_SAVE, IDS_ACC_SAVENAME, PAWUI_DO);
            break;

        case PAGE_PASSWORD:
            StringCchCopyW(App.Title, _countof(App.Title), Account->Me ? Text(IDS_ACC_PASSWORDMINE) : Text(IDS_ACC_PASSWORDTHEIRS, Account->Shown));
            Words(Text(IDS_ACC_PASSWORDHINT), 2);
            App.y += 6;
            if (Account->Me && Account->HasPassword)
                App.hOld = Field(IDS_ACC_OLDFIELD, TRUE, NULL);
            App.hNew = Field(IDS_ACC_NEWFIELD, TRUE, NULL);
            App.hAgain = Field(IDS_ACC_AGAINFIELD, TRUE, NULL);
            Buttons(DO_SAVE, IDS_ACC_SAVEPASSWORD, PAWUI_DO);
            break;

        case PAGE_REMOVE:
            StringCchCopyW(App.Title, _countof(App.Title), Text(IDS_ACC_REMOVETITLE));
            Words(Text(IDS_ACC_REMOVEHINT), 1);
            App.y += 6;
            App.hOld = Field(IDS_ACC_OLDFIELD, TRUE, NULL);
            Buttons(DO_SAVE, IDS_ACC_REMOVEBUTTON, PAWUI_DO);
            break;

        case PAGE_PICTURE:
            BuildPicture(Account);
            break;

        case PAGE_TYPE:
            StringCchCopyW(App.Title, _countof(App.Title), Account->Me ? Text(IDS_ACC_TYPEMINE) : Text(IDS_ACC_TYPETHEIRS, Account->Shown));
            Radio(DO_ADMIN, IDS_ACC_ADMIN, IDS_ACC_ADMIN2, App.NewAdmin);
            Radio(DO_LIMITED, IDS_ACC_LIMITED, IDS_ACC_LIMITED2, !App.NewAdmin);
            Buttons(DO_SAVE, IDS_ACC_SAVETYPE, PAWUI_DO);
            break;

        case PAGE_CREATE:
            StringCchCopyW(App.Title, _countof(App.Title), Text(IDS_ACC_CREATE));
            App.hName = Field(IDS_ACC_NAMEFIELD, FALSE, NULL);
            App.hNew = Field(IDS_ACC_NEWFIELD2, TRUE, NULL);
            App.hAgain = Field(IDS_ACC_AGAINFIELD, TRUE, NULL);
            Radio(DO_LIMITED, IDS_ACC_LIMITED, IDS_ACC_LIMITED2, !App.NewAdmin);
            Radio(DO_ADMIN, IDS_ACC_ADMIN, IDS_ACC_ADMIN2, App.NewAdmin);
            App.y -= 10;
            Buttons(DO_SAVE, IDS_ACC_CREATEBUTTON, PAWUI_DO);
            break;

        case PAGE_DELETE:
            StringCchCopyW(App.Title, _countof(App.Title), Text(IDS_ACC_DELETETITLE, Account->Shown));
            Words(Text(IDS_ACC_DELETE1, Account->Shown), 3);
            App.y += 6;
            Words(Text(IDS_ACC_DELETE2), 2);
            App.y += 14;
            Add(ITEM_TEXT, -1, LEFT, RIGHT, 20, NULL, NULL);
            App.y += 26;
            Add(ITEM_BUTTON, DO_KEEPFILES, LEFT, LEFT + 160, 32, Text(IDS_ACC_KEEPFILES), NULL)->Style = PAWUI_DO;
            Add(ITEM_BUTTON, DO_DELETEFILES, LEFT + 172, LEFT + 332, 32, Text(IDS_ACC_DELETEFILES), NULL)->Style = PAWUI_DANGER;
            Add(ITEM_BUTTON, DO_BACK, RIGHT - 100, RIGHT, 32, Text(IDS_ACC_CANCEL), NULL);
            App.y += 32;
            break;

        case PAGE_GUEST:
            StringCchCopyW(App.Title, _countof(App.Title), Text(IDS_ACC_GUESTTITLE));
            Words(Text(IDS_ACC_GUESTWHAT), 2);
            App.y += 6;
            Switch(DO_GUESTSWITCH, IDS_ACC_GUESTSWITCH, Describe(Account), !Account->Off, TRUE);
            Buttons(0, 0, 0);
            break;
    }
    App.Height = App.y + 24;
}

/* Clicking and the Tab key only go to these */
static BOOL
CanDo(PITEM Item)
{
    return Item->hEdit || (Item->Do > 0 && !(Item->State & PAWUI_DISABLED));
}

static VOID
SetScrollBar(VOID)
{
    SCROLLINFO Info = { sizeof(Info), SIF_RANGE | SIF_PAGE | SIF_POS };
    RECT rc;
    INT Old = App.Scroll, i;

    GetClientRect(App.hWnd, &rc);
    App.Scroll = max(0, min(App.Scroll, S(App.Height) - rc.bottom));
    Info.nMax = S(App.Height) - 1;
    Info.nPage = rc.bottom;
    Info.nPos = App.Scroll;
    SetScrollInfo(App.hWnd, SB_VERT, &Info, TRUE);

    for (i = 0; i < App.ItemCount; i++)
    {
        if (App.Items[i].hEdit)
        {
            RECT Edit = App.Items[i].Rect;
            InflateRect(&Edit, -S(9), -S(6));
            SetWindowPos(App.Items[i].hEdit, NULL, Edit.left, Edit.top - App.Scroll, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    if (Old != App.Scroll)
        InvalidateRect(App.hWnd, NULL, FALSE);
}

static VOID
SetFocusTo(INT Number)
{
    RECT rc;

    App.Focus = Number;
    if (Number >= 0)
    {
        PITEM Item = &App.Items[Number];

        GetClientRect(App.hWnd, &rc);
        if (Item->Rect.bottom - App.Scroll > rc.bottom - S(8))
            App.Scroll = Item->Rect.bottom - rc.bottom + S(16);
        if (Item->Rect.top - App.Scroll < 0)
            App.Scroll = max(0, Item->Rect.top - S(60));
        SetScrollBar();
        SetFocus(Item->hEdit ? Item->hEdit : App.hWnd);
    }
    else
    {
        SetFocus(App.hWnd);
    }
    InvalidateRect(App.hWnd, NULL, FALSE);
}

static VOID
NextFocus(INT Step)
{
    INT i, Number = App.Focus;

    App.ShowFocus = TRUE;
    for (i = 0; i < App.ItemCount; i++)
    {
        if (Number < 0 && Step < 0)
            Number = 0;
        Number = (Number + Step + App.ItemCount) % App.ItemCount;
        if (CanDo(&App.Items[Number]))
        {
            SetFocusTo(Number);
            return;
        }
    }
}

static VOID
ClearPage(VOID)
{
    INT i;

    for (i = 0; i < App.ItemCount; i++)
    {
        if (App.Items[i].hEdit)
        {
            /* Passwords don't stay behind */
            HWND hEdit = App.Items[i].hEdit;
            App.Items[i].hEdit = NULL;
            SetWindowTextW(hEdit, L"");
            DestroyWindow(hEdit);
        }
    }
    App.ItemCount = 0;
    App.hName = App.hOld = App.hNew = App.hAgain = NULL;
}

static VOID
ShowPage(INT Page)
{
    INT i, First = -1;

    if (Page != PAGE_MAIN && Page != PAGE_CREATE && App.Chosen < 0)
        Page = PAGE_MAIN;
    ClearPage();
    App.Page = Page;
    App.Hot = App.Focus = -1;
    App.Scroll = 0;
    App.Message[0] = 0;
    BuildPage();
    for (i = App.ItemCount - 1; i >= 0; i--)
    {
        if (App.Items[i].hEdit)
            First = i;
    }
    SetScrollBar();
    SetFocusTo(First);
}

/* The same page with other colors or sizes, what was typed stays */
static VOID
RebuildPage(VOID)
{
    WCHAR Kept[4][300] = { { 0 } };
    HWND *Fields[] = { &App.hName, &App.hOld, &App.hNew, &App.hAgain };
    INT i;

    for (i = 0; i < 4; i++)
    {
        if (*Fields[i])
            GetWindowTextW(*Fields[i], Kept[i], _countof(Kept[i]));
    }
    ShowPage(App.Page);
    for (i = 0; i < 4; i++)
    {
        if (*Fields[i])
            SetWindowTextW(*Fields[i], Kept[i]);
    }
    SecureZeroMemory(Kept, sizeof(Kept));
}

static VOID
GoBack(VOID)
{
    if (App.Page == PAGE_MAIN)
        DestroyWindow(App.hWnd);
    else if (App.Page == PAGE_ACCOUNT || App.Page == PAGE_CREATE || App.Page == PAGE_GUEST)
        ShowPage(PAGE_MAIN);
    else
        ShowPage(PAGE_ACCOUNT);
}

static VOID
Save(VOID)
{
    PACCOUNT Account = App.Chosen >= 0 ? &App.Accounts[App.Chosen] : NULL;
    NET_API_STATUS Status;

    switch (App.Page)
    {
        case PAGE_CREATE:
            CreateAccount();
            break;
        case PAGE_NAME:
            ChangeName(Account);
            break;
        case PAGE_PASSWORD:
            ChangePassword(Account, FALSE);
            break;
        case PAGE_REMOVE:
            ChangePassword(Account, TRUE);
            break;
        case PAGE_TYPE:
            if (Account->Admin && !App.NewAdmin && CountAdmins() < 2)
            {
                Say(IDS_ACC_LASTADMIN);
                break;
            }
            Status = SetType(Account, App.NewAdmin);
            if (Status != NERR_Success)
            {
                SayStatus(Status);
                break;
            }
            ReadAccounts();
            ShowPage(PAGE_ACCOUNT);
            break;
    }
}

static VOID
Do(PITEM Item)
{
    PACCOUNT Account = App.Chosen >= 0 ? &App.Accounts[App.Chosen] : NULL;
    INT What = Item->Do, Number = Item->Number;
    BOOL On = !!(Item->State & PAWUI_CHOSEN);

    if (Item->State & PAWUI_DISABLED)
        return;
    switch (What)
    {
        case DO_BACK:
            GoBack();
            break;
        case DO_CREATE:
            App.NewAdmin = FALSE;
            ShowPage(PAGE_CREATE);
            break;
        case DO_ACCOUNT:
            App.Chosen = Number;
            ShowPage(App.Accounts[Number].Guest ? PAGE_GUEST : PAGE_ACCOUNT);
            break;
        case DO_WELCOME:
            WriteMachine(WinlogonKey, L"LogonType", !On);
            RebuildPage();
            break;
        case DO_FAST:
            WriteMachine(PolicyKey, L"HideFastUserSwitching", On);
            RebuildPage();
            break;
        case DO_EXPERT:
            ShowExpertWindow(App.hWnd);
            ReadAccounts();
            ShowPage(PAGE_MAIN);
            break;
        case DO_NAME:
            ShowPage(PAGE_NAME);
            break;
        case DO_PASSWORD:
            ShowPage(PAGE_PASSWORD);
            break;
        case DO_NOPASSWORD:
            if (Account->Me)
            {
                /* Whoever walks by an unlocked PC can't do this: it takes the old one */
                ShowPage(PAGE_REMOVE);
                break;
            }
            if (Ask(IDS_ACC_REMOVEASK, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2, Account->Shown) == IDYES)
                ChangePassword(Account, TRUE);
            break;
        case DO_PICTURE:
            ShowPage(PAGE_PICTURE);
            break;
        case DO_TYPE:
            App.NewAdmin = Account->Admin;
            ShowPage(PAGE_TYPE);
            break;
        case DO_DELETE:
            if (Account->Admin && CountAdmins() < 2)
                Ask(IDS_ACC_LASTADMIN, MB_OK | MB_ICONINFORMATION, NULL);
            else if (IsSignedIn(Account))
                Ask(IDS_ACC_SIGNEDIN, MB_OK | MB_ICONINFORMATION, Account->Shown);
            else
                ShowPage(PAGE_DELETE);
            break;
        case DO_PRIVATE:
            SetPrivate(Account, !On);
            break;
        case DO_ADMIN:
        case DO_LIMITED:
            App.NewAdmin = What == DO_ADMIN;
            for (Number = 0; Number < App.ItemCount; Number++)
            {
                if (App.Items[Number].Kind == ITEM_RADIO)
                    App.Items[Number].State = (App.Items[Number].Do == What) ? PAWUI_CHOSEN : 0;
            }
            InvalidateRect(App.hWnd, NULL, FALSE);
            break;
        case DO_BUILTIN:
            if (!SavePicture(Account->Name, BuiltInPicture(Number)))
                Ask(IDS_ACC_FAILED, MB_OK | MB_ICONWARNING, NULL);
            ReadAccounts();
            ShowPage(PAGE_ACCOUNT);
            break;
        case DO_BROWSE:
            BrowsePicture(Account);
            ReadAccounts();
            ShowPage(PAGE_ACCOUNT);
            break;
        case DO_SAVE:
            Save();
            break;
        case DO_KEEPFILES:
            DeleteAccount(Account, TRUE);
            break;
        case DO_DELETEFILES:
            if (Ask(IDS_ACC_DELETEASK, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2, Account->Shown) == IDYES)
                DeleteAccount(Account, FALSE);
            break;
        case DO_GUESTSWITCH:
            SetGuest(Account, !On);
            break;
    }
}

/* THE WINDOW *****************************************************************/

static VOID
PaintItem(HDC hdc, PITEM Item, UINT State)
{
    PCPAWUI Ui = &App.Ui;
    RECT rc = Item->Rect, Line;
    INT Middle, Size;

    if (Item->State & PAWUI_DISABLED)
        State = 0;
    switch (Item->Kind)
    {
        case ITEM_TEXT:
            if (Item->Do == -1)
                PawUi_Text(Ui, hdc, Ui->Bold, Ui->Heading, App.Message, &rc, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            else
                PawUi_Text(Ui, hdc, Ui->Font, Ui->Dim, Item->Text, &rc, DT_LEFT | DT_WORDBREAK);
            return;

        case ITEM_HEADING:
            PawUi_Heading(Ui, hdc, &rc, Item->Text);
            return;

        case ITEM_EDIT:
            PawUi_RoundRect(hdc, &rc, S(7), Ui->Page, Ui->Page, 256, GetFocus() == Item->hEdit ? Ui->Accent : Ui->Line, 256);
            return;

        case ITEM_BUTTON:
            PawUi_Button(Ui, hdc, &rc, Item->Text, Item->Style, State);
            return;

        case ITEM_PICTURE:
            DrawPicture(hdc, BuiltInPicture(Item->Number), rc.left, rc.top, rc.right - rc.left, S(16));
            if (State)
            {
                InflateRect(&rc, S(3), S(3));
                PawUi_RoundRect(hdc, &rc, S(11), 0, 0, 0, Ui->Accent, 256);
            }
            return;
    }

    /* Rows */
    if (Item->Do != DO_NOTHING)
        PawUi_Row(Ui, hdc, &rc, State);
    rc.left += S(10);
    rc.right -= S(10);
    Middle = (rc.top + rc.bottom) / 2;

    if (Item->Kind == ITEM_ACCOUNT)
    {
        Size = S(46);
        DrawPicture(hdc, App.Accounts[Item->Number].hPicture ? App.Accounts[Item->Number].hPicture : BuiltInPicture(0),
                    rc.left, Middle - Size / 2, Size, S(10));
        rc.left += Size + S(14);
    }
    else if (Item->Kind == ITEM_SWITCH)
    {
        SetRect(&Line, rc.right - S(36), Middle - S(10), rc.right, Middle + S(10));
        PawUi_Switch(Ui, hdc, &Line, Item->State | State);
        rc.right -= S(50);
    }
    else if (Item->Kind == ITEM_RADIO)
    {
        SetRect(&Line, rc.left, Middle - S(8), rc.left + S(16), Middle + S(8));
        PawUi_RoundRect(hdc, &Line, S(8), Ui->Page, Ui->Page, 256, Item->State & PAWUI_CHOSEN ? Ui->Accent : Ui->Line, 256);
        if (Item->State & PAWUI_CHOSEN)
        {
            InflateRect(&Line, -S(4), -S(4));
            PawUi_RoundRect(hdc, &Line, S(4), Ui->Accent, Ui->Accent, 256, 0, 0);
        }
        rc.left += S(28);
    }

    Line = rc;
    if (Item->Below[0])
    {
        Line.top = Middle - S(20);
        Line.bottom = Middle;
        PawUi_Text(Ui, hdc, Ui->Bold, PawUi_RowText(Ui, State), Item->Text, &Line, 0);
        Line.top = Middle;
        Line.bottom = Middle + S(19);
        PawUi_Text(Ui, hdc, Ui->Font, Ui->Dim, Item->Below, &Line, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }
    else
    {
        PawUi_Text(Ui, hdc, Ui->Bold, Item->Kind == ITEM_LINK && !State ? Ui->Accent : PawUi_RowText(Ui, State), Item->Text, &Line, 0);
    }
}

static VOID
Paint(HDC hdc, const RECT *Client)
{
    RECT rc;
    INT i;

    FillRect(hdc, Client, App.Ui.FaceBrush);
    SetViewportOrgEx(hdc, 0, -App.Scroll, NULL);
    SetRect(&rc, S(LEFT), S(16), S(RIGHT), S(50));
    PawUi_Text(&App.Ui, hdc, App.Ui.Title, App.Ui.Text, App.Title, &rc, 0);
    for (i = 0; i < App.ItemCount; i++)
    {
        PaintItem(hdc, &App.Items[i],
                  (i == App.Hot ? PAWUI_HOT : 0) | (App.ShowFocus && i == App.Focus ? PAWUI_FOCUS | PAWUI_HOT : 0));
    }
    SetViewportOrgEx(hdc, 0, 0, NULL);
}

static LRESULT CALLBACK
EditProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    INT i;

    switch (Msg)
    {
        case WM_KEYDOWN:
            if (wParam == VK_TAB)
            {
                NextFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
                return 0;
            }
            if (wParam == VK_RETURN)
            {
                /* The next field that is still empty, or done */
                for (i = App.Focus + 1; i < App.ItemCount; i++)
                {
                    if (App.Items[i].hEdit && !GetWindowTextLengthW(App.Items[i].hEdit))
                    {
                        SetFocusTo(i);
                        return 0;
                    }
                }
                Save();
                return 0;
            }
            if (wParam == VK_ESCAPE)
            {
                GoBack();
                return 0;
            }
            break;
        case WM_CHAR:
            if (wParam == VK_TAB || wParam == VK_RETURN || wParam == VK_ESCAPE)
                return 0;
            break;
        case WM_SETFOCUS:
            for (i = 0; i < App.ItemCount; i++)
            {
                if (App.Items[i].hEdit == hWnd)
                    App.Focus = i;
            }
            /* fall through */
        case WM_KILLFOCUS:
            InvalidateRect(App.hWnd, NULL, FALSE);
            break;
    }
    return CallWindowProcW(App.OldEdit, hWnd, Msg, wParam, lParam);
}

static VOID
FitWindow(BOOL Move)
{
    RECT rc = { 0, 0, 0, 0 }, Work;

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    rc.right = S(RIGHT + LEFT);
    rc.bottom = S(600);
    AdjustWindowRect(&rc, GetWindowLongW(App.hWnd, GWL_STYLE), FALSE);
    rc.right -= rc.left - GetSystemMetrics(SM_CXVSCROLL);
    rc.bottom = min(rc.bottom - rc.top, Work.bottom - Work.top);
    SetWindowPos(App.hWnd, NULL, (Work.left + Work.right - rc.right) / 2, (Work.top + Work.bottom - rc.bottom) / 2,
                 rc.right, rc.bottom, SWP_NOZORDER | SWP_NOACTIVATE | (Move ? 0 : SWP_NOMOVE));
}

static LRESULT CALLBACK
AccountsProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    INT i;

    switch (Msg)
    {
        case WM_CREATE:
            App.hWnd = hWnd;
            PawUi_Load(&App.Ui, hWnd);
            ReadAccounts();
            FitWindow(TRUE);
            ShowPage(PAGE_MAIN);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            PawUi_Load(&App.Ui, hWnd);
            FitWindow(FALSE);
            RebuildPage();
            break;

        case WM_ERASEBKGND:
            return 1;

        case WM_SIZE:
            if (App.ItemCount)
                SetScrollBar();
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wParam, PawUi_ReadableOn(App.Ui.Page));
            SetBkColor((HDC)wParam, App.Ui.Page);
            return (LRESULT)App.Ui.PageBrush;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            RECT rc;
            HDC hdc = BeginPaint(hWnd, &ps), hdcMem;
            HBITMAP hBitmap;
            HGDIOBJ hOld;

            for (i = 0; i < App.ItemCount; i++)
            {
                if (App.Items[i].hEdit)
                {
                    /* The fields draw themselves */
                    GetWindowRect(App.Items[i].hEdit, &rc);
                    MapWindowPoints(NULL, hWnd, (POINT *)&rc, 2);
                    ExcludeClipRect(hdc, rc.left, rc.top, rc.right, rc.bottom);
                }
            }
            GetClientRect(hWnd, &rc);
            hdcMem = CreateCompatibleDC(hdc);
            hBitmap = CreateCompatibleBitmap(hdc, max(1, rc.right), max(1, rc.bottom));
            hOld = SelectObject(hdcMem, hBitmap);
            Paint(hdcMem, &rc);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
            SelectObject(hdcMem, hOld);
            DeleteObject(hBitmap);
            DeleteDC(hdcMem);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
        case WM_LBUTTONDOWN:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) + App.Scroll };
            INT Hot = -1;

            if (Msg != WM_MOUSELEAVE)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&Track);
                for (i = 0; i < App.ItemCount; i++)
                {
                    if (CanDo(&App.Items[i]) && PtInRect(&App.Items[i].Rect, pt))
                        Hot = i;
                }
            }
            if (Hot != App.Hot)
            {
                App.Hot = Hot;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            if (Msg == WM_LBUTTONDOWN)
            {
                App.ShowFocus = FALSE;
                if (Hot >= 0 && App.Items[Hot].hEdit)
                    SetFocusTo(Hot);
                else if (Hot >= 0)
                    Do(&App.Items[Hot]);
            }
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && (HWND)wParam == hWnd)
            {
                SetCursor(LoadCursorW(NULL, (PCWSTR)(App.Hot >= 0 && !App.Items[App.Hot].hEdit ? IDC_HAND : IDC_ARROW)));
                return TRUE;
            }
            break;

        case WM_KEYDOWN:
            if (wParam == VK_TAB || wParam == VK_DOWN || wParam == VK_UP)
                NextFocus((wParam == VK_TAB && GetKeyState(VK_SHIFT) < 0) || wParam == VK_UP ? -1 : 1);
            else if (wParam == VK_ESCAPE || wParam == VK_BACK)
                GoBack();
            else if ((wParam == VK_RETURN || wParam == VK_SPACE) && App.Focus >= 0)
                Do(&App.Items[App.Focus]);
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wParam) != WA_INACTIVE && App.Focus >= 0 && App.Focus < App.ItemCount && App.Items[App.Focus].hEdit)
            {
                SetFocus(App.Items[App.Focus].hEdit);
                return 0;
            }
            break;

        case WM_MOUSEWHEEL:
            App.Scroll -= (SHORT)HIWORD(wParam) * S(60) / WHEEL_DELTA;
            SetScrollBar();
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_VSCROLL:
        {
            SCROLLINFO Info = { sizeof(Info), SIF_ALL };

            GetScrollInfo(hWnd, SB_VERT, &Info);
            switch (LOWORD(wParam))
            {
                case SB_LINEUP: App.Scroll -= S(30); break;
                case SB_LINEDOWN: App.Scroll += S(30); break;
                case SB_PAGEUP: App.Scroll -= Info.nPage; break;
                case SB_PAGEDOWN: App.Scroll += Info.nPage; break;
                case SB_THUMBTRACK: App.Scroll = Info.nTrackPos; break;
            }
            SetScrollBar();
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;
        }

        case WM_DESTROY:
            ClearPage();
            FreeAccounts();
            for (i = 0; i < BUILTIN_COUNT; i++)
            {
                if (App.hBuiltIn[i])
                    DeleteObject(App.hBuiltIn[i]);
                App.hBuiltIn[i] = NULL;
            }
            PawUi_Free(&App.Ui);
            App.hWnd = NULL;
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

LONG
ShowAccountsWindow(HWND hOwner)
{
    WNDCLASSW Class = { 0 };
    WCHAR Title[64] = L"";
    HWND hWnd;
    MSG Msg;

    /* Rundll32 shows its own empty window on the taskbar, one button is enough */
    if (GetClassNameW(hOwner, Title, _countof(Title)) && !_wcsicmp(Title, L"RunDLL"))
        ShowWindow(hOwner, SW_HIDE);

    /* Once is enough */
    hWnd = FindWindowW(L"PawAccounts", NULL);
    if (hWnd)
    {
        SetForegroundWindow(hWnd);
        return TRUE;
    }

    ZeroMemory(&App, sizeof(App));
    App.Chosen = -1;
    Class.lpfnWndProc = AccountsProc;
    Class.hInstance = hApplet;
    Class.hIcon = LoadIconW(hApplet, MAKEINTRESOURCEW(IDI_USRMGR_ICON));
    Class.lpszClassName = L"PawAccounts";
    RegisterClassW(&Class);
    LoadStringW(hApplet, IDS_CPLNAME, Title, _countof(Title));
    hWnd = CreateWindowW(L"PawAccounts", Title, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN | WS_VSCROLL,
                         CW_USEDEFAULT, 0, 600, 600, NULL, NULL, hApplet, NULL);
    if (!hWnd)
        return FALSE;
    ShowWindow(hWnd, SW_SHOWNORMAL);
    SetForegroundWindow(hWnd);

    while (IsWindow(hWnd) && GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    UnregisterClassW(L"PawAccounts", hApplet);
    return TRUE;
}
