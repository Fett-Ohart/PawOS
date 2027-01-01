/*
 * PROJECT:     Paw Guard window
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The one home of the guard: firewall, scanner, and what happened lately
 *
 * The firewall lives in tcpip.sys and the scanner in pawguard.exe. Both work without any of this.
 */

#include "guard.h"
#include <shlwapi.h>

#define WINDOW_CX       760
#define WINDOW_CY       486
#define EDGE            28
#define MAX_SPOTS       48
#define ROW_CY          46
#define COLUMN_GAP      36          /* between the three parts of the guard */
#define COLUMN_CX       ((WINDOW_CX - 2 * EDGE - 2 * COLUMN_GAP) / 3)
#define COLUMN_Y        130

#define TIMER_LOOK      1
#define TIMER_MOVIE     2

#define COPY_CLOUD      0x50415743      /* WM_COPYDATA: a file to ask the cloud about */
#define COPY_SEND       0x50415753      /* and a driver for the free check */

#define COLOR_FIELD     0x1E1440        /* behind what is typed */

#define WM_CHECKED      (WM_APP + 1)    /* the check of the whole PC is over */

typedef enum _PAGE
{
    PageHome,
    PageVisitors,
    PageLocker,
    PageDog,
    PageMemory,
    PageDrivers,
    PageCloud,              /* asks about one file */
    PageSend,               /* a driver for the free check */
    PageAskFirewall,        /* really turn it off? */
    PageAskScanner,
    PageAskBack,            /* really give it back? */
    PageAskErase,
} PAGE;

typedef enum _ACTION
{
    ActNone,
    ActMain,                /* the big button at the top */
    ActFirewall,
    ActScanner,
    ActVisitors,
    ActLocker,
    ActMemory,
    ActLessMemory,
    ActDrivers,
    ActDriverCheck,
    ActDriverSwitch,
    ActDriverRefuse,
    ActHome,
    ActFirewallOff,
    ActScannerOff,
    ActEventAllow,
    ActEventBlock,
    ActRuleSwitch,
    ActRuleForget,
    ActAskBack,
    ActGiveBack,
    ActDelete,
    ActDog,
    ActDogPage,
    ActLearn,
    ActHow,                 /* the long explanation, or the notes */
    ActForgetNote,
    ActOpenFile,
    ActAskErase,
    ActErase,
    ActTipScrub,
    ActTipKeep,
    ActCloudAsk,
    ActCloudHome,
    ActCloudLink,
    ActSend,
    ActSendChoose,
    ActSendLink,
    ActSendForget,
    ActSendNow,
    ActSendStop,
    ActSendAgain,
    ActSendHome,
    ActMore,                /* the next part of a long list */
} ACTION;

/* A small tip beside a switch that was just turned off. It goes away by itself and then nothing
   was erased. */
typedef enum _TIP
{
    TipNone,
    TipAsk,                 /* scrub what the dog learned? */
    TipDone,
    TipFailed,
} TIP;

#define TIP_ASK_MS      15000
#define TIP_DONE_MS     4000

#define OLD_LIST_DAYS   7           /* a new one comes every day */
#define FEW_THREATS     1000        /* the scanner without its list */

typedef struct _WINDOW_DATA
{
    PAGE Page;
    int Scroll;
    int Rows, Shown;        /* in the list on this page, and how many of them fit */

    /* 0 off, 1 on, -1 can't be reached */
    int Firewall, Scanner, Dog;
    UINT idMovie;           /* plays on the first page, or 0 */
    BOOL bBackwards;
    DWORD dwMovie;          /* since when */
    CLOUD Cloud;
    SEND Send;
    HBRUSH hFieldBrush;
    WCHAR NextFile[PAWGUARD_MAX_PATH];  /* for the cloud, while it is still asked about another one */

    BOOL bLearn, bHow;
    ULONG LearnDays;
    ULONG Learned;          /* how many things the dog knows */
    TIP Tip;
    DWORD dwTip;            /* since when */
    RECT rcTip;
    BOOL bDriverCheck;      /* asks about unknown drivers */
    BOOL bLessMemory, bLoading, bNoList;
    ULONG SharedFolders;    /* open to the home network */
    BOOL bReading;          /* the scanner is on, but doesn't know its list yet */
    BOOL bCard;             /* a card on the screen waits for an answer */
    ULONG ListDays;         /* age of the virus list */
    ULONG Memory;           /* of the scanner, in MB */
    PAWGUARD_ITEM Chosen;
    BOOL bFailed;           /* the last thing didn't work */

    SPOT Spots[MAX_SPOTS];
    int SpotCount;
    int Hot, Focus;         /* -1 = none */
    BOOL bKeyboard;         /* only show where the keyboard is once it was used */

    /* The check of the whole PC, on a thread of its own */
    HANDLE hThread;
    volatile LONG bStop;
    volatile LONG Checked, Bad, Skipped;
    BOOL bDone;             /* a check has finished, show how it went */
} WINDOW_DATA, *PWINDOW_DATA;

HINSTANCE hApplet;

/* CHECKING THE WHOLE PC ******************************************************/

typedef struct _CHECK
{
    PWINDOW_DATA pData;
    WCHAR szWindows[MAX_PATH];
} CHECK, *PCHECK;

static
VOID
CheckFolder(PCHECK Check, PCWSTR Folder, int Depth)
{
    PWINDOW_DATA pData = Check->pData;
    struct { WIN32_FIND_DATAW Find; WCHAR szPath[PAWGUARD_MAX_PATH]; PAWGUARD_REPLY Reply; } *Work;
    HANDLE hFind;

    if (Depth > 60 || pData->bStop)
        return;
    Work = HeapAlloc(GetProcessHeap(), 0, sizeof(*Work));
    if (!Work)
        return;

    if (SUCCEEDED(StringCchPrintfW(Work->szPath, _countof(Work->szPath), L"%s\\*", Folder)) &&
        (hFind = FindFirstFileW(Work->szPath, &Work->Find)) != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(Work->Find.cFileName, L".") || !wcscmp(Work->Find.cFileName, L"..") ||
                (Work->Find.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                FAILED(StringCchPrintfW(Work->szPath, _countof(Work->szPath), L"%s\\%s", Folder, Work->Find.cFileName)))
            {
                continue;
            }
            if (Work->Find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                /* The locker is full of bad files, that's what it's for */
                if (_wcsicmp(Work->szPath, Check->szWindows))
                    CheckFolder(Check, Work->szPath, Depth + 1);
                continue;
            }
            if (GuardCall(PawGuardCheckFile, 0, 0, Work->szPath, &Work->Reply) == ERROR_SUCCESS)
            {
                InterlockedIncrement(&pData->Checked);
                if (Work->Reply.Value)
                    InterlockedIncrement(&pData->Bad);
            }
            else
            {
                InterlockedIncrement(&pData->Skipped);
            }
        } while (!pData->bStop && FindNextFileW(hFind, &Work->Find));
        FindClose(hFind);
    }
    HeapFree(GetProcessHeap(), 0, Work);
}

typedef struct _CHECK_START
{
    HWND hwnd;
    PWINDOW_DATA pData;
} CHECK_START, *PCHECK_START;

static
DWORD
WINAPI
CheckThread(PVOID Parameter)
{
    CHECK_START Start = *(PCHECK_START)Parameter;
    WCHAR szDrive[] = L"A:";
    WCHAR szRoot[] = L"A:\\";
    CHECK Check;

    HeapFree(GetProcessHeap(), 0, Parameter);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    Check.pData = Start.pData;
    GetWindowsDirectoryW(Check.szWindows, _countof(Check.szWindows));
    StringCchCatW(Check.szWindows, _countof(Check.szWindows), L"\\PawGuard");

    for (; szDrive[0] <= L'Z' && !Start.pData->bStop; szDrive[0]++)
    {
        szRoot[0] = szDrive[0];
        if (GetDriveTypeW(szRoot) == DRIVE_FIXED)
            CheckFolder(&Check, szDrive, 0);
    }
    PostMessageW(Start.hwnd, WM_CHECKED, 0, 0);
    return 0;
}

static
VOID
StartCheck(HWND hwnd, PWINDOW_DATA pData)
{
    PCHECK_START Start;

    if (pData->hThread || !(Start = HeapAlloc(GetProcessHeap(), 0, sizeof(*Start))))
        return;
    Start->hwnd = hwnd;
    Start->pData = pData;
    pData->bStop = pData->Checked = pData->Bad = pData->Skipped = 0;
    pData->bDone = FALSE;
    pData->hThread = CreateThread(NULL, 0, CheckThread, Start, 0, NULL);
    if (!pData->hThread)
        HeapFree(GetProcessHeap(), 0, Start);
}

static
VOID
EndCheck(PWINDOW_DATA pData)
{
    if (pData->hThread)
    {
        pData->bStop = TRUE;
        WaitForSingleObject(pData->hThread, INFINITE);
        CloseHandle(pData->hThread);
        pData->hThread = NULL;
    }
}

/* DRAWING ********************************************************************/

static
VOID
Button(PWINDOW_DATA pData, PCANVAS Canvas, int x, int y, int cx, int cy, PCWSTR Text, LOOK Look, ACTION Action, int Index)
{
    RECT rc = { x, y, x + cx, y + cy };
    int i = pData->SpotCount;

    if (Look == LookLink)
        rc.right = min(rc.right, x + WordsWidth(Canvas->hdc, Text, FontBold) + 4);
    if (i < MAX_SPOTS)
    {
        pData->Spots[i].rc = rc;
        pData->Spots[i].Action = Action;
        pData->Spots[i].Index = Index;
        pData->SpotCount++;
    }
    DrawButton(Canvas, &rc, Text, Look, pData->Hot == i, pData->bKeyboard && pData->Focus == i);
}

static
VOID
Say(PCANVAS Canvas, int x, int y, int cx, int cy, PCWSTR Text, FONT Font, DWORD Color, UINT uFormat)
{
    RECT rc = { x, y, x + cx, y + cy };
    DrawWords(Canvas, &rc, Text, Font, Color, uFormat);
}

#define ONE_LINE (DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS)

