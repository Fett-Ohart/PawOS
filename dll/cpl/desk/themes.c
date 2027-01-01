/*
 * PROJECT:     PawOS Display Control Panel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Themes property page: a picture of every look, one click picks it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "desk.h"
#include <shlwapi.h>
#include <pawui.h>

#define COLUMNS 3

/* The look that haunts this page: it picks itself every time the page opens (Fett's joke, 2026-12-31).
 * Nothing happens unless somebody presses Apply; OK and Cancel leave everything as it was. */
#define GHOST       L"seaglass"
#define WM_SHOWCHOSEN   (WM_APP + 1)
#define GHOST_KEY   L"Software\\PawOS\\Themes"
#define GHOST_VALUE L"LookBefore" /* the look to go back to, while the ghost has the desktop */

typedef struct _THEMES_PAGE
{
    PAWUI Ui;
    PTHEME pThemes;
    PTHEME *Items;          /* in the order they are shown */
    HBITMAP *Pictures;      /* drawn when they are first seen */
    INT cItems;
    INT iActive;            /* the look PawOS wears now */
    INT iChosen;
    SIZE Picture;
    INT Label;              /* height of the name below a picture */
    ULONG_PTR Token;
    BOOL bFilling;
    BOOL bGhost;            /* the ghost chose, not the person */
    HWND hwndBack;
} THEMES_PAGE, *PTHEMES_PAGE;

/* Our own looks come first, the plain old one last */
static INT
ThemeRank(PTHEME pTheme)
{
    if (!pTheme->ThemeFileName)
        return 1000;
    return PawThemeIndex(pTheme->ThemeFileName);
}

static VOID
FillPage(HWND hwndList, PTHEMES_PAGE pPage)
{
    THEME_SELECTION Active;
    PTHEME pTheme;
    INT i, j;
    LVITEMW Item;

    pPage->bFilling = TRUE;

    for (pTheme = pPage->pThemes; pTheme; pTheme = pTheme->NextTheme)
        pPage->cItems++;

    pPage->Items = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, pPage->cItems * sizeof(PTHEME));
    pPage->Pictures = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, pPage->cItems * sizeof(HBITMAP));
    if (!pPage->Items || !pPage->Pictures)
    {
        pPage->cItems = 0;
        return;
    }

    for (pTheme = pPage->pThemes, i = 0; pTheme; pTheme = pTheme->NextTheme, i++)
    {
        for (j = i; j > 0 && ThemeRank(pPage->Items[j - 1]) > ThemeRank(pTheme); j--)
            pPage->Items[j] = pPage->Items[j - 1];
        pPage->Items[j] = pTheme;
    }

    for (i = 0; i < pPage->cItems; i++)
    {
        ZeroMemory(&Item, sizeof(Item));
        Item.mask = LVIF_TEXT;
        Item.iItem = i;
        Item.pszText = pPage->Items[i]->DisplayName;
        ListView_InsertItem(hwndList, &Item);
    }

    pPage->iActive = pPage->cItems - 1;
    if (GetActiveTheme(pPage->pThemes, &Active) && Active.ThemeActive)
    {
        for (i = 0; i < pPage->cItems; i++)
        {
            if (pPage->Items[i] == Active.Theme)
                pPage->iActive = i;
        }
    }
    pPage->iChosen = pPage->iActive;
    pPage->bFilling = FALSE;
}

/* The list scrolls only as far as the item it would draw itself; ours are higher */
static VOID
ShowItem(HWND hwndList, PTHEMES_PAGE pPage, INT iItem)
{
    INT Ring = PawUi_Scale(&pPage->Ui, 3), Bottom;
    RECT rc, rcClient;

    rc.left = LVIR_BOUNDS;
    if (!SendMessageW(hwndList, LVM_GETITEMRECT, iItem, (LPARAM)&rc))
        return;
    GetClientRect(hwndList, &rcClient);
    Bottom = rc.top + pPage->Picture.cy + 3 * Ring + pPage->Label;
    if (Bottom > rcClient.bottom)
        ListView_Scroll(hwndList, 0, Bottom - rcClient.bottom);
    else if (rc.top < 0)
        ListView_Scroll(hwndList, 0, rc.top);
}

