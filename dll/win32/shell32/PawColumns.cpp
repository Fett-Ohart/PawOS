/*
 * PROJECT:     PawOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Folders side by side: the way here on the left, what is inside the selected item on the right
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include "PawTags.h"
#include "PawColumns.h"

#define COLUMNS_KEY     L"Software\\Rune Paw\\PawOS\\Columns"
#define PENDING_PROP    L"PawColumnsNext"
#define ID_BESIDE       0x5041
#define TIMER_BESIDE    PAWCOL_TIMER_BESIDE
#define TIMER_CHANGED   0x5042
#define BESIDE_MS       120         /* running through a list with the arrow keys shouldn't open every folder */
#define CHANGED_MS      400
#define MAX_ITEMS       5000        /* a list beside shows no more than this, and stops after */
#define MAX_FILL_MS     1500        /* this long. The folder itself shows them all */
#define GRIP            4
#define MAX_PICTURE     (12 * 1024 * 1024)

/* Travels from one view to the next one of the same window */
struct CPawNext
{
    LPITEMIDLIST Folder, Select;
    BOOL First;
    DWORD Clicked;          /* when and where, if it was a click in the last column */
    POINT Point;
    CPawNext() : Folder(NULL), Select(NULL), First(FALSE), Clicked(0) { }
    ~CPawNext() { ILFree(Folder); ILFree(Select); }
};

/***** the space for a file *****/

CPawDetails::CPawDetails() : m_Icon(-1), m_hPicture(NULL)
{
    m_Name[0] = m_Lines[0] = 0;
    m_Picture.cx = m_Picture.cy = 0;
}

CPawDetails::~CPawDetails()
{
    Clear();
}

void CPawDetails::Clear()
{
    m_Name[0] = m_Lines[0] = 0;
    m_Icon = -1;
    if (m_hPicture)
        DeleteObject(m_hPicture);
    m_hPicture = NULL;
}

static HBITMAP CreatePicture(INT cx, INT cy, DWORD **bits)
{
    BITMAPINFO bmi = { { sizeof(bmi.bmiHeader), cx, -cy, 1, 32, BI_RGB } };
    return CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (LPVOID *)bits, NULL, 0);
}

/* gdiplus leaves out points when it makes a picture smaller, and that looks grainy. So it draws the picture
 * a few times larger than needed, and here each square of points becomes one */
static HBITMAP Shrink(const DWORD *from, INT cx, INT cy, INT times)
{
    DWORD *to;
    HBITMAP hbm = CreatePicture(cx, cy, &to);
    if (!hbm)
        return NULL;
    for (INT y = 0; y < cy; y++)
    {
        for (INT x = 0; x < cx; x++)
        {
            UINT r = 0, g = 0, b = 0, count = times * times;
            for (INT j = 0; j < times; j++)
            {
                const DWORD *line = from + (SIZE_T)(y * times + j) * cx * times + x * times;
                for (INT i = 0; i < times; i++)
                {
                    r += (line[i] >> 16) & 255;
                    g += (line[i] >> 8) & 255;
                    b += line[i] & 255;
                }
            }
            *to++ = ((r / count) << 16) | ((g / count) << 8) | (b / count);
        }
    }
    return hbm;
}

/* gdiplus is only loaded once there is a picture to show */
void CPawDetails::LoadPicture(LPCWSTR path, ULONGLONG size)
{
    static const WCHAR *const types[] = { L".png", L".jpg", L".jpeg", L".bmp", L".gif", L".tif", L".tiff", L".webp", L".avif" };
    LPCWSTR type = PathFindExtensionW(path);
    BOOL known = FALSE;
    for (UINT i = 0; i < _countof(types); i++)
        known |= !_wcsicmp(type, types[i]);
    if (!known || !size || size > MAX_PICTURE)
        return;

    struct { UINT32 Version; LPVOID Debug; BOOL NoThread, NoCodecs; } input = { 1, NULL, FALSE, FALSE };
    typedef INT (WINAPI *STARTUP)(ULONG_PTR *, LPCVOID, LPVOID);
    typedef void (WINAPI *SHUTDOWN)(ULONG_PTR);
    typedef INT (WINAPI *LOADFILE)(LPCWSTR, LPVOID *);
    typedef INT (WINAPI *GETSIZE)(LPVOID, UINT *);
    typedef INT (WINAPI *FROMHDC)(HDC, LPVOID *);
    typedef INT (WINAPI *DRAWRECT)(LPVOID, LPVOID, INT, INT, INT, INT);
    typedef INT (WINAPI *FREEIT)(LPVOID);
    typedef INT (WINAPI *SETMODE)(LPVOID, INT);
    HMODULE hPlus = LoadLibraryW(L"gdiplus.dll");
    if (!hPlus)
        return;
#define GET(type, name) type p##name = (type)GetProcAddress(hPlus, #name)
    GET(STARTUP, GdiplusStartup);
    GET(SHUTDOWN, GdiplusShutdown);
    GET(LOADFILE, GdipLoadImageFromFile);
    GET(GETSIZE, GdipGetImageWidth);
    GET(GETSIZE, GdipGetImageHeight);
    GET(FROMHDC, GdipCreateFromHDC);
    GET(SETMODE, GdipSetInterpolationMode);
    GET(DRAWRECT, GdipDrawImageRectI);
    GET(FREEIT, GdipDeleteGraphics);
    GET(FREEIT, GdipDisposeImage);
#undef GET
    ULONG_PTR token = 0;
    LPVOID image = NULL, graphics = NULL;
    if (pGdiplusStartup && pGdiplusShutdown && pGdipLoadImageFromFile && pGdipGetImageWidth && pGdipGetImageHeight &&
        pGdipCreateFromHDC && pGdipSetInterpolationMode && pGdipDrawImageRectI && pGdipDeleteGraphics && pGdipDisposeImage &&
        !pGdiplusStartup(&token, &input, NULL))
    {
        UINT cx = 0, cy = 0;
        RECT rc;
        GetClientRect(&rc);
        INT maxX = max(rc.right - 32, 32), maxY = max(rc.bottom / 2, 32);
        if (!pGdipLoadImageFromFile(path, &image) && image && !pGdipGetImageWidth(image, &cx) &&
            !pGdipGetImageHeight(image, &cy) && cx && cy && cx <= 20000 && cy <= 20000)
        {
            INT x = cx, y = cy;
            if (x > maxX)
            {
                y = max(MulDiv(y, maxX, x), 1);
                x = maxX;
            }
            if (y > maxY)
            {
                x = max(MulDiv(x, maxY, y), 1);
                y = maxY;
            }
            INT times = min(max((INT)cx / x, 1), 4);
            DWORD *bits;
            HDC hdc = CreateCompatibleDC(NULL);
            HBITMAP hbmLarge = CreatePicture(x * times, y * times, &bits), hbm = NULL;
            HGDIOBJ hOld = SelectObject(hdc, hbmLarge);
            RECT rcPicture = { 0, 0, x * times, y * times };
            FillRect(hdc, &rcPicture, GetSysColorBrush(COLOR_WINDOW));
            BOOL good = FALSE;
            if (hbmLarge && !pGdipCreateFromHDC(hdc, &graphics))
            {
                pGdipSetInterpolationMode(graphics, 2 /* high quality */);
                good = !pGdipDrawImageRectI(graphics, image, 0, 0, x * times, y * times);
                pGdipDeleteGraphics(graphics);
            }
            SelectObject(hdc, hOld);
            DeleteDC(hdc);
            GdiFlush();
            if (good)
                hbm = Shrink(bits, x, y, times);
            if (hbmLarge)
                DeleteObject(hbmLarge);
            if (hbm)
            {
                m_hPicture = hbm;
                m_Picture.cx = x;
                m_Picture.cy = y;
                size_t length = wcslen(m_Lines);
                StringCchPrintfW(m_Lines + length, _countof(m_Lines) - length, L"%s%u x %u", length ? L"\n" : L"", cx, cy);
            }
        }
        if (image)
            pGdipDisposeImage(image);
        pGdiplusShutdown(token);
    }
    FreeLibrary(hPlus);
}

