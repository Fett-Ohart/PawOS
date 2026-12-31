/*
 * PROJECT:     PawOS live wallpaper
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The scenes: PawOS's own wallpapers, brought to life by the processor alone
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include "precomp.h"
#include <algorithm>
#include <vector>

/* A picture with 32 bits per dot, the top line first */
struct CCanvas
{
    DWORD *Bits;
    INT cx, cy;
};

#define TILE 64

/*
 * One scene on one screen. Base is the still wallpaper in the screen's size, Frame what is shown. A scene draws only
 * where something moves: Touch() marks squares, and each new picture starts by putting Base back into the squares of
 * the last one. Only marked squares are copied to the screen.
 */
class CScene
{
public:
    CCanvas Base, Frame;
    INT cTilesX, cTilesY;
    std::vector<BYTE> Now, Before;  /* squares touched in this picture and in the last one */

    virtual ~CScene() {}
    void Attach(const CCanvas &base, const CCanvas &frame, INT cxPicture, INT cyPicture);
    void Draw(double seconds, double step);     /* the time since the start, and since the last picture */
    BOOL IsChanged(INT x, INT y) const { return Now[y * cTilesX + x] || Before[y * cTilesX + x]; }

protected:
    double m_Scale;                 /* size of things: 1 on a screen with 1080 lines */
    double m_Zoom, m_Left, m_Top;   /* where the wallpaper's own dots ended up */

    virtual void Start() {}
    virtual void Move(double seconds, double step) = 0;

    /* a place in the wallpaper, 0 to 1 */
    INT X(double u) const { return (INT)(u * m_cxPicture * m_Zoom + m_Left); }
    INT Y(double v) const { return (INT)(v * m_cyPicture * m_Zoom + m_Top); }
    void Touch(INT left, INT top, INT right, INT bottom);
    void Glow(double x, double y, double radius, DWORD color, double strength, double stretch = 1);
    void Light(INT top, INT bottom, const std::vector<short> &across, const std::vector<short> &down);
    void Sway(INT left, INT top, INT right, INT bottom, double dx, double dy, double bend);

private:
    INT m_cxPicture, m_cyPicture;
};

struct SCENE_INFO
{
    LPCWSTR Id;
    LPCWSTR Picture;                /* in Web\Wallpaper */
    CScene *(*Make)();
};

extern const SCENE_INFO g_Scenes[];
extern const INT g_cScenes;

double Random(double from, double to);
