/*
 * PROJECT:     PawOS Shell
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Moving wallpaper behind the desktop icons
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define WM_SPAWN_WORKER 0x052C /* what wallpaper programs send to Progman */

class CLiveDesktop
{
    HWND m_hwndProgman = NULL;
    HWND m_hwndView = NULL;
    HWND m_hwndList = NULL;
    HWND m_hwndIcons = NULL;        /* the WorkerW that holds the icons */
    HWND m_hwndBack = NULL;         /* the WorkerW behind it, for wallpaper programs */
    BOOL m_Live = FALSE;
    BOOL m_Placing = FALSE;
    BOOL m_ListShown = FALSE;

    /* The icons drawn once on black and once on white: that tells how much of the picture behind shows through */
    INT m_cx = 0, m_cy = 0;
    HDC m_hdcBlack = NULL, m_hdcWhite = NULL, m_hdcFrame = NULL;
    HBITMAP m_hbmBlack = NULL, m_hbmWhite = NULL, m_hbmFrame = NULL;
    DWORD *m_Black = NULL, *m_White = NULL, *m_Frame = NULL;
    INT m_cTilesX = 0, m_cTilesY = 0;
    BYTE *m_Tiles = NULL;           /* 1: an icon or a letter touches this square */
    RECT *m_Rects = NULL;           /* the same as rectangles */
    INT m_cRects = 0;
    HRGN m_hrgn = NULL;             /* the same as a region, with the windows inside the list */

    static LRESULT CALLBACK IconsProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK BackProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ListProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR ref);

    BOOL HasWallpaperWindow();
    void Check();
    void Begin();
    void End();
    BOOL MakeLayers();
    void FreeLayers();
    void DrawIcons(const RECT *prc);
    void UpdateRegion();
    void Blend(const RECT *prcOnly);

public:
    ~CLiveDesktop();
    void Attach(HWND hwndProgman, HWND hwndView);
    void Spawn();
    void Resize(const RECT &rc);
    void StartOurs();
};
