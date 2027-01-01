/*
 * PROJECT:     Paw Guard window
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of the window share
 */

#pragma once

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <wingdi.h>
#include <winuser.h>
#include <winioctl.h>
#include <shellapi.h>
#include <cpl.h>
#include <strsafe.h>

#include <drivers/pawfw/pawfw.h>
#include <drivers/pawguard/pawguard.h>

#include "resource.h"
#include "../../../base/services/pawguard/odd.h"

extern HINSTANCE hApplet;

/* draw.c *********************************************************************/

typedef struct _CANVAS
{
    HDC hdc;
    HBITMAP hBitmap;
    HGDIOBJ hOldBitmap;
    PDWORD Bits;        /* 0x00RRGGBB, top row first */
    int cx, cy;
} CANVAS, *PCANVAS;

typedef enum _FONT
{
    FontText,
    FontBold,
    FontHead,
    FontTitle,
    FontCount
} FONT;

#define COLOR_WHITE     0xFFFFFF
#define COLOR_SOFT      0xD9CEF6
#define COLOR_TEAL      0x8FFCF0
#define COLOR_PINK      0xFF9CCD
#define COLOR_AMBER     0xFFD36B
#define COLOR_DARK      0x07222E

BOOL CanvasCreate(PCANVAS Canvas, HDC hdcLike, int cx, int cy);
VOID CanvasDelete(PCANVAS Canvas);
/* The window's glass: the wallpaper behind it, blurred and dark. It starts in the color where the
   title bar ends, so that both look like one piece. Give the window's place on the screen. */
VOID DrawBackground(PCANVAS Canvas, HDC hdcLike, int xScreen, int yScreen);
/* The wallpaper or the place has changed */
VOID ForgetBackground(VOID);
/* A thin line that fades away to the right */
VOID DrawFadeLine(PCANVAS Canvas, int x, int y, int cx, DWORD Color);
/* Mixes that glass over what is in the canvas already, 0..255 */
VOID DrawGlass(PCANVAS Canvas, int Strength);
VOID BlurCanvas(PCANVAS Canvas, int Radius);
/* A rounded box, from the top color to the bottom one. Alpha 0..255. */
VOID DrawBox(PCANVAS Canvas, const RECT *rc, int Radius, DWORD Top, DWORD Bottom, int Alpha);
VOID DrawFrame(PCANVAS Canvas, const RECT *rc, int Radius, DWORD Color, int Alpha);
VOID DrawPicture(PCANVAS Canvas, int x, int y, UINT idPicture, int cxFit);

/* Moving pictures play once and never in a loop */
#define MOVIE_FRAMES    24
#define MOVIE_FRAME_MS  50
VOID DrawMovie(PCANVAS Canvas, int x, int y, UINT idPicture, int cxFit, int Frame);
/* Which frame to show dwStart (GetTickCount) later. The last one if the user has animations turned off. */
int MovieFrame(DWORD dwStart);
/* Returns the height the text needs */
int DrawWords(PCANVAS Canvas, const RECT *rc, PCWSTR Text, FONT Font, DWORD Color, UINT uFormat);
int WordsHeight(HDC hdc, int cx, PCWSTR Text, FONT Font);
int WordsWidth(HDC hdc, PCWSTR Text, FONT Font);

typedef enum _LOOK
{
    LookPlain,          /* outlined */
    LookMain,           /* teal, the one to press */
    LookLink,           /* only words */
    LookSwitchOn,
    LookSwitchOff,
    LookClose,          /* the small x on a card */
} LOOK;

/* Something to press. The window keeps a list of them, made new at every drawing. */
typedef struct _SPOT
{
    RECT rc;
    int Action;
    int Index;
} SPOT, *PSPOT;

HFONT GetFont(FONT Font);

VOID DrawButton(PCANVAS Canvas, const RECT *rc, PCWSTR Text, LOOK Look, BOOL bHot, BOOL bFocus);

