/*
 * PROJECT:     PawOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Folders side by side: the way here on the left, what is inside the selected item on the right
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The folder itself stays the normal list of CDefView, so everything works there as in the other views.
 * The lists beside it are simple ones: a click in one of them goes to that folder.
 */

#pragma once

#define PAWCOL_TIMER_BESIDE     0x5041

/* Takes the place of Windows' filmstrip, which was never written here. So the mode is saved like any other one */
#define FVM_PAWCOLUMNS          FVM_THUMBSTRIP

#define SHV_PAWBROWSE           (WM_USER + 0x1120)
#define SHV_PAWCHANGED          (WM_USER + 0x1121)

/* On the browser's window while another tab comes to the front: its own view counts then, not the one before */
#define PAWCOL_TABSWITCH        L"PawTabSwitch"

/* What is known about a file, for the space beside the lists */
class CPawDetails : public CWindowImpl<CPawDetails>
{
public:
    CPawDetails();
    ~CPawDetails();
    void Show(IShellFolder *folder, LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD pidl);   /* pidl NULL: nothing */

    DECLARE_WND_CLASS_EX(L"PawColumnDetails", CS_HREDRAW | CS_VREDRAW, -1)
    BEGIN_MSG_MAP(CPawDetails)
    MESSAGE_HANDLER(WM_PAINT, OnPaint)
    MESSAGE_HANDLER(WM_ERASEBKGND, OnErase)
    END_MSG_MAP()

private:
    WCHAR m_Name[MAX_PATH], m_Lines[3 * 128];
    INT m_Icon;
    HBITMAP m_hPicture;
    SIZE m_Picture;

    void Clear();
    void LoadPicture(LPCWSTR path, ULONGLONG size);
    LRESULT OnPaint(UINT, WPARAM, LPARAM, BOOL &);
    LRESULT OnErase(UINT, WPARAM, LPARAM, BOOL &) { return 1; }
};

struct CPawColumn
{
    HWND List;
    LPITEMIDLIST Folder;                /* absolute */
    CComPtr<IShellFolder> ShellFolder;
    LPITEMIDLIST Marked;                /* the way to the folder that is open */

    CPawColumn() : List(NULL), Folder(NULL), Marked(NULL) { }
    ~CPawColumn()
    {
        if (List)
            DestroyWindow(List);
        ILFree(Folder);
        ILFree(Marked);
    }
};

class CPawColumns
{
public:
    CPawColumns();
    ~CPawColumns();

    BOOL On() const { return m_On; }
    void Enter(HWND hwndView, HWND hwndMain, HWND hwndBrowser, LPCITEMIDLIST pidlFolder);
    void Leave();
    /* What should be selected now that the folder is open? NULL and *first: the first item */
    LPITEMIDLIST TakeSelection(IShellView *previous, BOOL *first);

    void Layout();
    INT SavedWidth(UINT column, INT width) const { return m_On && column < (UINT)m_Widths.GetSize() ? m_Widths[column] : width; }

    /* the view's messages and notifications. TRUE: done */
    BOOL OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result);
    BOOL OnNotify(LPNMHDR hdr, LRESULT *result);
    BOOL OnKey(const MSG *msg, IShellFolder *folder, PCUITEMID_CHILD pidl);
    BOOL IsSecondClick(const MSG *msg);
    void SelectionChanged();
    void ShowBeside(IShellFolder *folder, PCUITEMID_CHILD pidl);    /* pidl NULL: nothing or several */

    /* where to go when SHV_PAWBROWSE comes. The caller frees it */
    LPITEMIDLIST TakeTarget();

    CPawColumn *At(HWND hwnd) const;
    static PCUITEMID_CHILD ItemOf(CPawColumn *column, INT item);

    /* for things that are dragged over the lists beside. 0: not over one of them, otherwise a number for this place */
    INT DropPlace(POINT ptScreen);
    HRESULT DropTarget(INT place, IDropTarget **target);
    void DropMark(INT place);

private:
    HWND m_hView, m_hMain, m_hBrowser;
    LPITEMIDLIST m_Folder, m_Target;
    CSimpleArray<CPawColumn *> m_Parents;
    CPawColumn *m_Child;
    CPawDetails m_Details;
    CSimpleArray<INT> m_Widths;            /* of the main list in the other views */
    INT m_Wanted, m_Width;              /* the width that was chosen, and one close to it that fits the window */
    INT m_Scroll, m_Total;
    INT m_Grip;                         /* the border that is being pulled, or -1 */
    INT m_GripLeft;                     /* where its column starts. That side stays put */
    BOOL m_On, m_InLayout, m_AtEnd;
    ULONG m_Notify, m_ChildNotify;
    DWORD m_ClickTime;
    POINT m_ClickPoint;
    LPITEMIDLIST m_DragFrom;

    CPawColumn *CreateColumn(LPITEMIDLIST pidlFolder);
    void Fill(CPawColumn *column);
    void Mark(CPawColumn *column);
    void RemoveChild();
    void Go(LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD select, BOOL first, DWORD clicked);
    void Drag(CPawColumn *column, INT item);
    void FitList(HWND hwndList);
    INT GripAt(POINT pt);
    ULONG Watch(LPCITEMIDLIST *folders, INT count);
};
