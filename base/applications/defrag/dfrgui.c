/*
 * PROJECT:     PawOS Disk Defragmenter
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window with the blocks
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "engine.h"

#include <stdlib.h>
#include <wingdi.h>
#include <winuser.h>
#include <windowsx.h>
#include <shellapi.h>
#include <strsafe.h>
#include <reactos/pawui.h>

#include "resource.h"

#define MAX_VOLUMES 26
#define MAX_ROWS    5           /* visible at once, more can be scrolled to */

#define WM_APP_NEWS (WM_APP + 1)    /* the job got further */
#define WM_APP_DONE (WM_APP + 2)

enum { ID_ANALYZE = 100, ID_GO, ID_PAUSE, ID_STOP, ID_REPORT };
#define BUTTON_COUNT 5

static PAWUI g_Ui;
static HWND g_Wnd, g_Buttons[BUTTON_COUNT];
static VOLUME_INFO g_Volumes[MAX_VOLUMES];
static int g_VolumeCount, g_Chosen, g_Hot = -1, g_Top;
static DEFRAG g_Job;
static HANDLE g_Thread;
static WCHAR g_JobLetter;       /* the picture belongs to this drive, 0 if there is none */
static BOOL g_Paused, g_CloseWhenDone;
static CELL g_Cells[CELL_COUNT];
static CELL_LOOK g_Before[CELL_COUNT];

/* Colors ********************************************************************/

/*
 * Blue, red and green mean the same as in Windows XP, so these don't change with the look. They get a little of the
 * window's color, and a shade that suits dark and light looks.
 */
static COLORREF
BlockColor(CELL_LOOK Look)
{
    COLORREF Color;

    switch (Look)
    {
        case LOOK_WHOLE:   Color = g_Ui.Dark ? RGB(92, 148, 255) : RGB(36, 92, 214); break;
        case LOOK_BROKEN:  Color = g_Ui.Dark ? RGB(255, 92, 92) : RGB(212, 38, 38); break;
        case LOOK_FIXED:   Color = g_Ui.Dark ? RGB(88, 200, 120) : RGB(34, 146, 66); break;
        case LOOK_CLEANED: return PawUi_Mix(g_Ui.Face, g_Ui.Dark ? RGB(150, 240, 240) : RGB(30, 160, 170), 110);
        case LOOK_FREE:    return PawUi_Mix(g_Ui.Face, g_Ui.Text, g_Ui.Dark ? 30 : 24);
        default:           return g_Ui.Face;
    }
    return PawUi_Mix(Color, g_Ui.Face, 24);
}

/* Places ********************************************************************/

typedef struct
{
    int Margin, Row, RowsTop, Rows, MapHeading, Before, Map, MapBottom, Legend, Status, Bar, Note, Buttons, Right;
} PLACES;

static int
S(int Size)
{
    return PawUi_Scale(&g_Ui, Size);
}

static PLACES
GetPlaces(void)
{
    PLACES P;
    RECT rc;

    GetClientRect(g_Wnd, &rc);
    P.Margin = S(20);
    P.Right = rc.right - P.Margin;
    P.Row = S(32);
    P.RowsTop = S(36);
    P.Rows = max(1, min(MAX_ROWS, g_VolumeCount));
    P.MapHeading = P.RowsTop + P.Rows * P.Row + S(14);
    P.Before = P.MapHeading + S(30);
    P.Map = P.Before + S(20);
    P.Buttons = rc.bottom - S(48);
    P.Note = P.Buttons - S(30);
    P.Bar = P.Note - S(14);
    P.Status = P.Bar - S(56);
    P.Legend = P.Status - S(28);
    P.MapBottom = P.Legend - S(8);
    return P;
}

static VOLUME_INFO *
Chosen(void)
{
    return g_Chosen >= 0 && g_Chosen < g_VolumeCount ? &g_Volumes[g_Chosen] : NULL;
}

