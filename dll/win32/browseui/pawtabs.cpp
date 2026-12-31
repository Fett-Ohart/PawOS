/*
 * PROJECT:     PawOS folder tabs
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The strip with the tabs, above the files of a folder window
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include "../../../base/applications/pawkit/canvas.h"
#include "pawtabs.h"

/***** a tab *****/

CPawTab::CPawTab(LPCITEMIDLIST pidl) : Pidl(NULL), Focused(NULL), Icon(NULL), HasLook(FALSE), Selected(FALSE)
{
    Name[0] = 0;
    SetFolder(pidl);
}

CPawTab::~CPawTab()
{
    ILFree(Pidl);
    ILFree(Focused);
    if (Icon)
        DestroyIcon(Icon);
}

void CPawTab::SetFolder(LPCITEMIDLIST pidl)
{
    LPITEMIDLIST copy = ILClone(pidl);
    ILFree(Pidl);
    Pidl = copy;
    ILFree(Focused);
    Focused = NULL;
    if (Icon)
        DestroyIcon(Icon);
    Icon = NULL;
    Name[0] = 0;

    SHFILEINFOW info = { 0 };
    if (Pidl && SHGetFileInfoW((LPCWSTR)Pidl, 0, &info, sizeof(info),
                               SHGFI_PIDL | SHGFI_DISPLAYNAME | SHGFI_ICON | SHGFI_SMALLICON))
    {
        Icon = info.hIcon;
        lstrcpynW(Name, info.szDisplayName, _countof(Name));
    }
}

/***** the strip *****/

CPawTabs::CPawTabs() : m_Owner(NULL), m_Active(0), m_Hot(NONE), m_Pressed(NONE), m_DropTab(NONE), m_HotClose(FALSE),
    m_PressedClose(FALSE), m_Dragging(FALSE), m_Tracking(FALSE), m_Canvas(NULL), m_Tip(NULL)
{
    m_TipText[0] = 0;
}

CPawTabs::~CPawTabs()
{
    for (INT i = 0; i < m_Tabs.GetSize(); i++)
        delete m_Tabs[i];
    delete m_Canvas;
}

BOOL CPawTabs::Open(HWND hwndParent, IPawTabsOwner *owner)
{
    if (m_hWnd)
        return TRUE;
    m_Owner = owner;
    if (!m_Canvas)
    {
        m_Canvas = new CCanvas();
        m_Canvas->ReadColors();
    }
    RECT rc = { 0, 0, 0, 0 };
    if (!Create(hwndParent, rc, NULL, WS_CHILD | WS_CLIPSIBLINGS))
        return FALSE;
    RegisterDragDrop(m_hWnd, this);

    m_Tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                            0, 0, 0, 0, m_hWnd, NULL, _AtlBaseModule.GetModuleInstance(), NULL);
    TOOLINFOW tool = { sizeof(tool), TTF_IDISHWND | TTF_SUBCLASS, m_hWnd, (UINT_PTR)m_hWnd };
    tool.lpszText = LPSTR_TEXTCALLBACKW;
    ::SendMessageW(m_Tip, TTM_ADDTOOLW, 0, (LPARAM)&tool);
    return TRUE;
}

void CPawTabs::Close()
{
    if (m_hWnd)
    {
        DropLeave();
        RevokeDragDrop(m_hWnd);
        ::DestroyWindow(m_Tip);
        DestroyWindow();
    }
    for (INT i = 0; i < m_Tabs.GetSize(); i++)
        delete m_Tabs[i];
    m_Tabs.RemoveAll();
    m_Active = 0;
}

BOOL CPawTabs::Insert(INT at, CPawTab *tab)
{
    if (!m_Tabs.Add(tab))
        return FALSE;
    for (INT i = m_Tabs.GetSize() - 1; i > at; i--)
        m_Tabs[i] = m_Tabs[i - 1];
    m_Tabs[at] = tab;
    if (m_Tabs.GetSize() > 1 && m_Active >= at)
        m_Active++;
    Redraw();
    return TRUE;
}

void CPawTabs::Remove(INT tab)
{
    DropLeave();
    m_Hot = m_Pressed = NONE;
    delete m_Tabs[tab];
    m_Tabs.RemoveAt(tab);
    if (m_Active > tab)
        m_Active--;
    Redraw();
}

