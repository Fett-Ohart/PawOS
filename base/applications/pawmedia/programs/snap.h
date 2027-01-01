/*
 * PROJECT:     Pawparazzi, PawOS's screenshots and recordings
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the windows of Pawparazzi share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <string>
#include <vector>
#include "ui.h"

#define SNAP_CLASS  L"PawSnap"
#define SNAP_KEY    L"Software\\Rune Paw\\PawOS\\Pawparazzi"

#define WM_PICKED       (WM_APP + 30)   /* wParam: TRUE, or FALSE if the user thought better of it */
#define WM_CLOSED_DRAW  (WM_APP + 31)   /* a picture's window has gone */

extern HWND g_hwnd;                     /* the main window, which lives on when it is hidden */

std::wstring Str(UINT id);
std::wstring Format(UINT id, LPCWSTR value);

enum SnapIcon { SNAP_NONE, SNAP_SCREEN, SNAP_WINDOW, SNAP_PART, SNAP_ARROW, SNAP_BOX, SNAP_PEN, SNAP_MARKER, SNAP_TEXT, SNAP_NUMBER,
                SNAP_HIDE, SNAP_CROP, SNAP_UNDO, SNAP_DOT, SNAP_STOP, SNAP_COLOR };
enum ItemKind { ITEM_TILE, ITEM_SWITCH, ITEM_CHOICE, ITEM_BUTTON, ITEM_DO, ITEM_DANGER, ITEM_LINK, ITEM_COLOR };

struct CItem
{
    INT Id;
    ItemKind Kind;
    RECT rc;
    std::wstring Text;
    SnapIcon Icon;
    BOOL On;
    COLORREF Color;
};

/* A window that draws itself: the canvas, and the things on it that can be pressed with the mouse or the keyboard */
struct CPanel
{
    HWND hwnd = NULL;
    CCanvas c;
    COLORREF Heading = 0, Danger = 0;
    std::vector<CItem> Items;
    INT Hot = 0, Down = 0, Focus = 0;
    BOOL Keys = FALSE;                  /* show where the keyboard is */

    void ReadColors();
    void Add(INT id, ItemKind kind, RECT rc, std::wstring text, BOOL on = FALSE, SnapIcon icon = SNAP_NONE, COLORREF color = 0);
    void DrawHeading(const RECT &rc, UINT text);
    void DrawItems();
    INT At(LPARAM lParam) const;
    /* TRUE: dealt with. *pressed gets the id of what was pressed, or 0 */
    BOOL Handle(UINT message, WPARAM wParam, LPARAM lParam, INT *pressed);
};

void DrawSnapIcon(CCanvas &c, SnapIcon icon, float x, float y, float s, COLORREF cr);

/***** pick.cpp: choosing a window or a part of the screen *****/

enum What { WHAT_SCREEN, WHAT_WINDOW, WHAT_PART };

struct CPicked
{
    RECT Area;          /* on the screen */
    HWND Window;        /* NULL: a part */
};
extern CPicked g_Picked;

void Pick_Start(What what);             /* sends WM_PICKED to the main window */
HBITMAP GrabScreen(const RECT &area, BOOL pointer);

/***** draw_on.cpp: a picture to draw on *****/

/* The picture belongs to the window from here on. path: where it is saved */
BOOL Draw_Open(HBITMAP hbm, LPCWSTR path);
BOOL Draw_OpenFile(LPCWSTR path);
INT Draw_Count();
BOOL SavePicture(HBITMAP hbm, LPCWSTR path);
BOOL CopyPicture(HWND hwnd, HBITMAP hbm);
