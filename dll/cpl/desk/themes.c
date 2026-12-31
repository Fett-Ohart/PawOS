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

static VOID
ChooseItem(HWND hwndList, PTHEMES_PAGE pPage, INT iItem)
{
    pPage->bFilling = TRUE;
    pPage->iChosen = iItem;
    ListView_SetItemState(hwndList, iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(hwndList, iItem, FALSE);
    pPage->bFilling = FALSE;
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
        ApplyScheme(&Scheme, &Selection);
        g_GlobalData.desktop_color = Scheme.crColor[COLOR_DESKTOP];
        g_GlobalData.ThemeSerial++;
        pPage->iActive = pPage->iChosen;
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
            ChooseItem(hwndList, pPage, pPage->iChosen);
            return TRUE;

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
                    InvalidateRect(hwndList, NULL, TRUE);
                    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                    break;
                }

                case PSN_APPLY:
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
