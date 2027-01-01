/*
 * PROJECT:     PawOS live wallpaper
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The scenes: PawOS's own wallpapers, brought to life by the processor alone
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A new scene: a class with Start and Move, a line in g_Scenes at the end, and its name in dll/cpl/desk (live.c and lang/paw.rc).
 */

#include "scenes.h"
#include <emmintrin.h>
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static ULONGLONG s_Seed = 0x5057504157504157ULL;

double Random(double from, double to)
{
    s_Seed ^= s_Seed << 13;
    s_Seed ^= s_Seed >> 7;
    s_Seed ^= s_Seed << 17;
    return from + (to - from) * ((s_Seed >> 11) * (1.0 / 9007199254740992.0));
}

static inline double Smooth(double x)
{
    x = x < 0 ? 0 : x > 1 ? 1 : x;
    return x * x * (3 - 2 * x);
}

/***** shared tools *****/

void CScene::Attach(const CCanvas &base, const CCanvas &frame, INT cxPicture, INT cyPicture)
{
    Base = base;
    Frame = frame;
    m_cxPicture = cxPicture;
    m_cyPicture = cyPicture;
    m_Scale = max(0.5, base.cy / 1080.0);
    m_Zoom = max(base.cx / (double)cxPicture, base.cy / (double)cyPicture);
    m_Left = (base.cx - cxPicture * m_Zoom) / 2;
    m_Top = (base.cy - cyPicture * m_Zoom) / 2;
    cTilesX = (base.cx + TILE - 1) / TILE;
    cTilesY = (base.cy + TILE - 1) / TILE;
    Now.assign(cTilesX * cTilesY, 1);
    Before = Now;
    memcpy(Frame.Bits, Base.Bits, (size_t)Base.cx * Base.cy * 4);
    Start();
}

void CScene::Draw(double seconds, double step)
{
    Before.swap(Now);
    std::fill(Now.begin(), Now.end(), 0);
    for (INT ty = 0; ty < cTilesY; ty++)
    {
        for (INT tx = 0; tx < cTilesX; tx++)
        {
            if (!Before[ty * cTilesX + tx])
                continue;
            INT left = tx * TILE, cb = (min(Base.cx, left + TILE) - left) * 4;
            for (INT y = ty * TILE; y < min(Base.cy, (ty + 1) * TILE); y++)
                memcpy(Frame.Bits + (size_t)y * Base.cx + left, Base.Bits + (size_t)y * Base.cx + left, cb);
        }
    }
    Move(seconds, step);
}

void CScene::Touch(INT left, INT top, INT right, INT bottom)
{
    left = max(left, 0) / TILE;
    top = max(top, 0) / TILE;
    right = min(right, Base.cx);
    bottom = min(bottom, Base.cy);
    for (INT y = top; y * TILE < bottom; y++)
    {
        for (INT x = left; x * TILE < right; x++)
            Now[y * cTilesX + x] = 1;
    }
}

static inline DWORD Mix(DWORD under, DWORD over, INT a)     /* a: 0 to 256 */
{
    DWORD rb = under & 0xFF00FF, g = under & 0xFF00;
    rb += (((over & 0xFF00FF) - rb) * a) >> 8;
    g += (((over & 0xFF00) - g) * a) >> 8;
    return (rb & 0xFF00FF) | (g & 0xFF00);
}