void CPawDetails::Show(IShellFolder *folder, LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD pidl)
{
    Clear();
    if (pidl)
    {
        CComHeapPtr<ITEMIDLIST> pidlFull(ILCombine(pidlFolder, pidl));
        SHFILEINFOW info = { NULL };
        if (pidlFull)
            SHGetFileInfoW((LPCWSTR)(LPITEMIDLIST)pidlFull, 0, &info, sizeof(info), SHGFI_PIDL | SHGFI_DISPLAYNAME | SHGFI_TYPENAME);
        StringCchCopyW(m_Name, _countof(m_Name), info.szDisplayName);
        StringCchCopyW(m_Lines, _countof(m_Lines), info.szTypeName);
        m_Icon = SHMapPIDLToSystemImageListIndex(folder, pidl, NULL);

        WCHAR path[MAX_PATH];
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (pidlFull && SHGetPathFromIDListW(pidlFull, path) && !PathIsRootW(path) &&
            GetFileAttributesExW(path, GetFileExInfoStandard, &data))
        {
            WCHAR text[128];
            ULONGLONG size = ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && StrFormatByteSizeW(size, text, _countof(text)))
            {
                StringCchCatW(m_Lines, _countof(m_Lines), L"\n");
                StringCchCatW(m_Lines, _countof(m_Lines), text);
            }
            FILETIME local;
            SYSTEMTIME st;
            WCHAR time[64];
            if (FileTimeToLocalFileTime(&data.ftLastWriteTime, &local) && FileTimeToSystemTime(&local, &st) &&
                GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &st, NULL, text, 64) &&
                GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &st, NULL, time, _countof(time)))
            {
                StringCchCatW(m_Lines, _countof(m_Lines), L"\n");
                StringCchCatW(m_Lines, _countof(m_Lines), text);
                StringCchCatW(m_Lines, _countof(m_Lines), L"  ");
                StringCchCatW(m_Lines, _countof(m_Lines), time);
            }
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                LoadPicture(path, size);
        }
    }
    if (m_hWnd)
        Invalidate();
}

LRESULT CPawDetails::OnPaint(UINT, WPARAM, LPARAM, BOOL &)
{
    PAINTSTRUCT ps;
    RECT rc, rcText;
    HDC hdcWindow = BeginPaint(&ps);
    GetClientRect(&rc);
    HDC hdc = CreateCompatibleDC(hdcWindow);
    HBITMAP hbm = CreateCompatibleBitmap(hdcWindow, max(rc.right, 1), max(rc.bottom, 1));
    HGDIOBJ hOldBitmap = SelectObject(hdc, hbm);
    FillRect(hdc, &rc, GetSysColorBrush(COLOR_WINDOW));

    INT y = 20;
    if (m_hPicture)
    {
        HDC hdcPicture = CreateCompatibleDC(hdc);
        HGDIOBJ hOld = SelectObject(hdcPicture, m_hPicture);
        BitBlt(hdc, (rc.right - m_Picture.cx) / 2, y, m_Picture.cx, m_Picture.cy, hdcPicture, 0, 0, SRCCOPY);
        SelectObject(hdcPicture, hOld);
        DeleteDC(hdcPicture);
        y += m_Picture.cy + 12;
    }
    else if (m_Icon >= 0)
    {
        HIMAGELIST himl;
        INT cx = 32, cy = 32;
        if (Shell_GetImageLists(&himl, NULL))
        {
            ImageList_GetIconSize(himl, &cx, &cy);
            ImageList_Draw(himl, m_Icon, hdc, (rc.right - cx) / 2, y, ILD_TRANSPARENT);
        }
        y += cy + 12;
    }
    if (m_Name[0])
    {
        LOGFONTW lf;
        SystemParametersInfoW(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0);
        HFONT hFont = CreateFontIndirectW(&lf);
        lf.lfWeight = FW_BOLD;
        HFONT hBold = CreateFontIndirectW(&lf);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));

        const UINT format = DT_CENTER | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX;
        HGDIOBJ hOldFont = SelectObject(hdc, hBold);
        SetRect(&rcText, 12, y, max(rc.right - 12, 13), rc.bottom);
        RECT rcSize = rcText;
        DrawTextW(hdc, m_Name, -1, &rcSize, format | DT_CALCRECT);
        DrawTextW(hdc, m_Name, -1, &rcText, format);
        rcText.top = rcSize.bottom + 8;
        SelectObject(hdc, hFont);
        DrawTextW(hdc, m_Lines, -1, &rcText, format);
        SelectObject(hdc, hOldFont);
        DeleteObject(hFont);
        DeleteObject(hBold);
    }
    BitBlt(hdcWindow, 0, 0, rc.right, rc.bottom, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, hOldBitmap);
    DeleteObject(hbm);
    DeleteDC(hdc);
    EndPaint(&ps);
    return 0;
}