void CPawTabs::Move(INT from, INT to)
{
    CPawTab *tab = m_Tabs[from], *front = m_Tabs[m_Active];
    for (INT i = from; i != to; i += from < to ? 1 : -1)
        m_Tabs[i] = m_Tabs[from < to ? i + 1 : i - 1];
    m_Tabs[to] = tab;
    m_Active = m_Tabs.Find(front);
    Redraw();
}

/***** where things are *****/

INT CPawTabs::S(INT x) const
{
    return m_Canvas ? m_Canvas->S(x) : x;
}

INT CPawTabs::Height()
{
    return m_hWnd && Count() > 1 ? S(32) : 0;
}

INT CPawTabs::TabWidth()
{
    RECT rc;
    GetClientRect(&rc);
    INT room = rc.right - S(4) - S(34);     /* the plus needs its place too */
    return max(S(16), min(S(190), room / max(1, Count())));
}

RECT CPawTabs::TabRect(INT tab)
{
    RECT rc;
    GetClientRect(&rc);
    INT width = TabWidth();
    RECT rcTab = { S(4) + tab * width, S(4), S(4) + (tab + 1) * width, rc.bottom };
    return rcTab;
}

/* Narrow tabs have a cross only when they are in front */
BOOL CPawTabs::HasClose(INT tab)
{
    INT width = TabWidth();
    return width >= S(90) || (tab == m_Active && width >= S(44));
}

RECT CPawTabs::CloseRect(INT tab)
{
    RECT rc = TabRect(tab);
    INT middle = (rc.top + rc.bottom) / 2;
    RECT rcClose = { rc.right - S(26), middle - S(9), rc.right - S(8), middle + S(9) };
    return rcClose;
}

INT CPawTabs::HitTest(POINT pt, BOOL *close)
{
    *close = FALSE;
    INT count = Count(), width = TabWidth(), x = pt.x - S(4);
    if (x < 0 || pt.y < 0)
        return NONE;
    INT tab = x / width;
    if (tab < count)
    {
        RECT rc = CloseRect(tab);
        *close = HasClose(tab) && PtInRect(&rc, pt);
        return tab;
    }
    x -= count * width;
    return x < S(34) ? (INT)PLUS : (INT)NONE;
}

/***** drawing *****/

void CPawTabs::Draw()
{
    CCanvas &c = *m_Canvas;
    COLORREF hot = Mix(c.Face, c.Dark ? RGB(255, 255, 255) : c.Accent, 26);

    for (INT i = 0; i < Count(); i++)
    {
        RECT rc = TabRect(i);
        CPawTab *tab = m_Tabs[i];
        BOOL front = i == m_Active;
        RECT rcPlate = { rc.left + 1, rc.top, rc.right - 1, rc.bottom + S(10) };   /* round at the top only */
        if (front)
            c.Plate(rcPlate, S(8), c.Page, c.Page, 256, c.LineColor, 256);
        else if (i == m_Hot || i == m_DropTab)
            c.Plate(rcPlate, S(8), hot, hot, 256, c.Accent, i == m_DropTab ? 256 : 0);
        else if (i + 1 < Count() && i + 1 != m_Active && i + 1 != m_Hot)
            c.Line((float)rc.right, (float)rc.top + S(8), (float)rc.right, (float)rc.bottom - S(8), 1, c.LineColor, 160);
        if (front)
        {
            RECT rcBar = { rc.left + S(10), rc.top + 1, rc.right - S(10), rc.top + 1 + S(3) };
            c.Plate(rcBar, S(1), c.Accent, c.Accent, 256, 0, 0);
        }

        INT icon = S(16), x = rc.left + S(10), middle = (rc.top + rc.bottom) / 2 + S(1);
        if (rc.right - rc.left < S(36))
            x = (rc.left + rc.right - icon) / 2;
        CPic pic;
        pic.FromIcon(tab->Icon, icon);
        c.Picture(pic, x, middle - icon / 2);

        RECT rcText = { x + icon + S(6), rc.top + S(1), HasClose(i) ? rc.right - S(28) : rc.right - S(6), rc.bottom };
        if (rcText.right - rcText.left > S(12))
            c.Text(c.Small, front ? c.Words : c.Sub, tab->Name, rcText);

        if (HasClose(i) && (front || i == m_Hot))
        {
            RECT rcClose = CloseRect(i);
            BOOL on = i == m_Hot && m_HotClose;
            if (on)
                c.Plate(rcClose, S(5), RGB(200, 52, 72), RGB(200, 52, 72), 256, 0, 0);
            float mx = (rcClose.left + rcClose.right) / 2.0f, my = (rcClose.top + rcClose.bottom) / 2.0f, r = (float)S(4);
            COLORREF cr = on ? RGB(255, 255, 255) : c.Words;
            c.Line(mx - r, my - r, mx + r, my + r, 1.5f * c.Dpi / 96, cr);
            c.Line(mx - r, my + r, mx + r, my - r, 1.5f * c.Dpi / 96, cr);
        }
    }

    RECT last = TabRect(Count() - 1);
    RECT rcPlus = { last.right + S(5), last.top + S(1), last.right + S(5) + S(24), last.top + S(1) + S(24) };
    if (m_Hot == PLUS)
        c.Plate(rcPlus, S(6), hot, hot, 256, 0, 0);
    float px = (rcPlus.left + rcPlus.right) / 2.0f, py = (rcPlus.top + rcPlus.bottom) / 2.0f, r = (float)S(5);
    c.Line(px - r, py, px + r, py, 1.6f * c.Dpi / 96, c.Words);
    c.Line(px, py - r, px, py + r, 1.6f * c.Dpi / 96, c.Words);
}

