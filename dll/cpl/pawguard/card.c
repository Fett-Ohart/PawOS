/*
 * PROJECT:     Paw Guard window
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The small card in the corner
 *
 * It only comes up for a good reason. It never takes the keyboard, waits until a full screen
 * game is over, and doing nothing is always the safe answer.
 */

#include "guard.h"
#include <winsvc.h>

#define CARD_CX         352
#define CARD_PAD        16
#define CARD_GAP        12          /* to the edge of the screen */
#define MAX_CARDS       8

#define TIMER_LISTEN    1
#define TIMER_SLIDE     2
#define TIMER_AWAY      3
#define TIMER_MOVIE     4

/* In seconds. PawOS starts him again by itself when somebody ends him, so give it time for that. */
#define GONE_PATIENCE   25
#define GONE_AT_START   120         /* a slow PC may take long until he's there for the first time */
#define GONE_FORGOTTEN  600         /* so long without trouble, and it counts anew */
#define GONE_TOO_OFTEN  3

typedef enum _CARD_ACTION
{
    CardClose,
    CardLetIn,
    CardKeepOut,
    CardCheck,
    CardDetails,
    CardFine,
    CardStopIt,
    CardAllow,
    CardRefuse,
    CardSend,
    CardWakeUp,
} CARD_ACTION;

typedef struct _CARD
{
    UINT idWhy;                     /* a program that looks odd, else a caught file */
    ULONG Bark;                     /* the guard dog asks, PAWGUARD_BARK_ */
    ULONGLONG BarkId;
    ULONGLONG DriverId;             /* a new driver, may it come in? */
    UINT idGone;                    /* the guard himself is gone, and this is what there is to say */
    UINT idDone;                    /* answered, and there is more to say about it */
    BOOL bFailed;
    BOOL bMisused;                  /* attackers like to use this driver */
    ULONG Level;
    ULONG Done;
    WCHAR Name[PAWGUARD_MAX_NAME];
    WCHAR Path[PAWFW_MAX_PATH];     /* NT path if it looks odd */
} CARD, *PCARD;

static CARD Cards[MAX_CARDS];       /* the first one is on the screen */
static ULONG CardCount;
static BOOL bShown;
static CANVAS Behind;               /* the blurred screen behind the card */
static SPOT Spots[4];
static int SpotCount, Hot = -1;
static int CardHeight, SlideStep;
static DWORD dwArrived;             /* since when the card is in its place */
static RECT rcFinal;
static DWORD dwGuardError;          /* what came back when he was asked for news */

/* Something that is over and done with: no question to answer */
static
BOOL
IsCaught(const CARD *Card)
{
    return !Card->idWhy && !Card->Bark && !Card->DriverId && !Card->idGone;
}

static
VOID
AddCard(const CARD *Card)
{
    ULONG First = bShown ? 1 : 0;
    ULONG i;

    /* Another installer asks about the same driver while its card is still there: one answer is for both */
    for (i = 0; Card->DriverId && i < CardCount; i++)
    {
        if (Cards[i].DriverId == Card->DriverId)
            return;
    }

    /* A program that is held can't wait behind the others. The question comes again when nobody answers it for long. */
    if (Card->Bark == PAWGUARD_BARK_SCRAMBLE)
    {
        for (i = 0; i < CardCount; i++)
        {
            if (Cards[i].Bark == PAWGUARD_BARK_SCRAMBLE && Cards[i].BarkId == Card->BarkId)
                return;
        }
        if (CardCount == MAX_CARDS)
            CardCount--;
        MoveMemory(Cards + First + 1, Cards + First, (CardCount - First) * sizeof(Cards[0]));
        Cards[First] = *Card;
        CardCount++;
        return;
    }

    /* When too many come at once, the window has them all */
    if (CardCount < MAX_CARDS)
        Cards[CardCount++] = *Card;
}

/* DRAWING ********************************************************************/

static
VOID
CardButton(PCANVAS Canvas, int x, int y, int cx, int cy, UINT idText, LOOK Look, CARD_ACTION Action)
{
    RECT rc = { x, y, x + cx, y + cy };

    if (SpotCount < _countof(Spots))
    {
        Spots[SpotCount].rc = rc;
        Spots[SpotCount].Action = Action;
        SpotCount++;
    }
    DrawButton(Canvas, &rc, idText ? Words(idText, NULL, NULL) : L"", Look, Hot == SpotCount - 1, FALSE);
}

