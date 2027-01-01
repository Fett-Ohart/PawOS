/*
 * PROJECT:     PawOS Explorer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The two column Start menu: programs on the left, places on the right, search below
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The menu is one window that draws itself into a picture. Its colors come from the theme. The glass is a
 * blurred copy of what was on the screen behind it when it opened, so it needs no help from the system.
 */

#include "precomp.h"
#include <math.h>
#include <reactos/pawkit.h>
#include "pawwords.h"
#include <reactos/pawui.h>
#include <lmcons.h>
#include <lmaccess.h>
#include <lmapibuf.h>
#include <lmerr.h>

#define MARGIN      14      /* room around the panel for its shadow */
#define CX_PANEL    472
#define CY_HEADER   72
#define CY_BIGROW   44
#define CY_ROW      34
#define CY_SEARCH   36
#define X_DIVIDER   256
#define PAD         12
#define MAX_PINS    6
#define MAX_FILES   5
#define TIMER_CARET 1
#define WM_SETTINGS (WM_APP + 1)    /* lParam: the list of settings, now ours */

static const WCHAR s_szKey[] = L"Software\\Rune Paw\\PawOS\\Start";
static const WCHAR s_szUsedKey[] = L"Software\\Rune Paw\\PawOS\\Start\\Used";

enum HITTYPE { HIT_NONE, HIT_PROGRAM, HIT_FOLDER, HIT_PLACE, HIT_COMMAND, HIT_LABEL, HIT_FILE, HIT_SETTING, HIT_ALL, HIT_BACK, HIT_FIND, HIT_LOGOFF, HIT_POWER, HIT_ACCOUNT, HIT_SCROLL };
enum VIEW { VIEW_START, VIEW_ALL, VIEW_SEARCH };

/* A picture with see-through parts, colors already multiplied by them */
struct CPic
{
    INT cx;
    DWORD *Bits;
    CPic() : cx(0), Bits(NULL) {}
    ~CPic() { delete[] Bits; }
};

struct CNode
{
    CNode *Next, *Child, *Parent;
    CStringW Name, Path;
    BOOL IsFolder, Open;
    CPic Icon[2];
    CNode() : Next(NULL), Child(NULL), Parent(NULL), IsFolder(FALSE), Open(FALSE) {}
    ~CNode()
    {
        while (Child)
        {
            CNode *p = Child;
            Child = p->Next;
            delete p;
        }
    }
};

struct CPlace
{
    INT Csidl;              /* a folder, or -1 */
    UINT Command;           /* a tray command, or 0 */
    LPCWSTR File;           /* or something to run */
    UINT Text;              /* its name, when the folder doesn't have one */
    LPCWSTR IconFile;
    INT IconIndex;
    BOOL LineAbove;
    CStringW Name;
    CPic Icon;
};

static CPlace s_Places[] =
{
    { CSIDL_PERSONAL },
    { CSIDL_MYPICTURES, 0, NULL, 0, L"shell32.dll", -236 },
    { CSIDL_MYMUSIC, 0, NULL, 0, L"shell32.dll", -237 },
    { -1, 0, L"%USERPROFILE%\\Games", IDS_PAWSTART_GAMES, L"sol.exe", 0 },    /* pawshelf.exe fills it */
    { CSIDL_DRIVES },
    { CSIDL_CONTROLS, 0, NULL, 0, NULL, 0, TRUE },
    { -1, 0, L"devmgmt.exe", IDS_PAWSTART_DEVICES, L"devmgmt.exe", 0 },
    { -1, TRAYCMD_RUN_DIALOG, NULL, IDS_PAWSTART_RUN, L"shell32.dll", 24 },
    { -1, TRAYCMD_HELP_AND_SUPPORT, NULL, IDS_PAWSTART_HELP, L"shell32.dll", 23 },
};

/* a file that PawKit found */
struct CFile
{
    CStringW Path, Name, Folder;
    CPic Icon;
};

/* a button of the Control Panel, or one of s_Tools */
struct CSetting
{
    LPITEMIDLIST Pidl;      /* or NULL */
    INT Tool;
    CStringW Name, Words;
    CPic Icon;
    CSetting() : Pidl(NULL), Tool(-1) {}
    ~CSetting() { ILFree(Pidl); }
};

typedef CAtlArray<CSetting *> CSettings;

static void FreeSettings(CSettings *list)
{
    for (size_t i = 0; list && i < list->GetCount(); i++)
        delete list->GetAt(i);
    delete list;
}

/* Runs beside the menu: the first time, every button of the Control Panel has to be loaded to hear its name.
   After that the Control Panel remembers them. */
static DWORD WINAPI ReadSettings(LPVOID param)
{
    CSettings *list = new CSettings;
    LPITEMIDLIST pidlPanel = SHCloneSpecialIDList(NULL, CSIDL_CONTROLS, FALSE);
    CComPtr<IShellFolder> desktop, panel;
    CComPtr<IEnumIDList> items;
    if (pidlPanel && SUCCEEDED(SHGetDesktopFolder(&desktop)) &&
        SUCCEEDED(desktop->BindToObject(pidlPanel, NULL, IID_PPV_ARG(IShellFolder, &panel))) &&
        panel->EnumObjects(NULL, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &items) == S_OK)
    {
        CComPtr<IShellFolder2> details;
        panel->QueryInterface(IID_PPV_ARG(IShellFolder2, &details));
        LPITEMIDLIST pidl;
        while (items->Next(1, &pidl, NULL) == S_OK)
        {
            WCHAR name[MAX_PATH] = L"", file[2 * MAX_PATH] = L"";
            STRRET ret;
            /* buttons that are a .cpl say only with their icon which file they are in */
            CComPtr<IExtractIconW> icon;
            INT index;
            UINT flags;
            PCUITEMID_CHILD child = pidl;
            if (SUCCEEDED(panel->GetUIObjectOf(NULL, 1, &child, IID_NULL_PPV_ARG(IExtractIconW, &icon))) &&
                icon->GetIconLocation(0, file, MAX_PATH, &index, &flags) != S_OK)
            {
                file[0] = 0;
            }
            StrCatBuffW(file, L"|", _countof(file));
            if (SUCCEEDED(panel->GetDisplayNameOf(pidl, SHGDN_INFOLDER, &ret)))
                StrRetToBufW(&ret, pidl, name, _countof(name));
            if (SUCCEEDED(panel->GetDisplayNameOf(pidl, SHGDN_FORPARSING, &ret)))
                StrRetToBufW(&ret, pidl, file + lstrlenW(file), MAX_PATH);
            if (name[0])
            {
                CSetting *setting = new CSetting;
                setting->Name = name;
                setting->Pidl = ILCombine(pidlPanel, pidl);
                for (UINT i = 0; i < _countof(s_SettingWords); i++)
                {
                    if (!StrStrIW(file, s_SettingWords[i].Key))
                        continue;
                    setting->Words = s_SettingWords[i].Words;
                    if (StrStrIW(s_SettingWords[i].Key, L".cpl"))
                    {
                        setting->Words += L" ";
                        setting->Words += s_SettingWords[i].Key;
                    }
                    break;
                }
                /* one that we don't know: what it says about itself */
                SHELLDETAILS sd;
                if (setting->Words.IsEmpty() && details && SUCCEEDED(details->GetDetailsOf(pidl, 1, &sd)) &&
                    SUCCEEDED(StrRetToBufW(&sd.str, pidl, name, _countof(name))))
                {
                    setting->Words = name;
                }
                list->Add(setting);
            }
            CoTaskMemFree(pidl);
        }
    }
    ILFree(pidlPanel);

    for (UINT i = 0; i < _countof(s_Tools); i++)
    {
        WCHAR path[MAX_PATH];
        if (!SearchPathW(NULL, s_Tools[i].Needs, NULL, _countof(path), path, NULL))
            continue;
        CSetting *setting = new CSetting;
        setting->Tool = i;
        setting->Name.LoadStringW(s_Tools[i].Name);
        setting->Words = s_Tools[i].Words;
        list->Add(setting);
    }
    if (!::PostMessageW((HWND)param, WM_SETTINGS, 0, (LPARAM)list))
        FreeSettings(list);
    return 0;
}

/* something the search found, other than files */
struct CResult
{
    HITTYPE Type;           /* HIT_PROGRAM, HIT_SETTING or HIT_PLACE */
    CNode *Node;
    INT Index;
};

struct CHit
{
    RECT rc;
    HITTYPE Type;
    INT Column;             /* 0 left, 1 right, 2 the header's buttons, 3 can't be chosen */
    CNode *Node;
    INT Index;
    INT Level;
};

static inline INT AbsInt(INT x) { return x < 0 ? -x : x; }

static inline BYTE Mix8(INT a, INT b, INT f) { return (BYTE)(a + (b - a) * f / 256); }

/* COLORREF in, COLORREF out. f from 0 (a) to 256 (b) */
static COLORREF Mix(COLORREF a, COLORREF b, INT f)
{
    return RGB(Mix8(GetRValue(a), GetRValue(b), f), Mix8(GetGValue(a), GetGValue(b), f), Mix8(GetBValue(a), GetBValue(b), f));
}