static VOID
ChooseItem(HWND hwndList, PTHEMES_PAGE pPage, INT iItem)
{
    pPage->bFilling = TRUE;
    pPage->iChosen = iItem;
    ListView_SetItemState(hwndList, iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    pPage->bFilling = FALSE;
    ShowItem(hwndList, pPage, iItem);
}

static VOID
ArrangePage(HWND hwndList, PTHEMES_PAGE pPage)
{
    RECT rc;
    TEXTMETRICW tm;
    HDC hdc;
    HFONT hOld;
    INT i, cx, Gap = PawUi_Scale(&pPage->Ui, 10);

    hdc = GetDC(hwndList);
    hOld = SelectObject(hdc, pPage->Ui.Bold);
    GetTextMetricsW(hdc, &tm);
    SelectObject(hdc, hOld);
    ReleaseDC(hwndList, hdc);
    pPage->Label = tm.tmHeight + PawUi_Scale(&pPage->Ui, 4);

    GetWindowRect(hwndList, &rc);
    cx = (rc.right - rc.left - GetSystemMetrics(SM_CXVSCROLL) - 4) / COLUMNS;
    pPage->Picture.cx = cx - Gap;
    pPage->Picture.cy = pPage->Picture.cx * 5 / 8;

    ListView_SetIconSpacing(hwndList, cx, pPage->Picture.cy + pPage->Label + Gap);
    for (i = 0; i < pPage->cItems; i++)
    {
        ListView_SetItemPosition(hwndList, i, i % COLUMNS * cx + Gap / 2,
                                 i / COLUMNS * (pPage->Picture.cy + pPage->Label + Gap) + Gap / 2);
    }
}

/* For a look that brings no picture: its colors, as a small desktop with a window */
static VOID
SketchTheme(PTHEMES_PAGE pPage, HDC hdc, PTHEME pTheme, INT cx, INT cy)
{
    COLOR_SCHEME Scheme;
    THEME_SELECTION Selection;
    HBRUSH hbr;
    RECT rc;
    BOOL bLoaded;

    LoadCurrentScheme(&Scheme);
    if (pTheme->ThemeFileName)
    {
        bLoaded = FindOrAppendTheme(pPage->pThemes, pTheme->ThemeFileName, NULL, NULL, &Selection) &&
                  LoadSchemeFromTheme(&Scheme, &Selection);
    }
    else
    {
        bLoaded = GetActiveClassicTheme(pPage->pThemes, &Selection) &&
                  LoadSchemeFromReg(&Scheme, &Selection);
    }

#define PAINT(Color, l, t, r, b) \
    SetRect(&rc, cx * (l) / 100, cy * (t) / 100, cx * (r) / 100, cy * (b) / 100); \
    hbr = CreateSolidBrush(bLoaded ? Scheme.crColor[Color] : GetSysColor(Color)); \
    FillRect(hdc, &rc, hbr); \
    DeleteObject(hbr);

    PAINT(COLOR_DESKTOP, 0, 0, 100, 100);
    PAINT(COLOR_BTNSHADOW, 24, 16, 77, 73);
    PAINT(COLOR_WINDOW, 25, 17, 76, 72);
    PAINT(COLOR_ACTIVECAPTION, 25, 17, 76, 28);
    PAINT(COLOR_BTNFACE, 0, 89, 100, 100);
    PAINT(COLOR_HIGHLIGHT, 2, 91, 15, 98);
#undef PAINT
}

static HBITMAP
MakePicture(PTHEMES_PAGE pPage, PTHEME pTheme)
{
    WCHAR szFile[MAX_PATH];
    GpImage *Image = NULL;
    GpGraphics *Graphics = NULL;
    BITMAPINFO bmi;
    HBITMAP hbm, hbmOld;
    HDC hdc;
    PVOID Bits;
    BOOL bDone = FALSE;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = pPage->Picture.cx;
    bmi.bmiHeader.biHeight = -pPage->Picture.cy;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &Bits, NULL, 0);
    if (!hbm)
        return NULL;

    hdc = CreateCompatibleDC(NULL);
    hbmOld = SelectObject(hdc, hbm);

    if (pTheme->ThemeFileName && pPage->Token &&
        SUCCEEDED(StringCchCopyW(szFile, _countof(szFile), pTheme->ThemeFileName)) &&
        PathRemoveFileSpecW(szFile) && PathAppendW(szFile, L"preview.jpg") &&
        GdipLoadImageFromFile(szFile, &Image) == Ok && Image)
    {
        if (GdipCreateFromHDC(hdc, &Graphics) == Ok)
        {
            GdipSetInterpolationMode(Graphics, InterpolationModeHighQualityBicubic);
            GdipSetPixelOffsetMode(Graphics, PixelOffsetModeHalf);
            bDone = GdipDrawImageRectI(Graphics, Image, 0, 0, pPage->Picture.cx, pPage->Picture.cy) == Ok;
            GdipDeleteGraphics(Graphics);
        }
        GdipDisposeImage(Image);
    }
    if (!bDone)
        SketchTheme(pPage, hdc, pTheme, pPage->Picture.cx, pPage->Picture.cy);

    GdiFlush();
    SelectObject(hdc, hbmOld);
    DeleteDC(hdc);
    return hbm;
}