/* A soft round dot. stretch above 1: higher than wide */
void CScene::Glow(double x, double y, double radius, DWORD color, double strength, double stretch)
{
    INT left = max(0, (INT)floor(x - radius)), right = min(Base.cx, (INT)ceil(x + radius) + 1);
    INT top = max(0, (INT)floor(y - radius * stretch)), bottom = min(Base.cy, (INT)ceil(y + radius * stretch) + 1);
    if (left >= right || top >= bottom || strength <= 0)
        return;
    float scale = (float)(1 / (radius * radius)), high = (float)(1 / (stretch * stretch));
    for (INT py = top; py < bottom; py++)
    {
        DWORD *row = Frame.Bits + (size_t)py * Base.cx;
        float dy = (float)(py - y), dy2 = dy * dy * high;
        for (INT px = left; px < right; px++)
        {
            float dx = (float)(px - x), d = 1 - (dx * dx + dy2) * scale;
            if (d > 0)
                row[px] = Mix(row[px], color, (INT)(d * d * (float)strength * 256));
        }
    }
    Touch(left, top, right, bottom);
}

/*
 * Makes lines brighter or darker: each dot times 1 + across[x] * down[y] / 2^18. across: -512 to 512, down: 0 to 512.
 */
void CScene::Light(INT top, INT bottom, const std::vector<short> &across, const std::vector<short> &down)
{
    const __m128i zero = _mm_setzero_si128();
    top = max(top, 0);
    bottom = min(bottom, Base.cy);
    for (INT y = top; y < bottom; y++)
    {
        INT d = min((INT)down[y - top], 511);
        if (!d)
            continue;
        DWORD *row = Frame.Bits + (size_t)y * Base.cx;
        const __m128i strength = _mm_set1_epi16((short)(d * 64));
        INT x = 0;
        for (; x + 4 <= Base.cx; x += 4)
        {
            /* neighbours share a value: nobody sees it, and it is half the work */
            __m128i gain = _mm_mulhi_epi16(_mm_set1_epi16(across[x]), strength);    /* -256 to 256 */
            __m128i dots = _mm_loadu_si128((const __m128i *)(row + x));
            __m128i lo = _mm_unpacklo_epi8(dots, zero), hi = _mm_unpackhi_epi8(dots, zero);
            __m128i g = _mm_slli_epi16(gain, 4);
            lo = _mm_add_epi16(lo, _mm_mulhi_epi16(_mm_slli_epi16(lo, 4), g));
            hi = _mm_add_epi16(hi, _mm_mulhi_epi16(_mm_slli_epi16(hi, 4), g));
            _mm_storeu_si128((__m128i *)(row + x), _mm_packus_epi16(lo, hi));
        }
    }
    Touch(0, top, Base.cx, bottom);
}

/*
 * Moves a piece of the wallpaper by dx, dy dots, most in the middle and not at all at the edge. bend: how far the lower
 * end swings on top of that.
 */
void CScene::Sway(INT left, INT top, INT right, INT bottom, double dx, double dy, double bend)
{
    const INT cx = right - left, cy = bottom - top;
    if (cx <= 0 || cy <= 0)
        return;
    std::vector<float> across(cx);
    for (INT i = 0; i < cx; i++)
        across[i] = (float)Smooth(min(i, cx - 1 - i) * 3.0 / cx);
    for (INT y = max(top, 0); y < min(bottom, Base.cy); y++)
    {
        double v = (y - top) / (double)cy, edge = Smooth(min(v, 1 - v) * 5);
        double mx = (dx + bend * v * v) * edge, my = dy * edge;
        DWORD *row = Frame.Bits + (size_t)y * Base.cx;
        for (INT x = max(left, 0); x < min(right, Base.cx); x++)
        {
            float k = across[x - left];
            INT sx = (INT)((x - mx * k) * 256), sy = (INT)((y - my * k) * 256);
            INT ix = sx >> 8, iy = sy >> 8;
            if (sx < 0 || sy < 0 || ix + 1 >= Base.cx || iy + 1 >= Base.cy)
                continue;
            const DWORD *from = Base.Bits + (size_t)iy * Base.cx + ix;
            row[x] = Mix(Mix(from[0], from[1], sx & 255), Mix(from[Base.cx], from[Base.cx + 1], sx & 255), sy & 255);
        }
    }
    Touch(left, top, right, bottom);
}

/***** Northern Lights: light wanders through the sky and over the lake *****/

