/*
 * PROJECT:     PawOS folder tabs
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The strip with the tabs, above the files of a folder window
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

class CCanvas;

/* What a tab remembers while another one is in front */
struct CPawTab
{
    LPITEMIDLIST Pidl, Focused;         /* its folder, and the file the frame was on */
    WCHAR Name[MAX_PATH];
    HICON Icon;
    CComPtr<ITravelLog> Log;            /* its own Back and Forward */
    FOLDERSETTINGS Look;
    BOOL HasLook, Selected;

    CPawTab(LPCITEMIDLIST pidl);
    ~CPawTab();
    void SetFolder(LPCITEMIDLIST pidl);
};

/* The folder window does the work, the strip only asks for it */
struct IPawTabsOwner
{
    virtual void TabShow(INT tab) = 0;
    virtual void TabClose(INT tab) = 0;
    virtual void TabNew() = 0;
    virtual void TabMenu(INT tab, POINT pt) = 0;    /* tab is -1 beside the tabs, pt is on the screen */
};

class CPawTabs :
    public CWindowImpl<CPawTabs, CWindow, CControlWinTraits>,
    public IDropTarget
{
    enum { NONE = -1, PLUS = -2 };

    IPawTabsOwner *m_Owner;
    CSimpleArray<CPawTab *> m_Tabs;
    INT m_Active, m_Hot, m_Pressed, m_DropTab;
    BOOL m_HotClose, m_PressedClose, m_Dragging, m_Tracking;
    CCanvas *m_Canvas;
    HWND m_Tip;
    WCHAR m_TipText[MAX_PATH];
    CComPtr<IDropTarget> m_DropFolder;
    CComPtr<IDataObject> m_DropData;

    INT S(INT x) const;
    INT TabWidth();
    RECT TabRect(INT tab);
    RECT CloseRect(INT tab);
    BOOL HasClose(INT tab);
    INT HitTest(POINT pt, BOOL *close);
    void SetHot(INT tab, BOOL close);
    void DropLeave();
    void Draw();

public:
    CPawTabs();
    ~CPawTabs();

    BOOL Open(HWND hwndParent, IPawTabsOwner *owner);
    void Close();

    INT Count() const { return m_Tabs.GetSize(); }
    INT Active() const { return m_Active; }
    CPawTab *Get(INT tab) const { return tab >= 0 && tab < m_Tabs.GetSize() ? m_Tabs[tab] : NULL; }
    BOOL Insert(INT at, CPawTab *tab);
    void Remove(INT tab);
    void Move(INT from, INT to);
    void SetActive(INT tab) { m_Active = tab; Redraw(); }
    void Redraw() { if (m_hWnd) InvalidateRect(NULL, FALSE); }
    INT Height();                       /* 0 while there is one tab only */

    /* IUnknown: lives as long as the folder window */
    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override;
    STDMETHOD_(ULONG, AddRef)() override { return 2; }
    STDMETHOD_(ULONG, Release)() override { return 1; }

    /* IDropTarget: files dropped on a tab go into its folder */
    STDMETHOD(DragEnter)(IDataObject *data, DWORD keys, POINTL pt, DWORD *effect) override;
    STDMETHOD(DragOver)(DWORD keys, POINTL pt, DWORD *effect) override;
    STDMETHOD(DragLeave)() override;
    STDMETHOD(Drop)(IDataObject *data, DWORD keys, POINTL pt, DWORD *effect) override;

    DECLARE_WND_CLASS_EX(L"PawTabs", 0, COLOR_BTNFACE)

    BEGIN_MSG_MAP(CPawTabs)
        MESSAGE_HANDLER(WM_PAINT, OnPaint)
        MESSAGE_HANDLER(WM_ERASEBKGND, OnErase)
        MESSAGE_HANDLER(WM_SIZE, OnSize)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, OnDown)
        MESSAGE_HANDLER(WM_LBUTTONUP, OnUp)
        MESSAGE_HANDLER(WM_LBUTTONDBLCLK, OnDown)
        MESSAGE_HANDLER(WM_MBUTTONUP, OnMiddle)
        MESSAGE_HANDLER(WM_RBUTTONUP, OnRight)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMove)
        MESSAGE_HANDLER(WM_MOUSELEAVE, OnLeave)
        MESSAGE_HANDLER(WM_CAPTURECHANGED, OnCapture)
        MESSAGE_HANDLER(WM_SYSCOLORCHANGE, OnColors)
        MESSAGE_HANDLER(WM_SETTINGCHANGE, OnColors)
        MESSAGE_HANDLER(WM_THEMECHANGED, OnColors)
        NOTIFY_CODE_HANDLER(TTN_GETDISPINFOW, OnTip)
    END_MSG_MAP()

    LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnErase(UINT, WPARAM, LPARAM, BOOL &) { return 1; }
    LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL &) { Redraw(); return 0; }
    LRESULT OnDown(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnUp(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnMiddle(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnRight(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnMove(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnLeave(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnCapture(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnColors(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnTip(INT, LPNMHDR, BOOL &);
};