/* Hangs under the switch that ends at xSwitch, ySwitch. Drawn last: what is behind it can't be pressed. */
static
VOID
DrawTip(PWINDOW_DATA pData, PCANVAS Canvas, int xSwitch, int ySwitch)
{
    const DWORD Fill = 0x3B2C70, Line = 0xBEA5FF;
    RECT rc = { xSwitch - 212, ySwitch + 17, xSwitch + 4, ySwitch + 17 + (pData->Tip == TipAsk ? 76 : 38) };
    RECT rcHit;
    int i, n;

    if (pData->Tip == TipNone)
        return;
    pData->rcTip = rc;
    for (i = n = 0; i < pData->SpotCount; i++)
    {
        if (!IntersectRect(&rcHit, &pData->Spots[i].rc, &rc))
            pData->Spots[n++] = pData->Spots[i];
    }
    pData->SpotCount = n;

    DrawBox(Canvas, &rc, 9, Fill, Fill, 255);
    DrawFrame(Canvas, &rc, 9, Line, 150);
    for (i = 0; i < 9; i++)
    {
        /* The small arrow that points at the switch */
        RECT rcRow = { xSwitch - 22 - i, rc.top - 8 + i, xSwitch - 21 + i, rc.top - 7 + i };
        RECT rcLeft = { rcRow.left - 1, rcRow.top, rcRow.left, rcRow.bottom };
        RECT rcRight = { rcRow.right, rcRow.top, rcRow.right + 1, rcRow.bottom };

        DrawBox(Canvas, &rcRow, 0, Fill, Fill, 255);
        if (i < 8)
        {
            DrawBox(Canvas, &rcLeft, 0, Line, Line, 150);
            DrawBox(Canvas, &rcRight, 0, Line, Line, 150);
        }
    }
    Say(Canvas, rc.left + 14, rc.top + 9, 190, 20,
        Words(pData->Tip == TipAsk ? IDS_TIP_SCRUB : pData->Tip == TipDone ? IDS_TIP_DONE : IDS_TIP_FAILED, NULL, NULL),
        FontBold, pData->Tip == TipFailed ? COLOR_AMBER : COLOR_WHITE, ONE_LINE);
    if (pData->Tip == TipAsk)
    {
        Button(pData, Canvas, rc.left + 12, rc.top + 38, 92, 27, Words(IDS_ERASE_KEEP, NULL, NULL), LookPlain, ActTipKeep, 0);
        Button(pData, Canvas, rc.left + 112, rc.top + 38, 92, 27, Words(IDS_ERASE, NULL, NULL), LookPlain, ActTipScrub, 0);
    }
}

static
VOID
ShowTip(PWINDOW_DATA pData, TIP Tip)
{
    pData->Tip = Tip;
    pData->dwTip = GetTickCount();
}

/* The name of a part of the page, with a line after it */
static
VOID
Heading(PCANVAS Canvas, int y, int cx, PCWSTR Text)
{
    int cxText = WordsWidth(Canvas->hdc, Text, FontHead);

    Say(Canvas, EDGE, y, cxText + 8, 24, Text, FontHead, COLOR_PINK, ONE_LINE);
    DrawFadeLine(Canvas, EDGE + cxText + 14, y + 13, cx - cxText - 14, COLOR_PINK);
}

static
VOID
Tile(PWINDOW_DATA pData, PCANVAS Canvas, int Column, UINT idPicture, UINT idName, PCWSTR Text, int State,
     ACTION ActSwitch, UINT idLink, ACTION ActLink)
{
    int cx = COLUMN_CX, x = EDGE + Column * (COLUMN_CX + COLUMN_GAP), y = COLUMN_Y;

    DrawPicture(Canvas, x, y, idPicture, 52);
    Say(Canvas, x + 64, y + 3, cx - 112, 24, Words(idName, NULL, NULL), FontHead, COLOR_WHITE, ONE_LINE);
    Say(Canvas, x + 64, y + 27, cx - 64, 18,
        Words(State == 1 ? IDS_ON : IDS_OFF, NULL, NULL),
        FontBold, State == 1 ? 0x6FF5E6 : COLOR_AMBER, ONE_LINE);
    if (State >= 0)
        Button(pData, Canvas, x + cx - 44, y + 5, 44, 24, L"", State ? LookSwitchOn : LookSwitchOff, ActSwitch, 0);
    Say(Canvas, x, y + 62, cx, 56, Text, FontText, COLOR_SOFT, DT_WORDBREAK);
    Button(pData, Canvas, x, y + 124, cx, 20, Words(idLink, NULL, NULL), LookLink, ActLink, 0);
}

static
VOID
WhenText(const FILETIME *Time, PWSTR Out, int cchOut)
{
    FILETIME Local;
    SYSTEMTIME st, Now;

    FileTimeToLocalFileTime(Time, &Local);
    FileTimeToSystemTime(&Local, &st);
    GetLocalTime(&Now);
    if (st.wYear == Now.wYear && st.wMonth == Now.wMonth && st.wDay == Now.wDay)
        GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &st, NULL, Out, cchOut);
    else
        GetDateFormatW(LOCALE_USER_DEFAULT, 0, &st, L"MMM d", Out, cchOut);
}

/* Shown when a list is longer than its place: goes on to the next part, and from the end to the start */
static
VOID
MoreLink(PWINDOW_DATA pData, PCANVAS Canvas, int y, int Shown)
{
    PCWSTR Text;
    int cx;

    pData->Shown = Shown;
    if (pData->Scroll == 0 && Shown >= pData->Rows)
        return;
    Text = Words(pData->Scroll + Shown < pData->Rows ? IDS_MORE : IDS_NEWEST, NULL, NULL);
    cx = WordsWidth(Canvas->hdc, Text, FontBold);
    Button(pData, Canvas, WINDOW_CX - EDGE - cx, y, cx + 4, 24, Text, LookLink, ActMore, 0);
}

static
VOID
DrawLately(PWINDOW_DATA pData, PCANVAS Canvas)
{
    GUARD_EVENT Events[MAX_EVENTS];
    int i, y = 324, Count = ReadEvents(Events, MAX_EVENTS);

    Heading(Canvas, 294, 470, Words(IDS_LATELY, NULL, NULL));
    if (!Count)
        Say(Canvas, EDGE, y, 600, 30, Words(IDS_LATELY_NONE, NULL, NULL), FontText, COLOR_SOFT, ONE_LINE);

    pData->Rows = Count;
    for (i = pData->Scroll; i < Count && y + ROW_CY <= WINDOW_CY - 8; i++, y += ROW_CY)
    {
        PGUARD_EVENT Event = &Events[i];
        PCWSTR Name = FileName(Event->Path), Title, Sub;
        BOOL bVisitor = Event->Kind == EventVisitor, bBark = Event->Kind == EventBark;
        ULONG Decision = bVisitor ? FirewallDecision(Event->Path) : 0;
        WCHAR szWhen[32] = L"";

        if (bVisitor)
        {
            Title = Words(IDS_EV_VISITOR, Name, NULL);
            Sub = Words(Decision == PAWFW_ALLOW ? IDS_EV_LET_IN : IDS_EV_KEPT_OUT, NULL, NULL);
        }
        else if (bBark && Event->Bark == PAWGUARD_BARK_SIGNED)
        {
            Title = Words(IDS_EV_SIGNED, Name, NULL);
            Sub = Words(IDS_EV_SIGNED_SUB, Event->Name, NULL);
            bBark = FALSE;
        }
        else if (bBark)
        {
            Title = Words(IDS_EV_BARK, Name, NULL);
            Sub = Words(IDS_EV_BARK_SUB + Event->Bark, NULL, NULL);
        }
        else if (Event->Kind == EventHeld)
        {
            Title = Words(IDS_EV_HELD, Name, NULL);
            Sub = Words(IDS_EV_HELD_SUB, NULL, NULL);
        }
        else if (Event->Kind == EventDriver)
        {
            Title = Words(IDS_EV_DRIVER, Name, NULL);
            Sub = Words(IDS_EV_DRIVER_SUB, NULL, NULL);
        }
        else
        {
            Title = Words(Event->Kind == EventLocked ? IDS_EV_LOCKED : IDS_EV_STOPPED, Name, NULL);
            Sub = Words(Event->Kind == EventLocked ? IDS_EV_LOCKED_SUB : IDS_EV_STOPPED_SUB, Event->Name, NULL);
        }
        DrawPicture(Canvas, EDGE, y + 4, bVisitor ? IDP_APP : bBark ? IDP_DOG_SMALL :
                    Event->Kind == EventDriver || Event->Kind == EventBark ? IDP_SCAN : IDP_SHIELD, 40);
        Say(Canvas, EDGE + 52, y + 5, 390, 19, Title, FontBold, COLOR_WHITE, ONE_LINE);
        Say(Canvas, EDGE + 52, y + 23, 390, 18, Sub, FontText, COLOR_SOFT, ONE_LINE);
        if (bVisitor)
        {
            Button(pData, Canvas, WINDOW_CX - EDGE - 210, y + 9, 124, 28,
                   Words(Decision == PAWFW_ALLOW ? IDS_KEEP_OUT : IDS_LET_IN, NULL, NULL), LookPlain,
                   Decision == PAWFW_ALLOW ? ActEventBlock : ActEventAllow, i);
        }
        WhenText(&Event->Time, szWhen, _countof(szWhen));
        Say(Canvas, WINDOW_CX - EDGE - 76, y + 9, 76, 28, szWhen, FontText, COLOR_SOFT, ONE_LINE | DT_RIGHT);
    }
    MoreLink(pData, Canvas, 294, i - pData->Scroll);
}

/* What the firewall does, and that shared folders are the exception */
static
PCWSTR
FirewallText(PWINDOW_DATA pData)
{
    WCHAR szCount[16];

    if (pData->SharedFolders == 0)
        return Words(IDS_FIREWALL_TEXT, NULL, NULL);
    StringCchPrintfW(szCount, _countof(szCount), L"%lu", pData->SharedFolders);
    return Words(pData->SharedFolders == 1 ? IDS_FIREWALL_SHARE : IDS_FIREWALL_SHARES, szCount, NULL);
}