/* Draws the card, or only finds out its height if bDraw is FALSE */
static
int
LayoutCard(PCANVAS Canvas, BOOL bDraw)
{
    PCARD Card = &Cards[0];
    const int xText = CARD_PAD + 56, cxText = CARD_CX - CARD_PAD - 22 - xText;
    WCHAR szPath[PAWFW_MAX_PATH];
    PCWSTR Title, Sub;
    int y = CARD_PAD, cy;

    if (Card->idGone)
    {
        Title = Words(Card->idGone == IDS_GONE_OFTEN ? IDS_GONE_AGAIN : IDS_GONE, NULL, NULL);
        Sub = Words(Card->bFailed ? IDS_GONE_FAILED : Card->idGone, NULL, NULL);
    }
    else if (Card->Bark == PAWGUARD_BARK_SCRAMBLE)
    {
        WCHAR szFiles[16];

        StringCchPrintfW(szFiles, _countof(szFiles), L"%lu", Card->Done);
        Title = Words(IDS_HELD, FileName(Card->Path), NULL);
        Sub = Card->bFailed ? Words(IDS_FAILED, NULL, NULL) : Words(IDS_HELD_SUB, szFiles, Card->Name);
    }
    else if (Card->DriverId)
    {
        Title = Words(Card->Done & PAWGUARD_TAKEN_BACK ? IDS_DRV_CARD_BACK : IDS_DRV_CARD, FileName(Card->Path), NULL);
        Sub = Card->bFailed ? Words(IDS_FAILED, NULL, NULL) :
              Card->idDone ? Words(Card->idDone, NULL, NULL) :
              Card->bMisused ? Words(IDS_DRV_CARD_MISUSED, NULL, NULL) :
              Card->Done & PAWGUARD_TAKEN_BACK ? Words(IDS_DRV_CARD_TAKEN_BACK, NULL, NULL) :
              Card->Done & PAWGUARD_EARLY ? Words(IDS_DRV_CARD_EARLY, NULL, NULL) :
              Words(Card->Name[0] ? IDS_DRV_CARD_BY : IDS_DRV_CARD_ANON, Card->Name, NULL);
    }
    else if (Card->Bark == PAWGUARD_BARK_SIGNED)
    {
        Title = Words(IDS_SIGNED, FileName(Card->Path), NULL);
        Sub = Words(Card->bFailed ? IDS_FAILED : IDS_SIGNED_SUB, Card->Name, NULL);
    }
    else if (Card->Bark)
    {
        BOOL bTool = Card->Bark == PAWGUARD_BARK_DOCUMENT || Card->Bark == PAWGUARD_BARK_HABIT;

        Title = Words(bTool ? IDS_BARK_TOOL : IDS_CARD_ODD, bTool ? Card->Name : FileName(Card->Path), NULL);
        Sub = Words(Card->bFailed ? IDS_FAILED : IDS_BARK + Card->Bark, NULL, NULL);
    }
    else if (Card->idWhy)
    {
        FriendlyPath(Card->Path, szPath, _countof(szPath));
        Title = Words(IDS_CARD_ODD, FileName(szPath), NULL);
        Sub = Words(Card->idWhy, NULL, NULL);
    }
    else
    {
        Title = Words(Card->Level == PAWGUARD_LEVEL_SEVERE ? IDS_CARD_SEVERE : IDS_CARD_CAUGHT, NULL, NULL);
        Sub = Words(Card->Done == PAWGUARD_DONE_LOCKED ? IDS_CARD_CAUGHT_SUB : IDS_CARD_STOPPED_SUB,
                    FileName(Card->Path), Card->Name);
    }

    SpotCount = 0;
    if (bDraw)
    {
        if (Card->Bark == PAWGUARD_BARK_SCRAMBLE || Card->idGone)
            DrawMovie(Canvas, CARD_PAD, CARD_PAD, IDP_GLINT_SMALL, 44, 0);
        else if (Card->DriverId || Card->Bark || Card->idWhy)
            DrawPicture(Canvas, CARD_PAD, CARD_PAD, Card->DriverId || Card->Bark == PAWGUARD_BARK_SIGNED ? IDP_SCAN :
                        Card->Bark ? IDP_DOG : IDP_APP, 44);
        else
            DrawMovie(Canvas, CARD_PAD, CARD_PAD, IDP_GLINT_SMALL, 44, SlideStep > 0 ? 0 : MovieFrame(dwArrived));
        /* Without an answer that program could never save a document again */
        if (Card->Bark != PAWGUARD_BARK_SCRAMBLE)
            CardButton(Canvas, CARD_CX - 34, 10, 24, 22, 0, LookClose, CardClose);
    }
    cy = WordsHeight(Canvas->hdc, cxText, Title, FontHead);
    if (bDraw)
    {
        RECT rc = { xText, y, xText + cxText, y + cy };
        DrawWords(Canvas, &rc, Title, FontHead, COLOR_WHITE, DT_WORDBREAK);
    }
    y += cy + 3;
    cy = WordsHeight(Canvas->hdc, cxText + 18, Sub, FontText);
    if (bDraw)
    {
        RECT rc = { xText, y, xText + cxText + 18, y + cy };
        DrawWords(Canvas, &rc, Sub, FontText, COLOR_SOFT, DT_WORDBREAK);
    }
    y += cy + 12;

    /* Sending it in is no answer: the card stays, and the driver stays out. One that is known to be trouble
       doesn't need a check. */
    if (Card->DriverId && SendEnabled() && !Card->bMisused && !(Card->Done & PAWGUARD_TAKEN_BACK))
    {
        if (bDraw && !Card->idDone)
            CardButton(Canvas, xText, y - 4, WordsWidth(Canvas->hdc, Words(IDS_SEND_CARD, NULL, NULL), FontBold) + 4, 18,
                       IDS_SEND_CARD, LookLink, CardSend);
        y += 26;
    }

    if (IsCaught(Card))
    {
        /* Three small bars: how bad it was */
        static const UINT Levels[] = { IDS_LEVEL_TEST, IDS_LEVEL_LOW, IDS_LEVEL_MEDIUM, IDS_LEVEL_SEVERE };
        ULONG Level = min(Card->Level, PAWGUARD_LEVEL_SEVERE), i;
        DWORD Color = Level == PAWGUARD_LEVEL_SEVERE ? COLOR_PINK : COLOR_AMBER;

        if (bDraw)
        {
            RECT rc = { CARD_PAD + 114, y, CARD_PAD + 214, y + 18 };

            for (i = 0; i < 3; i++)
            {
                RECT rcBar = { CARD_PAD + i * 35, y + 6, CARD_PAD + i * 35 + 30, y + 12 };
                DrawBox(Canvas, &rcBar, 3, i < Level ? Color : 0xBEA5FF, i < Level ? Color : 0xBEA5FF,
                        i < Level ? 255 : 60);
            }
            DrawWords(Canvas, &rc, Words(Levels[Level], NULL, NULL), FontBold,
                      Level == PAWGUARD_LEVEL_SEVERE ? COLOR_PINK : COLOR_WHITE, DT_SINGLELINE | DT_VCENTER);
            if (Level < PAWGUARD_LEVEL_SEVERE)
                CardButton(Canvas, CARD_CX - CARD_PAD - 76, y, 76, 18, IDS_CARD_DETAILS, LookLink, CardDetails);
        }
        y += 18;
        if (Level == PAWGUARD_LEVEL_SEVERE)
        {
            Sub = Words(IDS_CARD_SEVERE_TIP, NULL, NULL);
            y += 8;
            cy = WordsHeight(Canvas->hdc, CARD_CX - 2 * CARD_PAD, Sub, FontText);
            if (bDraw)
            {
                RECT rc = { CARD_PAD, y, CARD_CX - CARD_PAD, y + cy };
                DrawWords(Canvas, &rc, Sub, FontText, COLOR_SOFT, DT_WORDBREAK);
            }
            y += cy + 12;
        }
    }

    if (Card->idGone)
    {
        if (bDraw)
            CardButton(Canvas, CARD_CX - CARD_PAD - 150, y, 150, 34,
                       Card->idGone == IDS_GONE_OFTEN ? IDS_GONE_OPEN : IDS_GONE_START, LookMain, CardWakeUp);
        y += 34;
    }
    else if (Card->DriverId)
    {
        int cx = (CARD_CX - 2 * CARD_PAD - 9) / 2;

        if (bDraw && Card->idDone)
        {
            /* The answer may be shorter than the question, the card stays as it is */
            y = max(y, CardHeight - CARD_PAD - 34);
            CardButton(Canvas, CARD_PAD + cx + 9, y, cx, 34, IDS_CARD_OK, LookMain, CardClose);
        }
        else if (bDraw)
        {
            CardButton(Canvas, CARD_PAD, y, cx, 34, IDS_DRV_ALLOW, LookPlain, CardAllow);
            CardButton(Canvas, CARD_PAD + cx + 9, y, cx, 34, IDS_DRV_KEEP, LookMain, CardRefuse);
        }
        y += 34;
    }
    else if (Card->Bark)
    {
        int cx = (CARD_CX - 2 * CARD_PAD - 9) / 2;
        BOOL bHeld = Card->Bark == PAWGUARD_BARK_SCRAMBLE;
        BOOL bFine = Card->Bark == PAWGUARD_BARK_SIGNED; /* then the likely answer is the other one */
        UINT idStop = bHeld ? IDS_HELD_STOP : Card->Bark <= PAWGUARD_BARK_SYSTEM || bFine ? IDS_BARK_LOCK :
                      Card->Bark == PAWGUARD_BARK_AUTOSTART ? IDS_BARK_TAKE_OUT : IDS_BARK_CLOSE;

        if (bDraw)
        {
            CardButton(Canvas, CARD_PAD, y, cx, 34, bHeld ? IDS_HELD_MINE : IDS_BARK_FINE, bFine ? LookMain : LookPlain, CardFine);
            CardButton(Canvas, CARD_PAD + cx + 9, y, cx, 34, idStop, bFine ? LookPlain : LookMain, CardStopIt);
        }
        y += 34;
    }
    else if (Card->idWhy || Card->Level == PAWGUARD_LEVEL_SEVERE)
    {
        int cx = (CARD_CX - 2 * CARD_PAD - 9) / 2;

        if (bDraw)
        {
            CardButton(Canvas, CARD_PAD, y, cx, 34, Card->idWhy ? IDS_CARD_MINE : IDS_CARD_OK, LookPlain,
                       Card->idWhy ? CardLetIn : CardClose);
            CardButton(Canvas, CARD_PAD + cx + 9, y, cx, 34, Card->idWhy ? IDS_KEEP_OUT : IDS_CARD_CHECK, LookMain,
                       Card->idWhy ? CardKeepOut : CardCheck);
        }
        y += 34;
    }
    return y + CARD_PAD;
}