/***** the columns *****/

static INT Scale(INT x)
{
    HDC hdc = GetDC(NULL);
    INT dpi = GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(NULL, hdc);
    return MulDiv(x, dpi, 96);
}

CPawColumns::CPawColumns()
    : m_hView(NULL), m_hMain(NULL), m_hBrowser(NULL), m_Folder(NULL), m_Target(NULL), m_Child(NULL), m_Wanted(0), m_Width(0), m_Scroll(0),
      m_Total(0), m_Grip(-1), m_GripLeft(0), m_On(FALSE), m_InLayout(FALSE), m_AtEnd(TRUE), m_Notify(0), m_ChildNotify(0), m_ClickTime(0),
      m_DragFrom(NULL)
{
    m_ClickPoint.x = m_ClickPoint.y = 0;
}

CPawColumns::~CPawColumns()
{
    Leave();
    ILFree(m_Target);
}

CPawColumn *CPawColumns::At(HWND hwnd) const
{
    if (!m_On || !hwnd)
        return NULL;
    for (INT i = 0; i < m_Parents.GetSize(); i++)
    {
        if (m_Parents[i]->List == hwnd)
            return m_Parents[i];
    }
    return m_Child && m_Child->List == hwnd ? m_Child : NULL;
}

PCUITEMID_CHILD CPawColumns::ItemOf(CPawColumn *column, INT item)
{
    LVITEMW lvi = { LVIF_PARAM, item };
    if (item < 0 || !ListView_GetItem(column->List, &lvi))
        return NULL;
    return (PCUITEMID_CHILD)lvi.lParam;
}

static INT CALLBACK CompareItems(LPVOID p1, LPVOID p2, LPARAM lParam)
{
    HRESULT hr = ((IShellFolder *)lParam)->CompareIDs(0, (LPCITEMIDLIST)p1, (LPCITEMIDLIST)p2);
    return FAILED(hr) ? 0 : (SHORT)HRESULT_CODE(hr);
}