class CPawStart :
    public CWindowImpl<CPawStart, CWindow, CWinTraits<WS_POPUP | WS_CLIPCHILDREN, WS_EX_TOOLWINDOW | WS_EX_TOPMOST> >
{
    CComPtr<ITrayWindow> m_Tray;
    CNode *m_Root;
    CStringW m_Look;        /* the look its pictures are from */
    CAtlArray<CNode *> m_Pins;      /* what is kept on the list, then what is used most */
    INT m_cPinned;
    CAtlArray<CHit> m_Hits;
    INT m_Hot, m_Scroll, m_ScrollMax;
    VIEW m_View;
    CStringW m_Search, m_User, m_Date;
    CFile m_Files[MAX_FILES];
    INT m_cFiles;
    CSettings *m_Settings;
    DWORD m_SettingsAt;     /* when they were asked for, or 0 */
    CAtlArray<CResult> m_Results;
    DWORD m_AskId;
    DWORD m_ClosedAt;
    ULONGLONG m_ReadAt;
    BOOL m_bCaret, m_bMenu;
    INT m_Dpi;
    POINT m_LastMouse;
    RECT m_rcBar, m_rcThumb, m_rcList;
    INT m_DragFrom, m_DragScroll;

    HDC m_hdc;
    HBITMAP m_hbm, m_hbmOld;
    DWORD *m_Bits, *m_Back;         /* the picture, and the empty panel with its glass */
    INT m_cx, m_cy;
    HFONT m_Font, m_FontBold, m_FontBig;
    CPic m_Face;
    COLORREF m_crText, m_crSub, m_crAccent, m_crFace, m_crPage, m_crLine, m_crPower;

    INT S(INT x) const { return MulDiv(x, m_Dpi, 96); }

    /***** drawing *****/

    void Blend(INT x, INT y, COLORREF cr, INT a)
    {
        if (a <= 0 || x < 0 || y < 0 || x >= m_cx || y >= m_cy)
            return;
        DWORD &d = m_Bits[y * m_cx + x];
        INT r = (d >> 16) & 255, g = (d >> 8) & 255, b = d & 255;
        d = 0xFF000000 | (Mix8(r, GetRValue(cr), a) << 16) | (Mix8(g, GetGValue(cr), a) << 8) | Mix8(b, GetBValue(cr), a);
    }

    /* How far a pixel's middle is outside (+) or inside (-) a box with round corners */
    static float BoxDistance(float x, float y, const RECT &rc, float r)
    {
        float cx = (rc.left + rc.right) / 2.0f, cy = (rc.top + rc.bottom) / 2.0f;
        float dx = fabsf(x - cx) - ((rc.right - rc.left) / 2.0f - r);
        float dy = fabsf(y - cy) - ((rc.bottom - rc.top) / 2.0f - r);
        float ox = max(dx, 0.0f), oy = max(dy, 0.0f);
        return sqrtf(ox * ox + oy * oy) + min(max(dx, dy), 0.0f) - r;
    }

    static INT Cover(float d, INT a)
    {
        return d <= -0.5f ? a : d >= 0.5f ? 0 : (INT)((0.5f - d) * a);
    }

    void Plate(const RECT &rc, INT r, COLORREF top, COLORREF bottom, INT alpha, COLORREF edge, INT edgeAlpha)
    {
        INT h = max(1, (INT)(rc.bottom - rc.top - 1));
        for (INT y = rc.top; y < rc.bottom; y++)
        {
            COLORREF cr = Mix(top, bottom, (y - rc.top) * 256 / h);
            for (INT x = rc.left; x < rc.right; x++)
            {
                float d = BoxDistance(x + 0.5f, y + 0.5f, rc, (float)r);
                Blend(x, y, cr, Cover(d, alpha));
                if (edgeAlpha)
                    Blend(x, y, edge, Cover(fabsf(d + 0.5f) - 0.5f, edgeAlpha));
            }
        }
    }

    void Line(float x1, float y1, float x2, float y2, float w, COLORREF cr, INT alpha = 256)
    {
        float dx = x2 - x1, dy = y2 - y1, len = dx * dx + dy * dy;
        for (INT y = (INT)(min(y1, y2) - w - 1); y <= (INT)(max(y1, y2) + w + 1); y++)
        {
            for (INT x = (INT)(min(x1, x2) - w - 1); x <= (INT)(max(x1, x2) + w + 1); x++)
            {
                float px = x + 0.5f - x1, py = y + 0.5f - y1;
                float t = len > 0 ? max(0.0f, min(1.0f, (px * dx + py * dy) / len)) : 0;
                px -= t * dx;
                py -= t * dy;
                Blend(x, y, cr, Cover(sqrtf(px * px + py * py) - w / 2, alpha));
            }
        }
    }

    /* A ring, open at the top by gap (as a part of the radius) */
    void Ring(float cx, float cy, float r, float w, float gap, COLORREF cr)
    {
        for (INT y = (INT)(cy - r - w - 1); y <= (INT)(cy + r + w + 1); y++)
        {
            for (INT x = (INT)(cx - r - w - 1); x <= (INT)(cx + r + w + 1); x++)
            {
                float px = x + 0.5f - cx, py = y + 0.5f - cy;
                if (py < 0 && fabsf(px) < gap * r)
                    continue;
                Blend(x, y, cr, Cover(fabsf(sqrtf(px * px + py * py) - r) - w / 2, 256));
            }
        }
    }

    void Text(HFONT font, COLORREF cr, LPCWSTR text, RECT rc, UINT flags = 0)
    {
        HGDIOBJ old = SelectObject(m_hdc, font);
        SetTextColor(m_hdc, cr);
        SetBkMode(m_hdc, TRANSPARENT);
        DrawTextW(m_hdc, text, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | flags);
        SelectObject(m_hdc, old);
        GdiFlush();
    }

    void Picture(const CPic &pic, INT x0, INT y0)
    {
        if (!pic.Bits)
            return;
        for (INT y = 0; y < pic.cx; y++)
        {
            for (INT x = 0; x < pic.cx; x++)
            {
                DWORD s = pic.Bits[y * pic.cx + x];
                INT keep = 255 - (s >> 24), dx = x0 + x, dy = y0 + y;
                if (keep == 255 || dx < 0 || dy < 0 || dx >= m_cx || dy >= m_cy)
                    continue;
                DWORD &d = m_Bits[dy * m_cx + dx];
                DWORD r = ((s >> 16) & 255) + ((d >> 16) & 255) * keep / 255;
                DWORD g = ((s >> 8) & 255) + ((d >> 8) & 255) * keep / 255;
                DWORD b = (s & 255) + (d & 255) * keep / 255;
                d = 0xFF000000 | (min(r, 255u) << 16) | (min(g, 255u) << 8) | min(b, 255u);
            }
        }
    }

    /* Makes a picture of the wanted size from straight-alpha pixels, every source pixel weighed in */
    static void Scale(CPic &pic, const DWORD *src, INT sw, INT sh, INT size)
    {
        delete[] pic.Bits;
        pic.cx = size;
        pic.Bits = new DWORD[size * size];
        for (INT y = 0; y < size; y++)
        {
            for (INT x = 0; x < size; x++)
            {
                float x1 = (float)x * sw / size, x2 = (float)(x + 1) * sw / size;
                float y1 = (float)y * sh / size, y2 = (float)(y + 1) * sh / size;
                float a = 0, r = 0, g = 0, b = 0, sum = 0;
                for (INT j = (INT)y1; j < sh && j < y2; j++)
                {
                    float wy = min(y2, (float)(j + 1)) - max(y1, (float)j);
                    for (INT i = (INT)x1; i < sw && i < x2; i++)
                    {
                        float w = wy * (min(x2, (float)(i + 1)) - max(x1, (float)i));
                        DWORD c = src[j * sw + i];
                        float ca = (c >> 24) * w;
                        sum += w;
                        a += ca;
                        r += ((c >> 16) & 255) * ca / 255;
                        g += ((c >> 8) & 255) * ca / 255;
                        b += (c & 255) * ca / 255;
                    }
                }
                if (sum <= 0)
                    sum = 1;
                pic.Bits[y * size + x] = ((DWORD)(a / sum + 0.5f) << 24) | ((DWORD)(r / sum + 0.5f) << 16) |
                                         ((DWORD)(g / sum + 0.5f) << 8) | (DWORD)(b / sum + 0.5f);
            }
        }
    }

    static DWORD *GetPixels(HBITMAP hbm, INT &cx, INT &cy)
    {
        BITMAP bm;
        if (!hbm || !GetObjectW(hbm, sizeof(bm), &bm))
            return NULL;
        cx = bm.bmWidth;
        cy = AbsInt(bm.bmHeight);
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
        DWORD *bits = new DWORD[cx * cy];
        HDC hdc = ::GetDC(NULL);
        ZeroMemory(bits, cx * cy * sizeof(DWORD));
        GetDIBits(hdc, hbm, 0, cy, bits, &bmi, DIB_RGB_COLORS);
        ::ReleaseDC(NULL, hdc);
        return bits;
    }

    static void FromIcon(CPic &pic, HICON hIcon, INT size)
    {
        ICONINFO ii;
        if (!hIcon || !GetIconInfo(hIcon, &ii))
            return;
        INT cx = 0, cy = 0, mx = 0, my = 0;
        DWORD *color = GetPixels(ii.hbmColor, cx, cy);
        if (color)
        {
            BOOL alpha = FALSE;
            for (INT i = 0; i < cx * cy && !alpha; i++)
                alpha = (color[i] >> 24) != 0;
            if (!alpha)
            {
                DWORD *mask = GetPixels(ii.hbmMask, mx, my);
                for (INT i = 0; i < cx * cy; i++)
                {
                    if (!mask || i >= mx * my || !(mask[i] & 0xFFFFFF))
                        color[i] |= 0xFF000000;
                }
                delete[] mask;
            }
            Scale(pic, color, cx, cy, size);
            delete[] color;
        }
        if (ii.hbmColor)
            DeleteObject(ii.hbmColor);
        if (ii.hbmMask)
            DeleteObject(ii.hbmMask);
    }

    /* Lets go of all pictures when another look was chosen, because a look may bring its own icons */
    void CheckLook()
    {
        WCHAR look[MAX_PATH] = L"";
        DWORD cb = sizeof(look);
        if (SHGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager",
                        L"DllName", NULL, look, &cb) != ERROR_SUCCESS)
            look[0] = 0;
        if (m_Look == look)
            return;
        m_Look = look;
        for (CNode *p = m_Root; p; p = p == m_Root ? p->Child : NextNode(p))
            p->Icon[0].cx = p->Icon[1].cx = 0;
        for (UINT i = 0; i < _countof(s_Places); i++)
            s_Places[i].Icon.cx = 0;
        for (size_t i = 0; m_Settings && i < m_Settings->GetCount(); i++)
            m_Settings->GetAt(i)->Icon.cx = 0;
    }

    void NodeIcon(CNode *node, INT x, INT y, BOOL big)
    {
        INT size = S(big ? 32 : 24);
        CPic &pic = node->Icon[big ? 1 : 0];
        if (pic.cx != size)
        {
            SHFILEINFOW sfi = { 0 };
            /* from the list of icons, because there they come without the shortcut arrow */
            HIMAGELIST himl = (HIMAGELIST)SHGetFileInfoW(node->Path, 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_LARGEICON);
            HICON hIcon = himl ? ImageList_GetIcon(himl, sfi.iIcon, ILD_NORMAL) : NULL;
            if (hIcon)
            {
                FromIcon(pic, hIcon, size);
                DestroyIcon(hIcon);
            }
        }
        Picture(pic, x, y);
    }

    void FileIcon(CFile &file, INT x, INT y)
    {
        INT size = S(24);
        if (file.Icon.cx != size)
        {
            SHFILEINFOW sfi = { 0 };
            if (SHGetFileInfoW(file.Path, 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon)
            {
                FromIcon(file.Icon, sfi.hIcon, size);
                DestroyIcon(sfi.hIcon);
            }
        }
        Picture(file.Icon, x, y);
    }

    void SettingIcon(CSetting &setting, INT x, INT y)
    {
        INT size = S(24);
        if (setting.Icon.cx != size)
        {
            HICON hIcon = NULL;
            SHFILEINFOW sfi = { 0 };
            if (!setting.Pidl)
                ExtractIconExW(s_Tools[setting.Tool].Needs, 0, &hIcon, NULL, 1);
            else if (SHGetFileInfoW((LPCWSTR)setting.Pidl, 0, &sfi, sizeof(sfi), SHGFI_PIDL | SHGFI_ICON | SHGFI_LARGEICON))
                hIcon = sfi.hIcon;
            if (hIcon)
            {
                FromIcon(setting.Icon, hIcon, size);
                DestroyIcon(hIcon);
            }
        }
        Picture(setting.Icon, x, y);
    }

    void PlaceIcon(CPlace &place, INT x, INT y)
    {
        INT size = S(24);
        if (place.Icon.cx != size)
        {
            HICON hIcon = NULL;
            if (!place.IconFile)
            {
                LPITEMIDLIST pidl = SHCloneSpecialIDList(NULL, place.Csidl, FALSE);
                SHFILEINFOW sfi = { 0 };
                if (pidl && SHGetFileInfoW((LPCWSTR)pidl, 0, &sfi, sizeof(sfi), SHGFI_PIDL | SHGFI_ICON | SHGFI_LARGEICON))
                    hIcon = sfi.hIcon;
                ILFree(pidl);
            }
            else
            {
                ExtractIconExW(place.IconFile, place.IconIndex, &hIcon, NULL, 1);
            }
            if (hIcon)
            {
                FromIcon(place.Icon, hIcon, size);
                DestroyIcon(hIcon);
            }
        }
        Picture(place.Icon, x, y);
    }

    /* Three passes of a running average look like frosted glass */
    static void Blur(DWORD *bits, INT cx, INT cy, INT r)
    {
        INT n = max(cx, cy);
        DWORD *line = new DWORD[n];
        for (INT pass = 0; pass < 6; pass++)
        {
            BOOL down = pass & 1;
            INT count = down ? cx : cy, len = down ? cy : cx, step = down ? cx : 1;
            for (INT k = 0; k < count; k++)
            {
                DWORD *p = down ? bits + k : bits + k * cx;
                for (INT i = 0; i < len; i++)
                    line[i] = p[i * step];
                INT rs = 0, gs = 0, bs = 0, w = 2 * r + 1;
                for (INT i = -r; i <= r; i++)
                {
                    DWORD c = line[max(0, min(len - 1, i))];
                    rs += (c >> 16) & 255;
                    gs += (c >> 8) & 255;
                    bs += c & 255;
                }
                for (INT i = 0; i < len; i++)
                {
                    p[i * step] = 0xFF000000 | ((rs / w) << 16) | ((gs / w) << 8) | (bs / w);
                    DWORD in = line[min(len - 1, i + r + 1)], out = line[max(0, i - r)];
                    rs += (INT)((in >> 16) & 255) - (INT)((out >> 16) & 255);
                    gs += (INT)((in >> 8) & 255) - (INT)((out >> 8) & 255);
                    bs += (INT)(in & 255) - (INT)(out & 255);
                }
            }
        }
        delete[] line;
    }

    void FreePicture()
    {
        if (m_hdc)
        {
            SelectObject(m_hdc, m_hbmOld);
            DeleteObject(m_hbm);
            DeleteDC(m_hdc);
            m_hdc = NULL;
        }
        delete[] m_Back;
        m_Back = NULL;
        m_Bits = NULL;
    }

    /* Copies the screen behind the menu and makes the empty glass panel from it */
    BOOL MakePanel(INT x, INT y, INT cx, INT cy)
    {
        FreePicture();
        m_cx = cx;
        m_cy = cy;
        HDC hdcScreen = ::GetDC(NULL);
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
        m_hdc = CreateCompatibleDC(hdcScreen);
        m_hbm = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, (void **)&m_Bits, NULL, 0);
        if (!m_hdc || !m_hbm)
        {
            if (m_hdc)
                DeleteDC(m_hdc);
            m_hdc = NULL;
            m_Bits = NULL;
            ::ReleaseDC(NULL, hdcScreen);
            return FALSE;
        }
        m_hbmOld = (HBITMAP)SelectObject(m_hdc, m_hbm);
        BitBlt(m_hdc, 0, 0, cx, cy, hdcScreen, x, y, SRCCOPY);
        ::ReleaseDC(NULL, hdcScreen);
        GdiFlush();

        DWORD *sharp = new DWORD[cx * cy];
        CopyMemory(sharp, m_Bits, cx * cy * sizeof(DWORD));
        Blur(m_Bits, cx, cy, S(9));

        /* dark themes glow a little at the top, light ones get lighter */
        BOOL dark = GetRValue(m_crFace) + GetGValue(m_crFace) + GetBValue(m_crFace) < 384;
        COLORREF top = Mix(m_crFace, dark ? Mix(m_crLine, RGB(255, 255, 255), 40) : RGB(255, 255, 255), dark ? 80 : 150);
        COLORREF bottom = dark ? m_crPage : m_crFace;
        RECT rc = { S(MARGIN), S(MARGIN), cx - S(MARGIN), cy - S(MARGIN) };
        Plate(rc, 0, top, bottom, dark ? 208 : 226, 0, 0);

        /* put the sharp screen back around the round corners, under a soft shadow */
        float r = (float)S(14), m = (float)S(MARGIN);
        for (INT j = 0; j < cy; j++)
        {
            for (INT i = 0; i < cx; i++)
            {
                float d = BoxDistance(i + 0.5f, j + 0.5f, rc, r);
                if (d <= -1.5f)
                    continue;
                DWORD panel = m_Bits[j * cx + i], c = sharp[j * cx + i];
                float f = max(0.0f, 1 - max(d, 0.0f) / m);
                INT shade = (INT)(110 * f * f);
                INT in = Cover(d, 256);
                INT rr = Mix8((c >> 16) & 255, 0, shade), gg = Mix8((c >> 8) & 255, 0, shade), bb = Mix8(c & 255, 0, shade);
                m_Bits[j * cx + i] = 0xFF000000 | (Mix8(rr, (panel >> 16) & 255, in) << 16) |
                                     (Mix8(gg, (panel >> 8) & 255, in) << 8) | Mix8(bb, panel & 255, in);
                Blend(i, j, dark ? Mix(m_crLine, RGB(255, 255, 255), 130) : m_crLine, Cover(fabsf(d + 0.5f) - 0.5f, dark ? 110 : 256));
            }
        }
        delete[] sharp;
        m_Back = new DWORD[cx * cy];
        CopyMemory(m_Back, m_Bits, cx * cy * sizeof(DWORD));
        return TRUE;
    }

    void MakeFonts()
    {
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
        LOGFONTW lf = ncm.lfMenuFont;
        lf.lfWidth = 0;
        lf.lfWeight = FW_NORMAL;
        lf.lfHeight = -S(13);
        m_Font = CreateFontIndirectW(&lf);
        lf.lfWeight = FW_BOLD;
        m_FontBold = CreateFontIndirectW(&lf);
        lf.lfHeight = -S(21);
        m_FontBig = CreateFontIndirectW(&lf);
    }

    void FreeFonts()
    {
        if (m_Font)
        {
            DeleteObject(m_Font);
            DeleteObject(m_FontBold);
            DeleteObject(m_FontBig);
            m_Font = NULL;
        }
    }

    /***** the list of programs *****/

    static CNode *FindChild(CNode *parent, LPCWSTR name, BOOL folder)
    {
        for (CNode *p = parent->Child; p; p = p->Next)
        {
            if (p->IsFolder == folder && !lstrcmpiW(p->Name, name))
                return p;
        }
        return NULL;
    }

    /* Folders first, both by name */
    static void Insert(CNode *parent, CNode *node)
    {
        CNode **pp = &parent->Child;
        while (*pp && ((*pp)->IsFolder != node->IsFolder ? (*pp)->IsFolder : lstrcmpiW((*pp)->Name, node->Name) <= 0))
            pp = &(*pp)->Next;
        node->Next = *pp;
        node->Parent = parent;
        *pp = node;
    }

    static void ReadFolder(CNode *parent, LPCWSTR path, LPCWSTR skip, INT depth)
    {
        WIN32_FIND_DATAW fd;
        CStringW pattern(path);
        pattern += L"\\*";
        HANDLE hFind = FindFirstFileW(pattern, &fd);
        if (hFind == INVALID_HANDLE_VALUE)
            return;
        do
        {
            if (fd.cFileName[0] == L'.' || (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
                continue;
            CStringW full(path);
            full += L"\\";
            full += fd.cFileName;
            BOOL folder = !!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
            if (folder && (depth > 8 || (skip && !lstrcmpiW(full, skip))))
                continue;
            if (!folder && !lstrcmpiW(fd.cFileName, L"desktop.ini"))
                continue;

            SHFILEINFOW sfi = { 0 };
            CStringW name(fd.cFileName);
            if (SHGetFileInfoW(full, 0, &sfi, sizeof(sfi), SHGFI_DISPLAYNAME) && sfi.szDisplayName[0])
                name = sfi.szDisplayName;
            if (name.GetLength() > 4 && !lstrcmpiW(name.Right(4), L".lnk"))
                name = name.Left(name.GetLength() - 4);

            CNode *node = FindChild(parent, name, folder);
            if (!node)
            {
                node = new CNode;
                node->Name = name;
                node->Path = full;
                node->IsFolder = folder;
                Insert(parent, node);
            }
            if (folder)
                ReadFolder(node, full, skip, depth + 1);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

    /* A folder's time changes when something is added to it or taken away */
    static ULONGLONG TimeOf(LPCWSTR folder)
    {
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (!folder[0] || !GetFileAttributesExW(folder, GetFileExInfoStandard, &data))
            return 0;
        return ((ULONGLONG)data.ftLastWriteTime.dwHighDateTime << 32) | data.ftLastWriteTime.dwLowDateTime;
    }

    ULONGLONG TimeOfAll()
    {
        static const INT s_Tops[] = { CSIDL_STARTMENU, CSIDL_PROGRAMS, CSIDL_COMMON_STARTMENU, CSIDL_COMMON_PROGRAMS };
        ULONGLONG sum = 0;
        for (UINT i = 0; i < _countof(s_Tops); i++)
        {
            WCHAR path[MAX_PATH] = L"";
            SHGetSpecialFolderPathW(NULL, path, s_Tops[i], FALSE);
            sum = sum * 31 + TimeOf(path);
        }
        for (CNode *p = m_Root->Child; p; p = NextNode(p))
        {
            if (p->IsFolder)
                sum = sum * 31 + TimeOf(p->Path);
        }
        return sum;
    }

    void ReadPrograms()
    {
        static const INT s_Folders[][2] = { { CSIDL_STARTMENU, CSIDL_PROGRAMS }, { CSIDL_COMMON_STARTMENU, CSIDL_COMMON_PROGRAMS } };
        if (m_Root && m_ReadAt == TimeOfAll())
            return;     /* nothing new since last time */
        m_Pins.SetCount(0);
        m_Hits.SetCount(0);
        m_Results.SetCount(0);
        delete m_Root;
        m_Root = new CNode;
        m_Root->IsFolder = TRUE;
        for (UINT i = 0; i < _countof(s_Folders); i++)
        {
            WCHAR top[MAX_PATH] = L"", programs[MAX_PATH] = L"";
            SHGetSpecialFolderPathW(NULL, top, s_Folders[i][0], FALSE);
            SHGetSpecialFolderPathW(NULL, programs, s_Folders[i][1], FALSE);
            if (programs[0])
                ReadFolder(m_Root, programs, NULL, 0);
            if (top[0])
                ReadFolder(m_Root, top, programs, 0);
        }
        m_ReadAt = TimeOfAll();
    }

    static CNode *NextNode(CNode *node)
    {
        if (node->Child)
            return node->Child;
        while (node && !node->Next)
            node = node->Parent;
        return node ? node->Next : NULL;
    }

    CNode *FindPath(LPCWSTR path)
    {
        for (CNode *p = m_Root->Child; p; p = NextNode(p))
        {
            if (!p->IsFolder && !lstrcmpiW(p->Path, path))
                return p;
        }
        return NULL;
    }

    static CStringW TargetOf(LPCWSTR link)
    {
        WCHAR target[MAX_PATH] = L"";
        CComPtr<IShellLinkW> psl;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IShellLinkW, &psl))))
        {
            CComPtr<IPersistFile> ppf;
            if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARG(IPersistFile, &ppf))) && SUCCEEDED(ppf->Load(link, STGM_READ)))
                psl->GetPath(target, _countof(target), NULL, 0);
        }
        return target;
    }

    BOOL IsListed(CNode *node, INT count)
    {
        for (INT i = 0; i < count; i++)
        {
            if (m_Pins[i] == node)
                return TRUE;
        }
        return FALSE;
    }

    void SavePins()
    {
        CAtlArray<WCHAR> data;
        for (INT i = 0; i < m_cPinned; i++)
        {
            for (LPCWSTR p = m_Pins[i]->Path; *p; p++)
                data.Add(*p);
            data.Add(0);
        }
        data.Add(0);
        SHSetValueW(HKEY_CURRENT_USER, s_szKey, L"Kept", REG_MULTI_SZ, data.GetData(), (DWORD)(data.GetCount() * sizeof(WCHAR)));
    }

    void ReadPins()
    {
        m_Pins.SetCount(0);
        DWORD cb = 0, type = 0;
        if (SHGetValueW(HKEY_CURRENT_USER, s_szKey, L"Kept", &type, NULL, &cb) == ERROR_SUCCESS && type == REG_MULTI_SZ)
        {
            CAtlArray<WCHAR> data;
            data.SetCount(cb / sizeof(WCHAR) + 2);
            ZeroMemory(data.GetData(), data.GetCount() * sizeof(WCHAR));
            SHGetValueW(HKEY_CURRENT_USER, s_szKey, L"Kept", &type, data.GetData(), &cb);
            for (LPCWSTR p = data.GetData(); *p; p += lstrlenW(p) + 1)
            {
                CNode *node = FindPath(p);
                if (node && !IsListed(node, (INT)m_Pins.GetCount()))
                    m_Pins.Add(node);
            }
            m_cPinned = (INT)m_Pins.GetCount();
        }
        else
        {
            /* The first time: a few handy programs, if the Start menu has them */
            static const LPCWSTR s_Handy[] = { L"rapps.exe", L"wordpad.exe", L"notepad.exe", L"mspaint.exe", L"calc.exe" };
            CNode *found[_countof(s_Handy)] = { NULL };
            for (CNode *p = m_Root->Child; p; p = NextNode(p))
            {
                if (p->IsFolder)
                    continue;
                CStringW target = TargetOf(p->Path);
                for (UINT i = 0; i < _countof(s_Handy); i++)
                {
                    if (!found[i] && !lstrcmpiW(PathFindFileNameW(target), s_Handy[i]))
                        found[i] = p;
                }
            }
            for (UINT i = 0; i < _countof(s_Handy); i++)
            {
                if (found[i])
                    m_Pins.Add(found[i]);
            }
            m_cPinned = (INT)m_Pins.GetCount();
            if (m_cPinned)
                SavePins();
        }

        /* Fill up with what gets used most */
        while ((INT)m_Pins.GetCount() < MAX_PINS)
        {
            CNode *best = NULL;
            DWORD most = 0;
            for (CNode *p = m_Root->Child; p; p = NextNode(p))
            {
                DWORD used = 0, size = sizeof(used);
                if (!p->IsFolder && !IsListed(p, (INT)m_Pins.GetCount()) &&
                    SHGetValueW(HKEY_CURRENT_USER, s_szUsedKey, p->Path, NULL, &used, &size) == ERROR_SUCCESS && used > most)
                {
                    best = p;
                    most = used;
                }
            }
            if (!best)
                break;
            m_Pins.Add(best);
        }
    }

    void ReadNames()
    {
        for (UINT i = 0; i < _countof(s_Places); i++)
        {
            CPlace &place = s_Places[i];
            if (place.Csidl >= 0)
            {
                LPITEMIDLIST pidl = SHCloneSpecialIDList(NULL, place.Csidl, FALSE);
                SHFILEINFOW sfi = { 0 };
                if (pidl && SHGetFileInfoW((LPCWSTR)pidl, 0, &sfi, sizeof(sfi), SHGFI_PIDL | SHGFI_DISPLAYNAME))
                    place.Name = sfi.szDisplayName;
                ILFree(pidl);
            }
            else
            {
                place.Name.LoadStringW(place.Text);
            }
        }
        WCHAR text[256];
        DWORD cch = _countof(text);
        m_User = GetUserNameW(text, &cch) ? text : L"";
        if (!lstrcmpiW(m_User, L"SYSTEM"))
            m_User = L"PawOS";      /* the live CD has no real user */

        /* the name from User Accounts, if there is one */
        USER_INFO_10 *info = NULL;
        if (!m_User.IsEmpty() && NetUserGetInfo(NULL, m_User, 10, (PBYTE *)&info) == NERR_Success && info)
        {
            if (info->usri10_full_name && info->usri10_full_name[0])
                m_User = info->usri10_full_name;
            NetApiBufferFree(info);
        }
        m_Date = GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, NULL, NULL, text, _countof(text)) ? text : L"";
    }

    /***** where everything goes *****/

    void AddHit(HITTYPE type, INT column, INT x, INT y, INT cx, INT cy, CNode *node = NULL, INT index = 0, INT level = 0)
    {
        CHit hit = { { x, y, x + cx, y + cy }, type, column, node, index, level };
        m_Hits.Add(hit);
    }

    /* Does a word in the text start like this? */
    static BOOL HasWord(LPCWSTR text, LPCWSTR start)
    {
        for (LPCWSTR p = text; (p = StrStrIW(p, start)) != NULL; p++)
        {
            if (p == text || !IsCharAlphaNumericW(p[-1]))
                return TRUE;
        }
        return FALSE;
    }

    /* 4: the name starts like this, 3: a word in the name does, 2: every word that was typed is in the name or the
       other words for it, 1: it is somewhere inside the name, 0: no */
    static INT Matches(LPCWSTR name, LPCWSTR words, LPCWSTR text)
    {
        CStringW typed(text);
        typed.TrimRight();
        if (typed.IsEmpty())
            return 0;
        if (StrStrIW(name, typed) == name)
            return 4;
        if (HasWord(name, typed))
            return 3;
        BOOL all = TRUE;
        for (INT at = 0; all && at < typed.GetLength(); )
        {
            INT end = typed.Find(L' ', at);
            if (end < 0)
                end = typed.GetLength();
            if (end > at)
            {
                CStringW word = typed.Mid(at, end - at);
                all = HasWord(name, word) || HasWord(words, word);
            }
            at = end + 1;
        }
        return all ? 2 : StrStrIW(name, typed) ? 1 : 0;
    }

    static LPCWSTR WordsOf(CNode *node)
    {
        CStringW file(PathFindFileNameW(node->Path));
        for (UINT i = 0; i < _countof(s_ProgramWords); i++)
        {
            INT n = lstrlenW(s_ProgramWords[i].Key);
            if ((file[n < file.GetLength() ? n : 0] == L'.') && !StrCmpNIW(file, s_ProgramWords[i].Key, n))
                return s_ProgramWords[i].Words;
        }
        return L"";
    }

    static LPCWSTR WordsOf(const CPlace &place)
    {
        for (UINT i = 0; i < _countof(s_PlaceWords); i++)
        {
            if (place.Csidl == s_PlaceWords[i].Csidl)
                return s_PlaceWords[i].Words;
        }
        return L"";
    }

    LPCWSTR NameOf(const CResult &result)
    {
        switch (result.Type)
        {
            case HIT_PROGRAM: return result.Node->Name;
            case HIT_SETTING: return m_Settings->GetAt(result.Index)->Name;
            default:          return s_Places[result.Index].Name;
        }
    }

    void AddResult(HITTYPE type, CNode *node, INT index)
    {
        CResult result = { type, node, index };
        /* the same name once is enough: some settings are on the menu too */
        for (size_t i = 0; type != HIT_PROGRAM && i < m_Results.GetCount(); i++)
        {
            if (!lstrcmpiW(NameOf(m_Results[i]), NameOf(result)))
                return;
        }
        m_Results.Add(result);
    }

    /* Programs, settings and places for what was typed. The best fits come first */
    void Find()
    {
        m_Results.SetCount(0);
        if (m_Search.IsEmpty())
            return;
        for (INT fit = 4; fit > 0; fit--)
        {
            for (CNode *p = m_Root->Child; p; p = NextNode(p))
            {
                if (!p->IsFolder && Matches(p->Name, WordsOf(p), m_Search) == fit)
                    AddResult(HIT_PROGRAM, p, 0);
            }
            for (size_t i = 0; m_Settings && i < m_Settings->GetCount(); i++)
            {
                const CSetting *setting = m_Settings->GetAt(i);
                if (Matches(setting->Name, setting->Words, m_Search) == fit)
                    AddResult(HIT_SETTING, NULL, (INT)i);
            }
            for (INT i = 0; i < (INT)_countof(s_Places); i++)
            {
                if (s_Places[i].Text == IDS_PAWSTART_DEVICES)
                    continue;       /* that is the Device Manager, which has its own name on the menu */
                if (Matches(s_Places[i].Name, WordsOf(s_Places[i]), m_Search) == fit)
                    AddResult(HIT_PLACE, NULL, i);
            }
        }
    }

    /* PawOS's own files are no answer for people: what they can use has a name and is found above. Only when nothing
       was found, a program right in the system's folders may show up, by the start of its name */
    BOOL IsWantedFile(LPCWSTR path)
    {
        /* nor is one more shortcut to something that is in the list already */
        if (!lstrcmpiW(PathFindExtensionW(path), L".lnk"))
        {
            CStringW link(PathFindFileNameW(path));
            link = link.Left(link.GetLength() - 4);
            for (size_t i = 0; i < m_Results.GetCount(); i++)
            {
                if (!lstrcmpiW(NameOf(m_Results[i]), link))
                    return FALSE;
            }
        }
        WCHAR dir[MAX_PATH];
        INT n = GetWindowsDirectoryW(dir, _countof(dir));
        if (!n || StrCmpNIW(path, dir, n) || path[n] != L'\\')
            return TRUE;
        LPCWSTR name = path + n + 1, ext = PathFindExtensionW(path);
        if (!StrCmpNIW(name, L"system32\\", 9))
            name += 9;
        return !m_Results.GetCount() && !StrChrW(name, L'\\') && StrStrIW(name, m_Search) == name &&
               (!lstrcmpiW(ext, L".exe") || !lstrcmpiW(ext, L".msc"));
    }

    INT BodyTop() const { return S(MARGIN + CY_HEADER); }
    INT BodyBottom() const { return m_cy - S(MARGIN + PAD + CY_SEARCH + 10); }

    void Layout()
    {
        INT x0 = S(MARGIN), left = x0 + S(8), cxLeft = S(X_DIVIDER - 18), top = BodyTop(), bottom = BodyBottom();
        m_Hits.SetCount(0);
        m_ScrollMax = 0;
        SetRectEmpty(&m_rcBar);

        AddHit(HIT_LOGOFF, 2, m_cx - x0 - S(PAD + 2 * 34 + 8), S(MARGIN + 20), S(34), S(30));
        AddHit(HIT_POWER, 2, m_cx - x0 - S(PAD + 34), S(MARGIN + 20), S(34), S(30));
        AddHit(HIT_ACCOUNT, 2, x0 + S(8), S(MARGIN + 8), m_cx - 2 * x0 - S(PAD + 2 * 34 + 8 + 16), S(56));

        if (m_View == VIEW_START)
        {
            INT y = top;
            for (size_t i = 0; i < m_Pins.GetCount(); i++, y += S(CY_BIGROW))
                AddHit(HIT_PROGRAM, 0, left, y, cxLeft, S(CY_BIGROW - 2), m_Pins[i], (INT)i);
            AddHit(HIT_ALL, 0, left, bottom - S(CY_ROW), cxLeft, S(CY_ROW));
        }
        else
        {
            INT row = S(CY_ROW), y = top - m_Scroll, total = 0;
            INT listBottom = m_View == VIEW_ALL ? bottom - S(CY_ROW + 4) : bottom;
            SetRect(&m_rcList, left, top, left + cxLeft, listBottom);
            for (CNode *p = m_View == VIEW_ALL ? m_Root->Child : NULL; p; )
            {
                INT level = 0;
                for (CNode *up = p->Parent; up != m_Root; up = up->Parent)
                    level++;
                if (y + row > top && y < listBottom)
                    AddHit(p->IsFolder ? HIT_FOLDER : HIT_PROGRAM, 0, left, y, cxLeft, row, p, 0, level);
                y += row;
                total += row;
                if (p->IsFolder && !p->Open)
                {
                    /* closed: step over what is in it */
                    while (p && !p->Next)
                        p = p->Parent;
                    p = p ? p->Next : NULL;
                }
                else
                {
                    p = NextNode(p);
                }
            }
            if (m_View == VIEW_SEARCH)
            {
                for (size_t i = 0; i < m_Results.GetCount(); i++)
                {
                    const CResult &result = m_Results[i];
                    if (y + row > top && y < listBottom)
                        AddHit(result.Type, 0, left, y, cxLeft, row, result.Node, result.Index);
                    y += row;
                    total += row;
                }
                for (INT i = -1; i < m_cFiles && m_cFiles; i++)
                {
                    INT cy = i < 0 ? S(26) : row;
                    if (y + cy > top && y < listBottom)
                        AddHit(i < 0 ? HIT_LABEL : HIT_FILE, i < 0 ? 3 : 0, left, y, cxLeft, cy, NULL, i);
                    y += cy;
                    total += cy;
                }
                if (y + row > top && y < listBottom)
                    AddHit(HIT_FIND, 0, left, y, cxLeft, row);
                total += row;
            }
            else
            {
                AddHit(HIT_BACK, 0, left, bottom - S(CY_ROW), cxLeft, S(CY_ROW));
            }
            m_ScrollMax = max(0, total - (listBottom - top));
            if (m_ScrollMax)
            {
                INT x = left + cxLeft - S(8), h = listBottom - top, thumb = max(S(24), h * h / total);
                SetRect(&m_rcBar, x, top, x + S(8), listBottom);
                SetRect(&m_rcThumb, x + S(1), top + (h - thumb) * m_Scroll / m_ScrollMax, x + S(6), 0);
                m_rcThumb.bottom = m_rcThumb.top + thumb;
            }
        }

        INT x = x0 + S(X_DIVIDER + 8), y = top;
        for (INT i = 0; i < (INT)_countof(s_Places); i++, y += S(CY_ROW))
        {
            if (s_Places[i].LineAbove)
                y += S(10);
            AddHit(HIT_PLACE, 1, x, y, m_cx - x0 - S(8) - x, S(CY_ROW), NULL, i);
        }
    }

    void SetScroll(INT scroll)
    {
        scroll = max(0, min(m_ScrollMax, scroll));
        if (scroll != m_Scroll)
        {
            m_Scroll = scroll;
            Refresh();
        }
    }

    void Refresh()
    {
        Layout();
        if (m_Scroll > m_ScrollMax)
        {
            m_Scroll = m_ScrollMax;
            Layout();
        }
        if (m_Hot >= (INT)m_Hits.GetCount())
            m_Hot = -1;
        Invalidate(FALSE);
    }

    void SetView(VIEW view)
    {
        m_View = view;
        m_Scroll = 0;
        m_Hot = -1;
        Refresh();
    }

    void Draw()
    {
        if (!m_Bits)
            return;
        CopyMemory(m_Bits, m_Back, m_cx * m_cy * sizeof(DWORD));
        INT x0 = S(MARGIN);
        CStringW str;

        /* the lists first: rows that are half scrolled away get covered by the parts around them */
        for (INT i = 0; i < (INT)m_Hits.GetCount(); i++)
        {
            const CHit &hit = m_Hits[i];
            RECT rc = hit.rc, rcText = hit.rc;
            BOOL hot = i == m_Hot;
            BOOL big = m_View == VIEW_START && hit.Type == HIT_PROGRAM;
            BOOL list = m_View != VIEW_START && (hit.Type == HIT_PROGRAM || hit.Type == HIT_FOLDER || hit.Type == HIT_FILE || hit.Type == HIT_FIND ||
                                                 hit.Type == HIT_SETTING || (hit.Type == HIT_PLACE && hit.Column == 0));
            if (hit.Column == 2)
                continue;
            if (list && m_ScrollMax)
                rc.right -= S(11);
            if (hot)
                Plate(rc, S(8), Mix(m_crFace, m_crAccent, 110), Mix(m_crFace, m_crAccent, 74), 230, m_crAccent, 230);

            INT icon = S(big ? 32 : 24), y = rc.top + (rc.bottom - rc.top - icon) / 2, x = rc.left + S(8) + hit.Level * S(18);
            rcText.left = x + icon + S(10);
            rcText.right = rc.right - S(8);
            COLORREF crText = hot && GetRValue(m_crFace) <= 128 ? RGB(255, 255, 255) : m_crText;
            switch (hit.Type)
            {
                case HIT_PROGRAM:
                case HIT_FOLDER:
                    NodeIcon(hit.Node, x, y, big);
                    Text(big ? m_FontBold : m_Font, crText, hit.Node->Name, rcText);
                    if (hit.Type == HIT_FOLDER)
                    {
                        float ax = rcText.right - S(6) + 0.5f, ay = (rc.top + rc.bottom) / 2.0f, u = (float)S(3);
                        if (hit.Node->Open)
                        {
                            Line(ax - u, ay - u / 2, ax, ay + u / 2, 1.6f, m_crAccent);
                            Line(ax, ay + u / 2, ax + u, ay - u / 2, 1.6f, m_crAccent);
                        }
                        else
                        {
                            Line(ax - u / 2, ay - u, ax + u / 2, ay, 1.6f, m_crAccent);
                            Line(ax + u / 2, ay, ax - u / 2, ay + u, 1.6f, m_crAccent);
                        }
                    }
                    break;
                case HIT_PLACE:
                    if (s_Places[hit.Index].LineAbove && hit.Column == 1)
                        Line((float)rc.left + S(8), (float)rc.top - S(5), (float)rc.right - S(8), (float)rc.top - S(5), 1, m_crSub, 80);
                    PlaceIcon(s_Places[hit.Index], x, y);
                    Text(hit.Column == 1 ? m_FontBold : m_Font, crText, s_Places[hit.Index].Name, rcText);
                    break;
                case HIT_SETTING:
                    SettingIcon(*m_Settings->GetAt(hit.Index), x, y);
                    Text(m_Font, crText, m_Settings->GetAt(hit.Index)->Name, rcText);
                    break;
                case HIT_LABEL:
                    rcText.left = rc.left + S(12);
                    str.LoadStringW(IDS_PAWSTART_FILES);
                    Text(m_FontBold, m_crAccent, str, rcText);
                    break;
                case HIT_FILE:
                {
                    CFile &file = m_Files[hit.Index];
                    FileIcon(file, x, y);
                    Text(m_Font, crText, file.Name, rcText);
                    HGDIOBJ old = SelectObject(m_hdc, m_Font);
                    SIZE size = { 0 };
                    GetTextExtentPoint32W(m_hdc, file.Name, file.Name.GetLength(), &size);
                    SelectObject(m_hdc, old);
                    rcText.left += size.cx + S(10);
                    if (rcText.right - rcText.left > S(44))
                        Text(m_Font, hot ? crText : m_crSub, file.Folder, rcText);
                    break;
                }
                case HIT_FIND:
                    rcText.left = rc.left + S(12);
                    str.LoadStringW(IDS_PAWSTART_FIND);
                    Text(m_FontBold, hot ? crText : m_crAccent, str, rcText);
                    break;
                default:
                    break;
            }
        }
        if (m_View != VIEW_START)
        {
            /* clip the list by putting the panel back above and below it */
            for (INT y = 0; y < m_cy; y++)
            {
                if (y < m_rcList.top || y >= m_rcList.bottom)
                    CopyMemory(m_Bits + y * m_cx + m_rcList.left - S(2), m_Back + y * m_cx + m_rcList.left - S(2),
                               (m_rcList.right - m_rcList.left + S(4)) * sizeof(DWORD));
            }
            if (m_ScrollMax)
                Plate(m_rcThumb, S(2), m_crAccent, m_crAccent, m_DragFrom >= 0 ? 230 : 130, 0, 0);
        }

        /* All Programs, or the way back */
        for (INT i = 0; i < (INT)m_Hits.GetCount(); i++)
        {
            const CHit &hit = m_Hits[i];
            if (hit.Type != HIT_ALL && hit.Type != HIT_BACK)
                continue;
            RECT rc = hit.rc;
            if (i == m_Hot)
                Plate(rc, S(8), Mix(m_crFace, m_crAccent, 110), Mix(m_crFace, m_crAccent, 74), 230, m_crAccent, 230);
            str.LoadStringW(hit.Type == HIT_ALL ? IDS_PAWSTART_ALL : IDS_PAWSTART_BACK);
            float ay = (rc.top + rc.bottom) / 2.0f, u = (float)S(4);
            RECT rcText = rc;
            rcText.left += hit.Type == HIT_ALL ? S(12) : S(28);
            Text(m_FontBold, m_crAccent, str, rcText);
            float ax = (float)rc.left + S(16), d = -u / 2;
            if (hit.Type == HIT_ALL)
            {
                HGDIOBJ old = SelectObject(m_hdc, m_FontBold);
                SIZE size = { 0 };
                GetTextExtentPoint32W(m_hdc, str, str.GetLength(), &size);
                SelectObject(m_hdc, old);
                ax = (float)rcText.left + size.cx + S(12);
                d = u / 2;
            }
            Line(ax - d, ay - u, ax + d, ay, 1.8f, m_crAccent);
            Line(ax + d, ay, ax - d, ay + u, 1.8f, m_crAccent);
        }

        /* who is here */
        INT face = S(44);
        if (m_Face.cx != face)
        {
            /* the picture from User Accounts */
            WCHAR user[256 + 1] = L"";
            DWORD length = _countof(user);
            GetUserNameW(user, &length);
            HBITMAP hbm = PawUi_UserPicture(user);
            bool chosen = hbm != NULL;
            if (!hbm)
                hbm = (HBITMAP)LoadImageW(hExplorerInstance, MAKEINTRESOURCEW(IDB_PAWSTART_USER), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
            INT cx, cy;
            DWORD *bits = GetPixels(hbm, cx, cy);
            if (bits)
            {
                // Chosen pictures have no transparency, GDI hands that out as all see-through
                for (INT i = 0; chosen && i < cx * cy; i++)
                    bits[i] |= 0xFF000000;
                Scale(m_Face, bits, cx, cy, face);
            }
            delete[] bits;
            DeleteObject(hbm);
        }
        HITTYPE hot = m_Hot >= 0 ? m_Hits[m_Hot].Type : HIT_NONE;
        if (hot == HIT_ACCOUNT)
            Plate(m_Hits[m_Hot].rc, S(8), m_crText, m_crText, 24, m_crAccent, 200);
        Picture(m_Face, x0 + S(16), S(MARGIN + 14));
        RECT rcName = { x0 + S(72), S(MARGIN + 13), m_cx - x0 - S(100), S(MARGIN + 39) };
        Text(m_FontBig, m_crText, m_User, rcName);
        RECT rcDate = { x0 + S(72), S(MARGIN + 39), m_cx - x0 - S(100), S(MARGIN + 59) };
        str = m_Date;
        if (hot == HIT_LOGOFF || hot == HIT_POWER)
            str.LoadStringW(hot == HIT_POWER ? IDS_PAWSTART_POWER : IDS_PAWSTART_LOGOFF);
        else if (hot == HIT_ACCOUNT)
            str.LoadStringW(IDS_PAWSTART_ACCOUNT);
        Text(m_Font, hot == HIT_LOGOFF || hot == HIT_POWER || hot == HIT_ACCOUNT ? m_crAccent : m_crSub, str, rcDate);

        for (INT i = 0; i < 2; i++)
        {
            const RECT &rc = m_Hits[i].rc;
            float cx = (rc.left + rc.right) / 2.0f, cy = (rc.top + rc.bottom) / 2.0f, u = m_Dpi / 96.0f;
            if (m_Hits[i].Type == HIT_POWER)
            {
                INT f = i == m_Hot ? 60 : 0;
                Plate(rc, S(8), Mix(Mix(m_crPower, RGB(255, 255, 255), 24), RGB(255, 255, 255), f), Mix(Mix(m_crPower, 0, 40), RGB(255, 255, 255), f), 256,
                      Mix(m_crPower, RGB(255, 255, 255), 180), i == m_Hot ? 256 : 110);
                Ring(cx, cy + u, 6 * u, 1.9f * u, 0.45f, RGB(255, 255, 255));
                Line(cx, cy - 6.5f * u, cx, cy - u, 1.9f * u, RGB(255, 255, 255));
            }
            else
            {
                Plate(rc, S(8), m_crText, m_crText, i == m_Hot ? 60 : 24, i == m_Hot ? m_crAccent : m_crSub, i == m_Hot ? 256 : 140);
                Line(cx - u, cy - 6 * u, cx - 6 * u, cy - 6 * u, 1.7f * u, m_crText);
                Line(cx - 6 * u, cy - 6 * u, cx - 6 * u, cy + 6 * u, 1.7f * u, m_crText);
                Line(cx - 6 * u, cy + 6 * u, cx - u, cy + 6 * u, 1.7f * u, m_crText);
                Line(cx - 2 * u, cy, cx + 6 * u, cy, 1.7f * u, m_crText);
                Line(cx + 3 * u, cy - 3 * u, cx + 6 * u, cy, 1.7f * u, m_crText);
                Line(cx + 3 * u, cy + 3 * u, cx + 6 * u, cy, 1.7f * u, m_crText);
            }
        }

        /* the line between the columns, and the search box */
        float xl = x0 + S(X_DIVIDER) + 0.5f;
        Line(xl, (float)BodyTop() + S(2), xl, (float)BodyBottom() - S(4), 1, m_crSub, 80);
        RECT rc = { x0 + S(PAD), m_cy - S(MARGIN + PAD + CY_SEARCH), m_cx - x0 - S(PAD), m_cy - S(MARGIN + PAD) };
        BOOL dark = GetRValue(m_crFace) + GetGValue(m_crFace) + GetBValue(m_crFace) < 384;
        COLORREF field = dark ? Mix(m_crPage, 0, 90) : RGB(255, 255, 255);
        Plate(rc, S(9), field, field, 220, m_Search.IsEmpty() ? m_crSub : m_crAccent, m_Search.IsEmpty() ? 90 : 230);
        float u = m_Dpi / 96.0f, gx = rc.left + 19 * u, gy = (rc.top + rc.bottom) / 2.0f - u;
        Ring(gx, gy, 4.6f * u, 1.7f * u, 0, m_crText);
        Line(gx + 3.6f * u, gy + 3.6f * u, gx + 7.4f * u, gy + 7.4f * u, 1.9f * u, m_crText);
        RECT rcText = { rc.left + S(36), rc.top, rc.right - S(10), rc.bottom };
        INT caret = rcText.left - S(2);
        if (m_Search.IsEmpty())
        {
            str.LoadStringW(IDS_PAWSTART_SEARCH);
            Text(m_Font, m_crSub, str, rcText);
        }
        else
        {
            Text(m_Font, m_crText, m_Search, rcText);
            HGDIOBJ old = SelectObject(m_hdc, m_Font);
            SIZE size = { 0 };
            GetTextExtentPoint32W(m_hdc, m_Search, m_Search.GetLength(), &size);
            SelectObject(m_hdc, old);
            caret = min(rcText.right, rcText.left + size.cx + S(2));
        }
        if (m_bCaret)
            Line((float)caret, (float)rc.top + S(10), (float)caret, (float)rc.bottom - S(10), 1.2f * u, m_crAccent);
    }

    /***** what happens on a click *****/

    void Launch(LPCWSTR file, LPCITEMIDLIST pidl = NULL, LPCWSTR params = NULL)
    {
        SHELLEXECUTEINFOW sei = { sizeof(sei), pidl ? (ULONG)SEE_MASK_INVOKEIDLIST : 0 };
        WCHAR path[MAX_PATH];
        if (file && file[0] == L'%' && ExpandEnvironmentStringsW(file, path, _countof(path)) - 1 < _countof(path))
            file = path;
        sei.nShow = SW_SHOWNORMAL;
        sei.lpFile = file;
        sei.lpIDList = (LPVOID)pidl;
        sei.lpParameters = params;
        ShellExecuteExW(&sei);
    }

    void Run(CNode *node)
    {
        CStringW path(node->Path);
        DWORD used = 0, size = sizeof(used);
        SHGetValueW(HKEY_CURRENT_USER, s_szUsedKey, path, NULL, &used, &size);
        used++;
        SHSetValueW(HKEY_CURRENT_USER, s_szUsedKey, path, REG_DWORD, &used, sizeof(used));
        Hide();
        Launch(path);
    }

    void TrayCommand(UINT command)
    {
        Hide();
        ::PostMessageW(m_Tray->GetHWND(), WM_COMMAND, command, 0);
    }

    void Activate(INT index)
    {
        if (index < 0 || index >= (INT)m_Hits.GetCount())
            return;
        CHit hit = m_Hits[index];
        switch (hit.Type)
        {
            case HIT_PROGRAM:
                Run(hit.Node);
                break;
            case HIT_FILE:
            {
                CStringW path(m_Files[hit.Index].Path);
                Hide();
                Launch(path);
                break;
            }
            case HIT_SETTING:
            {
                const CSetting *setting = m_Settings->GetAt(hit.Index);
                INT tool = setting->Tool;
                LPITEMIDLIST pidl = setting->Pidl ? ILClone(setting->Pidl) : NULL;
                Hide();
                if (pidl)
                    Launch(NULL, pidl);
                else if (tool >= 0)
                    Launch(s_Tools[tool].File, NULL, s_Tools[tool].Params);
                ILFree(pidl);
                break;
            }
            case HIT_FOLDER:
                hit.Node->Open = !hit.Node->Open;
                Refresh();
                break;
            case HIT_PLACE:
            {
                CPlace &place = s_Places[hit.Index];
                if (place.Command)
                {
                    TrayCommand(place.Command);
                }
                else if (place.File)
                {
                    Hide();
                    Launch(place.File);
                }
                else
                {
                    LPITEMIDLIST pidl = SHCloneSpecialIDList(NULL, place.Csidl, TRUE);
                    Hide();
                    if (pidl)
                        Launch(NULL, pidl);
                    ILFree(pidl);
                }
                break;
            }
            case HIT_ALL:
                SetView(VIEW_ALL);
                break;
            case HIT_BACK:
                SetView(VIEW_START);
                break;
            case HIT_FIND:
                Hide();
                SHFindFiles(NULL, NULL);
                break;
            case HIT_ACCOUNT:
                Hide();
                Launch(L"rundll32.exe", NULL, L"shell32.dll,Control_RunDLL usrmgr.cpl");
                break;
            case HIT_LOGOFF:
                TrayCommand(TRAYCMD_LOGOFF_DIALOG);
                break;
            case HIT_POWER:
                TrayCommand(TRAYCMD_SHUTDOWN_DIALOG);
                break;
            default:
                break;
        }
    }

    void SetSearch(LPCWSTR text)
    {
        CStringW copy(text);
        m_Search = copy;
        Find();
        /* the files found so far stay while they still fit, until the answer to this search is here */
        INT kept = 0;
        for (INT i = 0; i < m_cFiles; i++)
        {
            if (m_Search.IsEmpty() || !StrStrIW(m_Files[i].Name, m_Search) || !IsWantedFile(m_Files[i].Path))
                continue;
            if (kept != i)
                SetFile(kept, m_Files[i].Path);
            kept++;
        }
        m_cFiles = kept;
        m_AskId++;
        if (!m_Search.IsEmpty() && !PawKit_AskFiles(m_hWnd, m_AskId, m_Search, PAWKIT_MAX_ANSWER))
            m_cFiles = 0;
        m_View = m_Search.IsEmpty() ? VIEW_START : VIEW_SEARCH;
        m_Scroll = 0;
        m_Hot = -1;
        Refresh();
        if (m_View == VIEW_SEARCH)
            m_Hot = FirstOf(0);     /* Enter starts the first one */
    }

    void SetFile(INT index, LPCWSTR path)
    {
        CFile &file = m_Files[index];
        CStringW copy(path);
        INT slash = copy.ReverseFind(L'\\');
        file.Path = copy;
        file.Name = copy.Mid(slash + 1);
        if (!lstrcmpiW(PathFindExtensionW(file.Name), L".lnk"))
            file.Name = file.Name.Left(file.Name.GetLength() - 4);
        copy = slash > 0 ? copy.Left(slash) : CStringW();
        file.Folder = copy.Mid(copy.ReverseFind(L'\\') + 1);
        file.Icon.cx = 0;
    }

    BOOL IsOnMenu(LPCWSTR path)
    {
        for (CNode *p = m_Root->Child; p; p = NextNode(p))
        {
            if (!p->IsFolder && !lstrcmpiW(p->Path, path))
                return TRUE;
        }
        return FALSE;
    }

    /* the files for a search, from PawKit */
    LRESULT OnCopyData(UINT, WPARAM, LPARAM lParam, BOOL &)
    {
        const COPYDATASTRUCT *data = (const COPYDATASTRUCT *)lParam;
        const PAWKITANSWER *answer = data ? (const PAWKITANSWER *)data->lpData : NULL;
        if (!answer || data->dwData != PAWKIT_ANSWER || data->cbData < FIELD_OFFSET(PAWKITANSWER, Paths))
            return FALSE;
        if (answer->Id != m_AskId || m_View != VIEW_SEARCH || !IsOpen())
            return TRUE;

        /* what is chosen stays chosen, unless that is only the first line */
        BOOL first = m_Hot < 0 || m_Hot == FirstOf(0);
        CHit hot = { { 0 } };
        CStringW path;
        if (!first)
        {
            hot = m_Hits[m_Hot];
            if (hot.Type == HIT_FILE)
                path = m_Files[hot.Index].Path;
        }

        const WCHAR *p = answer->Paths;
        const WCHAR *end = p + (data->cbData - FIELD_OFFSET(PAWKITANSWER, Paths)) / sizeof(WCHAR);
        m_cFiles = 0;
        for (DWORD i = 0; i < answer->Count && m_cFiles < MAX_FILES; i++)
        {
            const WCHAR *stop = p;
            while (stop < end && *stop)
                stop++;
            if (stop >= end)
                break;
            if (stop > p && IsWantedFile(p) && !IsOnMenu(p))
                SetFile(m_cFiles++, p);
            p = stop + 1;
        }

        m_Hot = -1;
        Refresh();
        for (INT i = 0; !first && i < (INT)m_Hits.GetCount(); i++)
        {
            const CHit &hit = m_Hits[i];
            if (hit.Type == hot.Type && hit.Node == hot.Node &&
                (hit.Type == HIT_FILE ? m_Files[hit.Index].Path == path : hit.Index == hot.Index))
            {
                m_Hot = i;
            }
        }
        if (m_Hot < 0)
            m_Hot = FirstOf(0);
        return TRUE;
    }

    /* the settings are here */
    LRESULT OnSettings(UINT, WPARAM, LPARAM lParam, BOOL &)
    {
        BOOL first = m_Hot < 0 || m_Hot == FirstOf(0);
        FreeSettings(m_Settings);
        m_Settings = (CSettings *)lParam;
        Find();
        if (m_View != VIEW_SEARCH || !IsOpen())
            return 0;
        for (INT i = m_cFiles; i-- > 0; )
        {
            if (IsWantedFile(m_Files[i].Path))
                continue;
            for (INT j = i + 1; j < m_cFiles; j++)
                SetFile(j - 1, m_Files[j].Path);
            m_cFiles--;
        }
        Refresh();
        if (first || m_Hot < 0)
            m_Hot = FirstOf(0);
        return 0;
    }

    /* could this be typed into Run? */
    static BOOL IsCommand(LPCWSTR text)
    {
        WCHAR path[MAX_PATH];
        return SearchPathW(NULL, text, L".exe", _countof(path), path, NULL) != 0;
    }

    INT FirstOf(INT column)
    {
        for (INT i = 0; i < (INT)m_Hits.GetCount(); i++)
        {
            if (m_Hits[i].Column == column)
                return i;
        }
        return -1;
    }

    void MoveHot(INT dx, INT dy)
    {
        if (m_Hot < 0)
        {
            m_Hot = FirstOf(dx > 0 ? 1 : 0);
        }
        else if (dy)
        {
            /* the nearest one above or below, scrolling a long list along */
            CHit from = m_Hits[m_Hot];
            INT best = -1;
            for (INT i = 0; i < (INT)m_Hits.GetCount(); i++)
            {
                if (m_Hits[i].Column != from.Column || (m_Hits[i].rc.top - from.rc.top) * dy <= 0)
                    continue;
                if (best < 0 || AbsInt(m_Hits[i].rc.top - from.rc.top) < AbsInt(m_Hits[best].rc.top - from.rc.top))
                    best = i;
            }
            BOOL list = m_View != VIEW_START && from.Column == 0 && from.Type != HIT_BACK;
            if (list && (best < 0 || m_Hits[best].Type == HIT_BACK || m_Hits[best].rc.top < m_rcList.top || m_Hits[best].rc.bottom > m_rcList.bottom))
            {
                INT old = m_Scroll;
                SetScroll(m_Scroll + dy * S(CY_ROW));
                if (m_Scroll != old)
                {
                    INT y = from.rc.top + dy * S(CY_ROW) - (m_Scroll - old);
                    for (INT i = 0; i < (INT)m_Hits.GetCount(); i++)
                    {
                        if (m_Hits[i].Column == 0 && m_Hits[i].Type != HIT_BACK && AbsInt(m_Hits[i].rc.top - y) < S(CY_ROW) / 2)
                            best = i;
                    }
                }
            }
            if (best >= 0)
                m_Hot = best;
        }
        else
        {
            INT column = m_Hits[m_Hot].Column == 1 ? 0 : 1, y = m_Hits[m_Hot].rc.top, best = -1;
            for (INT i = 0; i < (INT)m_Hits.GetCount(); i++)
            {
                if (m_Hits[i].Column == column && (best < 0 || AbsInt(m_Hits[i].rc.top - y) < AbsInt(m_Hits[best].rc.top - y)))
                    best = i;
            }
            m_Hot = best;
        }
        Invalidate(FALSE);
    }

    INT HitTest(POINT pt)
    {
        for (INT i = 0; i < (INT)m_Hits.GetCount(); i++)
        {
            const CHit &hit = m_Hits[i];
            if (hit.Type == HIT_LABEL || !PtInRect(&hit.rc, pt))
                continue;
            if (m_View != VIEW_START && hit.Column == 0 && hit.Type != HIT_BACK && !PtInRect(&m_rcList, pt))
                continue;
            return i;
        }
        return -1;
    }

    LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL &)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(&ps);
        Draw();
        if (m_hdc)
            BitBlt(hdc, 0, 0, m_cx, m_cy, m_hdc, 0, 0, SRCCOPY);
        EndPaint(&ps);
        NameForReaders();
        return 0;
    }

    /* We draw everything by ourselves, so a program that reads the screen aloud finds
       no text here. The window's title is always the name of the chosen entry. */
    VOID NameForReaders()
    {
        CStringW str;
        WCHAR szOld[MAX_PATH] = L"";
        if (m_Hot >= 0 && m_Hot < (INT)m_Hits.GetCount())
        {
            const CHit &hit = m_Hits[m_Hot];
            switch (hit.Type)
            {
                case HIT_PROGRAM:
                case HIT_FOLDER:  str = hit.Node->Name; break;
                case HIT_PLACE:   str = s_Places[hit.Index].Name; break;
                case HIT_FILE:    str = m_Files[hit.Index].Name; break;
                case HIT_SETTING: str = m_Settings->GetAt(hit.Index)->Name; break;
                case HIT_FIND:    str.LoadStringW(IDS_PAWSTART_FIND); break;
                case HIT_ALL:     str.LoadStringW(IDS_PAWSTART_ALL); break;
                case HIT_BACK:    str.LoadStringW(IDS_PAWSTART_BACK); break;
                case HIT_LOGOFF:  str.LoadStringW(IDS_PAWSTART_LOGOFF); break;
                case HIT_ACCOUNT: str.LoadStringW(IDS_PAWSTART_ACCOUNT); break;
                case HIT_POWER:   str.LoadStringW(IDS_PAWSTART_POWER); break;
                default: break;
            }
        }
        if (str.IsEmpty())
            str.LoadStringW(IDS_START);
        ::GetWindowTextW(m_hWnd, szOld, _countof(szOld));
        if (str != szOld)
        {
            SetWindowTextW(str);
            NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, m_hWnd, OBJID_WINDOW, CHILDID_SELF);
        }
    }

    LRESULT OnEraseBkgnd(UINT, WPARAM, LPARAM, BOOL &) { return TRUE; }

    LRESULT OnActivate(UINT, WPARAM wParam, LPARAM, BOOL &)
    {
        if (LOWORD(wParam) == WA_INACTIVE && !m_bMenu)
            Hide();
        return 0;
    }

    LRESULT OnMouseMove(UINT, WPARAM, LPARAM lParam, BOOL &)
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (m_DragFrom >= 0)
        {
            INT room = (m_rcBar.bottom - m_rcBar.top) - (m_rcThumb.bottom - m_rcThumb.top);
            SetScroll(m_DragScroll + MulDiv(pt.y - m_DragFrom, m_ScrollMax, max(1, room)));
            return 0;
        }
        /* a resting mouse doesn't take the choice away from the keyboard */
        if (pt.x == m_LastMouse.x && pt.y == m_LastMouse.y)
            return 0;
        m_LastMouse = pt;
        INT hot = HitTest(pt);
        if (hot != m_Hot)
        {
            m_Hot = hot;
            Invalidate(FALSE);
        }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, m_hWnd };
        TrackMouseEvent(&tme);
        return 0;
    }

    LRESULT OnMouseLeave(UINT, WPARAM, LPARAM, BOOL &)
    {
        if (!m_bMenu && m_View != VIEW_SEARCH)
        {
            m_Hot = -1;
            Invalidate(FALSE);
        }
        return 0;
    }

    LRESULT OnLButtonDown(UINT, WPARAM, LPARAM lParam, BOOL &)
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        RECT rc = { S(MARGIN), S(MARGIN), m_cx - S(MARGIN), m_cy - S(MARGIN) };
        if (!PtInRect(&rc, pt))
        {
            Hide();
        }
        else if (m_ScrollMax && PtInRect(&m_rcBar, pt))
        {
            if (pt.y < m_rcThumb.top || pt.y >= m_rcThumb.bottom)
                SetScroll(m_Scroll + (pt.y < m_rcThumb.top ? -1 : 1) * (m_rcBar.bottom - m_rcBar.top));
            m_DragFrom = pt.y;
            m_DragScroll = m_Scroll;
            SetCapture();
        }
        return 0;
    }

    LRESULT OnLButtonUp(UINT, WPARAM, LPARAM lParam, BOOL &)
    {
        if (m_DragFrom >= 0)
        {
            m_DragFrom = -1;
            ReleaseCapture();
            Invalidate(FALSE);
            return 0;
        }
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        Activate(HitTest(pt));
        return 0;
    }

    LRESULT OnCaptureChanged(UINT, WPARAM, LPARAM, BOOL &)
    {
        m_DragFrom = -1;
        return 0;
    }

    LRESULT OnMouseWheel(UINT, WPARAM wParam, LPARAM, BOOL &)
    {
        if (m_View != VIEW_START)
        {
            SetScroll(m_Scroll - GET_WHEEL_DELTA_WPARAM(wParam) * S(CY_ROW) * 2 / WHEEL_DELTA);
            m_Hot = -1;
            Invalidate(FALSE);
        }
        return 0;
    }

    /* Right click on a program: keep it on the list, or take it off */
    void FileMenu(LPCWSTR path, POINT pt)
    {
        enum { CMD_OPEN = 1, CMD_SHOW };
        HMENU hMenu = CreatePopupMenu();
        CStringW str;
        Invalidate(FALSE);
        str.LoadStringW(IDS_PAWSTART_OPEN);
        AppendMenuW(hMenu, MF_STRING, CMD_OPEN, str);
        SetMenuDefaultItem(hMenu, CMD_OPEN, FALSE);
        str.LoadStringW(IDS_PAWSTART_SHOW);
        AppendMenuW(hMenu, MF_STRING, CMD_SHOW, str);
        m_bMenu = TRUE;
        INT cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, m_hWnd, NULL);
        m_bMenu = FALSE;
        DestroyMenu(hMenu);
        if (cmd)
        {
            CStringW folder(path);
            folder = folder.Left(folder.ReverseFind(L'\\') + 1);
            Hide();
            Launch(cmd == CMD_OPEN ? path : (LPCWSTR)folder);
        }
        else if (GetForegroundWindow() != m_hWnd)
        {
            Hide();
        }
    }

    LRESULT OnContextMenu(UINT, WPARAM, LPARAM lParam, BOOL &)
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (pt.x == -1 && pt.y == -1)
        {
            if (m_Hot < 0)
                return 0;
            pt.x = m_Hits[m_Hot].rc.left + S(24);
            pt.y = m_Hits[m_Hot].rc.bottom;
            ClientToScreen(&pt);
        }
        else
        {
            POINT ptClient = pt;
            ScreenToClient(&ptClient);
            m_Hot = HitTest(ptClient);
        }
        if (m_Hot >= 0 && m_Hits[m_Hot].Type == HIT_FILE)
        {
            FileMenu(CStringW(m_Files[m_Hits[m_Hot].Index].Path), pt);
            return 0;
        }
        if (m_Hot < 0 || m_Hits[m_Hot].Type != HIT_PROGRAM)
            return 0;
        CNode *node = m_Hits[m_Hot].Node;
        BOOL kept = IsListed(node, m_cPinned), listed = IsListed(node, (INT)m_Pins.GetCount());
        Invalidate(FALSE);

        enum { CMD_OPEN = 1, CMD_KEEP, CMD_REMOVE };
        HMENU hMenu = CreatePopupMenu();
        CStringW str;
        str.LoadStringW(IDS_PAWSTART_OPEN);
        AppendMenuW(hMenu, MF_STRING, CMD_OPEN, str);
        SetMenuDefaultItem(hMenu, CMD_OPEN, FALSE);
        if (!kept)
        {
            str.LoadStringW(IDS_PAWSTART_KEEP);
            AppendMenuW(hMenu, MF_STRING, CMD_KEEP, str);
        }
        if (listed)
        {
            str.LoadStringW(IDS_PAWSTART_REMOVE);
            AppendMenuW(hMenu, MF_STRING, CMD_REMOVE, str);
        }
        m_bMenu = TRUE;
        INT cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, m_hWnd, NULL);
        m_bMenu = FALSE;
        DestroyMenu(hMenu);
        if (cmd == CMD_OPEN)
        {
            Run(node);
            return 0;
        }
        if (cmd == CMD_KEEP || cmd == CMD_REMOVE)
        {
            CAtlArray<CNode *> pins;
            for (INT i = 0; i < m_cPinned; i++)
            {
                if (m_Pins[i] != node)
                    pins.Add(m_Pins[i]);
            }
            if (cmd == CMD_KEEP)
            {
                if (pins.GetCount() >= MAX_PINS)
                    pins.SetCount(MAX_PINS - 1);
                pins.Add(node);
            }
            else
            {
                SHDeleteValueW(HKEY_CURRENT_USER, s_szUsedKey, node->Path);
            }
            m_Pins.SetCount(0);
            for (size_t i = 0; i < pins.GetCount(); i++)
                m_Pins.Add(pins[i]);
            m_cPinned = (INT)m_Pins.GetCount();
            SavePins();
            ReadPins();
            m_Hot = -1;
            Refresh();
        }
        if (GetForegroundWindow() != m_hWnd)
            Hide();
        return 0;
    }

    LRESULT OnKeyDown(UINT, WPARAM wParam, LPARAM, BOOL &)
    {
        switch (wParam)
        {
            case VK_ESCAPE:
                if (m_View == VIEW_START)
                    Hide();
                else
                    SetSearch(L"");
                break;
            case VK_UP:    MoveHot(0, -1); break;
            case VK_DOWN:  MoveHot(0, 1);  break;
            case VK_LEFT:  MoveHot(-1, 0); break;
            case VK_RIGHT: MoveHot(1, 0);  break;
            case VK_PRIOR: SetScroll(m_Scroll - (m_rcList.bottom - m_rcList.top)); break;
            case VK_NEXT:  SetScroll(m_Scroll + (m_rcList.bottom - m_rcList.top)); break;
            case VK_TAB:
                if (m_Hits.GetCount())
                {
                    INT n = (INT)m_Hits.GetCount();
                    do
                    {
                        m_Hot = m_Hot < 0 ? FirstOf(0) : (m_Hot + (GetKeyState(VK_SHIFT) < 0 ? n - 1 : 1)) % n;
                    } while (m_Hot >= 0 && m_Hits[m_Hot].Type == HIT_LABEL);
                    Invalidate(FALSE);
                }
                break;
            case VK_RETURN:
                if (m_View == VIEW_SEARCH && m_Hot >= 0 && FirstOf(0) == m_Hot &&
                    (m_Hits[m_Hot].Type == HIT_FIND || (m_Hits[m_Hot].Type == HIT_FILE && IsCommand(m_Search))))
                {
                    /* no such program on the menu: maybe it is a command, like in Run */
                    CStringW text(m_Search);
                    SHELLEXECUTEINFOW sei = { sizeof(sei), SEE_MASK_FLAG_NO_UI };
                    sei.nShow = SW_SHOWNORMAL;
                    sei.lpFile = text;
                    Hide();
                    if (!ShellExecuteExW(&sei))
                        SHFindFiles(NULL, NULL);
                    break;
                }
                Activate(m_Hot);
                break;
        }
        return 0;
    }

    LRESULT OnChar(UINT, WPARAM wParam, LPARAM, BOOL &)
    {
        CStringW text(m_Search);
        if (wParam == VK_BACK)
        {
            if (text.IsEmpty())
                return 0;
            text = text.Left(text.GetLength() - 1);
        }
        else if (wParam < L' ' || text.GetLength() > 60 || (wParam == L' ' && text.IsEmpty()))
        {
            return 0;
        }
        else
        {
            text += (WCHAR)wParam;
        }
        SetSearch(text);
        return 0;
    }

    LRESULT OnTimer(UINT, WPARAM, LPARAM, BOOL &)
    {
        m_bCaret = !m_bCaret;
        RECT rc = { S(MARGIN + PAD), m_cy - S(MARGIN + PAD + CY_SEARCH), m_cx - S(MARGIN + PAD), m_cy - S(MARGIN + PAD) };
        InvalidateRect(&rc, FALSE);
        return 0;
    }

    LRESULT OnGetDlgCode(UINT, WPARAM, LPARAM, BOOL &) { return DLGC_WANTALLKEYS | DLGC_WANTCHARS; }