static
VOID
DrawHome(PWINDOW_DATA pData, PCANVAS Canvas)
{
    WCHAR szChecked[32], szBad[16], szResult[300];
    BOOL bAll = pData->Firewall == 1 && pData->Scanner == 1;
    BOOL bUnknown = pData->Firewall < 0 || pData->Scanner < 0;
    BOOL bNominal = bAll;
    PCWSTR Title, Sub, Main;
    int Frame;

    StringCchPrintfW(szChecked, _countof(szChecked), L"%ld", pData->Checked);
    StringCchPrintfW(szBad, _countof(szBad), L"%ld", pData->Bad);
    if (pData->hThread)
    {
        Title = Words(IDS_CHECKING, NULL, NULL);
        Sub = Words(IDS_CHECKING_SUB, szChecked, NULL);
        Main = Words(IDS_STOP, NULL, NULL);
    }
    else if (bUnknown)
    {
        Title = Words(IDS_UNKNOWN, NULL, NULL);
        Sub = Words(IDS_UNKNOWN_SUB, NULL, NULL);
        Main = NULL;
    }
    else if (!bAll)
    {
        Title = Words(IDS_PARTLY, NULL, NULL);
        Sub = Words(IDS_PARTLY_SUB, NULL, NULL);
        Main = Words(IDS_TURN_ALL_ON, NULL, NULL);
    }
    else
    {
        WCHAR szDays[16];

        /* "All systems nominal" is only said when it's true */
        StringCchPrintfW(szDays, _countof(szDays), L"%lu", pData->ListDays);
        bNominal = FALSE;
        if (pData->bCard)
        {
            Title = Words(IDS_WAITING, NULL, NULL);
            Sub = Words(IDS_WAITING_SUB, NULL, NULL);
        }
        else if (pData->bNoList || pData->bReading)
        {
            Title = Words(IDS_NO_LIST, NULL, NULL);
            Sub = Words(pData->bNoList ? IDS_NO_LIST_SUB : IDS_READING_SUB, NULL, NULL);
        }
        else if (pData->ListDays > OLD_LIST_DAYS)
        {
            Title = Words(IDS_OLD_LIST, NULL, NULL);
            Sub = Words(IDS_OLD_LIST_SUB, szDays, NULL);
        }
        else
        {
            bNominal = !pData->bDone || !pData->Bad;
            Title = Words(bNominal ? IDS_SAFE : IDS_FOUND, NULL, NULL);
            Sub = Words(IDS_SAFE_SUB, NULL, NULL);
        }
        if (pData->bDone)
        {
            StringCchCopyW(szResult, _countof(szResult),
                           Words(pData->Bad ? IDS_CHECKED_FOUND : IDS_CHECKED_CLEAN, szChecked, szBad));
            if (pData->Skipped)
            {
                StringCchPrintfW(szBad, _countof(szBad), L"%ld", pData->Skipped);
                StringCchCatW(szResult, _countof(szResult), L" ");
                StringCchCatW(szResult, _countof(szResult), Words(IDS_CHECKED_SKIPPED, szBad, NULL));
            }
            Sub = szResult;
        }
        Main = Words(IDS_CHECK_PC, NULL, NULL);
    }
    if (pData->bFailed)
        Sub = Words(IDS_FAILED, NULL, NULL);

    /* The paw with the shield, and the pup beside it while the dog is on */
    Frame = pData->idMovie ? MovieFrame(pData->dwMovie) : MOVIE_FRAMES - 1;
    if (pData->idMovie == IDP_DOGSITS)
        DrawMovie(Canvas, EDGE, 16, IDP_DOGSITS, 96, pData->bBackwards ? MOVIE_FRAMES - 1 - Frame : Frame);
    else
        DrawMovie(Canvas, EDGE, 16, pData->Dog == 1 ? IDP_GLINT_DOG : IDP_GLINT, 96, Frame);
    Say(Canvas, EDGE + 112, 26, 410, 40, Title, FontTitle, bNominal || pData->hThread ? COLOR_WHITE : COLOR_AMBER, ONE_LINE);
    Say(Canvas, EDGE + 112, 68, 400, 36, Sub, FontText, COLOR_SOFT, DT_WORDBREAK);
    if (Main)
        Button(pData, Canvas, WINDOW_CX - EDGE - 168, 44, 168, 40, Main, pData->hThread ? LookPlain : LookMain, ActMain, 0);

    Tile(pData, Canvas, 0, IDP_NET, IDS_FIREWALL, FirewallText(pData), pData->Firewall,
         ActFirewall, IDS_FIREWALL_LINK, ActVisitors);
    Tile(pData, Canvas, 1, IDP_SCAN, IDS_SCANNER, Words(IDS_SCANNER_TEXT, NULL, NULL), pData->Scanner,
         ActScanner, IDS_SCANNER_LINK, ActLocker);
    if (pData->Scanner == 1)
    {
        Button(pData, Canvas, EDGE + COLUMN_CX + COLUMN_GAP, COLUMN_Y + 102, 118, 20,
               Words(IDS_MEMORY_LINK, NULL, NULL), LookLink, ActMemory, 0);
        Button(pData, Canvas, EDGE + COLUMN_CX + COLUMN_GAP + 122, COLUMN_Y + 102, COLUMN_CX - 122, 20,
               Words(IDS_DRIVERS_LINK, NULL, NULL), LookLink, ActDrivers, 0);
    }
    Tile(pData, Canvas, 2, IDP_DOG, IDS_DOG, Words(IDS_DOG_TEXT, NULL, NULL), pData->Dog,
         ActDog, IDS_DOG_LINK, ActDogPage);
    DrawLately(pData, Canvas);
    DrawTip(pData, Canvas, EDGE + 2 * (COLUMN_CX + COLUMN_GAP) + COLUMN_CX, COLUMN_Y + 29);
}

/* The top of every page but the first */
static
VOID
DrawPageTop(PWINDOW_DATA pData, PCANVAS Canvas, UINT idPicture, PCWSTR Title, PCWSTR Sub)
{
    DrawPicture(Canvas, EDGE, 22, idPicture, 46);
    Say(Canvas, EDGE + 62, 18, 520, 34, Title, FontTitle, COLOR_WHITE, ONE_LINE);
    Say(Canvas, EDGE + 62, 54, 620, 40, pData->bFailed ? Words(IDS_FAILED, NULL, NULL) : Sub,
        FontText, pData->bFailed ? COLOR_AMBER : COLOR_SOFT, DT_WORDBREAK);
}

static
VOID
DrawVisitors(PWINDOW_DATA pData, PCANVAS Canvas)
{
    WCHAR szPath[PAWFW_MAX_PATH];
    PAWFW_RULE Rule;
    ULONG Index;
    int y = 104, Shown = 0;

    DrawPageTop(pData, Canvas, IDP_NET, Words(IDS_VISITORS, NULL, NULL), Words(IDS_VISITORS_SUB, NULL, NULL));
    for (Index = 0; Index < PAWFW_MAX_RULES; Index++)
    {
        if (!FirewallCall(IOCTL_PAWFW_GET_RULE, &Index, sizeof(Index), &Rule, sizeof(Rule)))
            break;
        if ((int)Index < pData->Scroll || y + ROW_CY > WINDOW_CY - 60)
            continue;

        FriendlyPath(Rule.Program, szPath, _countof(szPath));
        DrawPicture(Canvas, EDGE, y + 4, IDP_APP, 40);
        Say(Canvas, EDGE + 52, y + 5, 400, 19, FileName(szPath), FontBold, COLOR_WHITE, ONE_LINE);
        Say(Canvas, EDGE + 52, y + 23, 400, 18, szPath, FontText, COLOR_SOFT, ONE_LINE | DT_PATH_ELLIPSIS);
        Button(pData, Canvas, WINDOW_CX - EDGE - 230, y + 9, 124, 28,
               Words(Rule.Action == PAWFW_ALLOW ? IDS_KEEP_OUT : IDS_LET_IN, NULL, NULL), LookPlain, ActRuleSwitch, Index);
        Button(pData, Canvas, WINDOW_CX - EDGE - 96, y + 9, 96, 28, Words(IDS_FORGET, NULL, NULL), LookPlain, ActRuleForget, Index);
        y += ROW_CY;
        Shown++;
    }
    pData->Rows = Index;
    MoreLink(pData, Canvas, WINDOW_CY - 46, Shown);
    if (!Index)
        Say(Canvas, EDGE + 62, y, 600, 30,
            Words(pData->SharedFolders ? IDS_VISITORS_HOME : IDS_VISITORS_NONE, NULL, NULL),
            FontBold, COLOR_WHITE, ONE_LINE);
    Button(pData, Canvas, EDGE, WINDOW_CY - 50, 110, 34, Words(IDS_BACK, NULL, NULL), LookMain, ActHome, 0);
}

static
VOID
DrawLocker(PWINDOW_DATA pData, PCANVAS Canvas)
{
    PAWGUARD_REPLY Reply;
    ULONG Index;
    int y = 104, Shown = 0;

    DrawPageTop(pData, Canvas, IDP_SCAN, Words(IDS_LOCKER, NULL, NULL), Words(IDS_LOCKER_SUB, NULL, NULL));
    for (Index = 0; Index < 1000; Index++)
    {
        if (GuardCall(PawGuardGetLocked, Index, 0, NULL, &Reply) != ERROR_SUCCESS)
            break;
        if ((int)Index < pData->Scroll || y + ROW_CY > WINDOW_CY - 60)
            continue;

        DrawPicture(Canvas, EDGE, y + 4, IDP_SHIELD, 40);
        Say(Canvas, EDGE + 52, y + 5, 400, 19, FileName(Reply.Item.Path), FontBold, COLOR_WHITE, ONE_LINE);
        Say(Canvas, EDGE + 52, y + 23, 400, 18, Words(IDS_EV_LOCKED_SUB, Reply.Item.Name, NULL), FontText, COLOR_SOFT, ONE_LINE);
        Button(pData, Canvas, WINDOW_CX - EDGE - 230, y + 9, 124, 28, Words(IDS_GIVE_BACK, NULL, NULL), LookPlain, ActAskBack, Index);
        Button(pData, Canvas, WINDOW_CX - EDGE - 96, y + 9, 96, 28, Words(IDS_DELETE, NULL, NULL), LookPlain, ActDelete, Index);
        y += ROW_CY;
        Shown++;
    }
    pData->Rows = Index;
    MoreLink(pData, Canvas, WINDOW_CY - 46, Shown);
    if (!Index)
        Say(Canvas, EDGE + 62, y, 600, 30, Words(IDS_LOCKER_NONE, NULL, NULL), FontBold, COLOR_WHITE, ONE_LINE);
    Button(pData, Canvas, EDGE, WINDOW_CY - 50, 110, 34, Words(IDS_BACK, NULL, NULL), LookMain, ActHome, 0);
}

