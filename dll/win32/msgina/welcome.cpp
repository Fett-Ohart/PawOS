/*
 * PROJECT:     PawOS logon
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The welcome screen: click your name, type your password, come in
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Nobody is logged on yet, so no look of anybody's can be used here: like in Windows XP this screen has
 * colors of its own. What lies behind it is the wallpaper for new users.
 * Turned off with LogonType = 0 below HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon.
 */

#define COM_NO_WINDOWS_H
#include "msgina.h"
#include <wingdi.h>
#include <winnls.h>
#include <lmcons.h>
#include <lmaccess.h>
#include <lmapibuf.h>
#include <lmerr.h>
#include <reactos/pawui.h>

#define IDC_PASSWORD    100
#define TIMER_CLOCK     1
#define MAX_USERS       32

static const COLORREF Night = RGB(24, 14, 58), Glow = RGB(70, 66, 150), White = RGB(248, 246, 255),
                      Soft = RGB(214, 206, 240), Edge = RGB(150, 138, 214), Teal = RGB(63, 224, 208),
                      Pink = RGB(255, 143, 204), Red = RGB(200, 30, 96), Field = RGB(26, 12, 52);

struct USER
{
    WCHAR Name[UNLEN + 1];
    WCHAR Shown[UNLEN + 1];
    bool Admin;
    bool SignedIn;
    HBITMAP hFace;      // the picture they chose, or NULL
};

enum HIT { HIT_NONE, HIT_ENTER, HIT_OTHER, HIT_RESTART, HIT_OFF, HIT_SWITCH, HIT_USER };

class CWelcome
{
    PGINA_CONTEXT m_Context;
    bool m_Locked;
    HWND m_hWnd, m_hEdit;
    WNDPROC m_OldEdit;

    USER m_Users[MAX_USERS];
    int m_Count, m_Selected, m_First;
    bool m_Password;            // the chosen one has to type one
    UINT m_Message;
    bool m_Error;
    int m_Hot, m_Focus;
    WORD m_Minute;
    bool m_Caps;

    int m_cx, m_cy;
    HDC m_hdc;                  // what is on the screen
    HBITMAP m_hBitmap;
    DWORD *m_Bits, *m_Back, *m_Glass;
    HGDIOBJ m_hOld;
    HFONT m_Clock, m_Date, m_Name, m_Bold, m_Text;
    HBRUSH m_FieldBrush;
    HBITMAP m_hFace;

public:
    CWelcome(PGINA_CONTEXT Context, bool Locked);
    ~CWelcome();
    bool FindUsers();
    static INT_PTR CALLBACK DialogProc(HWND, UINT, WPARAM, LPARAM);

private:
    static LRESULT CALLBACK EditProc(HWND, UINT, WPARAM, LPARAM);

    // Sizes are those of a screen that is 900 high, smaller screens don't get smaller letters than 80 percent
    int S(int Size) { return MulDiv(Size, max(m_cy, 720), 900); }

    void Start(HWND hWnd);
    bool FitScreen();
    void FreeScreen();
    void MakeBack();
    void Blur(int cx);
    HFONT Font(int Height, int Weight);

    int CardHeight(int User) { return User == m_Selected ? S(m_Password ? 214 : 144) : S(Row()); }
    int Gap() { return Row() < 72 ? 6 : 14; }
    int Row();
    void CardRect(int User, RECT *rc);
    void FieldRect(RECT *rc);
    bool ButtonRect(int Which, RECT *rc);
    int HitTest(POINT pt);

    void Card(const RECT &rc, int Radius, COLORREF Top, COLORREF Bottom, int Strength);
    void Write(HFONT hFont, COLORREF Color, LPCWSTR Text, RECT rc, UINT Flags);
    void Button(int Which, UINT Id, COLORREF Fill, int Strength);
    void Face(int User, int x, int y, int Size);
    void Draw();
    void Refresh();

    void Select(int User, bool Clicked);
    void Say(UINT Message, bool Error);
    void Enter();
    void Do(int Hit);
    void NextFocus(int Step);
    void Key(WPARAM Key);
};

CWelcome::CWelcome(PGINA_CONTEXT Context, bool Locked) :
    m_Context(Context), m_Locked(Locked), m_hWnd(NULL), m_hEdit(NULL), m_OldEdit(NULL),
    m_Count(0), m_Selected(-1), m_First(0), m_Password(false), m_Message(0), m_Error(false),
    m_Hot(HIT_NONE), m_Focus(HIT_NONE), m_Minute(0xFFFF), m_Caps(false), m_cx(0), m_cy(0),
    m_hdc(NULL), m_hBitmap(NULL), m_Bits(NULL), m_Back(NULL), m_Glass(NULL), m_hOld(NULL),
    m_Clock(NULL), m_Date(NULL), m_Name(NULL), m_Bold(NULL), m_Text(NULL), m_FieldBrush(NULL), m_hFace(NULL)
{
}

CWelcome::~CWelcome()
{
    FreeScreen();
    if (m_FieldBrush)
        DeleteObject(m_FieldBrush);
    if (m_hFace)
        DeleteObject(m_hFace);
    for (int i = 0; i < m_Count; i++)
    {
        if (m_Users[i].hFace)
            DeleteObject(m_Users[i].hFace);
    }
}

