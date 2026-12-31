/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How other parts of PawOS talk to the kit (base/applications/pawkit)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define PAWKIT_CLASS        L"PawKit"           /* its hidden window */
#define PAWKIT_EXE          L"pawkit.exe"

#define PAWKIT_OPEN_FIND    (WM_APP + 1)        /* opens the search box, or closes it */
#define PAWKIT_OPEN_VOLUME  (WM_APP + 2)        /* the same for the volume of the PC and of each program */

/*
 * Files for a search somewhere else, such as in the Start menu:
 *   PawKit_AskFiles(hwnd, id, text, 5)
 * comes back at once. The answer arrives at hwnd as WM_COPYDATA with dwData = PAWKIT_ANSWER, and lpData is a
 * PAWKITANSWER. Compare Id with the last one you asked for: an answer to an older question can still arrive.
 * The best file comes first. Get names and icons from the paths with SHGetFileInfo.
 */
#define PAWKIT_ASK          0x4B574150
#define PAWKIT_ANSWER       0x41574150
#define PAWKIT_MAX_ANSWER   20

/* WM_COPYDATA: opens the window for renaming many files of one folder. The data is their paths, each with a zero at its
 * end, and one more zero. Returns FALSE when it can't, for instance because they lie in several folders. */
#define PAWKIT_RENAME       0x4E574150

/* WM_COPYDATA: opens a pack, the data is its name with a zero at the end. For a shortcut: pawkit.exe /pack NAME */
#define PAWKIT_PACK         0x4B504150

typedef struct _PAWKITASK
{
    DWORD Id;
    DWORD Max;
    WCHAR Text[128];
} PAWKITASK;

typedef struct _PAWKITANSWER
{
    DWORD Id;
    DWORD Count;            /* how many paths follow */
    DWORD Total;            /* how many files fit in all */
    WCHAR Paths[1];         /* each with a zero at its end */
} PAWKITANSWER;

/* Not SMTO_ABORTIFHUNG: the kernel counts any program that has waited quietly for 20 seconds as hung */
static __inline BOOL PawKit_AskFiles(HWND hwndAnswer, DWORD Id, LPCWSTR Text, DWORD Max)
{
    PAWKITASK Ask;
    COPYDATASTRUCT Data;
    DWORD_PTR Result = 0;
    HWND hwnd = FindWindowW(PAWKIT_CLASS, NULL);
    if (!hwnd)
        return FALSE;
    Ask.Id = Id;
    Ask.Max = Max;
    lstrcpynW(Ask.Text, Text, 128);
    Data.dwData = PAWKIT_ASK;
    Data.cbData = sizeof(Ask);
    Data.lpData = &Ask;
    return SendMessageTimeoutW(hwnd, WM_COPYDATA, (WPARAM)hwndAnswer, (LPARAM)&Data, SMTO_NORMAL, 200, &Result) && Result;
}

/***** the peek window: pawpeek.exe *****/

#define PAWPEEK_CLASS       L"PawPeek"
#define PAWPEEK_EXE         L"pawpeek.exe"      /* pawpeek.exe OWNER PATH, the owner's window as a hex number */

/* pawpeek.exe /smaller: makes smaller copies of pictures. Their paths come through the standard input, as wide letters,
 * each with a zero at its end, and one more zero. */
#define PAWPEEK_SMALLER     L"/smaller"

#define PAWPEEK_SHOW        0x4B455050          /* WM_COPYDATA: wParam is the owner, the data is the path */
#define PAWPEEK_HIDE        (WM_APP + 1)
#define PAWPEEK_SCROLL      (WM_APP + 2)        /* wParam: pages, below zero is up */
#define PAWPEEK_OWNER       (WM_APP + 3)        /* returns the window it is showing something for, or 0 */