void CPawColumns::Fill(CPawColumn *column)
{
    SHELLSTATE state;
    SHGetSetSettings(&state, SSF_SHOWALLOBJECTS | SSF_SHOWSUPERHIDDEN, FALSE);
    DWORD flags = SHCONTF_FOLDERS | SHCONTF_NONFOLDERS;
    if (state.fShowAllObjects)
        flags |= SHCONTF_INCLUDEHIDDEN;
    if (state.fShowSuperHidden)
        flags |= SHCONTF_INCLUDESUPERHIDDEN;

    INT top = ListView_GetTopIndex(column->List);
    SendMessageW(column->List, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(column->List);

    /* no window for questions such as "put a disc in" */
    UINT oldMode = SetErrorMode(SEM_FAILCRITICALERRORS);
    CComPtr<IEnumIDList> items;
    HDPA hdpa = DPA_Create(64);
    if (hdpa && column->ShellFolder->EnumObjects(NULL, flags, &items) == S_OK && items)
    {
        PITEMID_CHILD pidl;
        ULONG fetched;
        DWORD start = GetTickCount();
        while (DPA_GetPtrCount(hdpa) < MAX_ITEMS && GetTickCount() - start < MAX_FILL_MS &&
               items->Next(1, &pidl, &fetched) == S_OK && fetched)
        {
            if (DPA_AppendPtr(hdpa, pidl) == -1)
                ILFree(pidl);
        }
        DPA_Sort(hdpa, CompareItems, (LPARAM)column->ShellFolder.p);
        INT count = DPA_GetPtrCount(hdpa);
        ListView_SetItemCount(column->List, count);
        for (INT i = 0; i < count; i++)
        {
            LVITEMW lvi = { LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM, i };
            lvi.pszText = LPSTR_TEXTCALLBACKW;
            lvi.iImage = I_IMAGECALLBACK;
            lvi.lParam = (LPARAM)DPA_GetPtr(hdpa, i);
            if (state.fShowAllObjects)
            {
                PCUITEMID_CHILD item = (PCUITEMID_CHILD)lvi.lParam;
                SFGAOF attributes = SFGAO_HIDDEN | SFGAO_GHOSTED;
                if (SUCCEEDED(column->ShellFolder->GetAttributesOf(1, &item, &attributes)) &&
                    (attributes & (SFGAO_HIDDEN | SFGAO_GHOSTED)))
                {
                    lvi.mask |= LVIF_STATE;
                    lvi.state = lvi.stateMask = LVIS_CUT;
                }
            }
            if (SendMessageW(column->List, LVM_INSERTITEMW, 0, (LPARAM)&lvi) == -1)
                ILFree((LPITEMIDLIST)lvi.lParam);
        }
    }
    if (hdpa)
        DPA_Destroy(hdpa);
    SetErrorMode(oldMode);

    INT last = ListView_GetItemCount(column->List) - 1;
    if (top > 0 && last >= 0)
    {
        ListView_EnsureVisible(column->List, last, FALSE);
        ListView_EnsureVisible(column->List, min(top, last), FALSE);
    }
    Mark(column);
    SendMessageW(column->List, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(column->List, NULL, TRUE);
}

/* Shows the way to the folder that is open */
void CPawColumns::Mark(CPawColumn *column)
{
    ListView_SetItemState(column->List, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (!column->Marked)
        return;
    INT count = ListView_GetItemCount(column->List);
    for (INT i = 0; i < count; i++)
    {
        PCUITEMID_CHILD pidl = ItemOf(column, i);
        if (pidl && column->ShellFolder->CompareIDs(SHCIDS_CANONICALONLY, pidl, column->Marked) == 0)
        {
            ListView_SetItemState(column->List, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(column->List, i, FALSE);
            break;
        }
    }
}

static HRESULT BindToFolder(LPCITEMIDLIST pidl, IShellFolder **folder)
{
    CComPtr<IShellFolder> desktop;
    HRESULT hr = SHGetDesktopFolder(&desktop);
    if (SUCCEEDED(hr) && pidl->mkid.cb)
        return desktop->BindToObject(pidl, NULL, IID_PPV_ARG(IShellFolder, folder));
    *folder = desktop.Detach();
    return hr;
}

/* Takes the pidl */
CPawColumn *CPawColumns::CreateColumn(LPITEMIDLIST pidlFolder)
{
    CPawColumn *column = new CPawColumn;
    column->Folder = pidlFolder;
    if (!pidlFolder || FAILED(BindToFolder(pidlFolder, &column->ShellFolder)))
    {
        delete column;
        return NULL;
    }
    column->List = CreateWindowExW(GetWindowLongPtrW(m_hMain, GWL_EXSTYLE) & WS_EX_CLIENTEDGE, WC_LISTVIEWW, NULL,
                                   WS_CHILD | WS_CLIPSIBLINGS | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL |
                                   LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS,
                                   0, 0, 0, 0, m_hView, (HMENU)ID_BESIDE, shell32_hInstance, NULL);
    if (!column->List)
    {
        delete column;
        return NULL;
    }
    ListView_SetExtendedListViewStyle(column->List, LVS_EX_FULLROWSELECT | LVS_EX_LABELTIP);
    ListView_SetImageList(column->List, ListView_GetImageList(m_hMain, LVSIL_SMALL), LVSIL_SMALL);
    LVCOLUMNW lvc = { LVCF_WIDTH };
    lvc.cx = m_Width;
    SendMessageW(column->List, LVM_INSERTCOLUMNW, 0, (LPARAM)&lvc);
    return column;
}

ULONG CPawColumns::Watch(LPCITEMIDLIST *folders, INT count)
{
    CAtlArray<SHChangeNotifyEntry> entries;
    for (INT i = 0; i < count; i++)
    {
        SHChangeNotifyEntry entry = { folders[i], FALSE };
        entries.Add(entry);
    }
    if (!count)
        return 0;
    const LONG events = SHCNE_CREATE | SHCNE_DELETE | SHCNE_MKDIR | SHCNE_RMDIR | SHCNE_RENAMEITEM | SHCNE_RENAMEFOLDER |
                        SHCNE_UPDATEDIR | SHCNE_DRIVEADD | SHCNE_DRIVEREMOVED | SHCNE_MEDIAINSERTED | SHCNE_MEDIAREMOVED;
    return SHChangeNotifyRegister(m_hView, SHCNRF_InterruptLevel | SHCNRF_ShellLevel, events, SHV_PAWCHANGED, count, entries.GetData());
}

void CPawColumns::Enter(HWND hwndView, HWND hwndMain, HWND hwndBrowser, LPCITEMIDLIST pidlFolder)
{
    if (m_On || !hwndMain || !pidlFolder)
        return;
    m_hView = hwndView;
    m_hMain = hwndMain;
    m_hBrowser = hwndBrowser;
    m_Folder = ILClone(pidlFolder);
    if (!m_Folder)
        return;
    m_On = TRUE;
    m_AtEnd = TRUE;

    DWORD width = 0, cb = sizeof(width);
    if (SHGetValueW(HKEY_CURRENT_USER, COLUMNS_KEY, L"Width", NULL, &width, &cb) || width < 100 || width > 2000)
        width = Scale(200);
    m_Wanted = m_Width = width;

    /* the main list keeps its columns, only without width */
    HWND hwndHeader = ListView_GetHeader(m_hMain);
    INT count = hwndHeader ? Header_GetItemCount(hwndHeader) : 0;
    m_Widths.RemoveAll();
    for (INT i = 0; i < count; i++)
        m_Widths.Add(ListView_GetColumnWidth(m_hMain, i));

    /* From This PC on, if it is in there. Desktop, This PC, C: would only push the rest out of sight */
    CComHeapPtr<ITEMIDLIST> pidlDrives;
    SHGetSpecialFolderLocation(NULL, CSIDL_DRIVES, &pidlDrives);
    LPITEMIDLIST pidl = ILClone(pidlFolder);
    while (pidl && pidl->mkid.cb && !(pidlDrives && ILIsEqual(pidl, pidlDrives)))
    {
        LPITEMIDLIST marked = ILClone(ILFindLastID(pidl));
        ILRemoveLastID(pidl);
        CPawColumn *column = CreateColumn(ILClone(pidl));
        if (!column)
        {
            ILFree(marked);
            break;
        }
        column->Marked = marked;
        m_Parents.Add(column);
    }
    ILFree(pidl);

    for (INT i = 0, j = m_Parents.GetSize() - 1; i < j; i++, j--)
    {
        CPawColumn *column = m_Parents[i];
        m_Parents[i] = m_Parents[j];
        m_Parents[j] = column;
    }

    CSimpleArray<LPCITEMIDLIST> folders;
    for (INT i = 0; i < m_Parents.GetSize(); i++)
    {
        Fill(m_Parents[i]);
        folders.Add(m_Parents[i]->Folder);
    }
    m_Notify = Watch(folders.GetData(), folders.GetSize());

    RECT rc = { 0 };
    m_Details.Create(m_hView, rc, NULL, WS_CHILD | WS_CLIPSIBLINGS, GetWindowLongPtrW(m_hMain, GWL_EXSTYLE) & WS_EX_CLIENTEDGE);
    Layout();
}

void CPawColumns::RemoveChild()
{
    if (m_ChildNotify)
        SHChangeNotifyDeregister(m_ChildNotify);
    m_ChildNotify = 0;
    CPawColumn *child = m_Child;
    m_Child = NULL;
    delete child;
}

void CPawColumns::Leave()
{
    if (!m_On)
        return;
    if (m_Notify)
        SHChangeNotifyDeregister(m_Notify);
    m_Notify = 0;
    KillTimer(m_hView, TIMER_BESIDE);
    KillTimer(m_hView, TIMER_CHANGED);
    RemoveChild();
    if (m_Details.IsWindow())
        m_Details.DestroyWindow();
    m_On = FALSE;
    for (INT i = 0; i < m_Parents.GetSize(); i++)
        delete m_Parents[i];
    m_Parents.RemoveAll();
    ILFree(m_Folder);
    m_Folder = NULL;
    if (IsWindow(m_hMain))
    {
        for (INT i = 0; i < m_Widths.GetSize(); i++)
            ListView_SetColumnWidth(m_hMain, i, m_Widths[i]);
        SCROLLINFO si = { sizeof(si), SIF_RANGE | SIF_PAGE };
        SetScrollInfo(m_hView, SB_HORZ, &si, TRUE);
    }
}

/* One column as wide as the list, with room for the scroll bar whether it is there or not */
void CPawColumns::FitList(HWND hwndList)
{
    RECT rc;
    GetWindowRect(hwndList, &rc);
    INT edges = GetWindowLongPtrW(hwndList, GWL_EXSTYLE) & WS_EX_CLIENTEDGE ? 2 * GetSystemMetrics(SM_CXEDGE) : 0;
    INT width = max(rc.right - rc.left - edges - GetSystemMetrics(SM_CXVSCROLL), 20);
    if (hwndList == m_hMain)
    {
        for (INT i = 1; i < m_Widths.GetSize(); i++)
        {
            if (ListView_GetColumnWidth(hwndList, i))
                ListView_SetColumnWidth(hwndList, i, 0);
        }
    }
    if (ListView_GetColumnWidth(hwndList, 0) != width)
        ListView_SetColumnWidth(hwndList, 0, width);
}

void CPawColumns::Layout()
{
    if (!m_On || m_InLayout)
        return;
    m_InLayout = TRUE;

    INT count = m_Parents.GetSize() + 2;      /* the folder itself, and what is beside it */
    RECT rc;
    GetClientRect(m_hView, &rc);
    m_Width = m_Wanted;
    if (m_Grip < 0)
    {
        /* a little wider or narrower, so that no column is cut off at the edge */
        INT fits = max((rc.right + GRIP + (m_Wanted + GRIP) / 2) / (m_Wanted + GRIP), 1);
        INT width = (rc.right + GRIP) / fits - GRIP;
        if (abs(width - m_Wanted) * 5 <= m_Wanted)
            m_Width = width;
    }
    m_Total = count * (m_Width + GRIP) - GRIP;
    /* the scroll bar takes room of its own, so it can take a second look */
    for (INT pass = 0; pass < 2; pass++)
    {
        GetClientRect(m_hView, &rc);
        INT most = max(m_Total - rc.right, 0);
        m_Scroll = m_AtEnd ? most : min(m_Scroll, most);
        SCROLLINFO si = { sizeof(si), SIF_ALL, 0, max(m_Total - 1, 0), (UINT)max(rc.right, 0), m_Scroll };
        SetScrollInfo(m_hView, SB_HORZ, &si, TRUE);
    }
    GetClientRect(m_hView, &rc);

    HWND hwndLast = m_Child ? m_Child->List : m_Details.m_hWnd;
    HDWP hdwp = BeginDeferWindowPos(count);
    for (INT i = 0; i < count && hdwp; i++)
    {
        HWND hwnd = i < count - 2 ? m_Parents[i]->List : i == count - 2 ? m_hMain : hwndLast;
        INT x = i * (m_Width + GRIP) - m_Scroll;
        INT width = i == count - 1 ? max(rc.right - x, m_Width) : m_Width;
        hdwp = DeferWindowPos(hdwp, hwnd, NULL, x, 0, width, rc.bottom, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    if (hdwp)
        EndDeferWindowPos(hdwp);
    if (m_Child)
        m_Details.ShowWindow(SW_HIDE);

    for (INT i = 0; i < m_Parents.GetSize(); i++)
        FitList(m_Parents[i]->List);
    FitList(m_hMain);
    if (m_Child)
        FitList(m_Child->List);
    InvalidateRect(m_hView, NULL, TRUE);
    m_InLayout = FALSE;
}

/***** what is beside the selected item *****/

void CPawColumns::SelectionChanged()
{
    if (m_On)
        SetTimer(m_hView, TIMER_BESIDE, BESIDE_MS, NULL);
}

/* Is this a folder that opens quickly and without asking for anything? */
static BOOL IsEasyFolder(IShellFolder *folder, PCUITEMID_CHILD pidl, LPCITEMIDLIST pidlFull)
{
    SFGAOF attributes = SFGAO_FOLDER | SFGAO_STREAM | SFGAO_ISSLOW;
    if (FAILED(folder->GetAttributesOf(1, &pidl, &attributes)) ||
        (attributes & (SFGAO_FOLDER | SFGAO_STREAM | SFGAO_ISSLOW)) != SFGAO_FOLDER)
    {
        return FALSE;
    }
    WCHAR path[MAX_PATH];
    if (!SHGetPathFromIDListW(pidlFull, path) || !path[0])
        return TRUE;
    if (PathIsUNCW(path))
        return FALSE;
    WCHAR root[] = { path[0], L':', L'\\', 0 };
    UINT type = GetDriveTypeW(root);
    if (type == DRIVE_REMOTE)
        return FALSE;
    return type != DRIVE_REMOVABLE || (towupper(path[0]) != L'A' && towupper(path[0]) != L'B');
}

void CPawColumns::ShowBeside(IShellFolder *folder, PCUITEMID_CHILD pidl)
{
    if (!m_On)
        return;
    CComHeapPtr<ITEMIDLIST> pidlFull(pidl ? ILCombine(m_Folder, pidl) : NULL);
    if (m_Child && pidlFull && ILIsEqual(m_Child->Folder, pidlFull))
        return;

    CPawColumn *old = m_Child;
    m_Child = NULL;
    if (m_ChildNotify)
        SHChangeNotifyDeregister(m_ChildNotify);
    m_ChildNotify = 0;
    if (pidlFull && IsEasyFolder(folder, pidl, pidlFull))
    {
        m_Child = CreateColumn(ILClone(pidlFull));
        if (m_Child)
        {
            LPCITEMIDLIST watched = m_Child->Folder;
            Fill(m_Child);
            m_ChildNotify = Watch(&watched, 1);
        }
    }
    Layout();
    if (!m_Child)
        m_Details.Show(folder, m_Folder, pidl);
    delete old;
}

/***** going somewhere *****/

void CPawColumns::Go(LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD select, BOOL first, DWORD clicked)
{
    LPITEMIDLIST target = ILClone(pidlFolder);
    CPawNext *next = new CPawNext;
    next->Folder = ILClone(pidlFolder);
    next->Select = select ? ILClone(select) : NULL;
    next->First = first;
    next->Clicked = clicked;
    DWORD pos = GetMessagePos();
    next->Point.x = GET_X_LPARAM(pos);
    next->Point.y = GET_Y_LPARAM(pos);
    delete (CPawNext *)RemovePropW(m_hBrowser, PENDING_PROP);
    if (!target || !SetPropW(m_hBrowser, PENDING_PROP, next))
    {
        delete next;
        ILFree(target);
        return;
    }
    ILFree(m_Target);
    m_Target = target;
    /* the view goes away while the browser changes folders, so not from in here */
    PostMessageW(m_hView, SHV_PAWBROWSE, 0, 0);
}

LPITEMIDLIST CPawColumns::TakeTarget()
{
    LPITEMIDLIST target = m_Target;
    m_Target = NULL;
    return target;
}

LPITEMIDLIST CPawColumns::TakeSelection(IShellView *previous, BOOL *first)
{
    LPITEMIDLIST select = NULL;
    *first = FALSE;
    if (!m_On)
        return NULL;
    CPawNext *next = (CPawNext *)RemovePropW(m_hBrowser, PENDING_PROP);
    if (next && ILIsEqual(next->Folder, m_Folder))
    {
        select = next->Select;
        next->Select = NULL;
        *first = next->First;
        if (next->Clicked && select)
        {
            m_ClickTime = next->Clicked;
            m_ClickPoint = next->Point;
        }
        delete next;
        return select;
    }
    delete next;

    /* came up from a folder in here? Then that one */
    CComPtr<IFolderView> view;
    CComPtr<IPersistFolder2> folder;
    CComHeapPtr<ITEMIDLIST> pidlOld;
    if (previous && SUCCEEDED(previous->QueryInterface(IID_PPV_ARG(IFolderView, &view))) &&
        SUCCEEDED(view->GetFolder(IID_PPV_ARG(IPersistFolder2, &folder))) && SUCCEEDED(folder->GetCurFolder(&pidlOld)) &&
        pidlOld && !ILIsEqual(m_Folder, pidlOld))
    {
        LPITEMIDLIST child = ILFindChild(m_Folder, pidlOld);
        if (child && child->mkid.cb)
            select = ILCloneFirst(child);
    }
    return select;
}

/* The first click of a double-click was in the last column. Since then everything has moved over by one,
 * so the second one lands on something else */
BOOL CPawColumns::IsSecondClick(const MSG *msg)
{
    BOOL second = m_On && m_ClickTime && msg->time - m_ClickTime < GetDoubleClickTime() &&
                  abs(msg->pt.x - m_ClickPoint.x) <= GetSystemMetrics(SM_CXDOUBLECLK) &&
                  abs(msg->pt.y - m_ClickPoint.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
    m_ClickTime = 0;
    return second;
}

BOOL CPawColumns::OnKey(const MSG *msg, IShellFolder *folder, PCUITEMID_CHILD pidl)
{
    if (!m_On || msg->message != WM_KEYDOWN || (msg->wParam != VK_LEFT && msg->wParam != VK_RIGHT) ||
        GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_SHIFT) < 0 || GetKeyState(VK_MENU) < 0)
    {
        return FALSE;
    }
    if (msg->wParam == VK_LEFT)
    {
        if (m_Parents.GetSize())
        {
            CPawColumn *parent = m_Parents[m_Parents.GetSize() - 1];
            Go(parent->Folder, parent->Marked, FALSE, 0);
        }
        return TRUE;
    }
    CComHeapPtr<ITEMIDLIST> pidlFull(pidl ? ILCombine(m_Folder, pidl) : NULL);
    SFGAOF attributes = SFGAO_FOLDER | SFGAO_STREAM;
    if (pidlFull && SUCCEEDED(folder->GetAttributesOf(1, &pidl, &attributes)) &&
        (attributes & (SFGAO_FOLDER | SFGAO_STREAM)) == SFGAO_FOLDER)
    {
        Go(pidlFull, NULL, TRUE, 0);
    }
    return TRUE;
}

/***** messages *****/

/* Over which border between two columns? */
INT CPawColumns::GripAt(POINT pt)
{
    INT x = pt.x + m_Scroll, step = m_Width + GRIP;
    INT i = x / step;
    return x >= 0 && x % step >= m_Width && i <= m_Parents.GetSize() ? i : -1;
}

BOOL CPawColumns::OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT *result)
{
    if (!m_On)
        return FALSE;
    *result = 0;
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    switch (message)
    {
        case WM_HSCROLL:
        {
            if (lParam)
                return FALSE;
            SCROLLINFO si = { sizeof(si), SIF_ALL };
            GetScrollInfo(m_hView, SB_HORZ, &si);
            INT most = max(si.nMax - (INT)si.nPage + 1, 0), pos = si.nPos;
            switch (LOWORD(wParam))
            {
                case SB_LINELEFT: pos -= m_Width / 4; break;
                case SB_LINERIGHT: pos += m_Width / 4; break;
                case SB_PAGELEFT: pos -= m_Width + GRIP; break;
                case SB_PAGERIGHT: pos += m_Width + GRIP; break;
                case SB_THUMBTRACK: case SB_THUMBPOSITION: pos = si.nTrackPos; break;
                case SB_LEFT: pos = 0; break;
                case SB_RIGHT: pos = most; break;
            }
            pos = max(min(pos, most), 0);
            m_AtEnd = pos == most;
            if (pos != m_Scroll)
            {
                m_Scroll = pos;
                Layout();
                UpdateWindow(m_hView);
            }
            return TRUE;
        }

        case WM_SETCURSOR:
            if ((HWND)wParam != m_hView || LOWORD(lParam) != HTCLIENT)
                return FALSE;
            GetCursorPos(&pt);
            ScreenToClient(m_hView, &pt);
            if (GripAt(pt) < 0)
                return FALSE;
            SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_SIZEWE));
            *result = TRUE;
            return TRUE;

        case WM_LBUTTONDOWN:
            m_Grip = GripAt(pt);
            if (m_Grip >= 0)
            {
                m_GripLeft = m_Grip * (m_Width + GRIP) - m_Scroll;
                SetCapture(m_hView);
            }
            return m_Grip >= 0;

        case WM_MOUSEMOVE:
            if (m_Grip >= 0)
            {
                INT width = pt.x - m_GripLeft - GRIP / 2;
                width = max(min(width, Scale(600)), Scale(110));
                if (width != m_Width)
                {
                    m_Wanted = width;
                    m_Scroll = max(m_Grip * (width + GRIP) - m_GripLeft, 0);
                    m_AtEnd = FALSE;
                    Layout();
                }
            }
            return m_Grip >= 0;

        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED:
            if (m_Grip >= 0)
            {
                DWORD width = m_Wanted;
                m_Grip = -1;
                if (message == WM_LBUTTONUP)
                    ReleaseCapture();
                SHSetValueW(HKEY_CURRENT_USER, COLUMNS_KEY, L"Width", REG_DWORD, &width, sizeof(width));
                Layout();
            }
            return TRUE;

        case SHV_PAWCHANGED:
            SetTimer(m_hView, TIMER_CHANGED, CHANGED_MS, NULL);
            return TRUE;

        case WM_TIMER:
            if (wParam != TIMER_CHANGED)
                return FALSE;           /* TIMER_BESIDE: the view knows what is selected */
            KillTimer(m_hView, TIMER_CHANGED);
            for (INT i = 0; i < m_Parents.GetSize(); i++)
                Fill(m_Parents[i]);
            if (m_Child)
                Fill(m_Child);
            return TRUE;
    }
    return FALSE;
}

BOOL CPawColumns::OnNotify(LPNMHDR hdr, LRESULT *result)
{
    CPawColumn *column = At(hdr->hwndFrom);
    if (!column)
        return FALSE;
    *result = 0;
    switch (hdr->code)
    {
        case LVN_GETDISPINFOW:
        {
            LVITEMW &item = ((NMLVDISPINFOW *)hdr)->item;
            PCUITEMID_CHILD pidl = ItemOf(column, item.iItem);
            if (!pidl)
                break;
            if (item.mask & LVIF_TEXT)
            {
                STRRET name;
                if (item.cchTextMax)
                    item.pszText[0] = 0;
                if (SUCCEEDED(column->ShellFolder->GetDisplayNameOf(pidl, SHGDN_INFOLDER, &name)))
                    StrRetToBufW(&name, pidl, item.pszText, item.cchTextMax);
            }
            if (item.mask & LVIF_IMAGE)
                item.iImage = SHMapPIDLToSystemImageListIndex(column->ShellFolder, pidl, NULL);
            item.mask |= LVIF_DI_SETITEM;
            break;
        }

        case LVN_DELETEITEM:
            ILFree((LPITEMIDLIST)((NMLISTVIEW *)hdr)->lParam);
            break;

        case NM_CLICK:
        case NM_DBLCLK:
        {
            INT item = ((NMITEMACTIVATE *)hdr)->iItem;
            Go(column->Folder, ItemOf(column, item), FALSE, column == m_Child ? GetMessageTime() : 0);
            break;
        }

        case NM_RETURN:
            Go(column->Folder, ItemOf(column, ListView_GetNextItem(column->List, -1, LVNI_SELECTED)), FALSE, 0);
            break;

        case LVN_BEGINDRAG:
            Drag(column, ((NMLISTVIEW *)hdr)->iItem);
            break;

        case NM_CUSTOMDRAW:
        {
            NMCUSTOMDRAW *draw = (NMCUSTOMDRAW *)hdr;
            if (draw->dwDrawStage == CDDS_PREPAINT)
                *result = PawTag_Any() ? CDRF_NOTIFYITEMDRAW : CDRF_DODEFAULT;
            else if (draw->dwDrawStage == CDDS_ITEMPREPAINT)
                *result = CDRF_NOTIFYPOSTPAINT;
            else if (draw->dwDrawStage == CDDS_ITEMPOSTPAINT)
                PawTag_Draw(column->List, draw->hdc, (INT)draw->dwItemSpec, column->Folder, ItemOf(column, (INT)draw->dwItemSpec));
            break;
        }
    }
    return TRUE;
}

/***** dragging *****/

class CPawDropSource : public IDropSource
{
    LONG m_Refs;
public:
    CPawDropSource() : m_Refs(1) { }
    virtual ~CPawDropSource() { }
    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override
    {
        if (riid != IID_IUnknown && riid != IID_IDropSource)
        {
            *ppv = NULL;
            return E_NOINTERFACE;
        }
        *ppv = static_cast<IDropSource *>(this);
        AddRef();
        return S_OK;
    }
    STDMETHOD_(ULONG, AddRef)() override { return InterlockedIncrement(&m_Refs); }
    STDMETHOD_(ULONG, Release)() override
    {
        ULONG refs = InterlockedDecrement(&m_Refs);
        if (!refs)
            delete this;
        return refs;
    }
    STDMETHOD(QueryContinueDrag)(BOOL escape, DWORD keys) override
    {
        if (escape)
            return DRAGDROP_S_CANCEL;
        return keys & (MK_LBUTTON | MK_RBUTTON) ? S_OK : DRAGDROP_S_DROP;
    }
    STDMETHOD(GiveFeedback)(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
};

void CPawColumns::Drag(CPawColumn *column, INT item)
{
    PCUITEMID_CHILD pidl = ItemOf(column, item);
    CComPtr<IDataObject> data;
    if (!pidl || FAILED(column->ShellFolder->GetUIObjectOf(m_hView, 1, &pidl, IID_NULL_PPV_ARG(IDataObject, &data))))
        return;
    SFGAOF attributes = SFGAO_CANCOPY | SFGAO_CANMOVE | SFGAO_CANLINK;      /* the same bits as DROPEFFECT_ */
    if (FAILED(column->ShellFolder->GetAttributesOf(1, &pidl, &attributes)))
        return;
    DWORD effect;
    CComPtr<IDropSource> source;
    source.Attach(new CPawDropSource);
    HWND hwndView = m_hView;
    LPITEMIDLIST from = ILClone(column->Folder);
    m_DragFrom = from;
    DoDragDrop(data, source, attributes & (DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK), &effect);
    if (IsWindow(hwndView))
        m_DragFrom = NULL;
    ILFree(from);
}

/* The number is made of the column and the item: less than -1, so it is never one of the main list */
#define PLACE(column, item)     (-2 - ((column) * 0x10000 + (item) + 1))
#define PLACE_COLUMN(place)     ((-2 - (place)) / 0x10000)
#define PLACE_ITEM(place)       ((-2 - (place)) % 0x10000 - 1)

INT CPawColumns::DropPlace(POINT ptScreen)
{
    if (!m_On)
        return 0;
    INT count = m_Parents.GetSize();
    for (INT i = 0; i <= count; i++)
    {
        CPawColumn *column = i < count ? m_Parents[i] : m_Child;
        RECT rc;
        if (!column || !GetWindowRect(column->List, &rc) || !PtInRect(&rc, ptScreen))
            continue;
        LVHITTESTINFO hit = { ptScreen };
        ScreenToClient(column->List, &hit.pt);
        INT item = ListView_HitTest(column->List, &hit);
        PCUITEMID_CHILD pidl = ItemOf(column, item);
        SFGAOF attributes = SFGAO_DROPTARGET;
        if (!pidl || FAILED(column->ShellFolder->GetAttributesOf(1, &pidl, &attributes)) || !(attributes & SFGAO_DROPTARGET))
            item = -1;
        return PLACE(i, item);
    }
    /* beside all lists, over the details: nowhere */
    RECT rc;
    GetWindowRect(m_hMain, &rc);
    return PtInRect(&rc, ptScreen) ? 0 : PLACE(count + 1, -1);
}

HRESULT CPawColumns::DropTarget(INT place, IDropTarget **target)
{
    *target = NULL;
    INT count = m_Parents.GetSize(), i = PLACE_COLUMN(place);
    CPawColumn *column = i < count ? m_Parents[i] : i == count ? m_Child : NULL;
    if (!column)
        return E_FAIL;
    PCUITEMID_CHILD pidl = ItemOf(column, PLACE_ITEM(place));
    if (pidl)
        return column->ShellFolder->GetUIObjectOf(m_hView, 1, &pidl, IID_IDropTarget, NULL, (LPVOID *)target);
    /* back to where it came from is no move */
    if (m_DragFrom && ILIsEqual(m_DragFrom, column->Folder))
        return E_FAIL;
    return column->ShellFolder->CreateViewObject(m_hView, IID_PPV_ARG(IDropTarget, target));
}

/* 0 takes the mark away */
void CPawColumns::DropMark(INT place)
{
    INT count = m_Parents.GetSize();
    for (INT i = 0; m_On && i <= count; i++)
    {
        CPawColumn *column = i < count ? m_Parents[i] : m_Child;
        if (!column)
            continue;
        ListView_SetItemState(column->List, -1, 0, LVIS_DROPHILITED);
        if (place < -1 && PLACE_COLUMN(place) == i && PLACE_ITEM(place) >= 0)
            ListView_SetItemState(column->List, PLACE_ITEM(place), LVIS_DROPHILITED, LVIS_DROPHILITED);
    }
}