class CNorthernLights : public CScene
{
    struct STAR { double x, y, r, speed, phase; };
    std::vector<STAR> m_Stars;
    std::vector<short> m_Across, m_Sky, m_Lake;
    INT m_Shore, m_Bottom;
    double m_NextFall = 6, m_Fall = -1, m_FallX = 0, m_FallY = 0;

    void Start()
    {
        m_Shore = min(Base.cy, Y(0.69));
        m_Bottom = Base.cy;
        for (INT i = 0; i < 90; i++)
        {
            double v = pow(Random(0, 1), 1.4);
            m_Stars.push_back({ Random(0, Base.cx), Y(0.01) + v * (Y(0.5) - Y(0.01)), Random(1.4, 2.8) * m_Scale,
                                Random(0.6, 2.2), Random(0, 6.3) });
        }
        /* the stars of the paw, as they stand in the picture */
        static const double Paw[][2] = {
            { 0.745, 0.18 }, { 0.763, 0.175 }, { 0.778, 0.135 }, { 0.79, 0.115 }, { 0.803, 0.155 }, { 0.822, 0.12 },
            { 0.836, 0.13 }, { 0.853, 0.19 }, { 0.862, 0.205 }, { 0.812, 0.205 }, { 0.775, 0.26 }, { 0.83, 0.26 } };
        for (const auto &p : Paw)
            m_Stars.push_back({ (double)X(p[0]), (double)Y(p[1]), 5 * m_Scale, Random(0.4, 1.1), Random(0, 6.3) });
        m_Across.resize(Base.cx);
        m_Sky.resize(max(m_Shore, 1));
        for (INT y = 0; y < m_Shore; y++)
        {
            double v = y / (double)m_Shore;
            m_Sky[y] = (short)(512 * Smooth(v * 3) * Smooth((1.02 - v) * 5));
        }
        m_Lake.resize(max(m_Bottom - m_Shore, 1));
        for (INT y = 0; y < m_Bottom - m_Shore; y++)
            m_Lake[y] = (short)(400 * Smooth(y / (0.12 * Base.cy)));
    }

    void Move(double t, double step)
    {
        /* waves on the lake: whole lines slide to the side, a little more the closer they are */
        for (INT y = m_Shore + 2; y < m_Bottom; y++)
        {
            double near_ = (y - m_Shore) / (double)max(1, m_Bottom - m_Shore);
            double shift = sin(y * 0.35 / m_Scale - t * 2.1) * sin(y * 0.061 / m_Scale + t * 0.6) * (0.6 + 4.5 * near_) * m_Scale;
            INT whole = (INT)floor(shift), part = (INT)((shift - whole) * 256);
            const DWORD *from = Base.Bits + (size_t)y * Base.cx;
            DWORD *to = Frame.Bits + (size_t)y * Base.cx;
            for (INT x = 0; x < Base.cx; x++)
            {
                INT a = min(max(x + whole, 0), Base.cx - 1), b = min(a + 1, Base.cx - 1);
                to[x] = Mix(from[a], from[b], part);
            }
        }

        double k = 6.283 / Base.cx;
        for (INT x = 0; x < Base.cx; x++)
        {
            double s = sin(x * k * 2.3 + t * 0.21) * 0.45 + sin(x * k * 5.1 - t * 0.33) * 0.3 +
                       sin(x * k * 13 + t * 0.52 + 2 * sin(t * 0.11)) * 0.25;
            m_Across[x] = (short)(s > 0 ? s * 300 : s * 170);
        }
        Light(0, m_Shore, m_Across, m_Sky);
        Light(m_Shore, m_Bottom, m_Across, m_Lake);

        for (const STAR &s : m_Stars)
        {
            double a = sin(t * s.speed + s.phase);
            if (a > 0)
                Glow(s.x, s.y, s.r * (1 + 0.6 * a), 0xF4FBFF, a * a * 0.9);
        }

        if (m_Fall < 0 && t > m_NextFall)
        {
            m_Fall = 0;
            m_FallX = Random(0.1, 0.6) * Base.cx;
            m_FallY = Random(0.04, 0.2) * Base.cy;
        }
        if (m_Fall >= 0)
        {
            m_Fall += step;
            double life = m_Fall / 0.9;
            if (life >= 1)
            {
                m_Fall = -1;
                m_NextFall = t + Random(14, 40);
            }
            else
            {
                for (INT i = 0; i < 26; i++)
                {
                    double at = life - i * 0.011;
                    if (at > 0)
                        Glow(m_FallX + at * 620 * m_Scale, m_FallY + at * 230 * m_Scale, (3.4 - i * 0.1) * m_Scale, 0xFFFFFF,
                             (1 - i / 26.0) * sin(life * M_PI));
                }
            }
        }
    }
};