LRESULT CPawTabs::OnPaint(UINT, WPARAM, LPARAM, BOOL &)
{
    PAINTSTRUCT ps;
    RECT rc;
    HDC hdc = BeginPaint(&ps);
    GetClientRect(&rc);
    if (rc.right > 0 && rc.bottom > 0 && Count() > 0)
    {
        if ((m_Canvas->hdc && m_Canvas->cx == rc.right && m_Canvas->cy == rc.bottom) ||
            m_Canvas->Plain(rc.right, rc.bottom, m_Canvas->Face))
        {
            m_Canvas->Clear();
            Draw();
            m_Canvas->Show(hdc);
        }
    }
    EndPaint(&ps);
    return 0;
}

LRESULT CPawTabs::OnColors(UINT, WPARAM, LPARAM, BOOL &)
{
    m_Canvas->Free();
    m_Canvas->ReadColors();
    Redraw();
    return 0;
}

/***** the mouse *****/

void CPawTabs::SetHot(INT tab, BOOL close)
{
    if (tab == m_Hot && close == m_HotClose)
        return;
    if (tab != m_Hot)
        ::SendMessageW(m_Tip, TTM_POP, 0, 0);
    m_Hot = tab;
    m_HotClose = close;
    Redraw();
}

LRESULT CPawTabs::OnDown(UINT, WPARAM, LPARAM lParam, BOOL &)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    BOOL close;
    INT tab = HitTest(pt, &close);
    if (tab == NONE)
        return 0;
    if (tab >= 0 && !close && tab != m_Active)
        m_Owner->TabShow(tab);
    m_Pressed = tab;
    m_PressedClose = close;
    m_Dragging = FALSE;
    ::SendMessageW(m_Tip, TTM_POP, 0, 0);
    SetCapture();
    return 0;
}

LRESULT CPawTabs::OnUp(UINT, WPARAM, LPARAM lParam, BOOL &)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    BOOL close, wasClose = m_PressedClose, dragged = m_Dragging;
    INT tab = HitTest(pt, &close), pressed = m_Pressed;
    m_Pressed = NONE;
    if (GetCapture() == m_hWnd)
        ReleaseCapture();
    if (dragged || tab != pressed)
        return 0;
    if (tab == PLUS)
        m_Owner->TabNew();
    else if (tab >= 0 && close && wasClose)
        m_Owner->TabClose(tab);     /* may be the end of this window: nothing after it */
    return 0;
}

LRESULT CPawTabs::OnMiddle(UINT, WPARAM, LPARAM lParam, BOOL &)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    BOOL close;
    INT tab = HitTest(pt, &close);
    if (tab >= 0)
        m_Owner->TabClose(tab);
    return 0;
}

LRESULT CPawTabs::OnRight(UINT, WPARAM, LPARAM lParam, BOOL &)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    BOOL close;
    INT tab = HitTest(pt, &close);
    ClientToScreen(&pt);
    m_Owner->TabMenu(tab >= 0 ? tab : -1, pt);
    return 0;
}