public:
    CPawStart() :
        m_Root(NULL), m_cPinned(0), m_Hot(-1), m_Scroll(0), m_ScrollMax(0), m_View(VIEW_START), m_cFiles(0), m_Settings(NULL), m_SettingsAt(0), m_AskId(0), m_ClosedAt(0), m_ReadAt(0),
        m_bCaret(TRUE), m_bMenu(FALSE), m_Dpi(96), m_DragFrom(-1), m_DragScroll(0),
        m_hdc(NULL), m_hbm(NULL), m_hbmOld(NULL), m_Bits(NULL), m_Back(NULL), m_cx(0), m_cy(0),
        m_Font(NULL), m_FontBold(NULL), m_FontBig(NULL)
    {
        SetRectEmpty(&m_rcList);
        SetRectEmpty(&m_rcBar);
        SetRectEmpty(&m_rcThumb);
    }

    DECLARE_WND_CLASS_EX(L"PawOSStartMenu", 0, -1)

    BEGIN_MSG_MAP(CPawStart)
        MESSAGE_HANDLER(WM_PAINT, OnPaint)
        MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
        MESSAGE_HANDLER(WM_ACTIVATE, OnActivate)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouseMove)
        MESSAGE_HANDLER(WM_MOUSELEAVE, OnMouseLeave)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, OnLButtonDown)
        MESSAGE_HANDLER(WM_LBUTTONUP, OnLButtonUp)
        MESSAGE_HANDLER(WM_CAPTURECHANGED, OnCaptureChanged)
        MESSAGE_HANDLER(WM_MOUSEWHEEL, OnMouseWheel)
        MESSAGE_HANDLER(WM_CONTEXTMENU, OnContextMenu)
        MESSAGE_HANDLER(WM_KEYDOWN, OnKeyDown)
        MESSAGE_HANDLER(WM_CHAR, OnChar)
        MESSAGE_HANDLER(WM_TIMER, OnTimer)
        MESSAGE_HANDLER(WM_COPYDATA, OnCopyData)
        MESSAGE_HANDLER(WM_SETTINGS, OnSettings)
        MESSAGE_HANDLER(WM_GETDLGCODE, OnGetDlgCode)
    END_MSG_MAP()

    /* A window that couldn't be finished for want of memory is gone without a word: forget it, so that a new one is made */
    BOOL HasWindow()
    {
        if (m_hWnd && !::IsWindow(m_hWnd))
            m_hWnd = NULL;
        return m_hWnd != NULL;
    }

    BOOL IsOpen() { return HasWindow() && IsWindowVisible(); }
    BOOL JustClosed() { return m_ClosedAt && GetTickCount() - m_ClosedAt < 300; }

    void Hide()
    {
        if (!IsOpen())
            return;
        KillTimer(TIMER_CARET);
        m_ClosedAt = GetTickCount();
        ShowWindow(SW_HIDE);
        FreePicture();
        FreeFonts();
        Tray_OnStartMenuDismissed(m_Tray);
    }

    /* rcButton: the Start button on the screen. edge: which side of the screen the taskbar is on */
    BOOL Show(ITrayWindow *tray, const RECT &rcButton, UINT edge)
    {
        m_Tray = tray;
        if (!HasWindow() && !Create(NULL, CWindow::rcDefault))
            return FALSE;

        HDC hdc = ::GetDC(NULL);
        m_Dpi = GetDeviceCaps(hdc, LOGPIXELSY);
        ::ReleaseDC(NULL, hdc);

        /* "Large fonts" in the display settings make the whole menu bigger, as far as the screen has room for it */
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromRect(&rcButton, MONITOR_DEFAULTTONEAREST), &mi);
        const INT rows = max(MAX_PINS * CY_BIGROW + CY_ROW + 6, (INT)_countof(s_Places) * CY_ROW + 10);
        const INT cyAll = CY_HEADER + rows + 10 + CY_SEARCH + PAD + 12;
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        {
            INT big = MulDiv(labs(ncm.lfMenuFont.lfHeight), 96, 12), most = MulDiv(mi.rcWork.bottom - mi.rcWork.top, 96, cyAll);
            m_Dpi = max(m_Dpi, min(big, most));
        }

        m_crText = GetSysColor(COLOR_WINDOWTEXT);
        m_crFace = GetSysColor(COLOR_BTNFACE);
        m_crPage = GetSysColor(COLOR_WINDOW);
        m_crAccent = GetSysColor(COLOR_HOTLIGHT);
        m_crLine = GetSysColor(COLOR_BTNSHADOW);
        /* the power button looks like the one that closes windows */
        m_crPower = RGB(207, 47, 116);
        if (HTHEME hTheme = OpenThemeData(m_hWnd, L"WINDOW"))
        {
            GetThemeColor(hTheme, WP_CLOSEBUTTON, CBS_NORMAL, TMT_FILLCOLORHINT, &m_crPower);
            CloseThemeData(hTheme);
        }
        m_crSub = Mix(m_crText, m_crFace, 60);
        m_Face.cx = 0;      /* they may have picked another one */
        FreeFonts();
        MakeFonts();
        ReadPrograms();
        CheckLook();
        ReadPins();
        ReadNames();

        RECT rcTray;
        ::GetWindowRect(m_Tray->GetHWND(), &rcTray);
        INT cx = S(CX_PANEL + 2 * MARGIN), cy = S(CY_HEADER + rows + 10 + CY_SEARCH + PAD + 2 * MARGIN), gap = S(6 - MARGIN);
        INT x = rcButton.left + gap, y = rcTray.top - cy - gap;
        if (edge == ABE_TOP)
            y = rcTray.bottom + gap;
        else if (edge == ABE_LEFT)
            x = rcTray.right + gap, y = rcButton.top + gap;
        else if (edge == ABE_RIGHT)
            x = rcTray.left - cx - gap, y = rcButton.top + gap;
        x = max(mi.rcMonitor.left + gap, min(x, mi.rcMonitor.right - cx - gap));
        y = max(mi.rcMonitor.top + gap, min(y, mi.rcMonitor.bottom - cy - gap));

        m_Search.Empty();
        m_cFiles = 0;
        m_View = VIEW_START;
        m_Hot = -1;
        m_Scroll = 0;
        m_DragFrom = -1;
        m_bCaret = TRUE;
        GetCursorPos(&m_LastMouse);
        m_LastMouse.x -= x;
        m_LastMouse.y -= y;
        if (!MakePanel(x, y, cx, cy))
            return FALSE;
        Layout();
        Draw();
        SetWindowPos(HWND_TOPMOST, x, y, cx, cy, SWP_SHOWWINDOW);
        SetForegroundWindow(m_hWnd);
        SetFocus();
        SetTimer(TIMER_CARET, 530, NULL);

        /* what the search should know of the Control Panel, now and then again because programs add buttons to it */
        if ((!m_SettingsAt || GetTickCount() - m_SettingsAt > 60000) && SHCreateThread(ReadSettings, m_hWnd, CTF_COINIT, NULL))
            m_SettingsAt = max(GetTickCount(), 1u);
        return TRUE;
    }
};

static CPawStart *s_pStart = NULL;

BOOL PawStart_IsWanted()
{
    SHELLSTATE ss = { 0 };
    SHGetSetSettings(&ss, SSF_STARTPANELON, FALSE);
    return ss.fStartPanelOn && !SHRestricted(REST_NOSTARTPANEL);
}

BOOL PawStart_IsOpen()
{
    return s_pStart && s_pStart->IsOpen();
}

VOID PawStart_Hide()
{
    if (s_pStart)
        s_pStart->Hide();
}

BOOL PawStart_Show(ITrayWindow *Tray, const RECT *prcButton, UINT Edge)
{
    if (!s_pStart)
        s_pStart = new CPawStart;
    /* The click on the Start button that closed the menu shouldn't open it again */
    if (s_pStart->JustClosed())
    {
        Tray_OnStartMenuDismissed(Tray);
        return TRUE;
    }
    return s_pStart->Show(Tray, *prcButton, Edge);
}