/* Drawing *******************************************************************/

static void
Text(HDC hdc, HFONT Font, COLORREF Color, PCWSTR String, int Left, int Top, int Right, int Bottom, UINT Flags)
{
    RECT rc = { Left, Top, Right, Bottom };

    PawUi_Text(&g_Ui, hdc, Font, Color, String, &rc, Flags);
}

static const int g_Columns[] = { 0, 300, 420, 520, 620, 720 }; /* thousandths of the width come from these */

static int
Column(const PLACES *P, int i)
{
    return P->Margin + S(10) + MulDiv(P->Right - P->Margin - S(10), g_Columns[i], g_Columns[5]);
}

static void
DrawVolumes(HDC hdc, const PLACES *P)
{
    static const PCWSTR Titles[] = { L"Volume", L"Kind", L"File System", L"Capacity", L"Free Space" };
    static const PCWSTR Kinds[] = { L"Doesn't say", L"Hard drive", L"SSD" };
    int i, c;

    for (c = 0; c < 5; c++)
        Text(hdc, g_Ui.Small, g_Ui.Dim, Titles[c], Column(P, c), S(12), Column(P, c + 1), S(32), 0);

    for (i = g_Top; i < g_VolumeCount && i < g_Top + P->Rows; i++)
    {
        const VOLUME_INFO *Volume = &g_Volumes[i];
        RECT rc = { P->Margin, P->RowsTop + (i - g_Top) * P->Row, P->Right, P->RowsTop + (i - g_Top + 1) * P->Row };
        UINT State = (i == g_Chosen ? PAWUI_CHOSEN : 0) | (i == g_Hot ? PAWUI_HOT : 0);
        WCHAR Line[5][96];
        COLORREF Color = PawUi_RowText(&g_Ui, State);

        PawUi_Row(&g_Ui, hdc, &rc, State);
        StringCchPrintfW(Line[0], 96, L"%s (%c:)", Volume->Label[0] ? Volume->Label : L"Local Disk", Volume->Letter);
        StringCchCopyW(Line[1], 96, Kinds[Volume->Kind]);
        StringCchCopyW(Line[2], 96, Volume->FsName);
        Defrag_SizeText(Volume->Total, Line[3], 96);
        Defrag_SizeText(Volume->Free, Line[4], 96);
        for (c = 0; c < 5; c++)
            Text(hdc, c ? g_Ui.Font : g_Ui.Bold, Color, Line[c], Column(P, c), rc.top, Column(P, c + 1) - S(6), rc.bottom,
                 DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }

    /* More drives than rows: show which part of the list this is */
    if (g_VolumeCount > P->Rows)
    {
        int Height = P->Rows * P->Row;
        RECT rc = { P->Right + S(6), P->RowsTop, P->Right + S(10), P->RowsTop + Height };

        PawUi_RoundRect(hdc, &rc, S(2), PawUi_Mix(g_Ui.Face, g_Ui.Text, 40), PawUi_Mix(g_Ui.Face, g_Ui.Text, 40), 256, 0, 0);
        rc.bottom = P->RowsTop + MulDiv(Height, g_Top + P->Rows, g_VolumeCount);
        rc.top = P->RowsTop + MulDiv(Height, g_Top, g_VolumeCount);
        PawUi_RoundRect(hdc, &rc, S(2), g_Ui.Dim, g_Ui.Dim, 256, 0, 0);
    }
}

/* Several cells of the engine share a block if the window is small, and the most telling one is shown */
static CELL_LOOK
BlockLook(const CELL *Cells, int From, int To)
{
    CELL Sum = { 0 };
    BOOLEAN Cleaned = TRUE;
    int i;

    for (i = From; i < max(To, From + 1) && i < CELL_COUNT; i++)
    {
        Sum.Size += Cells[i].Size;
        Sum.Used += Cells[i].Used;
        Sum.Leaving += Cells[i].Leaving;
        Sum.Whole += Cells[i].Whole;
        Sum.Broken += Cells[i].Broken;
        Cleaned = Cleaned && Cells[i].Cleaned;
    }
    Sum.Cleaned = Cleaned;
    return Defrag_CellLook(&Sum);
}

static void
DrawMap(HDC hdc, const PLACES *P, BOOL Picture, int Writing)
{
    int Side = S(9), Gap = max(1, S(2)), Width = P->Right - P->Margin, Height = P->MapBottom - P->Map;
    int Across, Down, Count, i, Left;
    HBRUSH Brushes[LOOK_NONE + 1], Hot;
    RECT rc;

    if (Height < Side || Width < Side)
        return;

    /* Never more blocks than there is knowledge: rather make them bigger */
    for (;;)
    {
        Across = (Width + Gap) / (Side + Gap);
        Down = (Height + Gap) / (Side + Gap);
        Count = Across * Down;
        if (Count <= CELL_COUNT)
            break;
        Side++;
    }
    if (Count <= 0)
        return;

    for (i = 0; i <= LOOK_NONE; i++)
        Brushes[i] = CreateSolidBrush(BlockColor(i));
    Hot = CreateSolidBrush(g_Ui.Text);
    Left = P->Margin + (Width - (Across * (Side + Gap) - Gap)) / 2;

    for (i = 0; i < Count; i++)
    {
        int From = (int)((INT64)i * CELL_COUNT / Count), To = (int)((INT64)(i + 1) * CELL_COUNT / Count);
        CELL_LOOK Look = Picture ? BlockLook(g_Cells, From, To) : LOOK_FREE;

        rc.left = Left + (i % Across) * (Side + Gap);
        rc.top = P->Map + (i / Across) * (Side + Gap);
        rc.right = rc.left + Side;
        rc.bottom = rc.top + Side;
        FillRect(hdc, &rc, Picture && Writing >= From && Writing < To ? Hot : Brushes[Look]);
    }

    for (i = 0; i <= LOOK_NONE; i++)
        DeleteObject(Brushes[i]);
    DeleteObject(Hot);
}

/* A thin strip: how the drive was before the work started, to compare */
static void
DrawBefore(HDC hdc, const PLACES *P, BOOL Have)
{
    int Left = P->Margin + S(56), Width = P->Right - Left, x, Step = max(1, S(2));

    if (!Have)
        return;
    Text(hdc, g_Ui.Small, g_Ui.Dim, L"Before", P->Margin, P->Before - S(4), Left, P->Before + S(14), 0);
    for (x = 0; x < Width; x += Step)
    {
        RECT rc = { Left + x, P->Before, min(P->Right, Left + x + Step), P->Before + S(10) };

        SetBkColor(hdc, BlockColor(g_Before[(int)((INT64)x * CELL_COUNT / Width)]));
        ExtTextOutW(hdc, 0, 0, ETO_OPAQUE, &rc, NULL, 0, NULL);
    }
}

static void
DrawLegend(HDC hdc, const PLACES *P, BOOL Ssd)
{
    static const struct { CELL_LOOK Look; PCWSTR Name; } Spinning[] =
    {
        { LOOK_BROKEN, L"Fragmented files" }, { LOOK_WHOLE, L"Contiguous files" },
        { LOOK_FIXED, L"Unmovable files" }, { LOOK_FREE, L"Free space" },
    }, Solid[] =
    {
        { LOOK_WHOLE, L"Files" }, { LOOK_FREE, L"Free space" }, { LOOK_CLEANED, L"Free space, cleaned" }, { LOOK_NONE, NULL },
    };
    int i, x = P->Margin;

    for (i = 0; i < 4; i++)
    {
        PCWSTR Name = Ssd ? Solid[i].Name : Spinning[i].Name;
        CELL_LOOK Look = Ssd ? Solid[i].Look : Spinning[i].Look;
        RECT rc = { x, P->Legend + S(5), x + S(10), P->Legend + S(15) };
        HGDIOBJ Old;
        SIZE Size;

        if (!Name)
            continue;
        SetBkColor(hdc, BlockColor(Look));
        ExtTextOutW(hdc, 0, 0, ETO_OPAQUE, &rc, NULL, 0, NULL);
        Old = SelectObject(hdc, g_Ui.Font);
        GetTextExtentPoint32W(hdc, Name, lstrlenW(Name), &Size);
        SelectObject(hdc, Old);
        Text(hdc, g_Ui.Font, g_Ui.Text, Name, x + S(16), P->Legend, x + S(20) + Size.cx, P->Legend + S(20), 0);
        x += S(16) + Size.cx + S(24);
    }
}

static void
Draw(HDC hdc, const RECT *Client)
{
    static const PCWSTR Phases[] =
    {
        L"", L"Looking where everything lies...", L"Putting files back in one piece...",
        L"Filling gaps with files from the end of the drive...", L"Telling the SSD which room is free...",
    };
    PLACES P = GetPlaces();
    const VOLUME_INFO *Volume = Chosen();
    WCHAR Line[128], Status[512] = L"", File[MAX_PATH] = L"";
    BOOL Mine, HaveMap = FALSE, HaveBefore = FALSE;
    int Permille = 0, Writing = -1;
    PHASE Phase = PHASE_IDLE;
    PCWSTR Why;
    RECT rc;

    FillRect(hdc, Client, g_Ui.FaceBrush);
    DrawVolumes(hdc, &P);
    if (!Volume)
    {
        Text(hdc, g_Ui.Font, g_Ui.Text, L"No drives found.", P.Margin, P.RowsTop, P.Right, P.RowsTop + P.Row, 0);
        return;
    }

    Mine = g_JobLetter == Volume->Letter;
    if (Mine)
    {
        EnterCriticalSection(&g_Job.Lock);
        CopyMemory(g_Cells, g_Job.Cells, sizeof(g_Cells));
        CopyMemory(g_Before, g_Job.Before, sizeof(g_Before));
        HaveMap = g_Job.HaveMap;
        HaveBefore = g_Job.HaveBefore;
        Phase = g_Job.Phase;
        Permille = g_Job.Permille;
        Writing = g_Job.Writing;
        StringCchCopyW(File, _countof(File), g_Job.File);
        LeaveCriticalSection(&g_Job.Lock);
    }

    StringCchPrintfW(Line, _countof(Line), L"How drive %c: looks", Volume->Letter);
    SetRect(&rc, P.Margin, P.MapHeading, P.Right, P.MapHeading + S(22));
    PawUi_Heading(&g_Ui, hdc, &rc, Line);
    DrawBefore(hdc, &P, HaveBefore);
    DrawMap(hdc, &P, HaveMap, Writing);
    DrawLegend(hdc, &P, Volume->Kind == KIND_SSD);

    Why = Volume_WhyNot(Volume, JOB_DEFRAGMENT);
    if (Phase != PHASE_IDLE)
        StringCchCopyW(Status, _countof(Status), g_Paused ? L"Paused" : Phases[Phase]);
    else if (Mine && g_Job.Result != RESULT_NONE)
        Defrag_Summary(&g_Job, Status, _countof(Status));
    else if (Why)
        StringCchCopyW(Status, _countof(Status), Why);
    else if (Volume->Kind == KIND_SSD)
        StringCchCopyW(Status, _countof(Status), L"This is an SSD. It never needs defragmenting, but it likes to know which room is free.");
    else
        StringCchCopyW(Status, _countof(Status), L"Press Analyze to see the blocks, or Defragment to put them in order.");

    Text(hdc, g_Ui.Bold, g_Ui.Text, Status, P.Margin, P.Status, P.Right, P.Status + S(File[0] ? 20 : 38), DT_WORDBREAK | DT_END_ELLIPSIS);
    if (File[0])
        Text(hdc, g_Ui.Font, g_Ui.Dim, File, P.Margin, P.Status + S(22), P.Right, P.Status + S(42), DT_SINGLELINE | DT_VCENTER | DT_PATH_ELLIPSIS);

    if (Phase != PHASE_IDLE)
    {
        SetRect(&rc, P.Margin, P.Bar, P.Right, P.Bar + S(6));
        PawUi_Bar(&g_Ui, hdc, &rc, Permille, g_Ui.Accent);
    }

    /* The promise. engine.c keeps it: no move without KIND_SPINS, and nothing twice. */
    if (Volume->Kind == KIND_SSD)
        Text(hdc, g_Ui.Font, g_Ui.Dim, L"Press Clean Up as often as you like, it can't hurt: it never moves or rewrites a file.",
             P.Margin, P.Note, P.Right, P.Note + S(20), DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    else if (Volume->Kind == KIND_SPINS && !Why)
        Text(hdc, g_Ui.Font, g_Ui.Dim, L"You can keep working meanwhile, and stop at any time. Pressing it often does no harm.",
             P.Margin, P.Note, P.Right, P.Note + S(20), DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
}

/* What can be done right now ************************************************/

static void
UpdateButtons(void)
{
    const VOLUME_INFO *Volume = Chosen();
    BOOL Busy = g_Thread != NULL;
    HWND Focus = GetFocus();
    int i;

    SetWindowTextW(g_Buttons[1], Volume && Volume->Kind == KIND_SSD ? L"&Clean Up" : L"&Defragment");
    SetWindowTextW(g_Buttons[2], g_Paused ? L"&Resume" : L"&Pause");
    EnableWindow(g_Buttons[0], !Busy && Volume && !Volume_WhyNot(Volume, JOB_ANALYZE));
    EnableWindow(g_Buttons[1], !Busy && Volume && !Volume_WhyNot(Volume, JOB_DEFRAGMENT));
    EnableWindow(g_Buttons[2], Busy);
    EnableWindow(g_Buttons[3], Busy);
    EnableWindow(g_Buttons[4], !Busy && Volume && g_JobLetter == Volume->Letter && g_Job.Result != RESULT_NONE);
    if (Focus && !IsWindowEnabled(Focus))
        SetFocus(g_Wnd);
    for (i = 0; i < BUTTON_COUNT; i++)
        InvalidateRect(g_Buttons[i], NULL, FALSE);
    InvalidateRect(g_Wnd, NULL, FALSE);
}

static void
FindVolumes(WCHAR Want)
{
    DWORD Drives = GetLogicalDrives();
    int i;

    g_VolumeCount = 0;
    g_Chosen = 0;
    for (i = 0; i < MAX_VOLUMES; i++)
    {
        if ((Drives & (1 << i)) && Volume_Query((WCHAR)(L'A' + i), &g_Volumes[g_VolumeCount]))
        {
            if (g_Volumes[g_VolumeCount].Letter == Want)
                g_Chosen = g_VolumeCount;
            g_VolumeCount++;
        }
    }
    g_Top = max(0, min(g_Top, g_VolumeCount - MAX_ROWS));
    if (g_Chosen >= g_Top + MAX_ROWS)
        g_Top = g_Chosen - MAX_ROWS + 1;
}

static void
OnNews(DEFRAG *Job, void *Context)
{
    PostMessageW(g_Wnd, WM_APP_NEWS, 0, 0);
}

static DWORD WINAPI
JobThread(void *Context)
{
    Defrag_Run(&g_Job);
    PostMessageW(g_Wnd, WM_APP_DONE, 0, 0);
    return 0;
}

static void
Start(JOB_KIND Kind)
{
    VOLUME_INFO *Volume = Chosen();

    if (g_Thread || !Volume)
        return;
    /* A stick may have been swapped since the list was made */
    if (!Volume_Query(Volume->Letter, Volume) || Volume_WhyNot(Volume, Kind))
    {
        FindVolumes(Volume->Letter);
        UpdateButtons();
        return;
    }
    g_Job.Volume = *Volume;
    g_Job.Kind = Kind;
    g_Job.Notify = OnNews;
    g_Job.Stop = FALSE;
    SetEvent(g_Job.GoOn);
    g_Paused = FALSE;
    g_JobLetter = Volume->Letter;
    g_Thread = CreateThread(NULL, 0, JobThread, NULL, 0, NULL);
    UpdateButtons();
}

static void
StopJob(void)
{
    if (!g_Thread)
        return;
    g_Job.Stop = TRUE;
    g_Paused = FALSE;
    SetEvent(g_Job.GoOn);
    UpdateButtons();
}

static void
ShowReport(void)
{
    const STATS *Stats = &g_Job.Stats;
    WCHAR Report[8192], Line[MAX_PATH + 96], Summary[512], Size[32];
    PWSTR End = Report;
    size_t Left = _countof(Report);
    ULONG i;

#define SAY(...) do { StringCchPrintfW(Line, _countof(Line), __VA_ARGS__); StringCchCopyExW(End, Left, Line, &End, &Left, 0); } while (0)
    Defrag_Summary(&g_Job, Summary, _countof(Summary));
    StringCchCopyExW(End, Left, Summary, &End, &Left, 0);
    if (g_Job.Volume.Kind != KIND_SSD)
    {
        Defrag_SizeText(Stats->Bytes, Size, _countof(Size));
        SAY(L"\n\nFiles: %I64u (%s)", Stats->Files, Size);
        SAY(L"\nStill in pieces: %I64u", Stats->BrokenFiles);
        if (Stats->SharedFiles)
            SAY(L"\nLeft alone, because a paw print or the system needs them where they are: %I64u", Stats->SharedFiles);
        if (Stats->Skipped)
            SAY(L"\nCouldn't be opened: %I64u", Stats->Skipped);
        Defrag_SizeText(Stats->LargestFree, Size, _countof(Size));
        SAY(L"\nLargest free gap: %s", Size);
        if (g_Job.WorstCount)
            SAY(L"\n\nIn the most pieces:");
        for (i = 0; i < g_Job.WorstCount; i++)
            SAY(L"\n%lu pieces: %s", g_Job.Worst[i].Pieces, g_Job.Worst[i].Path);
    }
#undef SAY
    MessageBoxW(g_Wnd, Report, L"Report", MB_OK);
}

/* The window ****************************************************************/

static void
Arrange(void)
{
    PLACES P = GetPlaces();
    int i, x = P.Margin;

    for (i = 0; i < BUTTON_COUNT; i++)
    {
        SendMessageW(g_Buttons[i], WM_SETFONT, (WPARAM)g_Ui.Bold, FALSE);
        MoveWindow(g_Buttons[i], x, P.Buttons, S(i == 1 ? 124 : 104), S(30), TRUE);
        x += S(i == 1 ? 124 : 104) + S(8);
    }
    InvalidateRect(g_Wnd, NULL, FALSE);
}

static int
RowAt(int x, int y)
{
    PLACES P = GetPlaces();
    int Row = (y - P.RowsTop) / P.Row;

    if (x < P.Margin || x >= P.Right || y < P.RowsTop || Row >= P.Rows || g_Top + Row >= g_VolumeCount)
        return -1;
    return g_Top + Row;
}

static void
Choose(int Row)
{
    if (Row < 0 || Row >= g_VolumeCount)
        return;
    g_Chosen = Row;
    if (Row < g_Top)
        g_Top = Row;
    if (Row >= g_Top + MAX_ROWS)
        g_Top = Row - MAX_ROWS + 1;
    UpdateButtons();
}

/* Never larger than the room above the taskbar, and never hanging out of it at the bottom or the right */
static void
SetSize(HWND hWnd, int Width, int Height)
{
    RECT Work, rc;

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    GetWindowRect(hWnd, &rc);
    Width = min(Width, Work.right - Work.left);
    Height = min(Height, Work.bottom - Work.top);
    SetWindowPos(hWnd, NULL, max(Work.left, min(rc.left, Work.right - Width)), max(Work.top, min(rc.top, Work.bottom - Height)),
                 Width, Height, SWP_NOZORDER | SWP_NOACTIVATE);
}

static LRESULT CALLBACK
WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_CREATE:
        {
            static const PCWSTR Names[BUTTON_COUNT] = { L"&Analyze", L"&Defragment", L"&Pause", L"&Stop", L"&View Report" };
            int i;

            g_Wnd = hWnd;
            PawUi_Load(&g_Ui, hWnd);
            for (i = 0; i < BUTTON_COUNT; i++)
                g_Buttons[i] = CreateWindowW(L"BUTTON", Names[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hWnd,
                                             (HMENU)(INT_PTR)(ID_ANALYZE + i), GetModuleHandleW(NULL), NULL);
            return 0;
        }

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
        {
            int Before = S(100);
            RECT rc;

            /* The window grows and shrinks with the letters */
            PawUi_Load(&g_Ui, hWnd);
            if (S(100) != Before && !IsZoomed(hWnd) && !IsIconic(hWnd) && GetWindowRect(hWnd, &rc))
                SetSize(hWnd, max(S(760), MulDiv(rc.right - rc.left, S(100), Before)),
                        max(S(620), MulDiv(rc.bottom - rc.top, S(100), Before)));
            Arrange();
            break;
        }

        case WM_SIZE:
            Arrange();
            return 0;

        case WM_GETMINMAXINFO:
            if (g_Ui.Dpi)
            {
                ((MINMAXINFO *)lParam)->ptMinTrackSize.x = S(620);
                ((MINMAXINFO *)lParam)->ptMinTrackSize.y = S(500);
            }
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            RECT rc;
            HDC hdc = BeginPaint(hWnd, &ps), hdcMem;
            HBITMAP hBitmap;
            HGDIOBJ hOld;

            GetClientRect(hWnd, &rc);
            hdcMem = CreateCompatibleDC(hdc);
            hBitmap = CreateCompatibleBitmap(hdc, max(1, rc.right), max(1, rc.bottom));
            hOld = SelectObject(hdcMem, hBitmap);
            Draw(hdcMem, &rc);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
            SelectObject(hdcMem, hOld);
            DeleteObject(hBitmap);
            DeleteDC(hdcMem);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_DRAWITEM:
            PawUi_DrawItemButton(&g_Ui, (DRAWITEMSTRUCT *)lParam, wParam == ID_GO ? PAWUI_DO : PAWUI_PLAIN);
            return TRUE;

        case WM_CTLCOLORBTN:
        case WM_CTLCOLORSTATIC:
            return (LRESULT)PawUi_CtlColor(&g_Ui, (HDC)wParam);

        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
        {
            int Hot = Msg == WM_MOUSEMOVE ? RowAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)) : -1;

            if (Msg == WM_MOUSEMOVE)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&Track);
            }
            if (Hot != g_Hot)
            {
                g_Hot = Hot;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONDOWN:
            SetFocus(hWnd);
            Choose(RowAt(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)));
            return 0;

        case WM_MOUSEWHEEL:
            g_Top = max(0, min(g_VolumeCount - MAX_ROWS, g_Top + (GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? -1 : 1)));
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_UP)
                Choose(g_Chosen - 1);
            else if (wParam == VK_DOWN)
                Choose(g_Chosen + 1);
            else if (wParam == VK_F5 && !g_Thread)
            {
                FindVolumes(Chosen() ? Chosen()->Letter : 0);
                Arrange();
                UpdateButtons();
            }
            return 0;

        case WM_DEVICECHANGE:
            if (!g_Thread)
            {
                FindVolumes(Chosen() ? Chosen()->Letter : 0);
                Arrange();
                UpdateButtons();
            }
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case ID_ANALYZE: Start(JOB_ANALYZE); break;
                case ID_GO:      Start(JOB_DEFRAGMENT); break;
                case ID_STOP:    StopJob(); break;
                case ID_REPORT:  ShowReport(); break;
                case ID_PAUSE:
                    if (!g_Thread)
                        break;
                    g_Paused = !g_Paused;
                    if (g_Paused)
                        ResetEvent(g_Job.GoOn);
                    else
                        SetEvent(g_Job.GoOn);
                    UpdateButtons();
                    break;
            }
            return 0;

        case WM_APP_NEWS:
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_APP_DONE:
            WaitForSingleObject(g_Thread, INFINITE);
            CloseHandle(g_Thread);
            g_Thread = NULL;
            g_Paused = FALSE;
            if (g_CloseWhenDone)
            {
                DestroyWindow(hWnd);
                return 0;
            }
            FindVolumes(Chosen() ? Chosen()->Letter : 0);
            UpdateButtons();
            return 0;

        case WM_CLOSE:
            if (g_Thread)
            {
                /* The move under way ends first, then the window goes */
                g_CloseWhenDone = TRUE;
                StopJob();
                return 0;
            }
            break;

        case WM_DESTROY:
            PawUi_Free(&g_Ui);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    WNDCLASSEXW Class = { sizeof(Class) };
    WCHAR Want = 0;
    HANDLE Mutex;
    HWND hWnd;
    MSG Msg;
    int i;

    /* "dfrgui C:", which is how a drive's Tools tab starts it. Skips the quotes and folders of a program name. */
    for (i = 0; lpCmdLine && lpCmdLine[i]; i++)
    {
        if (lpCmdLine[i + 1] == L':' && (!i || lpCmdLine[i - 1] == L' ') && lpCmdLine[i + 2] != L'\\')
            Want = towupper(lpCmdLine[i]);
    }

    /* Two of them on one drive would only get in each other's way */
    Mutex = CreateMutexW(NULL, FALSE, L"PawOS.Defragmenter");
    if (Mutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        hWnd = FindWindowW(L"PawDefragmenter", NULL);
        if (hWnd)
        {
            ShowWindow(hWnd, SW_RESTORE);
            SetForegroundWindow(hWnd);
        }
        return 0;
    }

    if (!Defrag_Init(&g_Job))
        return 1;

    Class.lpfnWndProc = WndProc;
    Class.hInstance = hInstance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_DEFRAG));
    Class.hIconSm = LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_DEFRAG), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    Class.lpszClassName = L"PawDefragmenter";
    RegisterClassExW(&Class);

    hWnd = CreateWindowW(L"PawDefragmenter", L"Disk Defragmenter", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                         0, 0, NULL, NULL, hInstance, NULL);
    if (!hWnd)
        return 1;
    FindVolumes(Want);
    if (!Want && g_VolumeCount)
    {
        WCHAR Windows[MAX_PATH];

        GetWindowsDirectoryW(Windows, _countof(Windows));
        for (i = 0; i < g_VolumeCount; i++)
        {
            if (g_Volumes[i].Letter == towupper(Windows[0]))
                g_Chosen = i;
        }
    }
    SetSize(hWnd, S(760), S(620));
    UpdateButtons();
    ShowWindow(hWnd, nCmdShow);
    SetFocus(g_Buttons[1]);

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (Msg.message == WM_KEYDOWN && (Msg.wParam == VK_UP || Msg.wParam == VK_DOWN || Msg.wParam == VK_F5))
            Msg.hwnd = hWnd;
        else if (IsDialogMessageW(hWnd, &Msg))
            continue;
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    Defrag_Free(&g_Job);
    return 0;
}
