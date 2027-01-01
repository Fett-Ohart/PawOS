/*
 * PROJECT:     PawOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The side bar of a folder window (tasks, other places, details), and tiles in groups
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Same places and names as in Windows XP. It follows Tools > Folder Options > Tasks.
 */

#pragma once

#include <pawui.h>

/* To the view: wParam PAWSIDE_*, lParam: what belongs to it */
#define SHV_PAWSIDE     (WM_USER + 0x1122)

enum
{
    PAWSIDE_COMMAND = 1,        /* one of the view's own, FCIDM_* */
    PAWSIDE_RUN,                /* number in the list of programs */
    PAWSIDE_GO,                 /* an absolute pidl. The view frees it */
    PAWSIDE_EMPTYBIN,
    PAWSIDE_RESTORE,            /* what is selected, or everything */
    PAWSIDE_FIND,               /* the text in the field changed: FindText() */
};

enum PAWKIND { PAWKIND_COMPUTER, PAWKIND_FILES, PAWKIND_BIN, PAWKIND_CONTROLS, PAWKIND_OTHER };

HICON PawIcon_Of(IShellFolder *folder, PCUITEMID_CHILD pidl, INT size);
/* free and total room of a drive, if it is known already. If not, the item changes when it is */
BOOL PawDrive_Space(PCUITEMID_CHILD pidl, ULONGLONG *free, ULONGLONG *total);
/* DRIVE_*, or DRIVE_UNKNOWN if it isn't a drive */
UINT PawDrive_Type(PCUITEMID_CHILD pidl);
/* another disc or drive is under this letter now */
void PawDrive_Changed(PCIDLIST_ABSOLUTE pidl);
void PawSide_Run(HWND hwnd, INT program);

class CPawSide : public CWindowImpl<CPawSide>
{
public:
    CPawSide();
    ~CPawSide();

    void Start(HWND hwndView, IShellFolder *folder, LPCITEMIDLIST pidlFolder, PAWKIND kind);
    INT WidthIn(INT width) const;       /* 0: no room for it */
    /* pidl: the selected item if it is exactly one */
    void Update(UINT selected, PCUITEMID_CHILD pidl, SFGAOF attributes);
    static BOOL Wanted();
    void FindText(LPWSTR text, INT count) const;

    DECLARE_WND_CLASS_EX(L"PawSideBar", CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS, -1)
    BEGIN_MSG_MAP(CPawSide)
    MESSAGE_HANDLER(WM_PAINT, OnPaint)
    MESSAGE_HANDLER(WM_ERASEBKGND, OnErase)
    MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouse)
    MESSAGE_HANDLER(WM_MOUSELEAVE, OnMouse)
    MESSAGE_HANDLER(WM_LBUTTONDOWN, OnMouse)
    MESSAGE_HANDLER(WM_LBUTTONDBLCLK, OnMouse)
    MESSAGE_HANDLER(WM_LBUTTONUP, OnMouse)
    MESSAGE_HANDLER(WM_CAPTURECHANGED, OnMouse)
    MESSAGE_HANDLER(WM_MOUSEWHEEL, OnWheel)
    MESSAGE_HANDLER(WM_SETCURSOR, OnCursor)
    MESSAGE_HANDLER(WM_CONTEXTMENU, OnNothing)
    MESSAGE_HANDLER(WM_COMMAND, OnCommand)
    MESSAGE_HANDLER(WM_CTLCOLOREDIT, OnEditColor)
    MESSAGE_HANDLER(WM_SIZE, OnSize)
    MESSAGE_HANDLER(WM_THEMECHANGED, OnLook)
    MESSAGE_HANDLER(WM_SYSCOLORCHANGE, OnLook)
    MESSAGE_HANDLER(WM_SETTINGCHANGE, OnLook)
    END_MSG_MAP()

private:
    enum WHAT { HEAD, LINK, NAME, NOTE, BAR };
    struct ROW
    {
        WHAT What;
        UINT Part;              /* the part it belongs to, for closing */
        WCHAR Text[MAX_PATH];
        HICON Icon;
        UINT Do;
        LPARAM Data;
        LPITEMIDLIST Go;
        INT Permille;
        RECT Rect;              /* without the scrolling */
        ROW *Next;
    };

    HWND m_hView;
    CComPtr<IShellFolder> m_Folder;
    LPITEMIDLIST m_pidlFolder;
    PAWKIND m_Kind;
    PAWUI m_Ui;
    HWND m_hFind;
    ROW *m_Rows, **m_End;
    ROW *m_Hot, *m_Down;
    UINT m_Part;
    DWORD m_Closed;             /* bit per part, remembered */
    INT m_Total, m_Scroll;

    void Clear();
    ROW *Add(WHAT what, LPCWSTR text);
    void Head(UINT part, UINT text);
    void Link(UINT text, UINT icon, UINT what, LPARAM data);
    void Place(int csidl, UINT name = 0);
    void PlaceOf(LPITEMIDLIST pidl, UINT name = 0);    /* takes it */
    void Note(LPCWSTR text);
    void NoteOf(UINT format, LPCWSTR text);
    void Details(UINT selected, PCUITEMID_CHILD pidl);
    void Arrange();
    ROW *At(POINT pt) const;
    void Draw(HDC hdc, const RECT *rcClient);

    LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnErase(UINT, WPARAM, LPARAM, BOOL &) { return 1; }
    LRESULT OnMouse(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnWheel(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnCursor(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnNothing(UINT, WPARAM, LPARAM, BOOL &) { return 0; }
    LRESULT OnLook(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnCommand(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnEditColor(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnSize(UINT, WPARAM, LPARAM, BOOL &);
    void PlaceFind();
};

/* Is this what somebody means who typed text? Every word has to be in the name, the line below it or our own words */
BOOL PawFind_Matches(IShellFolder *folder, PCUITEMID_CHILD pidl, LPCWSTR text);

/* The picture on the left, two or three lines beside it */
class CPawTiles
{
public:
    CPawTiles();
    ~CPawTiles();

    void Enter(HWND hwndList, IShellFolder *folder, PAWKIND kind);
    void Leave();
    BOOL On() const { return m_On; }
    void Forget();              /* something changed: read the lines and pictures again */
    void LookChanged();
    void Rearrange() { if (m_On) Apply(); }
    LRESULT OnCustomDraw(NMLVCUSTOMDRAW *draw, BOOL picture, BOOL tags);

private:
    struct TILE
    {
        HICON Icon;
        BOOL Link, HasBar;
        INT Permille;
        WCHAR Lines[3][128];
    };
    HWND m_hList;
    CComPtr<IShellFolder> m_Folder;
    PAWKIND m_Kind;
    BOOL m_On;
    PAWUI m_Ui;
    CSimpleMap<LPARAM, TILE *> m_Tiles;

    void Apply();
    TILE *Get(LPARAM pidl);
    INT Group(LPARAM pidl) const;
    static INT CALLBACK GroupOf(LPARAM context, INT item);
    void DrawTile(HDC hdc, INT item, LPARAM pidl, const RECT *rect, BOOL picture);
    void DrawHeads(HDC hdc, BOOL picture);
};