// Everything that has the size of the screen
void
CWelcome::FreeScreen()
{
    if (m_hdc)
    {
        if (m_hOld)
            SelectObject(m_hdc, m_hOld);
        DeleteDC(m_hdc);
    }
    HGDIOBJ Objects[] = { m_hBitmap, m_Clock, m_Date, m_Name, m_Bold, m_Text };
    for (int i = 0; i < (int)_countof(Objects); i++)
    {
        if (Objects[i])
            DeleteObject(Objects[i]);
    }
    delete[] m_Back;
    delete[] m_Glass;
    m_hdc = NULL;
    m_hOld = NULL;
    m_hBitmap = NULL;
    m_Clock = m_Date = m_Name = m_Bold = m_Text = NULL;
    m_Bits = m_Back = m_Glass = NULL;
}

/* WHO IS THERE ***************************************************************/

static bool
IsHidden(LPCWSTR Name)
{
    HKEY hKey;
    DWORD Value = 1;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon\\SpecialAccounts\\UserList",
                      0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (ReadRegDwordValue(hKey, Name, &Value) != ERROR_SUCCESS)
            Value = 1;
        RegCloseKey(hKey);
    }
    return Value == 0;
}

bool
CWelcome::FindUsers()
{
    USER_INFO_20 *Info = NULL;
    DWORD Read = 0, Total = 0, Resume = 0;
    NET_API_STATUS Status;
    int Admins = 0;

    if (m_Locked)
    {
        StringCchCopyW(m_Users[0].Name, _countof(m_Users[0].Name), m_Context->UserName);
        StringCchCopyW(m_Users[0].Shown, _countof(m_Users[0].Shown), m_Context->UserName);
        USER_INFO_10 *Mine = NULL;
        if (NetUserGetInfo(NULL, m_Users[0].Name, 10, (PBYTE *)&Mine) == NERR_Success && Mine)
        {
            if (Mine->usri10_full_name && Mine->usri10_full_name[0])
                StringCchCopyW(m_Users[0].Shown, _countof(m_Users[0].Shown), Mine->usri10_full_name);
            NetApiBufferFree(Mine);
        }
        m_Users[0].Admin = m_Users[0].SignedIn = false;
        m_Users[0].hFace = PawUi_UserPicture(m_Users[0].Name);
        m_Count = 1;
        return m_Context->UserName[0] != 0;
    }

    // Our NetUserEnum hands out one person at a time
    do
    {
        Status = NetUserEnum(NULL, 20, FILTER_NORMAL_ACCOUNT, (PBYTE *)&Info, MAX_PREFERRED_LENGTH, &Read, &Total, &Resume);
        if ((Status != NERR_Success && Status != ERROR_MORE_DATA) || !Info)
            break;

        for (DWORD i = 0; i < Read && m_Count < MAX_USERS; i++)
        {
            USER *User = &m_Users[m_Count];
            USER_INFO_1 *More = NULL;

            if ((Info[i].usri20_flags & UF_ACCOUNTDISABLE) || IsHidden(Info[i].usri20_name))
                continue;

            StringCchCopyW(User->Name, _countof(User->Name), Info[i].usri20_name);
            StringCchCopyW(User->Shown, _countof(User->Shown),
                           (Info[i].usri20_full_name && Info[i].usri20_full_name[0]) ? Info[i].usri20_full_name : Info[i].usri20_name);
            User->Admin = false;
            if (NetUserGetInfo(NULL, User->Name, 1, (PBYTE *)&More) == NERR_Success)
            {
                User->Admin = More->usri1_priv == USER_PRIV_ADMIN;
                NetApiBufferFree(More);
            }
            if (User->Admin && Info[i].usri20_user_id != DOMAIN_USER_RID_ADMIN)
                Admins++;
            // Kept apart until it's clear whether it is needed
            if (Info[i].usri20_user_id == DOMAIN_USER_RID_ADMIN)
                User->Shown[UNLEN] = L'!';
            m_Count++;
        }
        NetApiBufferFree(Info);
        Info = NULL;
    } while (Status == ERROR_MORE_DATA && Read);

    // The built-in Administrator only shows up while nobody else could look after this PC
    for (int i = 0; i < m_Count; i++)
    {
        bool BuiltIn = m_Users[i].Shown[UNLEN] == L'!';
        m_Users[i].Shown[UNLEN] = 0;
        if (BuiltIn && Admins && _wcsicmp(m_Users[i].Name, m_Context->UserName) != 0)
        {
            m_Count--;
            MoveMemory(&m_Users[i], &m_Users[i + 1], (m_Count - i) * sizeof(USER));
            i--;
        }
    }
    for (int i = 0; i < m_Count; i++)
    {
        m_Users[i].SignedIn = IsSignedIn(m_Context, m_Users[i].Name);
        m_Users[i].hFace = PawUi_UserPicture(m_Users[i].Name);
    }
    return m_Count > 0;
}

/* THE PICTURE ****************************************************************/