/***** First Snow *****/

class CFirstSnow : public CScene
{
    struct FLAKE { double x, y, r, fall, swing, phase; };
    std::vector<FLAKE> m_Flakes;

    void Start()
    {
        INT count = (INT)(420 * min(3.0, Base.cx / (1920 * m_Scale)));
        for (INT i = 0; i < count; i++)
        {
            double depth = pow(Random(0, 1), 2.2);      /* many small ones far away, a few big ones near */
            m_Flakes.push_back({ Random(0, Base.cx), Random(-20, Base.cy), (2.2 + 7.5 * depth) * m_Scale,
                                 (34 + 85 * depth) * m_Scale, (6 + 22 * depth) * m_Scale, Random(0, 6.3) });
        }
    }

    void Move(double t, double step)
    {
        double wind = (10 + 26 * sin(t * 0.13) * sin(t * 0.05 + 1)) * m_Scale;
        for (FLAKE &f : m_Flakes)
        {
            f.y += f.fall * step;
            f.x += wind * step * f.fall / (70 * m_Scale);
            if (f.y > Base.cy + f.r)
            {
                f.y = -f.r - Random(0, 30);
                f.x = Random(0, Base.cx);
            }
            if (f.x > Base.cx + 30)
                f.x -= Base.cx + 60;
            else if (f.x < -30)
                f.x += Base.cx + 60;
            double x = f.x + sin(t * 0.9 + f.phase) * f.swing;
            /* on the white ground a white flake needs a little shade around it */
            Glow(x + f.r * 0.25, f.y + f.r * 0.35, f.r * 1.15, 0x9DB9DC, 0.28);
            Glow(x, f.y, f.r, 0xFFFFFF, 0.95);
        }
    }
};

/***** Rainy Night: drops run down the window *****/

class CRainyNight : public CScene
{
    struct DROP { double x, y, r, speed, wait, trail; };
    struct BEAD { double x, y, r, life; };
    std::vector<DROP> m_Drops;
    std::vector<BEAD> m_Beads;
    std::vector<DWORD> m_Street;    /* what is behind the glass, out of focus */
    INT m_cx = 0, m_cy = 0;

    void Blur()
    {
        const INT step = 24;
        m_cx = Base.cx / step + 2;
        m_cy = Base.cy / step + 2;
        m_Street.resize(m_cx * m_cy);
        for (INT y = 0; y < m_cy; y++)
        {
            for (INT x = 0; x < m_cx; x++)
            {
                DWORD r = 0, g = 0, b = 0, n = 0;
                for (INT py = max(0, (y - 1) * step); py < min(Base.cy, (y + 1) * step); py += 3)
                {
                    for (INT px = max(0, (x - 1) * step); px < min(Base.cx, (x + 1) * step); px += 3, n++)
                    {
                        DWORD c = Base.Bits[(size_t)py * Base.cx + px];
                        r += c >> 16 & 255;
                        g += c >> 8 & 255;
                        b += c & 255;
                    }
                }
                m_Street[y * m_cx + x] = n ? (r / n) << 16 | (g / n) << 8 | b / n : m_Street[max(0, y * m_cx + x - 1)];
            }
        }
    }