/* talk.c *********************************************************************/

BOOL FirewallCall(DWORD dwCode, PVOID pIn, DWORD cbIn, PVOID pOut, DWORD cbOut);
BOOL FirewallDecide(PCWSTR Program, ULONG Action);
/* PAWFW_ALLOW, PAWFW_BLOCK, or PAWFW_FORGET if nobody decided */
ULONG FirewallDecision(PCWSTR Program);
/* Returns a Win32 error, 0 = fine */
DWORD GuardCall(ULONG Command, ULONG Value, ULONGLONG Id, PCWSTR Path, PPAWGUARD_REPLY Reply);

VOID FriendlyPath(PCWSTR NtPath, PWSTR Out, SIZE_T cchOut);
PCWSTR FileName(PCWSTR Path);
/* What a file says about itself, which anybody can write into it. Empty if it says nothing. */
VOID AboutFile(PCWSTR Path, PCWSTR Field, PWSTR Out, SIZE_T cchOut);
/* The text with this number, with %1 and %2 filled in. Good until eight calls later. */
PCWSTR Words(UINT idString, PCWSTR psz1, PCWSTR psz2);

typedef enum _EVENT_KIND
{
    EventVisitor,
    EventLocked,
    EventStopped,
    EventBark,
    EventHeld,                      /* a program that scrambled documents */
    EventDriver,
} EVENT_KIND;

typedef struct _GUARD_EVENT
{
    ULONG Kind;
    ULONG Bark;                     /* PAWGUARD_BARK_ */
    FILETIME Time;
    WCHAR Name[PAWGUARD_MAX_NAME];  /* what a bad file is called */
    WCHAR Path[PAWFW_MAX_PATH];     /* visitors: NT path, else Win32 path */
} GUARD_EVENT, *PGUARD_EVENT;

#define MAX_EVENTS  12

VOID NoteEvent(EVENT_KIND Kind, ULONG Bark, PCWSTR Name, PCWSTR Path);
/* Newest first */
ULONG ReadEvents(PGUARD_EVENT Events, ULONG Max);
/* Takes out what the dog reported */
BOOL ForgetBarks(VOID);

/* Reasons to speak up about a program that has a visitor. 0 = none, else the text for the card. */
UINT WhyOdd(PCWSTR Win32Path);

/* cloud.c ********************************************************************/

typedef enum _CLOUD_ANSWER
{
    CloudSilent,        /* couldn't be asked */
    CloudUnknown,
    CloudDoubt,         /* known, but from a source that isn't quite trusted */
    CloudKnown,         /* a file that others have too. Not a promise that it's harmless. */
    CloudBad,
} CLOUD_ANSWER;

typedef enum _CLOUD_STEP
{
    CloudQuestion,      /* nothing was sent yet */
    CloudAsking,
    CloudAnswered,
    CloudUnreadable,    /* couldn't read the file, so nobody was asked */
} CLOUD_STEP;

typedef struct _CLOUD
{
    volatile CLOUD_STEP Step;
    volatile BOOL bStop;
    HANDLE hThread;
    WCHAR Path[PAWGUARD_MAX_PATH];
    WCHAR Sha1[41], Sha256[65];
    CLOUD_ANSWER Here;              /* our own scanner */
    CLOUD_ANSWER Circl, Cymru;
    WCHAR Product[100];             /* what CIRCL says it belongs to, may be empty */
    int Percent;                    /* of the scanners that Team Cymru asked */
} CLOUD, *PCLOUD;

#define WM_CLOUD    (WM_APP + 2)    /* the answers are there */

/* Asks for Cloud->Path, on a thread of its own */
BOOL StartCloud(HWND hwnd, PCLOUD Cloud);
VOID EndCloud(PCLOUD Cloud);

/* send.c *********************************************************************/

#define MAX_SEND_FILES  64
#define MAX_SENT        4           /* as many as the page shows */

