/*
 * PROJECT:     PawOS Credits
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Names every open source project inside PawOS, with its full license
 *
 * Everything shown comes from the text files in %SystemRoot%\credits.
 * README.md describes them.
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <objidl.h>
#include <gdiplus.h>

#include "resource.h"

#define MAX_CREDIT_FILE (512 * 1024)

typedef struct _PROJECT
{
    PWSTR Name;
    PWSTR By;
    PWSTR For;
    PWSTR Web;
    PWSTR License;
    PWSTR Picture;  /* A file in the "pictures" folder, shown instead of a license */
    PWSTR Shared;   /* A file in the "licenses" folder, shown below Text */
    PWSTR Text;     /* What stands below the empty line */
} PROJECT, *PPROJECT;

static HINSTANCE g_hInstance;
static WCHAR g_Folder[MAX_PATH];
static HFONT g_hBold;
static GpImage *g_Picture;

/* Where the controls keep their distance to the right and lower edges */
static const struct { INT Id; BOOL MoveX, MoveY, GrowX, GrowY; } g_Anchors[] =
{
    { IDC_INTRO,    FALSE, FALSE, TRUE,  FALSE },
    { IDC_PROJECTS, FALSE, FALSE, FALSE, TRUE  },
    { IDC_NAME,     FALSE, FALSE, TRUE,  FALSE },
    { IDC_ABOUT,    FALSE, FALSE, TRUE,  FALSE },
    { IDC_WEB,      FALSE, FALSE, TRUE,  FALSE },
    { IDC_LICENSE,  FALSE, FALSE, TRUE,  TRUE  },
    { IDOK,         TRUE,  TRUE,  FALSE, FALSE },
};
static RECT g_Places[_countof(g_Anchors)];
static SIZE g_Client, g_Smallest;

static PVOID
Alloc(SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

/* Reads a UTF-8 text file; the lines come back with the \r\n that an edit control needs */
static PWSTR
ReadText(PCWSTR FileName)
{
    HANDLE hFile;
    DWORD Size, Read = 0;
    PSTR Bytes = NULL;
    PWSTR Wide = NULL, Text = NULL, In, Out;
    INT Length;

    hFile = CreateFileW(FileName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return NULL;

    Size = GetFileSize(hFile, NULL);
    if (Size != INVALID_FILE_SIZE && Size > 0 && Size <= MAX_CREDIT_FILE)
        Bytes = Alloc(Size);
    if (Bytes && ReadFile(hFile, Bytes, Size, &Read, NULL) && Read > 0)
    {
        Length = MultiByteToWideChar(CP_UTF8, 0, Bytes, Read, NULL, 0);
        Wide = Alloc((Length + 1) * sizeof(WCHAR));
        Text = Alloc((Length * 2 + 1) * sizeof(WCHAR));
        if (Wide && Text)
        {
            MultiByteToWideChar(CP_UTF8, 0, Bytes, Read, Wide, Length);
            In = Wide;
            if (*In == 0xFEFF)
                ++In;
            for (Out = Text; *In; ++In)
            {
                if (*In == L'\r' || *In == L'\f')
                    continue;
                if (*In == L'\n')
                    *Out++ = L'\r';
                *Out++ = *In;
            }
        }
        else if (Text)
        {
            HeapFree(GetProcessHeap(), 0, Text);
            Text = NULL;
        }
    }

    if (Wide)
        HeapFree(GetProcessHeap(), 0, Wide);
    if (Bytes)
        HeapFree(GetProcessHeap(), 0, Bytes);
    CloseHandle(hFile);
    return Text;
}

/* Cuts "Name: value" lines off the start of the text, up to the first empty line */
static PPROJECT
ReadProject(PCWSTR FileName)
{
    PPROJECT Project = Alloc(sizeof(*Project));
    PWSTR Line, Next, Value;

    if (!Project)
        return NULL;

    Line = ReadText(FileName);
    while (Line && *Line)
    {
        Next = wcsstr(Line, L"\r\n");
        if (Next)
        {
            *Next = UNICODE_NULL;
            Next += 2;
        }
        if (!*Line)
        {
            Project->Text = Next;
            break;
        }
        Value = wcschr(Line, L':');
        if (Value)
        {
            *Value++ = UNICODE_NULL;
            while (*Value == L' ')
                ++Value;
            if (!lstrcmpiW(Line, L"Name"))
                Project->Name = Value;
            else if (!lstrcmpiW(Line, L"By"))
                Project->By = Value;
            else if (!lstrcmpiW(Line, L"For"))
                Project->For = Value;
            else if (!lstrcmpiW(Line, L"Web"))
                Project->Web = Value;
            else if (!lstrcmpiW(Line, L"License"))
                Project->License = Value;
            else if (!lstrcmpiW(Line, L"Picture"))
                Project->Picture = Value;
            else if (!lstrcmpiW(Line, L"Text"))
                Project->Shared = Value;
        }
        Line = Next;
    }

    if (!Project->Name)
    {
        HeapFree(GetProcessHeap(), 0, Project);
        return NULL;
    }
    return Project;
}

static VOID
FillList(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_PROJECTS);
    WCHAR Path[MAX_PATH], Message[256];
    WIN32_FIND_DATAW Find;
    HANDLE hFind;
    PPROJECT Project;
    INT Index;

    StringCchPrintfW(Path, _countof(Path), L"%s\\*.txt", g_Folder);
    hFind = FindFirstFileW(Path, &Find);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            StringCchPrintfW(Path, _countof(Path), L"%s\\%s", g_Folder, Find.cFileName);
            Project = ReadProject(Path);
            if (!Project)
                continue;
            Index = (INT)SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)Project->Name);
            if (Index >= 0)
                SendMessageW(hList, LB_SETITEMDATA, Index, (LPARAM)Project);
        } while (FindNextFileW(hFind, &Find));
        FindClose(hFind);
    }

    if (SendMessageW(hList, LB_GETCOUNT, 0, 0) <= 0)
    {
        LoadStringW(g_hInstance, IDS_NOTHING, Message, _countof(Message));
        SetDlgItemTextW(hDlg, IDC_LICENSE, Message);
        return;
    }

    /* ReactOS is what PawOS is built on, so it opens the show */
    Index = (INT)SendMessageW(hList, LB_FINDSTRINGEXACT, -1, (LPARAM)L"ReactOS");
    SendMessageW(hList, LB_SETCURSEL, max(Index, 0), 0);
}