    DWORD Street(double x, double y) const
    {
        INT sx = (INT)(min(max(x, 0.0), Base.cx - 1.0) * 256 / 24), sy = (INT)(min(max(y, 0.0), Base.cy - 1.0) * 256 / 24);
        const DWORD *from = &m_Street[(sy >> 8) * m_cx + (sx >> 8)];
        return Mix(Mix(from[0], from[1], sx & 255), Mix(from[m_cx], from[m_cx + 1], sx & 255), sy & 255);
    }

    void New(DROP &d, BOOL anywhere)
    {
        d.r = Random(8, 17) * m_Scale;
        d.x = Random(0, Base.cx);
        d.y = anywhere ? Random(-0.1, 1) * Base.cy : Random(-0.25, 0) * Base.cy;
        d.speed = 0;
        d.wait = Random(0, 5);
        d.trail = 0;
    }

    void Start()
    {
        Blur();
        m_Drops.resize((INT)(34 * min(3.0, Base.cx / (1920 * m_Scale))));
        for (DROP &d : m_Drops)
            New(d, TRUE);
    }

    /* A drop is a small lens: it shows the street behind it upside down */
    void Lens(double x, double y, double r, double high, double alpha)
    {
        INT left = max(0, (INT)floor(x - r)), right = min(Base.cx, (INT)ceil(x + r) + 1);
        INT top = max(0, (INT)floor(y - r * high)), bottom = min(Base.cy, (INT)ceil(y + r * high) + 1);
        for (INT py = top; py < bottom; py++)
        {
            DWORD *row = Frame.Bits + (size_t)py * Base.cx;
            double v = (py - y) / (r * high);
            /* narrower at the top */
            double width = v < 0 ? 1 - 0.35 * v * v : 1;
            for (INT px = left; px < right; px++)
            {
                double u = (px - x) / (r * width), d = u * u + v * v;
                if (d >= 1)
                    continue;
                DWORD c = Street(x - u * r * 7, y - v * r * 9 + 8 * r);
                /* dark rim above, light below, a glint at the upper left */
                double shade = v * 0.55 * d;
                c = shade < 0 ? Mix(c, 0x070B16, (INT)(-shade * 256)) : Mix(c, 0xDCE8FF, (INT)(shade * 200));
                double gu = u + 0.35, gv = v + 0.42, glint = 1 - (gu * gu + gv * gv) * 16;
                if (glint > 0)
                    c = Mix(c, 0xFFFFFF, (INT)(glint * 190));
                double edge = min(1.0, (1 - d) * r * 0.55);
                row[px] = Mix(row[px], c, (INT)(edge * alpha * 256));
            }
        }
        Touch(left, top, right, bottom);
    }

    void Move(double t, double step)
    {
        for (size_t i = 0; i < m_Beads.size();)
        {
            BEAD &b = m_Beads[i];
            b.life -= step / 7;
            if (b.life <= 0)
            {
                b = m_Beads.back();
                m_Beads.pop_back();
                continue;
            }
            Lens(b.x, b.y, b.r * (0.5 + 0.5 * b.life), 1.1, min(1.0, b.life * 3));
            i++;
        }
        for (DROP &d : m_Drops)
        {
            /* it sticks, gives way, runs, and sticks again */
            d.wait -= step;
            if (d.wait < 0)
            {
                double most = d.r * 26;
                d.speed = min(most, d.speed + most * step * 1.6);
                if (d.wait < -Random(0.8, 6))
                {
                    d.wait = Random(0.4, 4.5);
                }
            }
            else
            {
                d.speed *= max(0.0, 1 - step * 5);
            }
            d.y += d.speed * step;
            d.x += sin(d.y * 0.03 / m_Scale + d.r) * d.speed * step * 0.10;
            d.trail += d.speed * step;
            if (d.trail > d.r * 3.2 && m_Beads.size() < 500)
            {
                d.trail = Random(-2, 0) * d.r;
                m_Beads.push_back({ d.x + Random(-0.3, 0.3) * d.r, d.y - d.r * 1.5, d.r * Random(0.18, 0.42), 1 });
            }
            if (d.y > Base.cy + d.r * 3)
                New(d, FALSE);
            Lens(d.x, d.y, d.r, 1.15 + min(0.6, d.speed / (d.r * 60)), 1);
        }
    }
};