typedef enum _SEND_STEP
{
    SendChoose,
    SendReady,          /* the question: this goes out, is that right? */
    SendBusy,
    SendOver,
} SEND_STEP;

/* In the order of the texts IDS_SEND_IS, and kept in the registry: new ones go to the end */
typedef enum _SEND_STATE
{
    StateSilent,        /* no answer that makes sense */
    StateUnknown,
    StateWaiting,
    StatePerson,        /* the machines are done, a person looks */
    StateChecked,
    StateCrash,         /* not OK, and why */
    StateGuard,
    StateScan,
    StateNoDriver,
    StateRefused,
    StateGone,          /* couldn't be finished */
    StateBusy,
    StateLater,
    StateTooBig,
    StateBad,
    StateUnreadable,    /* never left this PC */
    StateCount
} SEND_STATE;

typedef struct _SEND_FILE
{
    WCHAR Path[MAX_PATH];
    WCHAR Name[MAX_PATH];           /* what it is called in the package */
    ULONGLONG Size;
} SEND_FILE, *PSEND_FILE;

typedef struct _SENT_ITEM
{
    WCHAR Id[65];
    ULONGLONG Time;
    SEND_STATE State;
    WCHAR Label[100];
} SENT_ITEM;

typedef struct _SEND
{
    volatile SEND_STEP Step;
    volatile BOOL bStop;
    volatile LONG Percent;
    HANDLE hThread;
    HWND hLink, hMail;              /* the two fields to type in */
    UINT idProblem;                 /* what is wrong with what was picked or typed, or 0 */
    BOOL bPack;                     /* several files, else one download as it is */
    ULONG Count;
    SEND_FILE Files[MAX_SEND_FILES];
    ULONGLONG Total;
    WCHAR Label[100];               /* only for this PC */
    WCHAR Link[1000];
    WCHAR Mail[200];
    WCHAR Id[65];                   /* SHA-256 of what went out */
    SEND_STATE State;
    ULONG SentCount;
    SENT_ITEM Sent[MAX_SENT];
} SEND, *PSEND;

#define WM_SEND         (WM_APP + 3)    /* it's through, or with wParam 1: there is news about the old ones */
#define WM_FIELDKEY     (WM_APP + 4)    /* Tab, Enter or Esc in a field. lParam: with Shift */

#define SEND_LINK_FIELD { 36, 217, 620, 235 }
#define SEND_MAIL_FIELD { 36, 285, 420, 303 }

/* Is there a server? Else nothing of this may be seen. */
BOOL SendEnabled(VOID);
/* All of these belong to the window's thread, and only SendStart makes anything go out */
BOOL SendPick(PSEND Send, PCWSTR Path);
BOOL SendChooseFile(HWND hwnd, PSEND Send);
VOID SendTakeLink(PSEND Send);
BOOL SendStart(HWND hwnd, PSEND Send);
VOID SendDone(PSEND Send);
VOID EndSend(PSEND Send);
VOID SendLoad(PSEND Send);
VOID SendRefresh(HWND hwnd, PSEND Send);
BOOL SendForget(PSEND Send, ULONG Index);
VOID SendFields(HWND hwnd, PSEND Send, BOOL bPage);
/* The field that can be typed in now, or NULL */
HWND SendField(PSEND Send, BOOL bPage);

/* stick.c ********************************************************************/

/* From now on sticks and drives are looked at when they are plugged in. Doesn't wait. */
VOID WatchSticks(VOID);

/* window.c *******************************************************************/

/* With CloudPath it opens at "Check this file with the cloud", with SendPath at "Send this driver in?" */
VOID ShowGuardWindow(HWND hwndParent, BOOL bCheck, PCWSTR CloudPath, PCWSTR SendPath);

/* card.c *********************************************************************/

/* Starts it in a process of its own */
VOID OpenGuardWindow(BOOL bCheck);