LRESULT CPawTabs::OnMove(UINT, WPARAM, LPARAM lParam, BOOL &)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    BOOL close;
    INT tab = HitTest(pt, &close);

    if (!m_Tracking)
    {
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, m_hWnd, 0 };
        m_Tracking = TrackMouseEvent(&tme);
    }

    if (m_Pressed >= 0 && !m_PressedClose && GetCapture() == m_hWnd)
    {
        /* pulls the tab along, all tabs are equally wide */
        INT to = max(0, min(Count() - 1, (INT)(pt.x - S(4)) / TabWidth()));
        if (to != m_Pressed)
        {
            Move(m_Pressed, to);
            m_Pressed = to;
            m_Dragging = TRUE;
        }
        tab = m_Pressed;
        close = FALSE;
    }
    SetHot(tab, close);
    return 0;
}

LRESULT CPawTabs::OnLeave(UINT, WPARAM, LPARAM, BOOL &)
{
    m_Tracking = FALSE;
    SetHot(NONE, FALSE);
    return 0;
}

LRESULT CPawTabs::OnCapture(UINT, WPARAM, LPARAM, BOOL &)
{
    m_Pressed = NONE;
    return 0;
}

LRESULT CPawTabs::OnTip(INT, LPNMHDR hdr, BOOL &)
{
    NMTTDISPINFOW *info = (NMTTDISPINFOW *)hdr;
    m_TipText[0] = 0;
    CPawTab *tab = Get(m_Hot);
    if (tab && !SHGetPathFromIDListW(tab->Pidl, m_TipText))
        lstrcpynW(m_TipText, tab->Name, _countof(m_TipText));
    info->lpszText = m_TipText;
    return 0;
}

/***** files dropped on a tab *****/

STDMETHODIMP CPawTabs::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDropTarget))
    {
        *ppv = static_cast<IDropTarget *>(this);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

void CPawTabs::DropLeave()
{
    if (m_DropFolder)
        m_DropFolder->DragLeave();
    m_DropFolder.Release();
    if (m_DropTab != NONE)
    {
        m_DropTab = NONE;
        Redraw();
    }
}

STDMETHODIMP CPawTabs::DragEnter(IDataObject *data, DWORD keys, POINTL pt, DWORD *effect)
{
    m_DropData = data;
    return DragOver(keys, pt, effect);
}

STDMETHODIMP CPawTabs::DragOver(DWORD keys, POINTL ptl, DWORD *effect)
{
    POINT pt = { ptl.x, ptl.y };
    BOOL close;
    ScreenToClient(&pt);
    INT hit = HitTest(pt, &close);
    CPawTab *tab = Get(hit);

    if (tab && hit == m_DropTab)
    {
        if (m_DropFolder)
            return m_DropFolder->DragOver(keys, ptl, effect);
        *effect = DROPEFFECT_NONE;
        return S_OK;
    }
    DropLeave();
    if (tab && m_DropData)
    {
        CComPtr<IShellFolder> parent;
        PCUITEMID_CHILD child;
        m_DropTab = hit;
        if (FAILED(SHBindToParent(tab->Pidl, IID_PPV_ARG(IShellFolder, &parent), &child)) ||
            FAILED(parent->GetUIObjectOf(m_hWnd, 1, &child, IID_IDropTarget, NULL, (void **)&m_DropFolder)))
        {
            m_DropFolder.Release();
        }
        Redraw();
        if (m_DropFolder)
            return m_DropFolder->DragEnter(m_DropData, keys, ptl, effect);
    }
    *effect = DROPEFFECT_NONE;
    return S_OK;
}

STDMETHODIMP CPawTabs::DragLeave()
{
    DropLeave();
    m_DropData.Release();
    return S_OK;
}

STDMETHODIMP CPawTabs::Drop(IDataObject *data, DWORD keys, POINTL pt, DWORD *effect)
{
    HRESULT hr = S_OK;
    CComPtr<IDropTarget> folder = m_DropFolder;
    m_DropFolder.Release();     /* it gets a Drop, no DragLeave */
    if (folder)
        hr = folder->Drop(data, keys, pt, effect);
    else
        *effect = DROPEFFECT_NONE;
    DropLeave();
    m_DropData.Release();
    return hr;
}