/***** Deep Blue: jellyfish breathe, bubbles rise *****/

class CDeepBlue : public CScene
{
    struct BUBBLE { double x, y, r, speed, phase; };
    std::vector<BUBBLE> m_Bubbles;
    std::vector<short> m_Across, m_Down;

    void Start()
    {
        for (INT i = 0; i < 46; i++)
            m_Bubbles.push_back({ 0, 0, Random(2, 7) * m_Scale, Random(28, 70) * m_Scale, Random(0, 6.3) });
        for (BUBBLE &b : m_Bubbles)
        {
            b.x = Place();
            b.y = Random(0, 1) * Base.cy;
        }
        m_Across.resize(Base.cx);
        m_Down.resize(max(1, min(Base.cy, Y(0.62))));
        for (size_t y = 0; y < m_Down.size(); y++)
            m_Down[y] = (short)(470 * Smooth(1 - y / (double)m_Down.size()));
    }

    double Place()
    {
        return Random(0, 1) < 0.6 ? X(0.43 + Random(-0.05, 0.08)) : Random(0, Base.cx);
    }

    void Move(double t, double step)
    {
        /* left, top, right, bottom in the picture, then how fast it breathes */
        static const double Jelly[][5] = {
            { 0.63, 0.12, 0.85, 0.86, 0.75 }, { 0.50, 0.08, 0.61, 0.42, 1.05 },
            { 0.405, 0.32, 0.475, 0.55, 1.25 }, { 0.815, 0.47, 0.94, 0.88, 0.95 } };
        double phase = 0;
        for (const auto &j : Jelly)
        {
            double high = (Y(j[3]) - Y(j[1]));
            Sway(X(j[0]), Y(j[1]), X(j[2]), Y(j[3]), sin(t * j[4] * 0.45 + phase) * high * 0.014,
                 sin(t * j[4] + phase) * high * 0.022, sin(t * j[4] * 0.7 + phase + 1.2) * high * 0.03);
            phase += 1.9;
        }

        double k = 6.283 / Base.cx;
        for (INT x = 0; x < Base.cx; x++)
            m_Across[x] = (short)(85 * (sin(x * k * 4 + t * 0.35) + sin(x * k * 9.7 - t * 0.5)));
        Light(0, (INT)m_Down.size(), m_Across, m_Down);

        for (BUBBLE &b : m_Bubbles)
        {
            b.y -= b.speed * step;
            if (b.y < -20)
            {
                b.y = Base.cy + Random(5, 60);
                b.x = Place();
            }
            double x = b.x + sin(t * 1.4 + b.phase) * b.r * 1.6;
            Ring(x, b.y, b.r);
        }
    }

    void Ring(double x, double y, double r)
    {
        INT left = max(0, (INT)(x - r - 1)), right = min(Base.cx, (INT)(x + r + 2));
        INT top = max(0, (INT)(y - r - 1)), bottom = min(Base.cy, (INT)(y + r + 2));
        for (INT py = top; py < bottom; py++)
        {
            DWORD *row = Frame.Bits + (size_t)py * Base.cx;
            for (INT px = left; px < right; px++)
            {
                double d = sqrt((px - x) * (px - x) + (py - y) * (py - y));
                double a = 1 - fabs(d - r * 0.85) / (0.9 * m_Scale);
                double glint = 1 - (pow(px - x + r * 0.35, 2) + pow(py - y + r * 0.35, 2)) / (r * r * 0.07);
                a = max(a * 0.6, glint * 0.8);
                if (d < r)
                    a = max(a, 0.08);
                if (a > 0)
                    row[px] = Mix(row[px], 0xBFF4FF, (INT)(a * 256));
            }
        }
        Touch(left, top, right, bottom);
    }
};