static VOID
ShowProject(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_PROJECTS);
    WCHAR Format[64], Line[512], About[1536], Path[MAX_PATH];
    PWSTR Shared = NULL, All;
    PPROJECT Project;
    SIZE_T Length;
    INT Index;

    Index = (INT)SendMessageW(hList, LB_GETCURSEL, 0, 0);
    if (Index < 0)
        return;
    Project = (PPROJECT)SendMessageW(hList, LB_GETITEMDATA, Index, 0);
    if (!Project || Project == (PPROJECT)LB_ERR)
        return;

    SetDlgItemTextW(hDlg, IDC_NAME, Project->Name);

    About[0] = UNICODE_NULL;
    if (Project->For)
        StringCchCopyW(About, _countof(About), Project->For);
    if (Project->By)
    {
        LoadStringW(g_hInstance, IDS_BY, Format, _countof(Format));
        StringCchPrintfW(Line, _countof(Line), Format, Project->By);
        if (About[0])
            StringCchCatW(About, _countof(About), L"\n");
        StringCchCatW(About, _countof(About), Line);
    }
    if (Project->License)
    {
        LoadStringW(g_hInstance, IDS_LICENSE, Format, _countof(Format));
        StringCchPrintfW(Line, _countof(Line), Format, Project->License);
        if (About[0])
            StringCchCatW(About, _countof(About), L"\n");
        StringCchCatW(About, _countof(About), Line);
    }
    SetDlgItemTextW(hDlg, IDC_ABOUT, About);

    Line[0] = UNICODE_NULL;
    if (Project->Web)
        StringCchPrintfW(Line, _countof(Line), L"<a href=\"%s\">%s</a>", Project->Web, Project->Web);
    SetDlgItemTextW(hDlg, IDC_WEB, Line);
    ShowWindow(GetDlgItem(hDlg, IDC_WEB), Project->Web ? SW_SHOW : SW_HIDE);

    /* Only plain file names, nothing that leads out of the folder */
    if (Project->Shared && !wcspbrk(Project->Shared, L"\\/:"))
    {
        StringCchPrintfW(Path, _countof(Path), L"%s\\licenses\\%s", g_Folder, Project->Shared);
        Shared = ReadText(Path);
    }

    Length = (Project->Text ? wcslen(Project->Text) : 0) + (Shared ? wcslen(Shared) : 0) + 8;
    All = Alloc(Length * sizeof(WCHAR));
    if (All)
    {
        if (Project->Text)
            StringCchCatW(All, Length, Project->Text);
        if (Project->Text && Shared)
            StringCchCatW(All, Length, L"\r\n\r\n");
        if (Shared)
            StringCchCatW(All, Length, Shared);
        SetDlgItemTextW(hDlg, IDC_LICENSE, All);
        HeapFree(GetProcessHeap(), 0, All);
    }
    if (Shared)
        HeapFree(GetProcessHeap(), 0, Shared);

    if (g_Picture)
    {
        GdipDisposeImage(g_Picture);
        g_Picture = NULL;
    }
    if (Project->Picture && !wcspbrk(Project->Picture, L"\\/:"))
    {
        StringCchPrintfW(Path, _countof(Path), L"%s\\pictures\\%s", g_Folder, Project->Picture);
        if (GdipLoadImageFromFile(Path, &g_Picture) != Ok)
            g_Picture = NULL;
    }
    ShowWindow(GetDlgItem(hDlg, IDC_LICENSE), g_Picture ? SW_HIDE : SW_SHOW);
    InvalidateRect(hDlg, NULL, TRUE);
}