static
VOID
PaintCard(HWND hwnd)
{
    PAINTSTRUCT ps;
    CANVAS Canvas;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc = { 0, 0, CARD_CX, CardHeight };

    if (bShown && CanvasCreate(&Canvas, hdc, CARD_CX, CardHeight))
    {
        if (Behind.hdc)
            BitBlt(Canvas.hdc, 0, 0, CARD_CX, CardHeight, Behind.hdc, 0, 0, SRCCOPY);
        DrawGlass(&Canvas, Behind.hdc ? 214 : 255);
        DrawFrame(&Canvas, &rc, 18, 0xD6C4FF, 130);
        LayoutCard(&Canvas, TRUE);
        BitBlt(hdc, 0, 0, CARD_CX, CardHeight, Canvas.hdc, 0, 0, SRCCOPY);
        CanvasDelete(&Canvas);
    }
    EndPaint(hwnd, &ps);
}

/* COMING AND GOING ***********************************************************/

/* A game or film that fills the whole screen. The desktop does too, but it doesn't count. */
static
BOOL
IsFullScreen(VOID)
{
    HWND hwnd = GetForegroundWindow();
    MONITORINFO Monitor = { sizeof(Monitor) };
    WCHAR szClass[32];
    RECT rc;

    if (!hwnd || hwnd == GetDesktopWindow() || hwnd == GetShellWindow() || !GetWindowRect(hwnd, &rc))
        return FALSE;
    if (GetClassNameW(hwnd, szClass, _countof(szClass)) &&
        (!_wcsicmp(szClass, L"Progman") || !_wcsicmp(szClass, L"WorkerW") || !_wcsicmp(szClass, L"Shell_TrayWnd")))
    {
        return FALSE;
    }
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &Monitor))
        return FALSE;
    return rc.left <= Monitor.rcMonitor.left && rc.top <= Monitor.rcMonitor.top &&
           rc.right >= Monitor.rcMonitor.right && rc.bottom >= Monitor.rcMonitor.bottom;
}

