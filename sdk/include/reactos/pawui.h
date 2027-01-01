/*
 * PROJECT:     PawOS shared look
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The colors, letters and shapes of the chosen look, for windows that draw themselves
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The rules behind it, with an example: media/pawos/STYLE.md
 * In CMakeLists.txt: target_link_libraries(yours pawui) and add_importlibs(yours uxtheme gdi32 user32 ...)
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _PAWUI
{
    HWND hWnd;
    INT Dpi;
    BOOL Dark;              /* light letters on a dark window */

    /* Every one of these follows the chosen look. Don't write colors of your own. */
    COLORREF Face;          /* the window itself, one color from edge to edge */
    COLORREF Page;          /* where people type, and long lists */
    COLORREF Text;
    COLORREF Dim;           /* the second line, notes */
    COLORREF Line;          /* thin lines and outlines */
    COLORREF Heading;       /* names of the parts of a window */
    COLORREF Accent;        /* links, numbers, bars */
    COLORREF Pick;          /* the chosen row */
    COLORREF PickText;
    COLORREF Danger;        /* close, delete, stop, an alarm */
    COLORREF DangerText;

    HFONT Font;             /* normal text */
    HFONT Bold;             /* headings, names, buttons */
    HFONT Title;            /* once in a window, at the top */
    HFONT Small;            /* notes, never for anything important */
    HBRUSH FaceBrush;
    HBRUSH PageBrush;
} PAWUI, *PPAWUI;

typedef const PAWUI *PCPAWUI;

/* State, may be combined */
#define PAWUI_HOT       0x1     /* the mouse is on it */
#define PAWUI_PRESSED   0x2
#define PAWUI_DISABLED  0x4
#define PAWUI_CHOSEN    0x8     /* the selected row, a switch that is on */
#define PAWUI_FOCUS     0x10    /* the keyboard is on it */

/* Kinds of buttons */
#define PAWUI_PLAIN     0       /* outline only */
#define PAWUI_DO        1       /* the one main button of a window */
#define PAWUI_DANGER    2       /* close, delete, stop */

/* Zero the struct before the first call. Call again after WM_THEMECHANGED, WM_SYSCOLORCHANGE and
 * WM_SETTINGCHANGE, then redraw: that's all it takes to follow the look and the size of the letters. */
void PawUi_Load(PPAWUI Ui, HWND hWnd);
void PawUi_Free(PPAWUI Ui);

/* Pixels for a size that was planned for 96 dpi and normal letters; grows with Large letters too */
INT PawUi_Scale(PCPAWUI Ui, INT Size);

COLORREF PawUi_Mix(COLORREF From, COLORREF To, INT Amount);     /* 0 = From, 256 = To */
COLORREF PawUi_ReadableOn(COLORREF Back);                       /* near black or white */

/* The answer to WM_CTLCOLORDLG, WM_CTLCOLORSTATIC and WM_CTLCOLORBTN: no box behind any text */
HBRUSH PawUi_CtlColor(PCPAWUI Ui, HDC hdc);

/* Smooth shapes. Alpha from 0 to 256, 0 leaves the fill or the edge out. */
void PawUi_RoundRect(HDC hdc, const RECT *Rect, INT Radius, COLORREF Top, COLORREF Bottom, INT Alpha,
                     COLORREF Edge, INT EdgeAlpha);

/* Without a box behind it. Flags are those of DrawText; one line, in the middle of the height, if 0. */
void PawUi_Text(PCPAWUI Ui, HDC hdc, HFONT hFont, COLORREF Color, PCWSTR Text, const RECT *Rect, UINT Flags);

/* What parts of a window have instead of a box around them: a name and a line that fades out */
void PawUi_Heading(PCPAWUI Ui, HDC hdc, const RECT *Rect, PCWSTR Text);

/* Behind an entry in a list or a side bar. Draws nothing at all unless it is hot or chosen. */
void PawUi_Row(PCPAWUI Ui, HDC hdc, const RECT *Rect, UINT State);
COLORREF PawUi_RowText(PCPAWUI Ui, UINT State);

void PawUi_Button(PCPAWUI Ui, HDC hdc, const RECT *Rect, PCWSTR Text, UINT Kind, UINT State);
/* The same for a button with BS_OWNERDRAW: call it from WM_DRAWITEM */
void PawUi_DrawItemButton(PCPAWUI Ui, const DRAWITEMSTRUCT *Item, UINT Kind);

/* An on/off switch, 36 x 20 is a good size */
void PawUi_Switch(PCPAWUI Ui, HDC hdc, const RECT *Rect, UINT State);

/* A thin bar that is filled to Permille / 1000. Color: Ui->Accent, or Ui->Danger for "almost full". */
void PawUi_Bar(PCPAWUI Ui, HDC hdc, const RECT *Rect, INT Permille, COLORREF Color);

/*
 * The picture somebody chose for their account (needs advapi32), NULL if they have none. The path without
 * a name is the folder with everybody's pictures.
 */
HBITMAP PawUi_UserPicture(PCWSTR User);
BOOL PawUi_UserPicturePath(PCWSTR User, PWSTR Path, INT Count);

#ifdef __cplusplus
}
#endif