/* The picture stands where the license is for the others, never larger than it was made */
static VOID
DrawPicture(HWND hDlg, HDC hdc)
{
    GpGraphics *Graphics;
    UINT Width = 0, Height = 0;
    INT cx, cy;
    RECT rc;

    if (!g_Picture)
        return;

    GetWindowRect(GetDlgItem(hDlg, IDC_LICENSE), &rc);
    MapWindowPoints(NULL, hDlg, (LPPOINT)&rc, 2);
    GdipGetImageWidth(g_Picture, &Width);
    GdipGetImageHeight(g_Picture, &Height);
    if (!Width || !Height || GdipCreateFromHDC(hdc, &Graphics) != Ok)
        return;

    cy = min((INT)Height, rc.bottom - rc.top);
    cx = MulDiv(Width, cy, Height);
    if (cx > rc.right - rc.left)
    {
        cx = rc.right - rc.left;
        cy = MulDiv(Height, cx, Width);
    }
    GdipSetInterpolationMode(Graphics, InterpolationModeHighQualityBicubic);
    GdipDrawImageRectI(Graphics, g_Picture, (rc.left + rc.right - cx) / 2, (rc.top + rc.bottom - cy) / 2, cx, cy);
    GdipDeleteGraphics(Graphics);
}

static VOID
InitDialog(HWND hDlg)
{
    LOGFONTW Font;
    RECT rc;
    UINT i;

    SendMessageW(hDlg, WM_SETICON, ICON_BIG,
                 (LPARAM)LoadImageW(g_hInstance, MAKEINTRESOURCEW(IDI_CREDITS), IMAGE_ICON,
                                    GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    SendMessageW(hDlg, WM_SETICON, ICON_SMALL,
                 (LPARAM)LoadImageW(g_hInstance, MAKEINTRESOURCEW(IDI_CREDITS), IMAGE_ICON,
                                    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));

    if (GetObjectW((HFONT)SendMessageW(hDlg, WM_GETFONT, 0, 0), sizeof(Font), &Font))
    {
        Font.lfWeight = FW_BOLD;
        Font.lfHeight = MulDiv(Font.lfHeight, 5, 4);
        g_hBold = CreateFontIndirectW(&Font);
        if (g_hBold)
            SendDlgItemMessageW(hDlg, IDC_NAME, WM_SETFONT, (WPARAM)g_hBold, FALSE);
    }
    SendDlgItemMessageW(hDlg, IDC_LICENSE, EM_SETLIMITTEXT, 0, 0);

    GetClientRect(hDlg, &rc);
    g_Client.cx = rc.right;
    g_Client.cy = rc.bottom;
    GetWindowRect(hDlg, &rc);
    g_Smallest.cx = rc.right - rc.left;
    g_Smallest.cy = rc.bottom - rc.top;
    for (i = 0; i < _countof(g_Anchors); ++i)
    {
        GetWindowRect(GetDlgItem(hDlg, g_Anchors[i].Id), &g_Places[i]);
        MapWindowPoints(NULL, hDlg, (LPPOINT)&g_Places[i], 2);
    }

    FillList(hDlg);
    ShowProject(hDlg);
}

static VOID
Resize(HWND hDlg, INT Width, INT Height)
{
    INT dx = Width - g_Client.cx, dy = Height - g_Client.cy;
    HDWP hDefer;
    UINT i;

    if (!g_Client.cx || Width <= 0)
        return;

    hDefer = BeginDeferWindowPos(_countof(g_Anchors));
    for (i = 0; i < _countof(g_Anchors) && hDefer; ++i)
    {
        const RECT *prc = &g_Places[i];
        hDefer = DeferWindowPos(hDefer, GetDlgItem(hDlg, g_Anchors[i].Id), NULL,
                                prc->left + (g_Anchors[i].MoveX ? dx : 0),
                                prc->top + (g_Anchors[i].MoveY ? dy : 0),
                                prc->right - prc->left + (g_Anchors[i].GrowX ? dx : 0),
                                prc->bottom - prc->top + (g_Anchors[i].GrowY ? dy : 0),
                                SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (hDefer)
        EndDeferWindowPos(hDefer);
    InvalidateRect(hDlg, NULL, TRUE);
}

static INT_PTR CALLBACK
CreditsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            InitDialog(hDlg);
            SetFocus(GetDlgItem(hDlg, IDC_PROJECTS));
            return FALSE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hDlg, &ps);
            DrawPicture(hDlg, hdc);
            EndPaint(hDlg, &ps);
            return TRUE;
        }

        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED)
                Resize(hDlg, LOWORD(lParam), HIWORD(lParam));
            return TRUE;

        case WM_GETMINMAXINFO:
            if (g_Smallest.cx)
            {
                ((PMINMAXINFO)lParam)->ptMinTrackSize.x = g_Smallest.cx;
                ((PMINMAXINFO)lParam)->ptMinTrackSize.y = g_Smallest.cy;
            }
            return TRUE;

        case WM_NOTIFY:
        {
            LPNMHDR Header = (LPNMHDR)lParam;
            if (Header->idFrom == IDC_WEB && (Header->code == NM_CLICK || Header->code == NM_RETURN))
            {
                PCWSTR Url = ((PNMLINK)lParam)->item.szUrl;
                if (!StrCmpNIW(Url, L"https://", 8) || !StrCmpNIW(Url, L"http://", 7))
                    ShellExecuteW(hDlg, L"open", Url, NULL, NULL, SW_SHOWNORMAL);
                return TRUE;
            }
            break;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_PROJECTS && HIWORD(wParam) == LBN_SELCHANGE)
            {
                ShowProject(hDlg);
                return TRUE;
            }
            if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
            {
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
    INITCOMMONCONTROLSEX iccx = { sizeof(iccx), ICC_STANDARD_CLASSES | ICC_LINK_CLASS };
    struct GdiplusStartupInput Input = { 1, NULL, FALSE, FALSE };
    ULONG_PTR Token = 0;

    g_hInstance = hInstance;
    InitCommonControlsEx(&iccx);
    if (GdiplusStartup(&Token, &Input, NULL) != Ok)
        Token = 0;

    GetWindowsDirectoryW(g_Folder, _countof(g_Folder));
    PathAppendW(g_Folder, L"credits");

    DialogBoxParamW(hInstance, MAKEINTRESOURCEW(IDD_CREDITS), NULL, CreditsDlgProc, 0);
    if (g_hBold)
        DeleteObject(g_hBold);
    if (g_Picture)
        GdipDisposeImage(g_Picture);
    if (Token)
        GdiplusShutdown(Token);
    return 0;
}