static
VOID
ShowNextCard(HWND hwnd)
{
    HDC hdcScreen;
    CANVAS Measure;
    RECT rcWork;

    if (bShown || !CardCount || IsFullScreen())
        return;

    hdcScreen = GetDC(NULL);
    if (CanvasCreate(&Measure, hdcScreen, 1, 1))
    {
        CardHeight = LayoutCard(&Measure, FALSE);
        CanvasDelete(&Measure);

        SystemParametersInfoW(SPI_GETWORKAREA, 0, &rcWork, 0);
        SetRect(&rcFinal, rcWork.right - CARD_GAP - CARD_CX, rcWork.bottom - CARD_GAP - CardHeight,
                rcWork.right - CARD_GAP, rcWork.bottom - CARD_GAP);

        CanvasDelete(&Behind);
        if (CanvasCreate(&Behind, hdcScreen, CARD_CX, CardHeight))
        {
            BitBlt(Behind.hdc, 0, 0, CARD_CX, CardHeight, hdcScreen, rcFinal.left, rcFinal.top, SRCCOPY);
            BlurCanvas(&Behind, 12);
        }
        SetWindowRgn(hwnd, CreateRoundRectRgn(0, 0, CARD_CX + 1, CardHeight + 1, 36, 36), FALSE);

        bShown = TRUE;
        Hot = -1;
        SlideStep = 12;
        SetWindowPos(hwnd, HWND_TOPMOST, rcFinal.left + CARD_CX + CARD_GAP, rcFinal.top, CARD_CX, CardHeight,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetTimer(hwnd, TIMER_SLIDE, 15, NULL);

        /* Good news goes away by itself. A question and a severe one stay. */
        if (IsCaught(&Cards[0]) && Cards[0].Level < PAWGUARD_LEVEL_SEVERE)
            SetTimer(hwnd, TIMER_AWAY, 9000, NULL);
    }
    ReleaseDC(NULL, hdcScreen);
}

static
VOID
CloseCard(HWND hwnd)
{
    KillTimer(hwnd, TIMER_SLIDE);
    KillTimer(hwnd, TIMER_AWAY);
    KillTimer(hwnd, TIMER_MOVIE);
    ShowWindow(hwnd, SW_HIDE);
    bShown = FALSE;
    if (CardCount)
        MoveMemory(Cards, Cards + 1, --CardCount * sizeof(Cards[0]));
}

VOID
OpenGuardWindow(BOOL bCheck)
{
    ShellExecuteW(NULL, NULL, L"rundll32.exe", bCheck ? L"guard.cpl,GuardWindow check" : L"guard.cpl,GuardWindow",
                  NULL, SW_SHOWNORMAL);
}

/* WHO WATCHES THE GUARD? *****************************************************/

/* Is he there, on his way, or switched off for good by somebody who knows how? */
static
DWORD
GuardState(PBOOL pbDisabled)
{
    union { QUERY_SERVICE_CONFIGW Config; BYTE Room[2048]; } Buffer;
    SC_HANDLE hManager, hService = NULL;
    SERVICE_STATUS Status;
    DWORD dwState = 0, cb;

    *pbDisabled = FALSE;
    hManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (hManager)
        hService = OpenServiceW(hManager, L"PawGuard", SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
    if (hService && QueryServiceStatus(hService, &Status))
        dwState = Status.dwCurrentState;
    if (hService && QueryServiceConfigW(hService, &Buffer.Config, sizeof(Buffer), &cb))
        *pbDisabled = Buffer.Config.dwStartType == SERVICE_DISABLED;
    if (hService)
        CloseServiceHandle(hService);
    if (hManager)
        CloseServiceHandle(hManager);
    return dwState;
}

static
BOOL
WakeGuard(VOID)
{
    SC_HANDLE hManager, hService = NULL;
    BOOL bOk = FALSE;

    hManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (hManager)
        hService = OpenServiceW(hManager, L"PawGuard", SERVICE_START | SERVICE_CHANGE_CONFIG);
    if (hService)
    {
        /* Whoever ended him may have made sure that he can't start either */
        ChangeServiceConfigW(hService, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
                             NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        bOk = StartServiceW(hService, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
        CloseServiceHandle(hService);
    }
    if (hManager)
        CloseServiceHandle(hManager);
    return bOk;
}

/* Once a second. He can't say himself that he's gone. */
static
VOID
WatchGuard(HWND hwnd)
{
    static DWORD dwSince, dwLastGone;
    static BOOL bSeen, bGone, bToldGone, bToldOften;
    static ULONG Times;
    DWORD dwNow = GetTickCount(), dwState, i;
    UINT idGone = 0;
    BOOL bDisabled;
    CARD Card;

    if (!dwSince)
        dwSince = dwNow;
    if (dwGuardError != ERROR_FILE_NOT_FOUND)
    {
        /* He's back. Then the card about it has nothing to say any more. */
        if (bGone)
        {
            for (i = 0; i < CardCount; i++)
            {
                if (Cards[i].idGone != IDS_GONE_SUB)
                    continue;
                if (i == 0 && bShown)
                {
                    CloseCard(hwnd);
                }
                else
                {
                    CardCount--;
                    MoveMemory(Cards + i, Cards + i + 1, (CardCount - i) * sizeof(Cards[0]));
                }
                break;
            }
        }
        bSeen = TRUE;
        bGone = FALSE;
        if (Times && dwNow - dwLastGone > GONE_FORGOTTEN * 1000)
        {
            Times = 0;
            bToldOften = FALSE;
        }
        bToldGone = FALSE;
        dwSince = dwNow;
        return;
    }

    if (!bGone)
    {
        bGone = TRUE;
        dwSince = dwNow;
        dwLastGone = dwNow;
        if (bSeen)
            Times++;
    }
    /* One card for each time he stays down, and one if it happens again and again.
     * When PawOS shuts down he has to go. */
    if (Times >= GONE_TOO_OFTEN && !bToldOften)
        idGone = IDS_GONE_OFTEN;
    else if (!bToldGone && dwNow - dwSince >= (bSeen ? GONE_PATIENCE : GONE_AT_START) * 1000)
        idGone = IDS_GONE_SUB;
    if (!idGone || GetSystemMetrics(SM_SHUTTINGDOWN))
        return;
    dwState = GuardState(&bDisabled);
    if (!dwState || dwState == SERVICE_START_PENDING || (bDisabled && !bSeen))
        return;

    if (idGone == IDS_GONE_OFTEN)
        bToldOften = TRUE;
    else
        bToldGone = TRUE;
    ZeroMemory(&Card, sizeof(Card));
    Card.idGone = idGone;
    AddCard(&Card);
}

static
VOID
CardPressed(HWND hwnd, CARD_ACTION Action)
{
    switch (Action)
    {
        case CardLetIn:
        case CardKeepOut:
            FirewallDecide(Cards[0].Path, Action == CardLetIn ? PAWFW_ALLOW : PAWFW_BLOCK);
            break;

        case CardCheck:
        case CardDetails:
            OpenGuardWindow(Action == CardCheck);
            break;

        case CardSend:
        {
            WCHAR szCommand[PAWFW_MAX_PATH + 40];

            StringCchPrintfW(szCommand, _countof(szCommand), L"guard.cpl,GuardSend \"%s\"", Cards[0].Path);
            ShellExecuteW(NULL, NULL, L"rundll32.exe", szCommand, NULL, SW_SHOWNORMAL);
            return;
        }

        case CardFine:
        case CardStopIt:
        {
            static PAWGUARD_REPLY Reply;

            if (GuardCall(PawGuardAnswerBark, Action == CardStopIt, Cards[0].BarkId, NULL, &Reply) != ERROR_SUCCESS)
            {
                /* It may work on the second try, and the small x still closes the card */
                Cards[0].bFailed = TRUE;
                InvalidateRect(hwnd, NULL, FALSE);
                return;
            }
            if (Reply.Item.Id)
                NoteEvent(EventLocked, 0, Reply.Item.Name, Reply.Item.Path);
            break;
        }

        case CardAllow:
        case CardRefuse:
        {
            static PAWGUARD_REPLY Reply;
            DWORD dwError = GuardCall(PawGuardSetDriver, Action == CardAllow, Cards[0].DriverId, NULL, &Reply);

            Cards[0].bFailed = dwError != ERROR_SUCCESS;
            Cards[0].idDone = 0;
            if (dwError == ERROR_SUCCESS && Action == CardAllow && Reply.Value)
                Cards[0].idDone = IDS_DRV_CARD_DONE;
            else if (dwError == ERROR_SUCCESS && Action == CardRefuse && (Cards[0].Done & PAWGUARD_EARLY))
                Cards[0].idDone = Reply.Value == 2 ? IDS_DRV_CARD_STAYS : IDS_DRV_CARD_LATER;
            if (Cards[0].bFailed || Cards[0].idDone)
            {
                InvalidateRect(hwnd, NULL, FALSE);
                return;
            }
            break;
        }

        case CardWakeUp:
            if (!WakeGuard())
            {
                Cards[0].bFailed = TRUE;
                InvalidateRect(hwnd, NULL, FALSE);
                return;
            }
            if (Cards[0].idGone == IDS_GONE_OFTEN)
                OpenGuardWindow(TRUE);
            break;

        case CardClose:
            break;
    }
    CloseCard(hwnd);
}

/* Asks the firewall and the scanner what is new */
static
BOOL
Listen(VOID)
{
    static PAWGUARD_REPLY Reply;
    PAWFW_QUESTION Question;
    WCHAR szPath[PAWFW_MAX_PATH];
    CARD Card;

    while (FirewallCall(IOCTL_PAWFW_NEXT_QUESTION, NULL, 0, &Question, sizeof(Question)))
    {
        /* Ordinary programs get a quiet line in the window. The visitor stays outside anyway. */
        NoteEvent(EventVisitor, 0, NULL, Question.Program);
        ZeroMemory(&Card, sizeof(Card));
        FriendlyPath(Question.Program, szPath, _countof(szPath));
        Card.idWhy = WhyOdd(szPath);
        if (Card.idWhy)
        {
            StringCchCopyW(Card.Path, _countof(Card.Path), Question.Program);
            AddCard(&Card);
        }
    }
    if (GetLastError() == ERROR_ACCESS_DENIED)
        return FALSE;       /* not an administrator, nothing to do here */

    while ((dwGuardError = GuardCall(PawGuardNextAlert, 0, 0, NULL, &Reply)) == ERROR_SUCCESS)
    {
        BOOL bLocked = Reply.Item.Done == PAWGUARD_DONE_LOCKED;

        NoteEvent(bLocked ? EventLocked : EventStopped, 0, Reply.Item.Name, Reply.Item.Path);
        ZeroMemory(&Card, sizeof(Card));
        Card.Level = Reply.Item.Level;
        Card.Done = Reply.Item.Done;
        StringCchCopyW(Card.Name, _countof(Card.Name), Reply.Item.Name);
        StringCchCopyW(Card.Path, _countof(Card.Path), Reply.Item.Path);
        AddCard(&Card);
    }

    while (GuardCall(PawGuardNextBark, 0, 0, NULL, &Reply) == ERROR_SUCCESS)
    {
        BOOL bTool = Reply.Item.Level == PAWGUARD_BARK_DOCUMENT || Reply.Item.Level == PAWGUARD_BARK_HABIT;

        if (Reply.Item.Level < PAWGUARD_BARK_DISGUISE || Reply.Item.Level > PAWGUARD_BARK_SCRAMBLE)
            continue;
        NoteEvent(Reply.Item.Level == PAWGUARD_BARK_SCRAMBLE ? EventHeld : EventBark, Reply.Item.Level, Reply.Item.Name, bTool ? Reply.Item.Name : Reply.Item.Path);
        ZeroMemory(&Card, sizeof(Card));
        Card.Bark = Reply.Item.Level;
        Card.BarkId = Reply.Item.Id;
        Card.Done = Reply.Item.Done;
        StringCchCopyW(Card.Name, _countof(Card.Name), Reply.Item.Name);
        StringCchCopyW(Card.Path, _countof(Card.Path), Reply.Item.Path);
        AddCard(&Card);
    }

    while (GuardCall(PawGuardNextDriver, 0, 0, NULL, &Reply) == ERROR_SUCCESS)
    {
        NoteEvent(EventDriver, 0, NULL, Reply.Item.Path);
        ZeroMemory(&Card, sizeof(Card));
        Card.DriverId = Reply.Item.Id;
        Card.bMisused = Reply.Item.Name[0] != 0;
        Card.Done = Reply.Item.Done;
        StringCchCopyW(Card.Path, _countof(Card.Path), Reply.Item.Path);
        AboutFile(Card.Path, L"CompanyName", Card.Name, _countof(Card.Name));
        AddCard(&Card);
    }
    return TRUE;
}

static
LRESULT
CALLBACK
CardWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    POINT pt;
    int i, New = -1;

    switch (uMsg)
    {
        case WM_CREATE:
            SetTimer(hwnd, TIMER_LISTEN, 1000, NULL);
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_LISTEN)
            {
                if (!Listen())
                {
                    DestroyWindow(hwnd);
                }
                else
                {
                    WatchGuard(hwnd);
                    ShowNextCard(hwnd);
                }
            }
            else if (wParam == TIMER_SLIDE)
            {
                /* Fast at first, then slower */
                SlideStep--;
                SetWindowPos(hwnd, NULL, rcFinal.left + (CARD_CX + CARD_GAP) * SlideStep * SlideStep / 144, rcFinal.top,
                             0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                if (SlideStep <= 0)
                {
                    KillTimer(hwnd, TIMER_SLIDE);
                    dwArrived = GetTickCount();
                    if (IsCaught(&Cards[0]))
                        SetTimer(hwnd, TIMER_MOVIE, MOVIE_FRAME_MS, NULL);
                }
            }
            else if (wParam == TIMER_MOVIE)
            {
                /* Light runs over the shield, once */
                RECT rc = { CARD_PAD - 2, CARD_PAD - 2, CARD_PAD + 46, CARD_PAD + 46 };

                if (MovieFrame(dwArrived) >= MOVIE_FRAMES - 1)
                    KillTimer(hwnd, TIMER_MOVIE);
                InvalidateRect(hwnd, &rc, FALSE);
            }
            else if (wParam == TIMER_AWAY && Hot < 0)
            {
                CloseCard(hwnd);
            }
            return 0;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            PaintCard(hwnd);
            return 0;

        case WM_MOUSEMOVE:
        case WM_LBUTTONUP:
            pt.x = (short)LOWORD(lParam);
            pt.y = (short)HIWORD(lParam);
            for (i = 0; i < SpotCount; i++)
            {
                if (PtInRect(&Spots[i].rc, pt))
                    New = i;
            }
            if (uMsg == WM_LBUTTONUP)
            {
                if (New >= 0)
                    CardPressed(hwnd, Spots[New].Action);
            }
            else if (New != Hot)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hwnd, 0 };

                TrackMouseEvent(&Track);
                Hot = New;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_MOUSELEAVE:
            Hot = -1;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_DESTROY:
            CanvasDelete(&Behind);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* Started at logon: rundll32 guard.cpl,GuardWatch */
VOID
CALLBACK
GuardWatchW(HWND hwndParent, HINSTANCE hInst, LPWSTR pszCmdLine, int nCmdShow)
{
    WNDCLASSW wc;
    HANDLE hMutex;
    HWND hwnd;
    MSG msg;

    /* One per desktop is enough */
    hMutex = CreateMutexW(NULL, FALSE, L"Local\\PawGuardWatch");
    if (hMutex && GetLastError() != ERROR_ALREADY_EXISTS)
    {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc = CardWndProc;
        wc.hInstance = hApplet;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = L"PawGuardCard";
        RegisterClassW(&wc);

        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName,
                               Words(IDS_CPLNAME, NULL, NULL), WS_POPUP, 0, 0, CARD_CX, 100, NULL, NULL, hApplet, NULL);
        if (hwnd)
            WatchSticks();
        while (hwnd && GetMessageW(&msg, NULL, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (hMutex)
        CloseHandle(hMutex);
}

/* rundll32 guard.cpl,GuardWindow [check] */
VOID
CALLBACK
GuardWindowW(HWND hwndParent, HINSTANCE hInst, LPWSTR pszCmdLine, int nCmdShow)
{
    ShowGuardWindow(NULL, pszCmdLine && !_wcsicmp(pszCmdLine, L"check"), NULL, NULL);
}

/* The path out of a command line, with or without quotation marks */
static
BOOL
PathFrom(LPWSTR pszCmdLine, PWSTR szPath, SIZE_T cchPath)
{
    PWSTR End;

    if (!pszCmdLine)
        return FALSE;
    while (*pszCmdLine == L' ')
        pszCmdLine++;
    if (*pszCmdLine == L'"')
        pszCmdLine++;
    if (FAILED(StringCchCopyW(szPath, cchPath, pszCmdLine)))
        return FALSE;
    End = szPath + wcslen(szPath);
    while (End > szPath && (End[-1] == L'"' || End[-1] == L' '))
        *--End = 0;
    return szPath[0] != 0;
}

/* rundll32 guard.cpl,GuardCloud "C:\a file.exe" */
VOID
WINAPI
GuardCloudW(HWND hwndParent, HINSTANCE hInst, LPWSTR pszCmdLine, int nCmdShow)
{
    WCHAR szPath[PAWGUARD_MAX_PATH];

    if (PathFrom(pszCmdLine, szPath, _countof(szPath)))
        ShowGuardWindow(NULL, FALSE, szPath, NULL);
}

/* rundll32 guard.cpl,GuardSend "C:\a driver.sys" */
VOID
WINAPI
GuardSendW(HWND hwndParent, HINSTANCE hInst, LPWSTR pszCmdLine, int nCmdShow)
{
    WCHAR szPath[PAWGUARD_MAX_PATH];

    if (SendEnabled() && PathFrom(pszCmdLine, szPath, _countof(szPath)))
        ShowGuardWindow(NULL, FALSE, NULL, szPath);
}