HFONT
CWelcome::Font(int Height, int Weight)
{
    return CreateFontW(-Height, 0, 0, 0, Weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Nunito");
}

void
CWelcome::MakeBack()
{
    WCHAR Path[MAX_PATH] = L"", Full[MAX_PATH];
    DWORD Size = sizeof(Path) - sizeof(WCHAR);
    HBITMAP hPicture = NULL;
    BITMAP bm;
    HKEY hKey;
    RECT rc = { 0, 0, m_cx, m_cy };
    int x, y;

    if (RegOpenKeyExW(HKEY_USERS, L".DEFAULT\\Control Panel\\Desktop", 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        RegQueryValueExW(hKey, L"Wallpaper", NULL, NULL, (PBYTE)Path, &Size);
        RegCloseKey(hKey);
    }
    if (Path[0] && ExpandEnvironmentStringsW(Path, Full, _countof(Full)))
        hPicture = (HBITMAP)LoadImageW(NULL, Full, IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION);

    if (hPicture && GetObjectW(hPicture, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0)
    {
        // Fills the screen, what is too much on two sides is cut off
        HDC hdc = CreateCompatibleDC(m_hdc);
        HGDIOBJ hOld = SelectObject(hdc, hPicture);
        int cx = bm.bmWidth, cy = MulDiv(bm.bmWidth, m_cy, m_cx);

        if (cy > bm.bmHeight)
        {
            cy = bm.bmHeight;
            cx = MulDiv(bm.bmHeight, m_cx, m_cy);
        }
        SetStretchBltMode(m_hdc, HALFTONE);
        SetBrushOrgEx(m_hdc, 0, 0, NULL);
        StretchBlt(m_hdc, 0, 0, m_cx, m_cy, hdc, (bm.bmWidth - cx) / 2, (bm.bmHeight - cy) / 2, cx, cy, SRCCOPY);
        SelectObject(hdc, hOld);
        DeleteDC(hdc);
    }
    else
    {
        PawUi_RoundRect(m_hdc, &rc, 0, Night, Glow, 256, 0, 0);
    }
    if (hPicture)
        DeleteObject(hPicture);
    GdiFlush();

    // Darker at the left and at the bottom, where the letters are, so they can be read on any picture
    for (y = 0; y < m_cy; y++)
    {
        int Low = max(0, (y - m_cy * 3 / 4) * 480 / m_cy);

        for (x = 0; x < m_cx; x++)
        {
            int Dark = max(max(30, 130 - x * 200 / m_cx), min(Low, 120));
            DWORD c = m_Bits[y * m_cx + x];

            m_Bits[y * m_cx + x] = ((((c >> 16) & 255) * (256 - Dark) / 256) << 16) |
                                   ((((c >> 8) & 255) * (256 - Dark) / 256) << 8) |
                                   ((c & 255) * (256 - Dark) / 256);
        }
    }

    m_Back = new DWORD[m_cx * m_cy];
    m_Glass = new DWORD[m_cx * m_cy];
    CopyMemory(m_Back, m_Bits, m_cx * m_cy * sizeof(DWORD));
    CopyMemory(m_Glass, m_Bits, m_cx * m_cy * sizeof(DWORD));
    Blur(min(m_cx, S(640)));
}

// Three passes of a running average look like frosted glass
void
CWelcome::Blur(int cx)
{
    int r = S(14), w = 2 * r + 1;
    DWORD *Line = new DWORD[max(cx, m_cy)];

    for (int Pass = 0; Pass < 6; Pass++)
    {
        bool Down = Pass & 1;
        int Count = Down ? cx : m_cy, Length = Down ? m_cy : cx, Step = Down ? m_cx : 1;

        for (int k = 0; k < Count; k++)
        {
            DWORD *p = Down ? m_Glass + k : m_Glass + k * m_cx;
            int R = 0, G = 0, B = 0, i;

            for (i = 0; i < Length; i++)
                Line[i] = p[i * Step];
            for (i = -r; i <= r; i++)
            {
                DWORD c = Line[max(0, min(Length - 1, i))];
                R += (c >> 16) & 255;
                G += (c >> 8) & 255;
                B += c & 255;
            }
            for (i = 0; i < Length; i++)
            {
                DWORD In = Line[min(Length - 1, i + r + 1)], Out = Line[max(0, i - r)];
                p[i * Step] = ((R / w) << 16) | ((G / w) << 8) | (B / w);
                R += (int)((In >> 16) & 255) - (int)((Out >> 16) & 255);
                G += (int)((In >> 8) & 255) - (int)((Out >> 8) & 255);
                B += (int)(In & 255) - (int)(Out & 255);
            }
        }
    }
    delete[] Line;
}

// A piece of glass: PawUi_RoundRect does the color and the edge, the glass itself goes below it first
void
CWelcome::Card(const RECT &rc, int Radius, COLORREF Top, COLORREF Bottom, int Strength)
{
    GdiFlush();
    for (int y = rc.top; y < rc.bottom; y++)
    {
        // Whole pixels are enough here, the smooth edge comes on top
        int d = max(Radius - (y - rc.top), Radius - (rc.bottom - 1 - y)), In = 0;

        if (y < 0 || y >= m_cy)
            continue;
        if (d > 0)
        {
            while ((Radius - In) * (Radius - In) + d * d > Radius * Radius && In < Radius)
                In++;
        }
        int Left = max((int)rc.left + In, 0), Right = min((int)rc.right - In, m_cx);
        if (Right > Left)
            CopyMemory(&m_Bits[y * m_cx + Left], &m_Glass[y * m_cx + Left], (Right - Left) * sizeof(DWORD));
    }
    PawUi_RoundRect(m_hdc, &rc, Radius, Top, Bottom, Strength, Edge, 150);
}

void
CWelcome::Write(HFONT hFont, COLORREF Color, LPCWSTR Text, RECT rc, UINT Flags)
{
    HGDIOBJ hOld = SelectObject(m_hdc, hFont);

    SetBkMode(m_hdc, TRANSPARENT);
    SetTextColor(m_hdc, Color);
    DrawTextW(m_hdc, Text, -1, &rc, Flags | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(m_hdc, hOld);
}

void
CWelcome::Face(int User, int x, int y, int Size)
{
    HBITMAP hFace = m_Users[User].hFace ? m_Users[User].hFace : m_hFace;
    BITMAP bm;
    HDC hdc;
    HGDIOBJ hOld;
    HRGN hRound;

    if (!hFace || !GetObjectW(hFace, sizeof(bm), &bm))
        return;
    hdc = CreateCompatibleDC(m_hdc);
    hOld = SelectObject(hdc, hFace);
    SetStretchBltMode(m_hdc, HALFTONE);
    if (hFace == m_hFace)
    {
        /* Ours has see-through corners: put it on what is there, in its own size, then shrink that */
        HDC hdcMix = CreateCompatibleDC(m_hdc);
        HBITMAP hMix = CreateCompatibleBitmap(m_hdc, bm.bmWidth, bm.bmHeight);
        HGDIOBJ hOldMix = SelectObject(hdcMix, hMix);
        BLENDFUNCTION Blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };

        SetStretchBltMode(hdcMix, HALFTONE);
        StretchBlt(hdcMix, 0, 0, bm.bmWidth, bm.bmHeight, m_hdc, x, y, Size, Size, SRCCOPY);
        GdiAlphaBlend(hdcMix, 0, 0, bm.bmWidth, bm.bmHeight, hdc, 0, 0, bm.bmWidth, bm.bmHeight, Blend);
        StretchBlt(m_hdc, x, y, Size, Size, hdcMix, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
        SelectObject(hdcMix, hOldMix);
        DeleteObject(hMix);
        DeleteDC(hdcMix);
        SelectObject(hdc, hOld);
        DeleteDC(hdc);
        return;
    }
    hRound = CreateRoundRectRgn(x, y, x + Size + 1, y + Size + 1, Size / 5, Size / 5);
    SelectClipRgn(m_hdc, hRound);
    StretchBlt(m_hdc, x, y, Size, Size, hdc, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
    SelectObject(hdc, hOld);
    DeleteDC(hdc);
    SelectClipRgn(m_hdc, NULL);
    DeleteObject(hRound);
}

/* WHERE THINGS ARE ***********************************************************/

/* The height of everybody but the chosen one: smaller in a big family, so that nobody is out of sight */
int
CWelcome::Row()
{
    int Others = m_Count - 1, Room = MulDiv(m_cy - S(100) - S(330), 96, S(96)) - 214;

    if (Others < 1 || Room >= Others * (72 + 14))
        return 72;
    return max(40, min(64, Room / Others - 6));
}

void
CWelcome::CardRect(int User, RECT *rc)
{
    int y = S(330);

    for (int i = m_First; i < User; i++)
        y += CardHeight(i) + S(Gap());
    SetRect(rc, S(96), y, S(96) + S(540), y + CardHeight(User));
}

void
CWelcome::FieldRect(RECT *rc)
{
    CardRect(m_Selected, rc);
    rc->left += S(28);
    rc->right -= S(28) + S(110) + S(10);
    rc->bottom -= S(28);
    rc->top = rc->bottom - S(48);
}

bool
CWelcome::ButtonRect(int Which, RECT *rc)
{
    int Width = S(120), Right = m_cx - S(60);

    if (Which == HIT_ENTER)
    {
        if (m_Selected < 0)
            return false;
        CardRect(m_Selected, rc);
        rc->right -= S(28);
        rc->left = rc->right - S(110);
        rc->bottom -= m_Password ? S(28) : (rc->bottom - rc->top - S(48)) / 2;
        rc->top = rc->bottom - S(48);
        return m_Selected >= m_First;
    }
    if (Which == HIT_SWITCH)
    {
        if (!m_Locked)
            return false;
        SetRect(rc, Right - S(150), m_cy - S(46) - S(40), Right, m_cy - S(46));
        return true;
    }
    if (m_Locked || (Which != HIT_OTHER && !m_Context->bShutdownWithoutLogon))
        return false;

    // From the right: Turn Off, Restart, Other User
    int Place = HIT_OFF - Which;
    if (!m_Context->bShutdownWithoutLogon)
        Place = 0;
    SetRect(rc, Right - Place * (Width + S(12)) - Width, m_cy - S(46) - S(40), 0, m_cy - S(46));
    rc->right = rc->left + Width;
    return true;
}

int
CWelcome::HitTest(POINT pt)
{
    RECT rc;

    for (int i = HIT_ENTER; i <= HIT_SWITCH; i++)
    {
        if (ButtonRect(i, &rc) && PtInRect(&rc, pt))
            return i;
    }
    for (int i = m_First; i < m_Count; i++)
    {
        CardRect(i, &rc);
        if (rc.bottom > m_cy - S(100))
            break;
        if (PtInRect(&rc, pt))
            return HIT_USER + i;
    }
    return HIT_NONE;
}

void
CWelcome::Button(int Which, UINT Id, COLORREF Fill, int Strength)
{
    WCHAR Text[64];
    COLORREF Color = White, Outline = Edge;
    RECT rc;

    if (!ButtonRect(Which, &rc))
        return;
    if (Which == HIT_ENTER)
        Color = Night;
    if (m_Hot == Which)
    {
        Fill = PawUi_Mix(Fill, White, 48);
        Strength = 256;
    }
    if (m_Focus == Which)
        Outline = White;
    PawUi_RoundRect(m_hdc, &rc, S(11), PawUi_Mix(Fill, White, 26), Fill, Strength, Outline, m_Focus == Which ? 256 : 170);
    LoadStringW(hDllInstance, Id, Text, _countof(Text));
    Write(m_Bold, Color, Text, rc, DT_CENTER | DT_VCENTER);
}

void
CWelcome::Draw()
{
    WCHAR Text[128];
    SYSTEMTIME Now;
    RECT rc;

    CopyMemory(m_Bits, m_Back, m_cx * m_cy * sizeof(DWORD));

    // The clock
    GetLocalTime(&Now);
    m_Minute = Now.wMinute;
    GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &Now, NULL, Text, _countof(Text));
    SetRect(&rc, S(96), S(70), m_cx, S(200));
    Write(m_Clock, White, Text, rc, DT_TOP);
    GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &Now, NULL, Text, _countof(Text));
    SetRect(&rc, S(98), S(202), m_cx, S(244));
    Write(m_Date, White, Text, rc, DT_VCENTER);

    // Everybody who can come in
    bool Below = false;
    for (int i = m_First; i < m_Count; i++)
    {
        bool Chosen = i == m_Selected;
        int Edge1 = Row() < 72 ? 6 : 12;
        int Size = S(Chosen ? 88 : Row() - 2 * Edge1), Pad = S(Chosen ? 28 : Edge1);
        RECT Card1;

        CardRect(i, &Card1);
        if (Card1.bottom > m_cy - S(100))
        {
            Below = true;
            break;
        }
        Card(Card1, S(18), Chosen ? Glow : PawUi_Mix(Night, Glow, m_Hot == HIT_USER + i ? 200 : 90), Night, 176);
        Face(i, Card1.left + Pad, Card1.top + Pad, Size);

        rc = Card1;
        rc.left += Pad + Size + S(20);
        rc.right -= S(24);
        if (!Chosen)
        {
            if (m_Users[i].SignedIn && Row() < 72)
            {
                LoadStringW(hDllInstance, IDS_WELCOME_SIGNEDIN, Text, _countof(Text));
                Write(m_Text, Teal, Text, rc, DT_VCENTER | DT_RIGHT);
                rc.right -= S(110);
            }
            else if (m_Users[i].SignedIn)
            {
                LoadStringW(hDllInstance, IDS_WELCOME_SIGNEDIN, Text, _countof(Text));
                RECT Low = rc;
                Low.top += S(37);
                Low.bottom -= S(11);
                Write(m_Text, Teal, Text, Low, DT_VCENTER);
                rc.top += S(11);
                rc.bottom -= S(35);
            }
            Write(m_Bold, White, m_Users[i].Shown, rc, DT_VCENTER);
            continue;
        }
        if (!m_Password)
            rc.right -= S(110) + S(14);
        rc.top += Pad + S(6);
        rc.bottom = rc.top + S(44);
        Write(m_Name, White, m_Users[i].Shown, rc, DT_VCENTER);
        rc.top = rc.bottom;
        rc.bottom = rc.top + S(26);
        UINT Message = m_Message;
        if (m_Password && m_Caps)
            Message = IDS_WELCOME_CAPS;
        else if (!Message)
            Message = m_Locked ? IDS_WELCOME_LOCKED : m_Users[i].SignedIn ? IDS_WELCOME_OPEN :
                      m_Password ? IDS_WELCOME_TYPE : IDS_WELCOME_READY;
        LoadStringW(hDllInstance, Message, Text, _countof(Text));
        Write(m_Text, m_Error ? Pink : Soft, Text, rc, DT_VCENTER);

        if (m_Password)
        {
            FieldRect(&rc);
            PawUi_RoundRect(m_hdc, &rc, S(11), Field, Field, 256, Teal, m_Focus == HIT_NONE ? 256 : 120);
        }
        Button(HIT_ENTER, IDS_WELCOME_ENTER, Teal, 256);
    }

    if (Below || m_First > 0)
    {
        LoadStringW(hDllInstance, IDS_WELCOME_MORE, Text, _countof(Text));
        SetRect(&rc, S(96) + S(560), S(330), S(96) + S(960), S(356));
        Write(m_Text, Soft, Text, rc, DT_VCENTER);
    }

    // PawOS
    SetRect(&rc, S(96), m_cy - S(92), m_cx, m_cy - S(40));
    Write(m_Name, White, L"Paw", rc, DT_VCENTER);
    HGDIOBJ hOld = SelectObject(m_hdc, m_Name);
    SIZE Size = { 0 };
    GetTextExtentPoint32W(m_hdc, L"Paw", 3, &Size);
    SelectObject(m_hdc, hOld);
    rc.left += Size.cx;
    Write(m_Name, Pink, L"OS", rc, DT_VCENTER);

    Button(HIT_OTHER, IDS_WELCOME_OTHER, Glow, 200);
    Button(HIT_RESTART, IDS_WELCOME_RESTART, Glow, 200);
    Button(HIT_OFF, IDS_WELCOME_OFF, Red, 256);
    Button(HIT_SWITCH, IDS_WELCOME_SWITCH, Glow, 200);
    GdiFlush();
}

void
CWelcome::Refresh()
{
    RECT rc;

    if (!m_hdc)
        return;
    // Out of sight it still gets the keys
    if (m_Password && m_Selected >= m_First)
    {
        FieldRect(&rc);
        InflateRect(&rc, -S(14), 0);
        int Height = S(24);
        SetWindowPos(m_hEdit, NULL, rc.left, (rc.top + rc.bottom - Height) / 2, rc.right - rc.left, Height, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    else
    {
        SetWindowPos(m_hEdit, NULL, -200, -200, 20, 20, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    Draw();
    InvalidateRect(m_hWnd, NULL, FALSE);
    InvalidateRect(m_hEdit, NULL, TRUE);
}

/* COMING IN ******************************************************************/

void
CWelcome::Say(UINT Message, bool Error)
{
    m_Message = Message;
    m_Error = Error;
    Refresh();
    UpdateWindow(m_hWnd);
}

void
CWelcome::Select(int User, bool Clicked)
{
    NTSTATUS SubStatus = STATUS_SUCCESS;
    WCHAR Empty[] = L"", Computer[MAX_COMPUTERNAME_LENGTH + 1] = L"";
    DWORD Length = _countof(Computer);

    if (User < 0 || User >= m_Count)
        return;
    m_Selected = User;
    m_Focus = HIT_NONE;
    m_Message = 0;
    m_Error = false;
    if (User < m_First)
        m_First = User;
    SetWindowTextW(m_hEdit, L"");

    if (m_Locked)
    {
        // They may have made or removed their password since they signed in
        m_Password = !IsOwnPassword(m_Context, Empty);
    }
    else
    {
        // Somebody without a password isn't asked for one
        m_Password = true;
        GetComputerNameW(Computer, &Length);
        if (NT_SUCCESS(DoLoginTasks(m_Context, m_Users[User].Name, Computer, Empty, &SubStatus)))
        {
            CloseHandle(m_Context->UserToken);
            m_Context->UserToken = NULL;
            m_Password = false;
        }
    }

    // Everybody in sight if possible, but the chosen one for certain
    m_First = 0;
    for (;;)
    {
        RECT rc;
        CardRect(User, &rc);
        if (rc.bottom <= m_cy - S(100) || m_First >= User)
            break;
        m_First++;
    }
    SetFocus(m_hEdit);
    Refresh();

    if (Clicked && !m_Password)
        Enter();
}

void
CWelcome::Enter()
{
    WCHAR Password[256] = L"", Computer[MAX_COMPUTERNAME_LENGTH + 1] = L"";
    DWORD Length = _countof(Computer);
    NTSTATUS Status, SubStatus = STATUS_SUCCESS;

    if (m_Selected < 0)
        return;
    if (m_Password)
        GetWindowTextW(m_hEdit, Password, _countof(Password));

    if (m_Locked)
    {
        bool Right = IsOwnPassword(m_Context, Password) != FALSE;
        SecureZeroMemory(Password, sizeof(Password));
        if (Right)
        {
            EndDialog(m_hWnd, WLX_SAS_ACTION_UNLOCK_WKSTA);
            return;
        }
        SetWindowTextW(m_hEdit, L"");
        Say(IDS_WELCOME_WRONG, true);
        return;
    }

    Say(IDS_WELCOME_COMING, false);
    GetComputerNameW(Computer, &Length);
    Status = DoLoginTasks(m_Context, m_Users[m_Selected].Name, Computer, Password, &SubStatus);
    if (NT_SUCCESS(Status) && CreateProfile(m_Context, m_Users[m_Selected].Name, Computer, Password))
    {
        // It is compared with this when the PC gets locked
        StringCchCopyW(m_Context->Password, _countof(m_Context->Password), Password);
        SecureZeroMemory(Password, sizeof(Password));
        EndDialog(m_hWnd, WLX_SAS_ACTION_LOGON);
        return;
    }

    SetWindowTextW(m_hEdit, L"");
    if (Status == STATUS_LOGON_FAILURE || Status == STATUS_WRONG_PASSWORD)
    {
        SecureZeroMemory(Password, sizeof(Password));
        m_Password = true;
        Say(IDS_WELCOME_WRONG, true);
        return;
    }

    // Everything unusual, such as a password that has to be changed, is known by the other way to log on
    StringCchCopyW(m_Context->UserName, _countof(m_Context->UserName), m_Users[m_Selected].Name);
    SecureZeroMemory(Password, sizeof(Password));
    EndDialog(m_hWnd, WELCOME_OTHER_USER);
}

void
CWelcome::Do(int Hit)
{
    switch (Hit)
    {
        case HIT_NONE:
            break;
        case HIT_ENTER:
            Enter();
            break;
        case HIT_OTHER:
            EndDialog(m_hWnd, WELCOME_OTHER_USER);
            break;
        case HIT_RESTART:
            EndDialog(m_hWnd, WLX_SAS_ACTION_SHUTDOWN_REBOOT);
            break;
        case HIT_OFF:
            EndDialog(m_hWnd, WLX_SAS_ACTION_SHUTDOWN_POWER_OFF);
            break;
        case HIT_SWITCH:
            EndDialog(m_hWnd, WLX_SAS_ACTION_SWITCH_CONSOLE);
            break;
        default:
            if (Hit - HIT_USER != m_Selected)
                Select(Hit - HIT_USER, true);
            else if (!m_Password)
                Enter();
            break;
    }
}

void
CWelcome::NextFocus(int Step)
{
    RECT rc;

    // The password field is HIT_NONE
    do
        m_Focus = (m_Focus + Step + HIT_USER) % HIT_USER;
    while (m_Focus != HIT_NONE && !ButtonRect(m_Focus, &rc));
    Refresh();
}

void
CWelcome::Key(WPARAM Key)
{
    switch (Key)
    {
        case VK_RETURN:
            if (m_Focus > HIT_ENTER)
                Do(m_Focus);
            else
                Enter();
            break;
        case VK_UP:
            Select(max(m_Selected - 1, 0), false);
            break;
        case VK_DOWN:
            Select(min(m_Selected + 1, m_Count - 1), false);
            break;
        case VK_TAB:
            NextFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
            break;
    }
}

LRESULT CALLBACK
CWelcome::EditProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    CWelcome *This = (CWelcome *)GetWindowLongPtrW(hWnd, GWLP_USERDATA);

    switch (Msg)
    {
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS;
        case WM_KEYDOWN:
            if (wParam == VK_RETURN || wParam == VK_UP || wParam == VK_DOWN || wParam == VK_TAB)
            {
                This->Key(wParam);
                return 0;
            }
            break;
        case WM_KEYUP:
            if (wParam == VK_CAPITAL && This->m_Caps != !!(GetKeyState(VK_CAPITAL) & 1))
            {
                This->m_Caps = !This->m_Caps;
                This->Refresh();
            }
            break;
        case WM_CHAR:
            if (wParam == VK_RETURN || wParam == VK_TAB || wParam == VK_ESCAPE)
                return 0;
            if (This->m_Focus != HIT_NONE)
            {
                if (wParam == VK_SPACE)
                {
                    This->Do(This->m_Focus);
                    return 0;
                }
                This->m_Focus = HIT_NONE;
                This->Refresh();
            }
            break;
        case WM_CONTEXTMENU:
            return 0;
    }
    return CallWindowProcW(This->m_OldEdit, hWnd, Msg, wParam, lParam);
}

// At the start, and when another screen has become the main one
bool
CWelcome::FitScreen()
{
    BITMAPINFO Info = {{ sizeof(Info.bmiHeader) }};
    HDC hdc;

    FreeScreen();
    m_cx = GetSystemMetrics(SM_CXSCREEN);
    m_cy = GetSystemMetrics(SM_CYSCREEN);

    Info.bmiHeader.biWidth = m_cx;
    Info.bmiHeader.biHeight = -m_cy;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    hdc = GetDC(NULL);
    m_hdc = CreateCompatibleDC(hdc);
    m_hBitmap = CreateDIBSection(hdc, &Info, DIB_RGB_COLORS, (PVOID *)&m_Bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (!m_hdc || !m_hBitmap)
    {
        // The other way to log on needs less memory
        FreeScreen();
        EndDialog(m_hWnd, WELCOME_OTHER_USER);
        return false;
    }
    m_hOld = SelectObject(m_hdc, m_hBitmap);

    m_Clock = Font(S(112), FW_NORMAL);
    m_Date = Font(S(26), FW_BOLD);
    m_Name = Font(S(31), FW_BOLD);
    m_Bold = Font(S(17), FW_BOLD);
    m_Text = Font(S(17), FW_NORMAL);
    MakeBack();

    SetWindowPos(m_hWnd, HWND_TOP, GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                 GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN), SWP_NOACTIVATE);
    return true;
}

void
CWelcome::Start(HWND hWnd)
{
    int Last = -1;

    m_hWnd = hWnd;
    if (!FitScreen())
        return;
    m_FieldBrush = CreateSolidBrush(Field);
    m_hFace = (HBITMAP)LoadImageW(hDllInstance, MAKEINTRESOURCEW(IDB_WELCOME_USER), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
    {
        DIBSECTION Dib;

        /* AlphaBlend wants the colors multiplied with the alpha */
        if (GetObjectW(m_hFace, sizeof(Dib), &Dib) == sizeof(Dib) && Dib.dsBm.bmBitsPixel == 32)
        {
            BYTE *Pixel = (BYTE *)Dib.dsBm.bmBits;
            GdiFlush();
            for (LONG i = Dib.dsBm.bmWidth * Dib.dsBm.bmHeight; i > 0; i--, Pixel += 4)
            {
                for (int c = 0; c < 3; c++)
                    Pixel[c] = (BYTE)(Pixel[c] * Pixel[3] / 255);
            }
        }
    }

    m_hEdit = CreateWindowExW(0, L"EDIT", NULL, WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL,
                              -200, -200, 20, 20, hWnd, (HMENU)IDC_PASSWORD, hDllInstance, NULL);
    SetWindowLongPtrW(m_hEdit, GWLP_USERDATA, (LONG_PTR)this);
    m_OldEdit = (WNDPROC)SetWindowLongPtrW(m_hEdit, GWLP_WNDPROC, (LONG_PTR)EditProc);
    SendMessageW(m_hEdit, WM_SETFONT, (WPARAM)m_Bold, FALSE);
    SendMessageW(m_hEdit, EM_SETPASSWORDCHAR, 0x2022, 0);
    SendMessageW(m_hEdit, EM_LIMITTEXT, 255, 0);
    m_Caps = !!(GetKeyState(VK_CAPITAL) & 1);

    SetTimer(hWnd, TIMER_CLOCK, 1000, NULL);

    // Whoever was here last is chosen already, or the only one there is
    for (int i = 0; i < m_Count; i++)
    {
        if (!m_Context->bDontDisplayLastUserName && _wcsicmp(m_Users[i].Name, m_Context->UserName) == 0)
            Last = i;
    }
    if (m_Count == 1)
        Last = 0;
    if (Last >= 0)
        Select(Last, false);
    else
        Refresh();
}

INT_PTR CALLBACK
CWelcome::DialogProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    CWelcome *This = (CWelcome *)GetWindowLongPtrW(hWnd, DWLP_USER);

    if (Msg == WM_INITDIALOG)
    {
        This = (CWelcome *)lParam;
        SetWindowLongPtrW(hWnd, DWLP_USER, lParam);
        This->Start(hWnd);
        if (This->m_hEdit)
            SetFocus(This->m_hEdit);
        return FALSE;
    }
    if (!This)
        return FALSE;

    // With more than one screen the window begins where the leftmost of them does
    int x0 = -GetSystemMetrics(SM_XVIRTUALSCREEN), y0 = -GetSystemMetrics(SM_YVIRTUALSCREEN);

    switch (Msg)
    {
        case WM_ERASEBKGND:
            SetWindowLongPtrW(hWnd, DWLP_MSGRESULT, TRUE);
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);

            BitBlt(hdc, x0, y0, This->m_cx, This->m_cy, This->m_hdc, 0, 0, SRCCOPY);
            ExcludeClipRect(hdc, x0, y0, x0 + This->m_cx, y0 + This->m_cy);
            FillRect(hdc, &ps.rcPaint, (HBRUSH)GetStockObject(BLACK_BRUSH));
            EndPaint(hWnd, &ps);
            return TRUE;
        }

        case WM_DISPLAYCHANGE:
            // Somebody plugged in a screen, or pulled one out
            if (This->FitScreen())
            {
                SendMessageW(This->m_hEdit, WM_SETFONT, (WPARAM)This->m_Bold, FALSE);
                This->Refresh();
            }
            return TRUE;

        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wParam, White);
            SetBkColor((HDC)wParam, Field);
            return (INT_PTR)This->m_FieldBrush;

        case WM_TIMER:
        {
            SYSTEMTIME Now;

            GetLocalTime(&Now);
            if (Now.wMinute != This->m_Minute)
            {
                This->Draw();
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return TRUE;
        }

        case WM_MOUSEMOVE:
        case WM_LBUTTONDOWN:
        {
            POINT pt = { (SHORT)LOWORD(lParam) - x0, (SHORT)HIWORD(lParam) - y0 };
            int Hit = This->HitTest(pt);

            if (Msg == WM_LBUTTONDOWN)
            {
                SetFocus(This->m_hEdit);
                This->Do(Hit);
            }
            else if (Hit != This->m_Hot)
            {
                This->m_Hot = Hit;
                This->Draw();
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return TRUE;
        }

        case WM_SETFOCUS:
        case WM_ACTIVATE:
            if (This->m_hEdit && (Msg == WM_SETFOCUS || LOWORD(wParam) != WA_INACTIVE))
                SetFocus(This->m_hEdit);
            return TRUE;

        case WM_MOUSEWHEEL:
        {
            int First = This->m_First + ((SHORT)HIWORD(wParam) > 0 ? -1 : 1);

            if (First >= 0 && First < This->m_Count)
            {
                This->m_First = First;
                This->Refresh();
            }
            return TRUE;
        }

        case WM_COMMAND:
            // Escape and Enter never close it
            return LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL;

        case WM_DESTROY:
            KillTimer(hWnd, TIMER_CLOCK);
            SetWindowTextW(This->m_hEdit, L"");
            return TRUE;
    }
    return FALSE;
}

/* PUBLIC *********************************************************************/

extern "C" BOOL
WelcomeIsOn(VOID)
{
    HKEY hKey;
    DWORD Value = 0;

    if (GetSystemMetrics(SM_REMOTESESSION))
        return FALSE;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon", 0,
                      KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    if (ReadRegDwordValue(hKey, L"LogonType", &Value) != ERROR_SUCCESS)
        Value = 0;
    RegCloseKey(hKey);
    return Value != 0;
}

/* An action for winlogon, or WELCOME_OTHER_USER for the old way */
extern "C" INT
WelcomeScreen(PGINA_CONTEXT pgContext, BOOL Locked)
{
    CWelcome *Welcome = new CWelcome(pgContext, Locked != FALSE);
    INT Result = WELCOME_OTHER_USER;

    if (Welcome && Welcome->FindUsers())
    {
        Result = pgContext->pWlxFuncs->WlxDialogBoxParam(pgContext->hWlx,
                                                         pgContext->hDllInstance,
                                                         MAKEINTRESOURCEW(IDD_WELCOMESCREEN),
                                                         NULL,
                                                         CWelcome::DialogProc,
                                                         (LPARAM)Welcome);
        if (Result == -1)
            Result = WELCOME_OTHER_USER;
    }
    delete Welcome;
    return Result;
}