static VOID
DropPictures(PTHEMES_PAGE pPage)
{
    INT i;

    for (i = 0; i < pPage->cItems; i++)
    {
        if (pPage->Pictures[i])
            DeleteObject(pPage->Pictures[i]);
        pPage->Pictures[i] = NULL;
    }
}

/* The look whose picture or name is at a point. The list itself knows no big pictures */
static INT
LookAt(HWND hwndList, PTHEMES_PAGE pPage, POINT pt)
{
    INT i, Ring = PawUi_Scale(&pPage->Ui, 3);
    RECT rc;

    for (i = 0; i < pPage->cItems; i++)
    {
        rc.left = LVIR_BOUNDS;
        if (!SendMessageW(hwndList, LVM_GETITEMRECT, i, (LPARAM)&rc))
            continue;
        rc.right = rc.left + pPage->Picture.cx + 2 * Ring;
        rc.bottom = rc.top + pPage->Picture.cy + 2 * Ring + pPage->Label;
        if (PtInRect(&rc, pt))
            return i;
    }
    return -1;
}

static VOID
DrawLook(HWND hwndList, PTHEMES_PAGE pPage, HDC hdc, INT iItem)
{
    PAWUI *Ui = &pPage->Ui;
    RECT rc, rcRing;
    HDC hdcMem;
    HBITMAP hbmOld;
    BOOL bChosen = iItem == pPage->iChosen;
    INT i, Ring = PawUi_Scale(Ui, 3);

    rc.left = LVIR_BOUNDS;
    if (iItem < 0 || iItem >= pPage->cItems || !SendMessageW(hwndList, LVM_GETITEMRECT, iItem, (LPARAM)&rc))
        return;

    if (!pPage->Pictures[iItem])
        pPage->Pictures[iItem] = MakePicture(pPage, pPage->Items[iItem]);

    /* Room for the ring on every side */
    OffsetRect(&rc, Ring, Ring);
    rc.right = rc.left + pPage->Picture.cx;
    rc.bottom = rc.top + pPage->Picture.cy;
    hdcMem = CreateCompatibleDC(hdc);
    hbmOld = SelectObject(hdcMem, pPage->Pictures[iItem]);
    BitBlt(hdc, rc.left, rc.top, pPage->Picture.cx, pPage->Picture.cy, hdcMem, 0, 0, SRCCOPY);
    SelectObject(hdcMem, hbmOld);
    DeleteDC(hdcMem);

    if (bChosen)
    {
        rcRing = rc;
        for (i = 0; i < Ring; i++)
        {
            InflateRect(&rcRing, 1, 1);
            PawUi_RoundRect(hdc, &rcRing, PawUi_Scale(Ui, 2) + i, 0, 0, 0, Ui->Accent, 256);
        }
    }

    rc.top = rc.bottom + Ring;
    rc.bottom = rc.top + pPage->Label;
    PawUi_Text(Ui, hdc, bChosen ? Ui->Bold : Ui->Font, bChosen ? Ui->Accent : Ui->Text,
               pPage->Items[iItem]->DisplayName, &rc,
               DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
}

static BOOL
IsGhost(PTHEMES_PAGE pPage, INT iItem)
{
    PCWSTR pszFile = iItem < pPage->cItems ? pPage->Items[iItem]->ThemeFileName : NULL;

    return pszFile && StrCmpNIW(PathFindFileNameW(pszFile), GHOST L".", _countof(GHOST)) == 0;
}

/* The look to go back to: the plain old one has no file and is kept as an empty text */
static INT
LookBefore(PTHEMES_PAGE pPage)
{
    WCHAR szFile[MAX_PATH];
    DWORD cb = sizeof(szFile);
    INT i;

    if (!IsGhost(pPage, pPage->iActive) ||
        SHGetValueW(HKEY_CURRENT_USER, GHOST_KEY, GHOST_VALUE, NULL, szFile, &cb) != ERROR_SUCCESS)
    {
        return -1;
    }
    for (i = 0; i < pPage->cItems; i++)
    {
        PCWSTR pszFile = pPage->Items[i]->ThemeFileName;
        if (_wcsicmp(pszFile ? pszFile : L"", szFile) == 0)
            return i;
    }
    return -1;
}

/* One big button below the pictures while there is something to bring back */
static VOID
ShowWayBack(HWND hwndDlg, PTHEMES_PAGE pPage)
{
    HWND hwndList = GetDlgItem(hwndDlg, IDC_THEMES_LIST);
    BOOL bShow = LookBefore(pPage) >= 0;
    WCHAR szText[128];
    RECT rc, rcButton = { 0, 0, 0, 18 };
    INT Gap = PawUi_Scale(&pPage->Ui, 8);

    if (bShow == (pPage->hwndBack != NULL))
        return;

    MapDialogRect(hwndDlg, &rcButton);
    GetWindowRect(hwndList, &rc);
    MapWindowPoints(NULL, hwndDlg, (LPPOINT)&rc, 2);

    if (bShow)
    {
        LoadStringW(hApplet, IDS_THEMES_BACK, szText, _countof(szText));
        rc.bottom -= rcButton.bottom + Gap;
        pPage->hwndBack = CreateWindowExW(0, L"BUTTON", szText, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                          rc.left, rc.bottom + Gap, rc.right - rc.left, rcButton.bottom,
                                          hwndDlg, (HMENU)IDC_THEMES_BACK, hApplet, NULL);
        SendMessageW(pPage->hwndBack, WM_SETFONT, (WPARAM)pPage->Ui.Bold, FALSE);
    }
    else
    {
        rc.bottom += rcButton.bottom + Gap;
        DestroyWindow(pPage->hwndBack);
        pPage->hwndBack = NULL;
    }
    SetWindowPos(hwndList, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowItem(hwndList, pPage, pPage->iChosen);
}

static VOID
ApplyLook(HWND hwndDlg, PTHEMES_PAGE pPage)
{
    HWND hwndSheet = GetParent(hwndDlg);
    BOOL bInFront = GetForegroundWindow() == hwndSheet;
    THEME_SELECTION Selection, Before;
    COLOR_SCHEME Scheme;
    PTHEME pTheme = pPage->Items[pPage->iChosen];
    BOOL bBefore, bOk;

    bBefore = GetActiveTheme(pPage->pThemes, &Before) && Before.ThemeActive && Before.Size;
    LoadCurrentScheme(&Scheme);

    if (pTheme->ThemeFileName)
    {
        /* The letters stay as large as they were */
        bOk = FindOrAppendTheme(pPage->pThemes, pTheme->ThemeFileName, NULL,
                                bBefore ? Before.Size->StyleName : NULL, &Selection) &&
              LoadSchemeFromTheme(&Scheme, &Selection);
    }
    else
    {
        bOk = GetActiveClassicTheme(pPage->pThemes, &Selection) &&
              LoadSchemeFromReg(&Scheme, &Selection);
    }

    if (bOk && ActivateTheme(&Selection))
    {
        if (IsGhost(pPage, pPage->iChosen))
        {
            PCWSTR pszFile = pPage->Items[pPage->iActive]->ThemeFileName;
            if (!pszFile)
                pszFile = L"";
            SHSetValueW(HKEY_CURRENT_USER, GHOST_KEY, GHOST_VALUE, REG_SZ, pszFile, (lstrlenW(pszFile) + 1) * sizeof(WCHAR));
        }
        else
        {
            SHDeleteValueW(HKEY_CURRENT_USER, GHOST_KEY, GHOST_VALUE);
        }
        pPage->bGhost = FALSE;

        ApplyScheme(&Scheme, &Selection);
        g_GlobalData.desktop_color = Scheme.crColor[COLOR_DESKTOP];
        g_GlobalData.ThemeSerial++;
        pPage->iActive = pPage->iChosen;
        ShowWayBack(hwndDlg, pPage);
        LeaveHighContrast();

        /* The colors came one after the other: draw this window once more, with all of them */
        RedrawWindow(hwndSheet, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
        if (bInFront)
            SetForegroundWindow(hwndSheet);
    }
}

INT_PTR CALLBACK
ThemesPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PTHEMES_PAGE pPage = (PTHEMES_PAGE)GetWindowLongPtrW(hwndDlg, DWLP_USER);
    HWND hwndList = GetDlgItem(hwndDlg, IDC_THEMES_LIST);
    struct GdiplusStartupInput Input = { 1, NULL, FALSE, FALSE };
    INT i;

    switch (uMsg)
    {
        case WM_INITDIALOG:
            pPage = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pPage));
            if (!pPage)
                return FALSE;
            SetWindowLongPtrW(hwndDlg, DWLP_USER, (LONG_PTR)pPage);
            if (GdiplusStartup(&pPage->Token, &Input, NULL) != Ok)
                pPage->Token = 0;

            PawUi_Load(&pPage->Ui, hwndDlg);
            pPage->pThemes = LoadThemes();
            ListView_SetBkColor(hwndList, pPage->Ui.Face);
            FillPage(hwndList, pPage);
            ArrangePage(hwndList, pPage);
            ShowWayBack(hwndDlg, pPage);
            for (i = 0; i < pPage->cItems && !IsGhost(pPage, pPage->iActive); i++)
            {
                if (IsGhost(pPage, i))
                {
                    pPage->iChosen = i;
                    pPage->bGhost = TRUE;
                    PostMessageW(GetParent(hwndDlg), PSM_CHANGED, (WPARAM)hwndDlg, 0);
                }
            }
            ChooseItem(hwndList, pPage, pPage->iChosen);
            PostMessageW(hwndDlg, WM_SHOWCHOSEN, 0, 0);
            return TRUE;

        case WM_SHOWCHOSEN:
            /* Only now does the list know how long it is */
            if (pPage)
                ShowItem(hwndList, pPage, pPage->iChosen);
            break;

        case WM_COMMAND:
            if (pPage && LOWORD(wParam) == IDC_THEMES_BACK && (i = LookBefore(pPage)) >= 0)
            {
                ChooseItem(hwndList, pPage, i);
                InvalidateRect(hwndList, NULL, TRUE);
                pPage->bGhost = FALSE;
                ApplyLook(hwndDlg, pPage);
            }
            break;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            if (!pPage)
                break;
            PawUi_Load(&pPage->Ui, hwndDlg);
            ListView_SetBkColor(hwndList, pPage->Ui.Face);
            InvalidateRect(hwndList, NULL, TRUE);
            break;

        case WM_NOTIFY:
        {
            LPNMHDR pnmh = (LPNMHDR)lParam;

            if (!pPage)
                break;

            switch (pnmh->code)
            {
                case NM_CUSTOMDRAW:
                {
                    LPNMLVCUSTOMDRAW pcd = (LPNMLVCUSTOMDRAW)lParam;
                    LRESULT Result = CDRF_DODEFAULT;

                    if (pnmh->idFrom != IDC_THEMES_LIST)
                        break;
                    if (pcd->nmcd.dwDrawStage == CDDS_PREPAINT)
                    {
                        Result = CDRF_NOTIFYITEMDRAW;
                    }
                    else if (pcd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
                    {
                        DrawLook(hwndList, pPage, pcd->nmcd.hdc, (INT)pcd->nmcd.dwItemSpec);
                        Result = CDRF_SKIPDEFAULT;
                    }
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, Result);
                    return TRUE;
                }

                case NM_CLICK:
                case NM_DBLCLK:
                {
                    INT iItem;

                    if (pnmh->idFrom != IDC_THEMES_LIST)
                        break;
                    iItem = LookAt(hwndList, pPage, ((LPNMITEMACTIVATE)lParam)->ptAction);
                    if (iItem >= 0)
                        pPage->bGhost = FALSE; /* now it's the person's own choice */
                    if (iItem >= 0 && iItem != pPage->iChosen)
                    {
                        ListView_SetItemState(hwndList, iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                    }
                    break;
                }

                case LVN_ITEMCHANGED:
                {
                    LPNMLISTVIEW pnmv = (LPNMLISTVIEW)lParam;

                    if (pPage->bFilling || !(pnmv->uChanged & LVIF_STATE) || !(pnmv->uNewState & LVIS_SELECTED) ||
                        (pnmv->uOldState & LVIS_SELECTED) || pnmv->iItem == pPage->iChosen)
                    {
                        break;
                    }
                    pPage->iChosen = pnmv->iItem;
                    pPage->bGhost = FALSE;
                    InvalidateRect(hwndList, NULL, TRUE);
                    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                    break;
                }

                case PSN_APPLY:
                    /* What the ghost chose counts only for somebody who looks at it and presses Apply, not OK */
                    if (pPage->bGhost && (((LPPSHNOTIFY)lParam)->lParam ||
                                          PropSheet_GetCurrentPageHwnd(GetParent(hwndDlg)) != hwndDlg))
                    {
                        SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                        return TRUE;
                    }
                    if (pPage->iChosen != pPage->iActive && pPage->iChosen < pPage->cItems)
                        ApplyLook(hwndDlg, pPage);
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                    return TRUE;
            }
            break;
        }

        case WM_DESTROY:
            if (!pPage)
                break;
            SetWindowLongPtrW(hwndDlg, DWLP_USER, 0);
            if (pPage->Pictures)
                DropPictures(pPage);
            HeapFree(GetProcessHeap(), 0, pPage->Pictures);
            HeapFree(GetProcessHeap(), 0, pPage->Items);
            CleanupThemes(pPage->pThemes);
            if (pPage->Token)
                GdiplusShutdown(pPage->Token);
            PawUi_Free(&pPage->Ui);
            HeapFree(GetProcessHeap(), 0, pPage);
            break;
    }

    return FALSE;
}