/***** Summer Breeze: cloud shadows wander over the hills, seeds drift by *****/

class CSummerBreeze : public CScene
{
    struct SEED { double x, y, r, speed, phase; };
    std::vector<SEED> m_Seeds;
    std::vector<short> m_Across, m_Down;
    INT m_Ground;

    void Start()
    {
        for (INT i = 0; i < 26; i++)
        {
            double r = Random(4, 9) * m_Scale;
            m_Seeds.push_back({ Random(0, Base.cx), Random(0.25, 0.95) * Base.cy, r, r * Random(4, 7), Random(0, 6.3) });
        }
        m_Ground = max(0, Y(0.45));
        m_Across.resize(Base.cx);
        m_Down.resize(max(1, Base.cy - m_Ground));
        for (size_t y = 0; y < m_Down.size(); y++)
            m_Down[y] = (short)(512 * Smooth(y / (0.10 * Base.cy)));
    }

    void Move(double t, double step)
    {
        /* the tree */
        Sway(X(0.62), Y(0.19), X(0.83), Y(0.50), (sin(t * 0.9) + 0.4 * sin(t * 2.3)) * 2.2 * m_Scale, sin(t * 1.3) * 0.7 * m_Scale, 0);

        /* only shadows, the sun is bright enough */
        double k = 6.283 / Base.cx;
        for (INT x = 0; x < Base.cx; x++)
        {
            double s = sin(x * k * 1.1 - t * 0.12) + 0.6 * sin(x * k * 2.7 - t * 0.17 + 1);
            m_Across[x] = (short)(-170 * Smooth(s * 0.6));
        }
        Light(m_Ground, Base.cy, m_Across, m_Down);

        for (SEED &s : m_Seeds)
        {
            s.x += s.speed * step * (1 + 0.5 * sin(t * 0.3));
            s.y += sin(t * 0.7 + s.phase) * 9 * m_Scale * step;
            if (s.x > Base.cx + 20)
            {
                s.x = -20;
                s.y = Random(0.25, 0.95) * Base.cy;
            }
            /* a tuft and the seed hanging from it */
            for (INT i = 0; i < 7; i++)
            {
                double a = M_PI * (1.0 + i / 6.0) + 0.25 * sin(t + s.phase);
                Glow(s.x + cos(a) * s.r * 1.3, s.y + sin(a) * s.r * 1.3, s.r * 0.55, 0xFFFFFF, 0.75);
            }
            Glow(s.x, s.y, s.r * 0.5, 0xFFFFFF, 0.8);
            Glow(s.x, s.y + s.r * 1.2, s.r * 0.42, 0x6B5A3A, 0.8, 2);
        }
    }
};

const SCENE_INFO g_Scenes[] =
{
    { L"northernlights", L"Midnight Rune.bmp", []() -> CScene * { return new CNorthernLights; } },
    { L"firstsnow", L"Fresh Tracks.jpg", []() -> CScene * { return new CFirstSnow; } },
    { L"rainynight", L"Rainy Window.jpg", []() -> CScene * { return new CRainyNight; } },
    { L"deepblue", L"Deep Blue.jpg", []() -> CScene * { return new CDeepBlue; } },
    { L"summerbreeze", L"Sunny Hills.jpg", []() -> CScene * { return new CSummerBreeze; } },
};
const INT g_cScenes = sizeof(g_Scenes) / sizeof(g_Scenes[0]);