static
VOID
DrawDog(PWINDOW_DATA pData, PCANVAS Canvas)
{
    static PAWGUARD_REPLY Reply;
    WCHAR szNumber[16], szDay[32], szFile[MAX_PATH + 32];
    SYSTEMTIME st;
    PCWSTR Text;
    DWORD Color = COLOR_WHITE;
    ULONG Index;
    int y = 252, Shown = 0, cx;

    DrawPageTop(pData, Canvas, IDP_DOG, Words(IDS_DOG_PAGE, NULL, NULL), Words(IDS_DOG_PAGE_SUB, NULL, NULL));

    Say(Canvas, EDGE + 62, 100, 400, 24, Words(IDS_LEARN, NULL, NULL), FontHead, COLOR_WHITE, ONE_LINE);
    Say(Canvas, EDGE + 62, 127, 540, 40, Words(IDS_LEARN_SUB, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
    if (pData->Dog >= 0)
        Button(pData, Canvas, WINDOW_CX - EDGE - 44, 102, 44, 24, L"", pData->bLearn ? LookSwitchOn : LookSwitchOff, ActLearn, 0);
    StringCchPrintfW(szNumber, _countof(szNumber), L"%lu", pData->LearnDays);
    if (!pData->bLearn)
        Text = Words(IDS_LEARN_OFF, NULL, NULL);
    else if (pData->Dog != 1)
        Text = Words(IDS_LEARN_DOG_OFF, NULL, NULL), Color = COLOR_AMBER;
    else
        Text = Words(pData->LearnDays ? IDS_LEARN_WAIT : IDS_LEARN_READY, szNumber, NULL);
    Say(Canvas, EDGE + 62, 172, 440, 20, Text, FontBold, Color, ONE_LINE);
    Text = Words(pData->bHow ? IDS_HOW_CLOSE : IDS_HOW, NULL, NULL);
    cx = WordsWidth(Canvas->hdc, Text, FontBold);
    Button(pData, Canvas, WINDOW_CX - EDGE - cx, 172, cx + 4, 20, Text, LookLink, ActHow, 0);

    pData->Rows = pData->Shown = 0;
    if (pData->bHow)
    {
        Heading(Canvas, 212, 640, Words(IDS_HOW_TITLE, NULL, NULL));
        Say(Canvas, EDGE, 244, 680, 40, Words(IDS_HOW_TEXT1, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
        Say(Canvas, EDGE, 296, 680, 40, Words(IDS_HOW_TEXT2, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
        Say(Canvas, EDGE, 348, 680, 40, Words(IDS_HOW_TEXT3, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
        GetWindowsDirectoryW(szFile, _countof(szFile));
        StringCchCatW(szFile, _countof(szFile), L"\\PawGuard\\Dog\\notes.txt");
        Say(Canvas, EDGE, 400, 680, 40, Words(IDS_OPEN_FILE_SUB, szFile, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
    }
    else
    {
        Heading(Canvas, 212, 640, Words(IDS_NOTES, NULL, NULL));
        for (Index = 0; Index < 5000; Index++)
        {
            /* Behind the visible ones, only ask if there is one more */
            if ((int)Index >= pData->Scroll && y + ROW_CY > WINDOW_CY - 56)
            {
                if (GuardCall(PawGuardGetNote, Index, 0, NULL, &Reply) == ERROR_SUCCESS)
                    Index++;
                break;
            }
            if ((int)Index < pData->Scroll)
                continue;
            if (GuardCall(PawGuardGetNote, Index, 0, NULL, &Reply) != ERROR_SUCCESS)
                break;

            FileTimeToSystemTime((PFILETIME)&Reply.Item.Time, &st);
            szDay[0] = 0;
            GetDateFormatW(LOCALE_USER_DEFAULT, 0, &st, L"MMM d", szDay, _countof(szDay));
            StringCchPrintfW(szNumber, _countof(szNumber), L"%lu", Reply.Item.Level);
            DrawPicture(Canvas, EDGE, y + 4, IDP_APP, 40);
            Say(Canvas, EDGE + 52, y + 5, 520, 19, FileName(Reply.Item.Path), FontBold, COLOR_WHITE, ONE_LINE);
            Say(Canvas, EDGE + 52, y + 23, 520, 18, Words(Reply.Item.Level == 1 ? IDS_NOTE_SUB1 : IDS_NOTE_SUB, szNumber, szDay),
                FontText, COLOR_SOFT, ONE_LINE);
            Button(pData, Canvas, WINDOW_CX - EDGE - 96, y + 9, 96, 28, Words(IDS_FORGET, NULL, NULL), LookPlain, ActForgetNote, Index);
            y += ROW_CY;
            Shown++;
        }
        pData->Rows = Index;
        MoreLink(pData, Canvas, WINDOW_CY - 46, Shown);
        if (!Shown && !pData->Scroll)
            Say(Canvas, EDGE, y, 600, 24, Words(IDS_NOTES_NONE, NULL, NULL), FontText, COLOR_SOFT, ONE_LINE);
    }
    Button(pData, Canvas, EDGE, WINDOW_CY - 50, 110, 34, Words(IDS_BACK, NULL, NULL), LookMain, ActHome, 0);
    if (pData->Dog >= 0)
    {
        Button(pData, Canvas, EDGE + 122, WINDOW_CY - 50, 130, 34, Words(IDS_OPEN_FILE, NULL, NULL), LookPlain, ActOpenFile, 0);
        Button(pData, Canvas, EDGE + 264, WINDOW_CY - 50, 110, 34, Words(IDS_ERASE, NULL, NULL), LookPlain, ActAskErase, 0);
    }
    DrawTip(pData, Canvas, WINDOW_CX - EDGE, 126);
}

static
VOID
DrawMemory(PWINDOW_DATA pData, PCANVAS Canvas)
{
    WCHAR szMemory[16];

    DrawPageTop(pData, Canvas, IDP_SCAN, Words(IDS_MEMORY, NULL, NULL), Words(IDS_MEMORY_SUB, NULL, NULL));
    Say(Canvas, EDGE + 62, 130, 400, 24, Words(IDS_MEMORY_LESS, NULL, NULL), FontHead, COLOR_WHITE, ONE_LINE);
    Say(Canvas, EDGE + 62, 158, 540, 68, Words(IDS_MEMORY_LESS_SUB, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
    if (pData->Scanner >= 0)
        Button(pData, Canvas, WINDOW_CX - EDGE - 44, 132, 44, 24, L"",
               pData->bLessMemory ? LookSwitchOn : LookSwitchOff, ActLessMemory, 0);

    StringCchPrintfW(szMemory, _countof(szMemory), L"%lu", pData->Memory);
    Say(Canvas, EDGE + 62, 226, 640, 22, Words(IDS_MEMORY_NOW, szMemory, NULL), FontBold, COLOR_WHITE, ONE_LINE);
    if (pData->bLoading)
        Say(Canvas, EDGE + 62, 250, 600, 40, Words(IDS_MEMORY_LOADING, NULL, NULL), FontText, COLOR_AMBER, DT_WORDBREAK);
    Button(pData, Canvas, EDGE, WINDOW_CY - 50, 110, 34, Words(IDS_BACK, NULL, NULL), LookMain, ActHome, 0);
}

static
VOID
DrawDrivers(PWINDOW_DATA pData, PCANVAS Canvas)
{
    static PAWGUARD_REPLY Reply;
    WCHAR szMaker[PAWGUARD_MAX_NAME], szSub[160];
    BOOL bIn;
    UINT idState;
    ULONG Index;
    int y = 160, Shown = 0;

    DrawPageTop(pData, Canvas, IDP_SCAN, Words(IDS_DRIVERS, NULL, NULL), Words(IDS_DRIVERS_SUB, NULL, NULL));
    Say(Canvas, EDGE + 62, 92, 400, 24, Words(IDS_DRIVERS_ASK, NULL, NULL), FontHead, COLOR_WHITE, ONE_LINE);
    Say(Canvas, EDGE + 62, 118, 560, 20, Words(pData->bDriverCheck ? IDS_DRV_RESTART : IDS_DRIVERS_OFF, NULL, NULL),
        FontText, pData->bDriverCheck ? COLOR_SOFT : COLOR_AMBER, ONE_LINE);
    if (pData->Scanner >= 0)
        Button(pData, Canvas, WINDOW_CX - EDGE - 44, 94, 44, 24, L"",
               pData->bDriverCheck ? LookSwitchOn : LookSwitchOff, ActDriverCheck, 0);

    for (Index = 0; Index < 5000; Index++)
    {
        if (GuardCall(PawGuardGetDriver, Index, 0, NULL, &Reply) != ERROR_SUCCESS)
            break;
        if ((int)Index >= pData->Scroll && y + ROW_CY > WINDOW_CY - 56)
        {
            /* Only to know that there is one more */
            Index++;
            break;
        }
        if ((int)Index < pData->Scroll)
            continue;

        bIn = Reply.Item.Level == PAWGUARD_DRIVER_ALLOWED;
        idState = IDS_DRV_IS + min(Reply.Item.Level, PAWGUARD_DRIVER_BAD);
        if ((Reply.Item.Done & PAWGUARD_EARLY) && Reply.Item.Level == PAWGUARD_DRIVER_WAITING)
            idState = IDS_DRV_IS_EARLY;
        else if ((Reply.Item.Done & PAWGUARD_EARLY) && Reply.Item.Level == PAWGUARD_DRIVER_REFUSED)
            idState = IDS_DRV_IS_STILL;
        AboutFile(Reply.Item.Path, L"CompanyName", szMaker, _countof(szMaker));
        StringCchPrintfW(szSub, _countof(szSub), szMaker[0] ? L"%s  \x00B7  %s" : L"%s",
                         Words(idState, NULL, NULL), szMaker);
        if (Reply.Item.Name[0] && (bIn || idState == IDS_DRV_IS_WAITING))
        {
            StringCchCopyW(szSub, _countof(szSub), Words(idState, NULL, NULL));
            StringCchCatW(szSub, _countof(szSub), L", ");
            StringCchCatW(szSub, _countof(szSub), Words(IDS_DRV_IS_MISUSED, NULL, NULL));
        }
        DrawPicture(Canvas, EDGE, y + 4, IDP_SCAN, 40);
        Say(Canvas, EDGE + 52, y + 5, 500, 19, FileName(Reply.Item.Path), FontBold, COLOR_WHITE, ONE_LINE);
        Say(Canvas, EDGE + 52, y + 23, 500, 18, szSub, FontText, bIn ? COLOR_SOFT : COLOR_AMBER, ONE_LINE);
        Button(pData, Canvas, WINDOW_CX - EDGE - 124, y + 9, 124, 28, Words(bIn ? IDS_DRV_KEEP : IDS_DRV_ALLOW, NULL, NULL),
               LookPlain, ActDriverSwitch, Index);
        if (idState == IDS_DRV_IS_EARLY)
            Button(pData, Canvas, WINDOW_CX - EDGE - 256, y + 9, 124, 28, Words(IDS_DRV_KEEP, NULL, NULL), LookPlain, ActDriverRefuse, Index);
        y += ROW_CY;
        Shown++;
    }
    pData->Rows = Index;
    MoreLink(pData, Canvas, WINDOW_CY - 46, Shown);
    if (!Index)
        Say(Canvas, EDGE + 62, y, 600, 30, Words(IDS_DRIVERS_NONE, NULL, NULL), FontBold, COLOR_WHITE, ONE_LINE);
    Button(pData, Canvas, EDGE, WINDOW_CY - 50, 110, 34, Words(IDS_BACK, NULL, NULL), LookMain, ActHome, 0);
    if (SendEnabled())
        Button(pData, Canvas, EDGE + 130, WINDOW_CY - 44, WordsWidth(Canvas->hdc, Words(IDS_SEND_LINK, NULL, NULL), FontBold) + 4, 22,
               Words(IDS_SEND_LINK, NULL, NULL), LookLink, ActSend, 0);
}

/* One of those who were asked, and what it said */
static
VOID
CloudRow(PCANVAS Canvas, int y, UINT idPicture, UINT idName, PCWSTR Text, CLOUD_ANSWER Answer)
{
    DrawPicture(Canvas, EDGE, y, idPicture, 40);
    Say(Canvas, EDGE + 52, y + 1, 620, 19, Words(idName, NULL, NULL), FontBold, COLOR_WHITE, ONE_LINE);
    Say(Canvas, EDGE + 52, y + 20, 640, 38, Text, FontText, Answer == CloudBad ? COLOR_AMBER : COLOR_SOFT, DT_WORDBREAK);
}

static
VOID
DrawCloud(PWINDOW_DATA pData, PCANVAS Canvas)
{
    PCLOUD Cloud = &pData->Cloud;
    UINT idTitle, idSub, idCircl;
    WCHAR szPercent[16];
    BOOL bAgain = FALSE;
    int cx;

    if (Cloud->Step == CloudQuestion)
    {
        DrawPageTop(pData, Canvas, IDP_NET, Words(IDS_CLOUD_ASK, NULL, NULL), Cloud->Path);
        Heading(Canvas, 98, 640, Words(IDS_CLOUD_WHO, NULL, NULL));
        CloudRow(Canvas, 130, IDP_NET, IDS_CLOUD_CIRCL, Words(IDS_CLOUD_CIRCL_SUB, NULL, NULL), CloudUnknown);
        CloudRow(Canvas, 196, IDP_NET, IDS_CLOUD_CYMRU, Words(IDS_CLOUD_CYMRU_SUB, NULL, NULL), CloudUnknown);
        Heading(Canvas, 266, 640, Words(IDS_CLOUD_SEE, NULL, NULL));
        Say(Canvas, EDGE, 298, 690, 100, Words(IDS_CLOUD_SEE_SUB, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
        Button(pData, Canvas, EDGE, WINDOW_CY - 50, 130, 34, Words(IDS_CLOUD_YES, NULL, NULL), LookMain, ActCloudAsk, 0);
        Button(pData, Canvas, EDGE + 142, WINDOW_CY - 50, 130, 34, Words(IDS_CLOUD_NO, NULL, NULL), LookPlain, ActCloudHome, 0);
        return;
    }
    if (Cloud->Step == CloudAsking)
    {
        DrawPageTop(pData, Canvas, IDP_NET, Words(IDS_CLOUD_WAIT, NULL, NULL), Cloud->Path);
        Say(Canvas, EDGE + 62, 110, 600, 40, Words(IDS_CLOUD_WAIT_SUB, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
        Button(pData, Canvas, EDGE, WINDOW_CY - 50, 130, 34, Words(IDS_STOP, NULL, NULL), LookPlain, ActCloudHome, 0);
        return;
    }
    if (Cloud->Step == CloudUnreadable)
    {
        DrawPageTop(pData, Canvas, IDP_NET, Words(IDS_CLOUD_UNREAD, NULL, NULL), Cloud->Path);
        Say(Canvas, EDGE + 62, 110, 600, 40, Words(IDS_CLOUD_UNREAD_SUB, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
        Button(pData, Canvas, EDGE, WINDOW_CY - 50, 130, 34, Words(IDS_CLOUD_AGAIN, NULL, NULL), LookMain, ActCloudAsk, 0);
        Button(pData, Canvas, EDGE + 142, WINDOW_CY - 50, 130, 34, Words(IDS_CLOUD_DONE, NULL, NULL), LookPlain, ActCloudHome, 0);
        return;
    }

    /* Never say that a file is safe: not being on a list proves nothing */
    if (Cloud->Here == CloudBad)
        idTitle = IDS_CLOUD_BAD, idSub = IDS_CLOUD_CAUGHT_SUB;
    else if (Cloud->Circl == CloudBad || (Cloud->Cymru == CloudBad && Cloud->Circl != CloudKnown))
        idTitle = IDS_CLOUD_BAD, idSub = IDS_CLOUD_BAD_SUB;
    else if (Cloud->Cymru == CloudBad)
        idTitle = IDS_CLOUD_SPLIT, idSub = IDS_CLOUD_SPLIT_SUB;
    else if (Cloud->Circl == CloudKnown)
        idTitle = IDS_CLOUD_KNOWN, idSub = IDS_CLOUD_KNOWN_SUB;
    else if (Cloud->Circl == CloudSilent && Cloud->Cymru == CloudSilent)
        idTitle = IDS_CLOUD_SILENT, idSub = IDS_CLOUD_SILENT_SUB, bAgain = TRUE;
    else
        idTitle = IDS_CLOUD_UNKNOWN, idSub = IDS_CLOUD_UNKNOWN_SUB;

    DrawPageTop(pData, Canvas, idTitle == IDS_CLOUD_BAD ? IDP_SHIELD : IDP_NET, Words(idTitle, NULL, NULL), Words(idSub, NULL, NULL));
    Heading(Canvas, 104, 640, FileName(Cloud->Path));
    CloudRow(Canvas, 140, IDP_SCAN, IDS_CLOUD_HERE, Words(IDS_CLOUD_HERE_IS + Cloud->Here, NULL, NULL), Cloud->Here);
    idCircl = Cloud->Circl == CloudKnown && Cloud->Product[0] ? IDS_CLOUD_CIRCL_NAME : IDS_CLOUD_CIRCL_IS + Cloud->Circl;
    CloudRow(Canvas, 194, IDP_NET, IDS_CLOUD_CIRCL, Words(idCircl, Cloud->Product, NULL), Cloud->Circl);
    StringCchPrintfW(szPercent, _countof(szPercent), L"%d", Cloud->Percent);
    CloudRow(Canvas, 248, IDP_NET, IDS_CLOUD_CYMRU, Words(IDS_CLOUD_CYMRU_IS + Cloud->Cymru, szPercent, NULL), Cloud->Cymru);

    cx = WordsWidth(Canvas->hdc, Words(IDS_CLOUD_LINK, NULL, NULL), FontBold);
    Button(pData, Canvas, EDGE + 52, 318, cx + 4, 20, Words(IDS_CLOUD_LINK, NULL, NULL), LookLink, ActCloudLink, 0);
    Say(Canvas, EDGE + 52, 340, 640, 38, Words(IDS_CLOUD_LINK_SUB, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
    Say(Canvas, EDGE + 52, 390, 660, 20, Words(IDS_CLOUD_PRINT, Cloud->Sha256, NULL), FontText, COLOR_SOFT, ONE_LINE);

    Button(pData, Canvas, EDGE, WINDOW_CY - 50, 130, 34, Words(IDS_CLOUD_DONE, NULL, NULL), LookMain, ActCloudHome, 0);
    if (bAgain)
        Button(pData, Canvas, EDGE + 142, WINDOW_CY - 50, 130, 34, Words(IDS_CLOUD_AGAIN, NULL, NULL), LookPlain, ActCloudAsk, 0);
}

/* A field to type in is a window of its own, this is only the box around it */
static
VOID
FieldBox(PCANVAS Canvas, const RECT *rcField)
{
    RECT rc = *rcField;

    InflateRect(&rc, 8, 6);
    DrawBox(Canvas, &rc, 8, COLOR_FIELD, COLOR_FIELD, 255);
    DrawFrame(Canvas, &rc, 8, 0xD6C4FF, 130);
}

static
VOID
DrawSend(PWINDOW_DATA pData, PCANVAS Canvas)
{
    static const RECT rcLink = SEND_LINK_FIELD, rcMail = SEND_MAIL_FIELD;
    PSEND Send = &pData->Send;
    WCHAR szSize[32], szText[MAX_PATH + 40];
    BOOL bIn = Send->State >= StateWaiting && Send->State <= StateRefused;
    BOOL bOld = bIn && Send->State != StateWaiting;
    ULONG i, Shown;
    int y;

    if (Send->Step == SendChoose)
    {
        DrawPageTop(pData, Canvas, IDP_SCAN, Words(IDS_SEND, NULL, NULL), Words(IDS_SEND_SUB, NULL, NULL));
        Heading(Canvas, 104, 640, Words(IDS_SEND_FILES, NULL, NULL));
        Say(Canvas, EDGE, 134, 540, 36, Words(IDS_SEND_FILES_SUB, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
        Button(pData, Canvas, WINDOW_CX - EDGE - 124, 132, 124, 30, Words(IDS_SEND_CHOOSE, NULL, NULL), LookMain, ActSendChoose, 0);
        Heading(Canvas, 178, 640, Words(IDS_SEND_OR_LINK, NULL, NULL));
        FieldBox(Canvas, &rcLink);
        Button(pData, Canvas, WINDOW_CX - EDGE - 96, 211, 96, 30, Words(IDS_SEND_NEXT, NULL, NULL), LookPlain, ActSendLink, 0);
        if (Send->idProblem)
            Say(Canvas, EDGE, 246, 690, 20, Words(Send->idProblem, NULL, NULL), FontBold, COLOR_AMBER, ONE_LINE);
        Heading(Canvas, 270, 640, Words(IDS_SEND_MINE, NULL, NULL));
        for (i = 0, y = 298; i < Send->SentCount; i++, y += 33)
        {
            BOOL bFine = Send->Sent[i].State >= StateWaiting && Send->Sent[i].State <= StateChecked;

            Say(Canvas, EDGE, y, 580, 17, Send->Sent[i].Label, FontBold, COLOR_WHITE, ONE_LINE);
            Say(Canvas, EDGE, y + 15, 580, 17, Words(IDS_SEND_IS + Send->Sent[i].State, NULL, NULL), FontText,
                bFine ? COLOR_SOFT : COLOR_AMBER, ONE_LINE);
            Button(pData, Canvas, WINDOW_CX - EDGE - 80, y + 6, 80, 20, Words(IDS_FORGET, NULL, NULL), LookLink, ActSendForget, i);
        }
        if (!Send->SentCount)
            Say(Canvas, EDGE, 300, 690, 20, Words(IDS_SEND_NONE, NULL, NULL), FontText, COLOR_SOFT, ONE_LINE);
        Button(pData, Canvas, EDGE, WINDOW_CY - 50, 110, 34, Words(IDS_BACK, NULL, NULL), LookPlain, ActDrivers, 0);
        return;
    }
    if (Send->Step == SendReady)
    {
        DrawPageTop(pData, Canvas, IDP_SCAN, Words(IDS_SEND_ASK, NULL, NULL), Send->Label);
        Heading(Canvas, 94, 640, Words(IDS_SEND_OUT, NULL, NULL));
        if (Send->Link[0])
            Say(Canvas, EDGE, 122, 700, 54, Send->Link, FontText, COLOR_WHITE, DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS);
        /* Six lines, and the last one says so if there are more */
        Shown = Send->Count > 6 ? 5 : Send->Count;
        for (i = 0, y = 122; i < Shown; i++, y += 18)
        {
            StrFormatByteSizeW(Send->Files[i].Size, szSize, _countof(szSize));
            StringCchPrintfW(szText, _countof(szText), L"%s  \x00B7  %s", Send->Files[i].Name, szSize);
            Say(Canvas, EDGE, y, 690, 18, szText, FontText, COLOR_WHITE, ONE_LINE);
        }
        if (Shown < Send->Count)
        {
            StringCchPrintfW(szSize, _countof(szSize), L"%lu", Send->Count - Shown);
            Say(Canvas, EDGE, y, 690, 18, Words(IDS_SEND_MORE, szSize, NULL), FontBold, COLOR_WHITE, ONE_LINE);
        }
        Heading(Canvas, 244, 640, Words(IDS_SEND_MAIL, NULL, NULL));
        FieldBox(Canvas, &rcMail);
        if (Send->idProblem)
            Say(Canvas, 440, 276, 290, 36, Words(Send->idProblem, NULL, NULL), FontBold, COLOR_AMBER, DT_WORDBREAK);
        Say(Canvas, EDGE, 314, 700, 36, Words(IDS_SEND_MAIL_SUB, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
        Heading(Canvas, 358, 640, Words(IDS_SEND_SEE, NULL, NULL));
        Say(Canvas, EDGE, 386, 700, 36, Words(IDS_SEND_SEE_SUB, NULL, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
        Button(pData, Canvas, EDGE, WINDOW_CY - 50, 130, 34, Words(IDS_SEND_YES, NULL, NULL), LookMain, ActSendNow, 0);
        Button(pData, Canvas, EDGE + 142, WINDOW_CY - 50, 130, 34, Words(IDS_SEND_NO, NULL, NULL), LookPlain, ActSendHome, 0);
        return;
    }
    if (Send->Step == SendBusy)
    {
        DrawPageTop(pData, Canvas, IDP_NET, Words(IDS_SEND_WAIT, NULL, NULL), Send->Label);
        StringCchPrintfW(szSize, _countof(szSize), L"%ld", Send->Percent);
        Say(Canvas, EDGE + 62, 110, 600, 40, Words(IDS_SEND_PERCENT, szSize, NULL), FontText, COLOR_SOFT, DT_WORDBREAK);
        Button(pData, Canvas, EDGE, WINDOW_CY - 50, 130, 34, Words(IDS_STOP, NULL, NULL), LookPlain, ActSendStop, 0);
        return;
    }
    DrawPageTop(pData, Canvas, IDP_SCAN, Words(bOld ? IDS_SEND_KNOWN : bIn ? IDS_SEND_THANKS : IDS_SEND_NOT, NULL, NULL), Send->Label);
    Say(Canvas, EDGE + 62, 110, 600, 60, Words(IDS_SEND_IS + Send->State, NULL, NULL), FontHead, bIn ? COLOR_WHITE : COLOR_AMBER, DT_WORDBREAK);
    if (bIn)
    {
        StringCchCopyNW(szSize, _countof(szSize), Send->Id, 8);
        Say(Canvas, EDGE + 62, 170, 600, 20, Words(IDS_SEND_NUMBER, szSize, NULL), FontText, COLOR_SOFT, ONE_LINE);
    }
    Button(pData, Canvas, EDGE, WINDOW_CY - 50, 130, 34, Words(IDS_CLOUD_DONE, NULL, NULL), bIn ? LookMain : LookPlain, ActSendHome, 0);
    if (!bIn)
        Button(pData, Canvas, EDGE + 142, WINDOW_CY - 50, 130, 34, Words(IDS_CLOUD_AGAIN, NULL, NULL), LookMain, ActSendAgain, 0);
}

/* A question in the middle of the window. The safe answer is the teal one, and Enter gives it. */
static
VOID
DrawQuestion(PWINDOW_DATA pData, PCANVAS Canvas)
{
    PCWSTR Title, Sub, Yes;
    ACTION ActYes, ActNo = ActHome;
    UINT idPicture = IDP_NET, idNo = IDS_KEEP_ON;

    if (pData->Page == PageAskFirewall)
    {
        Title = Words(IDS_OFF_FIREWALL, NULL, NULL);
        Sub = Words(IDS_OFF_FIREWALL_SUB, NULL, NULL);
        Yes = Words(IDS_TURN_OFF, NULL, NULL);
        ActYes = ActFirewallOff;
    }
    else if (pData->Page == PageAskScanner)
    {
        idPicture = IDP_SCAN;
        Title = Words(IDS_OFF_SCANNER, NULL, NULL);
        Sub = Words(IDS_OFF_SCANNER_SUB, NULL, NULL);
        Yes = Words(IDS_TURN_OFF, NULL, NULL);
        ActYes = ActScannerOff;
    }
    else if (pData->Page == PageAskErase)
    {
        idPicture = IDP_DOG;
        idNo = IDS_ERASE_KEEP;
        Title = Words(IDS_ERASE_TITLE, NULL, NULL);
        Sub = Words(IDS_ERASE_SUB, NULL, NULL);
        Yes = Words(IDS_ERASE, NULL, NULL);
        ActYes = ActErase;
        ActNo = ActDogPage;
    }
    else
    {
        idPicture = IDP_SHIELD;
        idNo = IDS_LEAVE_LOCKED;
        Title = Words(IDS_BACK_TITLE, FileName(pData->Chosen.Path), NULL);
        Sub = Words(IDS_BACK_SUB, pData->Chosen.Name, NULL);
        Yes = Words(IDS_GIVE_BACK, NULL, NULL);
        ActYes = ActGiveBack;
        ActNo = ActLocker;
    }

    DrawPicture(Canvas, 110, 140, idPicture, 46);
    Say(Canvas, 176, 134, 480, 40, Title, FontTitle, COLOR_WHITE, ONE_LINE);
    Say(Canvas, 176, 182, 460, 80, Sub, FontText, COLOR_SOFT, DT_WORDBREAK);
    Button(pData, Canvas, 176, 262, 170, 38, Words(idNo, NULL, NULL), LookMain, ActNo, 0);
    Button(pData, Canvas, 360, 262, 140, 38, Yes, LookPlain, ActYes, 0);
}

static
int
SpotAt(PWINDOW_DATA pData, LPARAM lParam)
{
    POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
    int i;

    for (i = 0; i < pData->SpotCount; i++)
    {
        if (PtInRect(&pData->Spots[i].rc, pt))
            return i;
    }
    return -1;
}

static
VOID
PaintWindow(HWND hwnd, PWINDOW_DATA pData)
{
    PAINTSTRUCT ps;
    CANVAS Canvas;
    HDC hdc = BeginPaint(hwnd, &ps);
    POINT pt = { 0, 0 };

    pData->SpotCount = 0;
    if (CanvasCreate(&Canvas, hdc, WINDOW_CX, WINDOW_CY))
    {
        ClientToScreen(hwnd, &pt);
        DrawBackground(&Canvas, hdc, pt.x, pt.y);
        switch (pData->Page)
        {
            case PageHome:      DrawHome(pData, &Canvas); break;
            case PageVisitors:  DrawVisitors(pData, &Canvas); break;
            case PageLocker:    DrawLocker(pData, &Canvas); break;
            case PageDog:       DrawDog(pData, &Canvas); break;
            case PageMemory:    DrawMemory(pData, &Canvas); break;
            case PageDrivers:   DrawDrivers(pData, &Canvas); break;
            case PageCloud:     DrawCloud(pData, &Canvas); break;
            case PageSend:      DrawSend(pData, &Canvas); break;
            default:            DrawQuestion(pData, &Canvas); break;
        }
        BitBlt(hdc, 0, 0, WINDOW_CX, WINDOW_CY, Canvas.hdc, 0, 0, SRCCOPY);
        CanvasDelete(&Canvas);
    }
    EndPaint(hwnd, &ps);

    /* The page may have changed under a mouse that didn't move */
    if (pData->Hot >= 0 && GetCursorPos(&pt) && ScreenToClient(hwnd, &pt))
    {
        int i = SpotAt(pData, MAKELPARAM(pt.x, pt.y));

        if (i != pData->Hot)
        {
            pData->Hot = i;
            InvalidateRect(hwnd, NULL, FALSE);
        }
    }
}

/* WHAT THE BUTTONS DO ********************************************************/

static
VOID
PlayMovie(HWND hwnd, PWINDOW_DATA pData, UINT idMovie, BOOL bBackwards)
{
    pData->idMovie = idMovie;
    pData->bBackwards = bBackwards;
    pData->dwMovie = GetTickCount();
    SetTimer(hwnd, TIMER_MOVIE, MOVIE_FRAME_MS, NULL);
}

/* The folders that the Sharing tab opened to the home network (base/services/pawshare/settings.c) */
static
ULONG
CountSharedFolders(VOID)
{
    WCHAR szName[256];
    HKEY hShares, hShare;
    DWORD i, cch;
    ULONG Count = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\pawshare\\Parameters\\Shares",
                      0, KEY_READ, &hShares) != ERROR_SUCCESS)
    {
        return 0;
    }
    for (i = 0; cch = _countof(szName),
                RegEnumKeyExW(hShares, i, szName, &cch, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; i++)
    {
        if (RegOpenKeyExW(hShares, szName, 0, KEY_READ, &hShare) != ERROR_SUCCESS)
            continue;
        if (RegQueryValueExW(hShare, L"Path", NULL, NULL, NULL, NULL) == ERROR_SUCCESS)
            Count++;
        RegCloseKey(hShare);
    }
    RegCloseKey(hShares);
    return Count;
}

/* How many days ago the virus list came in, or was still the newest one */
static
ULONG
ListAge(VOID)
{
    WCHAR szPath[MAX_PATH];
    WIN32_FIND_DATAW Find;
    ULARGE_INTEGER Now, Best, Time;
    HANDLE hFind;
    DWORD cb = sizeof(Time.QuadPart);
    HKEY hKey;

    GetSystemTimeAsFileTime((PFILETIME)&Now);
    Best.QuadPart = 0;
    GetWindowsDirectoryW(szPath, _countof(szPath));
    StringCchCatW(szPath, _countof(szPath), L"\\PawGuard\\Engines\\ClamAV\\Rules\\daily.c?d");
    hFind = FindFirstFileW(szPath, &Find);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        Best.LowPart = Find.ftLastWriteTime.dwLowDateTime;
        Best.HighPart = Find.ftLastWriteTime.dwHighDateTime;
        FindClose(hFind);
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Rune Paw\\PawOS\\Lists", 0,
                      KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        /* Only written when the servers answered */
        if (RegQueryValueExW(hKey, L"Refreshed", NULL, NULL, (PBYTE)&Time.QuadPart, &cb) == ERROR_SUCCESS &&
            cb == sizeof(Time.QuadPart) && Time.QuadPart > Best.QuadPart)
        {
            Best = Time;
        }
        RegCloseKey(hKey);
    }
    return Now.QuadPart > Best.QuadPart ? (ULONG)min((Now.QuadPart - Best.QuadPart) / (24 * 3600 * 10000000ULL), 9999) : 0;
}

static
VOID
LookAgain(HWND hwnd, PWINDOW_DATA pData)
{
    int OldDog = pData->Dog;
    PAWGUARD_REPLY Reply;
    PAWFW_STATUS Status;
    HWND hwndCard;

    pData->SharedFolders = CountSharedFolders();
    pData->Firewall = -1;
    if (FirewallCall(IOCTL_PAWFW_GET_STATUS, NULL, 0, &Status, sizeof(Status)))
        pData->Firewall = Status.Enabled ? 1 : 0;
    pData->Scanner = pData->Dog = -1;
    if (GuardCall(PawGuardStatus, 0, 0, NULL, &Reply) == ERROR_SUCCESS)
    {
        pData->Scanner = Reply.Status.Enabled ? 1 : 0;
        pData->Dog = Reply.Status.Dog ? 1 : 0;
        pData->bLearn = Reply.Status.Learn != 0;
        pData->LearnDays = Reply.Status.LearnDays;
        pData->Learned = Reply.Status.Learned;
        pData->bLessMemory = Reply.Status.LessMemory != 0;
        pData->bDriverCheck = Reply.Status.DriverCheck != 0;
        pData->bLoading = Reply.Status.Loading != 0;
        pData->bNoList = Reply.Status.ListMissing != 0;
        pData->bReading = pData->bLoading || Reply.Status.Known < FEW_THREATS;
        pData->ListDays = ListAge();
        pData->Memory = Reply.Status.Memory;
    }
    SendFields(hwnd, &pData->Send, pData->Page == PageSend);
    hwndCard = FindWindowW(L"PawGuardCard", NULL);
    pData->bCard = hwndCard && IsWindowVisible(hwndCard);

    /* The pup trots in when the dog goes on, and out again when it goes off */
    if (OldDog >= 0 && pData->Dog >= 0 && OldDog != pData->Dog)
        PlayMovie(hwnd, pData, IDP_DOGSITS, !pData->Dog);
    InvalidateRect(hwnd, NULL, FALSE);
}

/* Everything: what the service keeps, and the dog's lines under "Lately" */
static
BOOL
Scrub(VOID)
{
    PAWGUARD_REPLY Reply;
    BOOL bOk = GuardCall(PawGuardForgetNotes, 0, 0, NULL, &Reply) == ERROR_SUCCESS;

    return ForgetBarks() && bOk;
}

static
BOOL
SwitchFirewall(ULONG Enable)
{
    return FirewallCall(IOCTL_PAWFW_SET_ENABLED, &Enable, sizeof(Enable), NULL, 0);
}

static
BOOL
SwitchScanner(ULONG Enable)
{
    PAWGUARD_REPLY Reply;
    return GuardCall(PawGuardSetEnabled, Enable, 0, NULL, &Reply) == ERROR_SUCCESS;
}

static
VOID
GoTo(PWINDOW_DATA pData, PAGE Page)
{
    pData->Page = Page;
    pData->Scroll = 0;
    pData->Hot = -1;
    pData->Tip = TipNone;
    /* On a question Enter gives the safe answer */
    pData->Focus = Page >= PageAskFirewall ? 0 : -1;
}

/* Only shows the question. Nothing is sent before the user has pressed the button there. */
static
VOID
AskAboutFile(PWINDOW_DATA pData, PCWSTR Path)
{
    if (pData->Cloud.hThread)
    {
        /* WM_CLOUD comes back to this */
        pData->Cloud.bStop = TRUE;
        StringCchCopyW(pData->NextFile, _countof(pData->NextFile), Path);
        return;
    }
    StringCchCopyW(pData->Cloud.Path, _countof(pData->Cloud.Path), Path);
    pData->Cloud.Step = CloudQuestion;
    pData->NextFile[0] = 0;
    GoTo(pData, PageCloud);
}

/* Only shows what would go out */
static
VOID
AskToSend(PWINDOW_DATA pData, PCWSTR Path)
{
    if (!SendEnabled())
        return;
    SendPick(&pData->Send, Path);
    SendLoad(&pData->Send);
    GoTo(pData, PageSend);
}

static
VOID
Press(HWND hwnd, PWINDOW_DATA pData, ACTION Action, int Index)
{
    GUARD_EVENT Events[MAX_EVENTS];
    PAWGUARD_REPLY Reply;
    PAWFW_RULE Rule;
    BOOL bOk = TRUE;

    pData->Tip = TipNone;
    switch (Action)
    {
        case ActMain:
            if (pData->hThread)
            {
                pData->bStop = TRUE;
            }
            else if (pData->Firewall == 1 && pData->Scanner == 1)
            {
                StartCheck(hwnd, pData);
            }
            else
            {
                if (pData->Firewall == 0)
                    bOk = SwitchFirewall(TRUE);
                if (pData->Scanner == 0)
                    bOk = SwitchScanner(TRUE) && bOk;
            }
            break;

        case ActFirewall:
            if (pData->Firewall == 1)
                GoTo(pData, PageAskFirewall);
            else
                bOk = SwitchFirewall(TRUE);
            break;

        case ActScanner:
            if (pData->Scanner == 1)
                GoTo(pData, PageAskScanner);
            else
                bOk = SwitchScanner(TRUE);
            break;

        case ActFirewallOff:
            bOk = SwitchFirewall(FALSE);
            GoTo(pData, PageHome);
            break;

        case ActScannerOff:
            bOk = SwitchScanner(FALSE);
            GoTo(pData, PageHome);
            break;

        case ActVisitors:
            GoTo(pData, PageVisitors);
            break;

        case ActLocker:
            GoTo(pData, PageLocker);
            break;

        case ActDog:
            bOk = GuardCall(PawGuardSetDog, pData->Dog != 1, 0, NULL, &Reply) == ERROR_SUCCESS;
            if (bOk && pData->Dog == 1 && pData->Learned)
                ShowTip(pData, TipAsk);
            break;

        case ActDogPage:
            pData->bHow = FALSE;
            GoTo(pData, PageDog);
            break;

        case ActLearn:
            bOk = GuardCall(PawGuardSetLearn, !pData->bLearn, 0, NULL, &Reply) == ERROR_SUCCESS;
            if (bOk && pData->bLearn && pData->Learned)
                ShowTip(pData, TipAsk);
            break;

        case ActHow:
            pData->bHow = !pData->bHow;
            pData->Scroll = 0;
            break;

        case ActForgetNote:
            bOk = GuardCall(PawGuardGetNote, Index, 0, NULL, &Reply) == ERROR_SUCCESS;
            if (bOk)
            {
                pData->Chosen = Reply.Item;
                bOk = GuardCall(PawGuardForgetNotes, 0, 0, pData->Chosen.Path, &Reply) == ERROR_SUCCESS;
            }
            pData->Scroll = 0;
            break;

        case ActOpenFile:
            bOk = GuardCall(PawGuardNotesFile, 0, 0, NULL, &Reply) == ERROR_SUCCESS;
            if (bOk)
            {
                WCHAR szFile[PAWGUARD_MAX_PATH + 2];

                StringCchPrintfW(szFile, _countof(szFile), L"\"%s\"", Reply.Item.Path);
                ShellExecuteW(hwnd, NULL, L"notepad.exe", szFile, NULL, SW_SHOWNORMAL);
            }
            break;

        case ActAskErase:
            GoTo(pData, PageAskErase);
            break;

        case ActErase:
            bOk = Scrub();
            GoTo(pData, PageDog);
            break;

        case ActTipScrub:
            ShowTip(pData, Scrub() ? TipDone : TipFailed);
            break;

        case ActTipKeep:
            break;

        case ActMemory:
            GoTo(pData, PageMemory);
            break;

        case ActLessMemory:
            bOk = GuardCall(PawGuardSetLessMemory, !pData->bLessMemory, 0, NULL, &Reply) == ERROR_SUCCESS;
            break;

        case ActDrivers:
            GoTo(pData, PageDrivers);
            break;

        case ActDriverCheck:
            bOk = GuardCall(PawGuardSetDriverCheck, !pData->bDriverCheck, 0, NULL, &Reply) == ERROR_SUCCESS;
            break;

        case ActDriverSwitch:
            bOk = GuardCall(PawGuardGetDriver, Index, 0, NULL, &Reply) == ERROR_SUCCESS &&
                  GuardCall(PawGuardSetDriver, Reply.Item.Level != PAWGUARD_DRIVER_ALLOWED, Reply.Item.Id, NULL,
                            &Reply) == ERROR_SUCCESS;
            break;

        case ActDriverRefuse:
            bOk = GuardCall(PawGuardGetDriver, Index, 0, NULL, &Reply) == ERROR_SUCCESS &&
                  GuardCall(PawGuardSetDriver, 0, Reply.Item.Id, NULL, &Reply) == ERROR_SUCCESS;
            break;

        case ActHome:
            GoTo(pData, PageHome);
            break;

        case ActEventAllow:
        case ActEventBlock:
            if (Index < (int)ReadEvents(Events, MAX_EVENTS))
                bOk = FirewallDecide(Events[Index].Path, Action == ActEventAllow ? PAWFW_ALLOW : PAWFW_BLOCK);
            break;

        case ActRuleSwitch:
        case ActRuleForget:
            if (Action == ActRuleForget)
                pData->Scroll = 0;
            bOk = FirewallCall(IOCTL_PAWFW_GET_RULE, &Index, sizeof(ULONG), &Rule, sizeof(Rule)) &&
                  FirewallDecide(Rule.Program, Action == ActRuleForget ? PAWFW_FORGET :
                                               Rule.Action == PAWFW_ALLOW ? PAWFW_BLOCK : PAWFW_ALLOW);
            break;

        case ActAskBack:
            bOk = GuardCall(PawGuardGetLocked, Index, 0, NULL, &Reply) == ERROR_SUCCESS;
            if (bOk)
            {
                pData->Chosen = Reply.Item;
                GoTo(pData, PageAskBack);
            }
            break;

        case ActGiveBack:
            bOk = GuardCall(PawGuardGiveBack, 0, pData->Chosen.Id, NULL, &Reply) == ERROR_SUCCESS;
            GoTo(pData, PageLocker);
            break;

        case ActDelete:
            pData->Scroll = 0;
            bOk = GuardCall(PawGuardGetLocked, Index, 0, NULL, &Reply) == ERROR_SUCCESS &&
                  GuardCall(PawGuardDelete, 0, Reply.Item.Id, NULL, &Reply) == ERROR_SUCCESS;
            break;

        case ActCloudAsk:
            bOk = StartCloud(hwnd, &pData->Cloud);
            pData->Focus = -1;
            break;

        case ActCloudHome:
            pData->Cloud.bStop = TRUE;
            GoTo(pData, PageHome);
            break;

        case ActCloudLink:
        {
            WCHAR szLink[120];

            StringCchPrintfW(szLink, _countof(szLink), L"https://www.virustotal.com/gui/file/%s", pData->Cloud.Sha256);
            bOk = (INT_PTR)ShellExecuteW(hwnd, NULL, szLink, NULL, NULL, SW_SHOWNORMAL) > 32;
            break;
        }

        case ActSend:
        case ActSendHome:
            if (!pData->Send.hThread)
                pData->Send.Step = SendChoose;
            pData->Send.idProblem = 0;
            GoTo(pData, PageSend);
            SendRefresh(hwnd, &pData->Send);
            break;

        case ActSendChoose:
            bOk = SendChooseFile(hwnd, &pData->Send);
            pData->Focus = -1;
            break;

        case ActSendLink:
            SendTakeLink(&pData->Send);
            pData->Focus = -1;
            break;

        case ActSendForget:
            bOk = SendForget(&pData->Send, Index);
            break;

        case ActSendNow:
            bOk = SendStart(hwnd, &pData->Send);
            pData->Focus = -1;
            break;

        case ActSendStop:
            pData->Send.bStop = TRUE;
            break;

        case ActSendAgain:
            pData->Send.Step = SendReady;
            pData->Focus = -1;
            break;

        case ActMore:
            pData->Scroll += pData->Shown;
            if (!pData->Shown || pData->Scroll >= pData->Rows)
                pData->Scroll = 0;
            break;

        default:
            return;
    }
    pData->bFailed = !bOk;
    LookAgain(hwnd, pData);
}

static
VOID
KeyPressed(HWND hwnd, PWINDOW_DATA pData, WPARAM wKey)
{
    switch (wKey)
    {
        case VK_TAB:
        case VK_RIGHT:
        case VK_LEFT:
            if (pData->SpotCount)
            {
                BOOL bBack = wKey == VK_LEFT || (wKey == VK_TAB && GetKeyState(VK_SHIFT) < 0);

                /* The field comes after the last button */
                if (wKey == VK_TAB && SendField(&pData->Send, pData->Page == PageSend) &&
                    pData->Focus == (bBack ? 0 : pData->SpotCount - 1))
                {
                    pData->Focus = -1;
                    SetFocus(SendField(&pData->Send, TRUE));
                }
                else if (pData->Focus < 0)
                    pData->Focus = bBack ? pData->SpotCount - 1 : 0;
                else
                    pData->Focus = (pData->Focus + (bBack ? pData->SpotCount - 1 : 1)) % pData->SpotCount;
            }
            pData->bKeyboard = TRUE;
            break;

        case VK_RETURN:
        case VK_SPACE:
            if (pData->Focus >= 0 && pData->Focus < pData->SpotCount)
                Press(hwnd, pData, pData->Spots[pData->Focus].Action, pData->Spots[pData->Focus].Index);
            break;

        case VK_UP:
            pData->Scroll = max(pData->Scroll - 1, 0);
            break;

        case VK_DOWN:
            pData->Scroll = min(pData->Scroll + 1, max(pData->Rows - 1, 0));
            break;

        case VK_ESCAPE:
            if (pData->Tip != TipNone)
                pData->Tip = TipNone;
            else if (pData->Page == PageHome)
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            else if (pData->Page == PageCloud)
                Press(hwnd, pData, ActCloudHome, 0);
            else if (pData->Page == PageSend)
                Press(hwnd, pData, pData->Send.Step == SendChoose ? ActDrivers : pData->Send.Step == SendBusy ? ActSendStop : ActSendHome, 0);
            else
                GoTo(pData, pData->Page == PageAskBack ? PageLocker :
                            pData->Page == PageAskErase ? PageDog : PageHome);
            break;

        default:
            return;
    }
    InvalidateRect(hwnd, NULL, FALSE);
}

static
LRESULT
CALLBACK
GuardWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PWINDOW_DATA pData = (PWINDOW_DATA)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    int i;

    switch (uMsg)
    {
        case WM_CREATE:
            pData = ((LPCREATESTRUCTW)lParam)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)pData);
            pData->Dog = -1;
            LookAgain(hwnd, pData);
            PlayMovie(hwnd, pData, IDP_GLINT, FALSE);
            SetTimer(hwnd, TIMER_LOOK, 1000, NULL);
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_MOVIE)
            {
                RECT rc = { EDGE, 16, EDGE + 96, 16 + 96 };

                if (MovieFrame(pData->dwMovie) >= MOVIE_FRAMES - 1)
                {
                    KillTimer(hwnd, TIMER_MOVIE);
                    pData->idMovie = 0;
                }
                if (pData->Page == PageHome)
                    InvalidateRect(hwnd, &rc, FALSE);
                return 0;
            }
            /* Not while the mouse is on it */
            if (pData->Tip != TipNone &&
                GetTickCount() - pData->dwTip >= (pData->Tip == TipAsk ? TIP_ASK_MS : TIP_DONE_MS))
            {
                POINT pt;

                if (!GetCursorPos(&pt) || !ScreenToClient(hwnd, &pt) || !PtInRect(&pData->rcTip, pt))
                    pData->Tip = TipNone;
            }
            LookAgain(hwnd, pData);
            return 0;

        case WM_CHECKED:
            pData->bDone = !pData->bStop;
            EndCheck(pData);
            if (pData->bDone && !pData->Bad)
                PlayMovie(hwnd, pData, IDP_GLINT, FALSE);
            LookAgain(hwnd, pData);
            return 0;

        case WM_CLOUD:
            EndCloud(&pData->Cloud);
            pData->Focus = -1;
            pData->Hot = -1;
            if (pData->NextFile[0])
                AskAboutFile(pData, pData->NextFile);
            LookAgain(hwnd, pData);
            return 0;

        case WM_SEND:
            if (wParam)
                SendLoad(&pData->Send);
            else
                SendDone(&pData->Send);
            pData->Focus = pData->Hot = -1;
            LookAgain(hwnd, pData);
            return 0;

        case WM_FIELDKEY:
            if (wParam == VK_RETURN)
            {
                Press(hwnd, pData, pData->Send.Step == SendReady ? ActSendNow : ActSendLink, 0);
                return 0;
            }
            if (wParam == VK_TAB)
            {
                pData->Focus = lParam ? pData->SpotCount - 1 : 0;
                pData->bKeyboard = TRUE;
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            KeyPressed(hwnd, pData, wParam);
            return 0;

        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wParam, RGB(0xFF, 0xFF, 0xFF));
            SetBkColor((HDC)wParam, RGB(COLOR_FIELD >> 16, (COLOR_FIELD >> 8) & 0xFF, COLOR_FIELD & 0xFF));
            if (!pData->hFieldBrush)
                pData->hFieldBrush = CreateSolidBrush(RGB(COLOR_FIELD >> 16, (COLOR_FIELD >> 8) & 0xFF, COLOR_FIELD & 0xFF));
            return (LRESULT)pData->hFieldBrush;

        case WM_COPYDATA:
        {
            /* Another right-click on a file while this window is open. Anyone can send this, so
               it can't do more than bring up the question. */
            const COPYDATASTRUCT *Copy = (const COPYDATASTRUCT*)lParam;
            WCHAR szPath[PAWGUARD_MAX_PATH];

            if ((Copy->dwData != COPY_CLOUD && Copy->dwData != COPY_SEND) || Copy->cbData < sizeof(WCHAR) || Copy->cbData > sizeof(szPath) ||
                (Copy->cbData % sizeof(WCHAR)))
            {
                return FALSE;
            }
            CopyMemory(szPath, Copy->lpData, Copy->cbData);
            szPath[Copy->cbData / sizeof(WCHAR) - 1] = 0;
            if (Copy->dwData == COPY_CLOUD)
                AskAboutFile(pData, szPath);
            else if (!pData->Send.hThread)
                AskToSend(pData, szPath);
            SendFields(hwnd, &pData->Send, pData->Page == PageSend);
            InvalidateRect(hwnd, NULL, FALSE);
            return TRUE;
        }

        case WM_EXITSIZEMOVE:
        case WM_SETTINGCHANGE:
        case WM_DISPLAYCHANGE:
            ForgetBackground();
            InvalidateRect(hwnd, NULL, FALSE);
            break;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            PaintWindow(hwnd, pData);
            return 0;

        case WM_MOUSEMOVE:
            i = SpotAt(pData, lParam);
            if (i != pData->Hot)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hwnd, 0 };

                TrackMouseEvent(&Track);
                pData->Hot = i;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_MOUSELEAVE:
            pData->Hot = -1;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && pData && pData->Hot >= 0)
            {
                SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_HAND));
                return TRUE;
            }
            break;

        case WM_LBUTTONUP:
            i = SpotAt(pData, lParam);
            pData->bKeyboard = FALSE;
            if (i >= 0)
                Press(hwnd, pData, pData->Spots[i].Action, pData->Spots[i].Index);
            else if (pData->Tip != TipNone)
            {
                /* A click beside it means "not now" */
                POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };

                if (!PtInRect(&pData->rcTip, pt))
                    pData->Tip = TipNone;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_MOUSEWHEEL:
            KeyPressed(hwnd, pData, (short)HIWORD(wParam) > 0 ? VK_UP : VK_DOWN);
            return 0;

        case WM_KEYDOWN:
            KeyPressed(hwnd, pData, wParam);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, TIMER_LOOK);
            KillTimer(hwnd, TIMER_MOVIE);
            EndCheck(pData);
            EndCloud(&pData->Cloud);
            EndSend(&pData->Send);
            if (pData->hFieldBrush)
                DeleteObject(pData->hFieldBrush);
            ForgetBackground();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

VOID
ShowGuardWindow(HWND hwndParent, BOOL bCheck, PCWSTR CloudPath, PCWSTR SendPath)
{
    static const WCHAR szClass[] = L"PawGuardWindow";
    const DWORD dwStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT rc = { 0, 0, WINDOW_CX, WINDOW_CY }, rcWork;
    PWINDOW_DATA pData;
    WNDCLASSW wc;
    HWND hwnd;
    MSG msg;

    /* One is enough */
    hwnd = FindWindowW(szClass, NULL);
    if (hwnd)
    {
        if (CloudPath || SendPath)
        {
            PCWSTR Path = CloudPath ? CloudPath : SendPath;
            COPYDATASTRUCT Copy = { CloudPath ? COPY_CLOUD : COPY_SEND, (DWORD)((wcslen(Path) + 1) * sizeof(WCHAR)), (PVOID)Path };
            SendMessageW(hwnd, WM_COPYDATA, 0, (LPARAM)&Copy);
        }
        ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        return;
    }

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = GuardWndProc;
    wc.hInstance = hApplet;
    wc.hIcon = LoadIconW(hApplet, MAKEINTRESOURCEW(IDI_GUARD));
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = szClass;
    RegisterClassW(&wc);

    pData = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pData));
    if (!pData)
        return;
    pData->Hot = pData->Focus = -1;
    if (CloudPath)
        AskAboutFile(pData, CloudPath);
    else if (SendPath)
        AskToSend(pData, SendPath);

    AdjustWindowRect(&rc, dwStyle, FALSE);
    OffsetRect(&rc, -rc.left, -rc.top);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &rcWork, 0);
    hwnd = CreateWindowExW(0, szClass, Words(IDS_CPLNAME, NULL, NULL), dwStyle,
                           max((rcWork.left + rcWork.right - rc.right) / 2, rcWork.left),
                           max((rcWork.top + rcWork.bottom - rc.bottom) / 2, rcWork.top),
                           rc.right, rc.bottom, hwndParent, NULL, hApplet, pData);
    if (hwnd)
    {
        if (bCheck && pData->Scanner == 1)
            StartCheck(hwnd, pData);
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        while (GetMessageW(&msg, NULL, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    HeapFree(GetProcessHeap(), 0, pData);
}

/* CONTROL PANEL **************************************************************/

LONG
CALLBACK
CPlApplet(HWND hwndCPl, UINT uMsg, LPARAM lParam1, LPARAM lParam2)
{
    PAWGUARD_REPLY Reply;
    CPLINFO *pInfo;

    switch (uMsg)
    {
        case CPL_INIT:
            return TRUE;

        case CPL_GETCOUNT:
            return 1;

        case CPL_INQUIRE:
            pInfo = (CPLINFO*)lParam2;
            pInfo->lData = 0;
            pInfo->idIcon = GuardCall(PawGuardStatus, 0, 0, NULL, &Reply) == ERROR_SUCCESS && Reply.Status.Dog ?
                            IDI_GUARD_DOG : IDI_GUARD;
            pInfo->idName = IDS_CPLNAME;
            pInfo->idInfo = IDS_CPLDESCRIPTION;
            break;

        case CPL_DBLCLK:
            /* In a process of its own, so that control.exe doesn't add a second taskbar button */
            OpenGuardWindow(FALSE);
            break;
    }
    return FALSE;
}

BOOL
WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
