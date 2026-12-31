/*
 * PROJECT:     PawOS Reader
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shows PDF files
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * PDFium does the reading and drawing of pages, on a thread of its own. It can only do one thing at a time, so every
 * call to it happens inside s_Lock. It is built without JavaScript, and nothing in a file can start a program: the only
 * thing that leaves the window is a web address, and only after the user said yes to it.
 */

#include "precomp.h"
#include <map>
#include <string>
#include <vector>
#include <fpdfview.h>
#include <fpdf_doc.h>
#include <fpdf_text.h>
#include <fpdf_formfill.h>
#include <fpdf_annot.h>
#include <fpdf_fwlevent.h>
#include <fpdf_save.h>
#include "ui.h"

#define READER_CLASS    L"PawOS Reader"
#define CY_BAR          50
#define GAP             12
#define MAX_PIXELS      (24.0 * 1024 * 1024)
#define WM_PAGE_READY   (WM_APP + 1)
#define WM_FORM_ACTION  (WM_APP + 2)
#define TIMER_FORM      100     /* and up */
#define FORM_COLOR      0xFF7D4A     /* blue, green, red */
#define FORM_ALPHA      34

enum { ID_PAGE = 100, ID_FIND };
enum Button { B_OPEN, B_PRINT, B_MINUS, B_PLUS, B_WIDTH, B_PAGE, B_TURN, B_UP, B_DOWN, B_SAVE, B_COUNT, B_NONE };
enum { FORM_CHANGED, FORM_PRINT, FORM_NEXT, FORM_PREVIOUS, FORM_FIRST, FORM_LAST, FORM_SAVE, FORM_ADDRESS };
enum Fit { FIT_NONE, FIT_WIDTH, FIT_PAGE };

HINSTANCE g_hInstance;

struct CPage
{
    float w, h;             /* points, as the file has it */
    HBITMAP hbm;
    INT cx, cy, Turn;       /* what hbm was made for */
    BOOL Changed;           /* this part of it, by filling in a form */
    double Left, Right, Bottom, Top;
};

struct CSpot
{
    INT Page, Char;
    bool operator<(const CSpot &o) const { return Page != o.Page ? Page < o.Page : Char < o.Char; }
    bool operator==(const CSpot &o) const { return Page == o.Page && Char == o.Char; }
};

static HWND s_hwnd, s_hwndPage, s_hwndFind, s_hwndTip;
static CCanvas s_Bar;
static CRITICAL_SECTION s_Lock;         /* PDFium and everything it made */
static CRITICAL_SECTION s_PageLock;     /* the pictures in s_Pages, and what is wanted */
static HANDLE s_Work;
static BOOL s_Quit;
static FPDF_DOCUMENT s_Doc;
static FPDF_FORMHANDLE s_Form;
static HANDLE s_File = INVALID_HANDLE_VALUE;
static FPDF_FILEACCESS s_Access;
static std::vector<CPage> s_Pages;
static std::map<INT, std::pair<FPDF_PAGE, FPDF_TEXTPAGE> > s_Texts;
static std::wstring s_Text, s_Path, s_Password;
static BOOL s_Changed;                  /* a form was filled in and not saved */
static BOOL s_MayReplace;               /* the user has already said where to save */
static double s_Zoom = 1;               /* 1: as big as on paper */
static Fit s_Fit = FIT_WIDTH;
static INT s_Turn, s_X, s_Y, s_FullX, s_FullY;
static std::vector<INT> s_Tops;
static INT s_First, s_Last = -1;        /* wanted by the drawing thread */
static LONG s_Generation;
static Button s_Hot = B_NONE, s_Down = B_NONE;
static CSpot s_From = { -1, 0 }, s_To = { -1, 0 };  /* the chosen text, s_To is not in it */
static BOOL s_Selecting;
static std::wstring s_Query;

static std::wstring Str(UINT id)
{
    WCHAR text[512];
    text[0] = 0;
    LoadStringW(g_hInstance, id, text, _countof(text));
    return text;
}

static std::wstring Format(UINT id, LPCWSTR value)
{
    WCHAR text[2600];
    StringCchPrintfW(text, _countof(text), Str(id).c_str(), value);
    return text;
}

static INT Ask(UINT flags, const std::wstring &text)
{
    return MessageBoxW(s_hwnd, text.c_str(), Str(IDS_READER).c_str(), flags);
}

struct CLock
{
    CRITICAL_SECTION *Section;
    CLock(CRITICAL_SECTION &cs) : Section(&cs) { EnterCriticalSection(Section); }
    ~CLock() { LeaveCriticalSection(Section); }
};

/***** where the pages are *****/

static double Scale() { return s_Zoom * s_Bar.Dpi / 72; }

static SIZE PageSize(INT page)
{
    double w = s_Pages[page].w, h = s_Pages[page].h, scale = Scale();
    if (s_Turn & 1)
    {
        double t = w;
        w = h;
        h = t;
    }
    SIZE size = { max((LONG)1, (LONG)(w * scale + 0.5)), max((LONG)1, (LONG)(h * scale + 0.5)) };
    return size;
}

static RECT ViewRect()
{
    RECT rc;
    GetClientRect(s_hwnd, &rc);
    rc.top = min(rc.bottom, (LONG)s_Bar.S(CY_BAR));
    return rc;
}

/* on the window */
static RECT PageRect(INT page)
{
    RECT view = ViewRect();
    SIZE size = PageSize(page);
    INT width = max((INT)(view.right - view.left), s_FullX);
    RECT rc = { view.left + (width - size.cx) / 2 - s_X, view.top + s_Tops[page] - s_Y, 0, 0 };
    rc.right = rc.left + size.cx;
    rc.bottom = rc.top + size.cy;
    return rc;
}

/* The page at the top of the window */
static INT CurrentPage()
{
    RECT view = ViewRect();
    INT middle = s_Y + (view.bottom - view.top) / 3, low = 0, high = (INT)s_Pages.size() - 1;
    while (low < high)
    {
        INT at = (low + high + 1) / 2;
        if (s_Tops[at] <= middle)
            low = at;
        else
            high = at - 1;
    }
    return max(0, low);
}

static void UpdateBarTexts()
{
    if (GetFocus() == s_hwndPage)
        return;
    SetWindowTextW(s_hwndPage, s_Pages.empty() ? L"" : std::to_wstring(CurrentPage() + 1).c_str());
}

static void RedrawBar()
{
    RECT rc;
    GetClientRect(s_hwnd, &rc);
    rc.bottom = s_Bar.S(CY_BAR);
    InvalidateRect(s_hwnd, &rc, FALSE);
}

static void WantPages()
{
    if (s_Pages.empty())
        return;
    RECT view = ViewRect();
    INT first = CurrentPage(), last = first;
    while (first > 0 && PageRect(first - 1).bottom > view.top)
        first--;
    while (last + 1 < (INT)s_Pages.size() && PageRect(last + 1).top < view.bottom)
        last++;
    {
        CLock lock(s_PageLock);
        s_First = first;
        s_Last = last;
        /* pages far away give their memory back */
        for (INT i = 0; i < (INT)s_Pages.size(); i++)
        {
            if ((i < first - 2 || i > last + 2) && s_Pages[i].hbm)
            {
                DeleteObject(s_Pages[i].hbm);
                s_Pages[i].hbm = NULL;
            }
        }
    }
    SetEvent(s_Work);
}

static void ScrollTo(INT x, INT y)
{
    RECT view = ViewRect();
    INT w = view.right - view.left, h = view.bottom - view.top;
    s_X = max(0, min(x, s_FullX - w));
    s_Y = max(0, min(y, s_FullY - h));
    SCROLLINFO si = { sizeof(si), SIF_ALL };
    si.nMax = max(0, s_FullY - 1);
    si.nPage = h;
    si.nPos = s_Y;
    SetScrollInfo(s_hwnd, SB_VERT, &si, TRUE);
    si.nMax = max(0, s_FullX - 1);
    si.nPage = w;
    si.nPos = s_X;
    SetScrollInfo(s_hwnd, SB_HORZ, &si, TRUE);
    WantPages();
    UpdateBarTexts();
    InvalidateRect(s_hwnd, NULL, FALSE);
}

/* Works out all places again, and keeps the page that was on top there */
static void Arrange()
{
    static BOOL s_Busy;
    if (s_Busy)     /* a scroll bar that comes or goes changes the window's size */
        return;
    s_Busy = TRUE;
    INT page = 0;
    double part = 0;
    if (!s_Pages.empty() && !s_Tops.empty() && s_Tops.size() == s_Pages.size())
    {
        page = CurrentPage();
        INT high = (page + 1 < (INT)s_Tops.size() ? s_Tops[page + 1] : s_FullY) - s_Tops[page];
        part = (s_Y - s_Tops[page]) / (double)max(1, high);
    }
    RECT view = ViewRect();
    INT w = view.right - view.left, h = view.bottom - view.top, gap = s_Bar.S(GAP);
    if (s_Fit != FIT_NONE && !s_Pages.empty() && w > gap * 3 && h > gap * 3)
    {
        double wide = 1, high = 1;
        for (size_t i = 0; i < s_Pages.size(); i++)
        {
            wide = max(wide, (double)(s_Turn & 1 ? s_Pages[i].h : s_Pages[i].w));
            high = max(high, (double)(s_Turn & 1 ? s_Pages[i].w : s_Pages[i].h));
        }
        s_Zoom = (w - 2 * gap) / wide;
        if (s_Fit == FIT_PAGE)
            s_Zoom = min(s_Zoom, (h - 2 * gap) / high);
        s_Zoom = max(0.05, min(5.0, s_Zoom * 72 / s_Bar.Dpi));
    }
    s_Tops.resize(s_Pages.size());
    INT y = gap, wide = 0;
    for (INT i = 0; i < (INT)s_Pages.size(); i++)
    {
        SIZE size = PageSize(i);
        s_Tops[i] = y;
        y += size.cy + gap;
        wide = max(wide, (INT)size.cx);
    }
    s_FullY = y;
    s_FullX = wide + (wide > w - 2 * gap ? 2 * gap : 0);
    INT top = 0;
    if (!s_Pages.empty())
    {
        INT high = (page + 1 < (INT)s_Tops.size() ? s_Tops[page + 1] : s_FullY) - s_Tops[page];
        top = s_Tops[page] + (INT)(part * high);
    }
    ScrollTo(s_X, top);
    s_Busy = FALSE;
}

static void SetZoom(double zoom, Fit fit)
{
    s_Fit = fit;
    if (fit == FIT_NONE)
        s_Zoom = max(0.1, min(5.0, zoom));
    Arrange();
}

static void GoToPage(INT page)
{
    if (s_Pages.empty())
        return;
    page = max(0, min((INT)s_Pages.size() - 1, page));
    ScrollTo(s_X, s_Tops[page] - s_Bar.S(GAP) / 2);
}

/***** forms *****/

/* Text boxes, ticks and lists are drawn and edited by PDFium itself. It wants the same page handle every time, so the
   pages of a file with a form stay open for a while. All of this happens with s_Lock held */
static std::map<INT, FPDF_PAGE> s_FormPages;
static std::map<INT, TimerCallback> s_Timers;
static std::vector<FS_RECTF> s_FormChosen;     /* chosen text in a field, told while drawing */
static BOOL s_FormDrawing, s_FormMouse;     /* PDFium is only drawing; the mouse button went down in a field */

static INT FormFocusPage()
{
    INT page = -1;
    FPDF_ANNOTATION annot = NULL;
    if (!s_Form || !FORM_GetFocusedAnnot(s_Form, &page, &annot) || !annot)
        return -1;
    FPDFPage_CloseAnnot(annot);
    return page;
}

static void CloseFormPages(BOOL all)
{
    INT focus = all ? -1 : FormFocusPage();
    for (std::map<INT, FPDF_PAGE>::iterator i = s_FormPages.begin(); i != s_FormPages.end();)
    {
        if (!all && (i->first == focus || (i->first >= s_First - 1 && i->first <= s_Last + 1)))
        {
            ++i;
            continue;
        }
        FORM_OnBeforeClosePage(i->second, s_Form);
        FPDF_ClosePage(i->second);
        s_FormPages.erase(i++);
    }
}

static FPDF_PAGE FormPageOf(INT page)
{
    std::map<INT, FPDF_PAGE>::iterator found = s_FormPages.find(page);
    if (found != s_FormPages.end())
        return found->second;
    if (s_FormPages.size() >= 12)
        CloseFormPages(FALSE);
    FPDF_PAGE handle = FPDF_LoadPage(s_Doc, page);
    if (handle)
    {
        s_FormPages[page] = handle;
        FORM_OnAfterLoadPage(handle, s_Form);
    }
    return handle;
}

/* Something on a page looks different now. The drawing thread draws that part again */
static void FormArea(FPDF_FORMFILLINFO *, FPDF_PAGE handle, double left, double top, double right, double bottom)
{
    if (s_FormDrawing)
        return;
    for (std::map<INT, FPDF_PAGE>::iterator i = s_FormPages.begin(); i != s_FormPages.end(); ++i)
    {
        if (i->second != handle)
            continue;
        CLock lock(s_PageLock);
        CPage &page = s_Pages[i->first];
        double l = min(left, right), r = max(left, right), b = min(top, bottom), t = max(top, bottom);
        if (page.Changed)
        {
            l = min(l, page.Left);
            r = max(r, page.Right);
            b = min(b, page.Bottom);
            t = max(t, page.Top);
        }
        page.Changed = TRUE;
        page.Left = l;
        page.Right = r;
        page.Bottom = b;
        page.Top = t;
        SetEvent(s_Work);
        break;
    }
}

static void FormChanged(FPDF_FORMFILLINFO *)
{
    if (!s_FormDrawing && !s_Changed)
    {
        s_Changed = TRUE;
        PostMessageW(s_hwnd, WM_FORM_ACTION, FORM_CHANGED, 0);
    }
}

static int FormSetTimer(FPDF_FORMFILLINFO *, int elapse, TimerCallback callback)
{
    INT id = TIMER_FORM;
    while (s_Timers.count(id))
        id++;
    if (!SetTimer(s_hwnd, id, elapse, NULL))
        return 0;
    s_Timers[id] = callback;
    return id;
}

static void FormKillTimer(FPDF_FORMFILLINFO *, int id)
{
    if (s_Timers.erase(id))
        KillTimer(s_hwnd, id);
}

static FPDF_SYSTEMTIME FormTime(FPDF_FORMFILLINFO *)
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    FPDF_SYSTEMTIME time = { now.wYear, now.wMonth, now.wDayOfWeek, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds };
    return time;
}

/* A button of the form. What it wants happens later, when PDFium is done with the click */
static void FormAction(FPDF_FORMFILLINFO *, FPDF_BYTESTRING name)
{
    static const struct { LPCSTR Name; INT Action; } known[] =
    {
        { "Print", FORM_PRINT }, { "NextPage", FORM_NEXT }, { "PrevPage", FORM_PREVIOUS }, { "FirstPage", FORM_FIRST },
        { "LastPage", FORM_LAST }, { "SaveAs", FORM_SAVE }, { "Save", FORM_SAVE }
    };
    for (size_t i = 0; i < _countof(known); i++)
    {
        if (!lstrcmpiA(name, known[i].Name))
            PostMessageW(s_hwnd, WM_FORM_ACTION, known[i].Action, 0);
    }
}

static void FormAddress(FPDF_FORMFILLINFO *, FPDF_BYTESTRING address)
{
    LPSTR copy = StrDupA(address);
    if (copy && !PostMessageW(s_hwnd, WM_FORM_ACTION, FORM_ADDRESS, (LPARAM)copy))
        LocalFree(copy);
}

static void FormSelected(FPDF_FORMFILLINFO *, FPDF_PAGE, double left, double top, double right, double bottom)
{
    FS_RECTF box = { (float)left, (float)top, (float)right, (float)bottom };
    if (s_FormDrawing)
        s_FormChosen.push_back(box);
}

/* what PDFium asks that needs no answer here */
static void FormCursor(FPDF_FORMFILLINFO *, int) {}
static FPDF_PAGE FormPage(FPDF_FORMFILLINFO *, FPDF_DOCUMENT, int page) { return FormPageOf(page); }
static FPDF_PAGE FormCurrentPage(FPDF_FORMFILLINFO *, FPDF_DOCUMENT) { return FormPageOf(max(0, s_First)); }
static int FormTurn(FPDF_FORMFILLINFO *, FPDF_PAGE) { return 0; }
static void FormFocus(FPDF_FORMFILLINFO *, FPDF_WIDESTRING, FPDF_DWORD, FPDF_BOOL) {}

static void OpenForm()
{
    static FPDF_FORMFILLINFO info;
    info.version = 1;
    info.FFI_Invalidate = FormArea;
    info.FFI_OutputSelectedRect = FormSelected;
    info.FFI_SetCursor = FormCursor;
    info.FFI_SetTimer = FormSetTimer;
    info.FFI_KillTimer = FormKillTimer;
    info.FFI_GetLocalTime = FormTime;
    info.FFI_OnChange = FormChanged;
    info.FFI_GetPage = FormPage;
    info.FFI_GetCurrentPage = FormCurrentPage;
    info.FFI_GetRotation = FormTurn;
    info.FFI_ExecuteNamedAction = FormAction;
    info.FFI_SetTextFieldFocus = FormFocus;
    info.FFI_DoURIAction = FormAddress;
    s_Form = FPDFDOC_InitFormFillEnvironment(s_Doc, &info);
    if (s_Form)
    {
        FPDF_SetFormFieldHighlightColor(s_Form, FPDF_FORMFIELD_UNKNOWN, FORM_COLOR);
        FPDF_SetFormFieldHighlightAlpha(s_Form, FORM_ALPHA);
    }
}

static void CloseForm()
{
    if (s_Form)
    {
        FORM_ForceToKillFocus(s_Form);
        CloseFormPages(TRUE);
        FPDFDOC_ExitFormFillEnvironment(s_Form);
    }
    s_Form = NULL;
    while (!s_Timers.empty())
        FormKillTimer(NULL, s_Timers.begin()->first);
    s_FormMouse = FALSE;
}

/* Finishes what is being typed, as if the user had clicked somewhere else */
static void LeaveField()
{
    CLock lock(s_Lock);
    if (s_Form)
        FORM_ForceToKillFocus(s_Form);
}

/***** drawing the pages, on a thread of their own *****/

/* part: only that much of the page, in pixels */
static HBITMAP DrawPage(INT page, INT cx, INT cy, INT turn, UINT extra, const RECT *part = NULL)
{
    RECT all = { 0, 0, cx, cy };
    if (!part)
        part = &all;
    INT w = part->right - part->left, h = part->bottom - part->top;
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB } };
    void *bits;
    HBITMAP hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!hbm)
        return NULL;
    memset(bits, 0xFF, (size_t)w * h * 4);
    s_FormDrawing = TRUE;
    FPDF_PAGE handle = s_Form ? FormPageOf(page) : FPDF_LoadPage(s_Doc, page);
    FPDF_BITMAP bitmap = handle ? FPDFBitmap_CreateEx(w, h, FPDFBitmap_BGRx, bits, w * 4) : NULL;
    if (bitmap)
    {
        FPDF_RenderPageBitmap(bitmap, handle, -part->left, -part->top, cx, cy, turn, FPDF_ANNOT | extra);
        if (s_Form)
        {
            /* the color that shows where one can type isn't for paper */
            if (extra & FPDF_PRINTING)
                FPDF_SetFormFieldHighlightAlpha(s_Form, 0);
            s_FormChosen.clear();
            FPDF_FFLDraw(s_Form, bitmap, handle, -part->left, -part->top, cx, cy, turn, FPDF_ANNOT | extra);
            FPDF_SetFormFieldHighlightAlpha(s_Form, FORM_ALPHA);
            for (size_t i = 0; i < s_FormChosen.size() && !(extra & FPDF_PRINTING); i++)
            {
                const FS_RECTF &box = s_FormChosen[i];
                int x1, y1, x2, y2;
                if (!FPDF_PageToDevice(handle, -part->left, -part->top, cx, cy, turn, box.left, box.top, &x1, &y1) ||
                    !FPDF_PageToDevice(handle, -part->left, -part->top, cx, cy, turn, box.right, box.bottom, &x2, &y2))
                    continue;
                for (INT y = max(0, min(y1, y2)); y < min(h, max(y1, y2)); y++)
                {
                    BYTE *at = (BYTE *)bits + ((size_t)y * w + max(0, min(x1, x2))) * 4;
                    for (INT x = max(0, min(x1, x2)); x < min(w, max(x1, x2)); x++, at += 4)
                    {
                        at[0] = (BYTE)((at[0] * 166 + 255 * 90) >> 8);
                        at[1] = (BYTE)((at[1] * 166 + 110 * 90) >> 8);
                        at[2] = (BYTE)((at[2] * 166 + 70 * 90) >> 8);
                    }
                }
            }
        }
        FPDFBitmap_Destroy(bitmap);
    }
    if (handle && !s_Form)
        FPDF_ClosePage(handle);
    s_FormDrawing = FALSE;
    return hbm;
}

static DWORD WINAPI DrawThread(LPVOID)
{
    for (;;)
    {
        WaitForSingleObject(s_Work, INFINITE);
        for (;;)
        {
            if (s_Quit)
                return 0;
            INT todo = -1, cx = 0, cy = 0, turn = 0;
            LONG generation;
            BOOL again = FALSE;     /* only a part, because of a form */
            double left = 0, right = 0, bottom = 0, top = 0;
            {
                /* first what is on the screen, then one page further each way */
                CLock lock(s_PageLock);
                generation = s_Generation;
                turn = s_Turn;
                for (INT step = 0; step < s_Last - s_First + 3 && todo < 0; step++)
                {
                    INT i = step <= s_Last - s_First ? s_First + step : step == s_Last - s_First + 1 ? s_Last + 1 : s_First - 1;
                    if (i < 0 || i >= (INT)s_Pages.size())
                        continue;
                    SIZE size = PageSize(i);
                    double f = min(1.0, sqrt(MAX_PIXELS / ((double)size.cx * size.cy)));
                    cx = max(1, (INT)(size.cx * f));
                    cy = max(1, (INT)(size.cy * f));
                    CPage &page = s_Pages[i];
                    again = page.hbm && page.cx == cx && page.cy == cy && page.Turn == turn;
                    if (!again || page.Changed)
                    {
                        todo = i;
                        left = page.Left;
                        right = page.Right;
                        bottom = page.Bottom;
                        top = page.Top;
                        page.Changed = FALSE;
                    }
                }
            }
            if (todo < 0)
                break;
            HBITMAP hbm = NULL;
            RECT part = { 0, 0, cx, cy };
            {
                CLock lock(s_Lock);
                if (s_Doc && generation == s_Generation)
                {
                    FPDF_PAGE handle = again && s_Form ? FormPageOf(todo) : NULL;
                    int x1, y1, x2, y2;
                    if (handle && FPDF_PageToDevice(handle, 0, 0, cx, cy, turn, left, top, &x1, &y1) &&
                        FPDF_PageToDevice(handle, 0, 0, cx, cy, turn, right, bottom, &x2, &y2))
                    {
                        RECT all = part, box = { min(x1, x2) - 3, min(y1, y2) - 3, max(x1, x2) + 3, max(y1, y2) + 3 };
                        if (!IntersectRect(&part, &all, &box))
                            continue;
                    }
                    hbm = DrawPage(todo, cx, cy, turn, 0, &part);
                }
            }
            CLock lock(s_PageLock);
            if (generation != s_Generation || !hbm)
            {
                if (hbm)
                    DeleteObject(hbm);
                if (generation == s_Generation)
                    break;
                continue;
            }
            CPage &page = s_Pages[todo];
            if (again)
            {
                /* the big picture may be gone or another by now, then it gets drawn anyway */
                if (page.hbm && page.cx == cx && page.cy == cy && page.Turn == turn)
                {
                    HDC to = CreateCompatibleDC(NULL), from = CreateCompatibleDC(NULL);
                    HGDIOBJ oldTo = SelectObject(to, page.hbm), oldFrom = SelectObject(from, hbm);
                    BitBlt(to, part.left, part.top, part.right - part.left, part.bottom - part.top, from, 0, 0, SRCCOPY);
                    SelectObject(to, oldTo);
                    SelectObject(from, oldFrom);
                    DeleteDC(to);
                    DeleteDC(from);
                }
                DeleteObject(hbm);
                PostMessageW(s_hwnd, WM_PAGE_READY, todo, 0);
                continue;
            }
            if (page.hbm)
                DeleteObject(page.hbm);
            page.hbm = hbm;
            page.cx = cx;
            page.cy = cy;
            page.Turn = turn;
            PostMessageW(s_hwnd, WM_PAGE_READY, todo, 0);
        }
    }
}

/***** opening *****/

static int ReadBlock(void *, unsigned long position, unsigned char *buffer, unsigned long size)
{
    DWORD got = 0;
    OVERLAPPED at = { };
    at.Offset = position;
    return ReadFile(s_File, buffer, size, &got, &at) && got == size;
}

static INT_PTR CALLBACK PasswordProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    static LPWSTR s_Out;
    if (message == WM_INITDIALOG)
    {
        s_Out = (LPWSTR)lParam;
        SetWindowTextW(hwnd, Str(IDS_READER).c_str());
        SetDlgItemTextW(hwnd, 10, Str(*s_Out ? IDS_R_WRONG : IDS_R_PASSWORD).c_str());
        SetDlgItemTextW(hwnd, IDOK, Str(IDS_R_OK).c_str());
        SetDlgItemTextW(hwnd, IDCANCEL, Str(IDS_R_CANCEL).c_str());
        SendDlgItemMessageW(hwnd, 11, EM_LIMITTEXT, 120, 0);
        return TRUE;
    }
    if (message == WM_COMMAND && (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL))
    {
        if (LOWORD(wParam) == IDOK)
            GetDlgItemTextW(hwnd, 11, s_Out, 128);
        EndDialog(hwnd, LOWORD(wParam));
        return TRUE;
    }
    return FALSE;
}

static void CloseTexts()
{
    for (std::map<INT, std::pair<FPDF_PAGE, FPDF_TEXTPAGE> >::iterator i = s_Texts.begin(); i != s_Texts.end(); ++i)
    {
        FPDFText_ClosePage(i->second.second);
        FPDF_ClosePage(i->second.first);
    }
    s_Texts.clear();
}

static void CloseFile()
{
    CLock lock(s_Lock);
    CloseForm();
    CLock pages(s_PageLock);
    s_Generation++;
    for (size_t i = 0; i < s_Pages.size(); i++)
    {
        if (s_Pages[i].hbm)
            DeleteObject(s_Pages[i].hbm);
    }
    s_Pages.clear();
    s_Tops.clear();
    s_First = 0;
    s_Last = -1;
    s_From.Page = s_To.Page = -1;
    CloseTexts();
    if (s_Doc)
        FPDF_CloseDocument(s_Doc);
    s_Doc = NULL;
    if (s_File != INVALID_HANDLE_VALUE)
        CloseHandle(s_File);
    s_File = INVALID_HANDLE_VALUE;
    s_Changed = FALSE;
}

static void LoadFile(const std::wstring path, std::wstring first)
{
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    CloseFile();
    s_Path = path;
    LPCWSTR name = PathFindFileNameW(s_Path.c_str());
    unsigned long error = FPDF_ERR_UNKNOWN;
    BOOL gone;
    s_File = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    gone = s_File == INVALID_HANDLE_VALUE && (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ||
                                              GetLastError() == ERROR_NOT_READY);
    LARGE_INTEGER size;
    if (s_File != INVALID_HANDLE_VALUE && GetFileSizeEx(s_File, &size) && size.QuadPart > 0 && size.QuadPart < 0xFFFFFFFF)
    {
        WCHAR password[128];
        char utf8[512];
        lstrcpynW(password, first.c_str(), _countof(password));
        WideCharToMultiByte(CP_UTF8, 0, password, -1, utf8, sizeof(utf8), NULL, NULL);
        s_Access.m_FileLen = (unsigned long)size.QuadPart;
        s_Access.m_GetBlock = ReadBlock;
        for (;;)
        {
            {
                CLock lock(s_Lock);
                s_Doc = FPDF_LoadCustomDocument(&s_Access, *utf8 ? utf8 : NULL);
                error = s_Doc ? FPDF_ERR_SUCCESS : FPDF_GetLastError();
            }
            if (error != FPDF_ERR_PASSWORD ||
                DialogBoxParamW(g_hInstance, L"PASSWORD", s_hwnd, PasswordProc, (LPARAM)password) != IDOK)
                break;
            WideCharToMultiByte(CP_UTF8, 0, password, -1, utf8, sizeof(utf8), NULL, NULL);
        }
        s_Password = password;      /* to open it again after saving */
        SecureZeroMemory(password, sizeof(password));
        SecureZeroMemory(utf8, sizeof(utf8));
    }
    s_Text.clear();
    if (s_Doc)
    {
        CLock lock(s_Lock);
        OpenForm();
        CLock pages(s_PageLock);
        INT count = FPDF_GetPageCount(s_Doc);
        for (INT i = 0; i < count; i++)
        {
            CPage page = { 612, 792 };
            FS_SIZEF points;
            if (FPDF_GetPageSizeByIndexF(s_Doc, i, &points) && points.width > 0 && points.height > 0)
            {
                page.w = points.width;
                page.h = points.height;
            }
            s_Pages.push_back(page);
        }
    }
    if (s_Pages.empty())
        s_Text = Format(gone ? IDS_R_GONE : error == FPDF_ERR_PASSWORD ? IDS_R_LOCKED : IDS_R_BROKEN, name);
    SetWindowTextW(s_hwnd, (std::wstring(name) + L" - " + Str(IDS_READER)).c_str());
    s_Turn = s_X = s_Y = 0;
    s_Fit = FIT_WIDTH;
    Arrange();
    SetCursor(old);
    SetFocus(s_hwnd);
}

static void PipesToZeros(LPWSTR filter, INT size, UINT id)
{
    lstrcpynW(filter, Str(id).c_str(), size - 1);
    for (LPWSTR p = filter; *p; p++)
    {
        if (*p == L'|')
            *p = 0;
    }
}

/***** saving a form *****/

struct CWriter : FPDF_FILEWRITE
{
    HANDLE File;
};

static int WriteBlock(FPDF_FILEWRITE *self, const void *data, unsigned long size)
{
    DWORD done = 0;
    return WriteFile(((CWriter *)self)->File, data, size, &done, NULL) && done == size;
}

/* First to a file beside it, so that nothing is lost when the drive is full. Then the new one takes the old one's place */
static BOOL SaveTo(const std::wstring &path)
{
    std::wstring temp = path + L".new";
    CWriter writer;
    writer.version = 1;
    writer.WriteBlock = WriteBlock;
    writer.File = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    BOOL done = writer.File != INVALID_HANDLE_VALUE;
    if (done)
    {
        {
            CLock lock(s_Lock);
            done = FPDF_SaveAsCopy(s_Doc, &writer, 0) && FlushFileBuffers(writer.File);
        }
        CloseHandle(writer.File);
        if (done)
        {
            /* the file being shown can't be replaced while it is open */
            Fit fit = s_Fit;
            double zoom = s_Zoom;
            INT x = s_X, y = s_Y, turn = s_Turn;
            std::wstring back = s_Path;
            CloseFile();
            done = MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            /* couldn't: go on with the filled-in copy, so that what was typed isn't lost */
            LoadFile(done ? path : temp, s_Password);
            if (!done)
                s_Path = back;
            s_Fit = fit;
            s_Zoom = zoom;
            s_Turn = turn;
            Arrange();
            ScrollTo(x, y);
            s_Changed = !done;
        }
        else
        {
            DeleteFileW(temp.c_str());
        }
    }
    RedrawBar();
    return done;
}

static BOOL Save(BOOL ask)
{
    if (s_Pages.empty())
        return FALSE;
    LeaveField();
    WCHAR path[MAX_PATH * 4], filter[256];
    lstrcpynW(path, s_Path.c_str(), _countof(path));
    if (ask || !s_MayReplace)
    {
        PipesToZeros(filter, _countof(filter), IDS_R_FILTER);
        OPENFILENAMEW ofn = { sizeof(ofn) };
        ofn.hwndOwner = s_hwnd;
        ofn.lpstrFilter = filter;
        ofn.lpstrFile = path;
        ofn.nMaxFile = _countof(path);
        ofn.lpstrDefExt = L"pdf";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | OFN_NOREADONLYRETURN | OFN_EXPLORER;
        if (!GetSaveFileNameW(&ofn))
            return FALSE;
    }
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    BOOL done = SaveTo(path);
    SetCursor(old);
    if (done)
        s_MayReplace = TRUE;
    else
        Ask(MB_OK | MB_ICONWARNING, Format(IDS_R_SAVEFAIL, PathFindFileNameW(path)));
    return done;
}

/* FALSE: the user wants to stay */
static BOOL MayLeave()
{
    LeaveField();
    if (!s_Changed)
        return TRUE;
    INT answer = Ask(MB_YESNOCANCEL | MB_ICONQUESTION, Format(IDS_R_SAVE, PathFindFileNameW(s_Path.c_str())));
    return answer == IDNO || (answer == IDYES && Save(FALSE));
}

static void OpenFile(const std::wstring &path)
{
    if (!MayLeave())
        return;
    s_MayReplace = FALSE;
    LoadFile(path, L"");
}

static void AskForFile()
{
    WCHAR path[MAX_PATH * 4] = L"", filter[256];
    PipesToZeros(filter, _countof(filter), IDS_R_FILTER);
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = s_hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = path;
    ofn.nMaxFile = _countof(path);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn))
        OpenFile(path);
}

/***** text: choosing, copying, finding. Everything here with s_Lock held *****/

static FPDF_TEXTPAGE TextOf(INT page)
{
    std::map<INT, std::pair<FPDF_PAGE, FPDF_TEXTPAGE> >::iterator found = s_Texts.find(page);
    if (found != s_Texts.end())
        return found->second.second;
    if (s_Texts.size() >= 12)
        CloseTexts();
    FPDF_PAGE handle = FPDF_LoadPage(s_Doc, page);
    FPDF_TEXTPAGE text = handle ? FPDFText_LoadPage(handle) : NULL;
    if (!text)
    {
        if (handle)
            FPDF_ClosePage(handle);
        return NULL;
    }
    s_Texts[page] = std::make_pair(handle, text);
    return text;
}

static INT PageAt(POINT pt)
{
    if (s_Pages.empty() || pt.y < ViewRect().top)
        return -1;
    for (INT i = max(0, s_First - 1); i <= min((INT)s_Pages.size() - 1, s_Last + 1); i++)
    {
        RECT rc = PageRect(i);
        if (PtInRect(&rc, pt))
            return i;
    }
    return -1;
}

static BOOL ToPage(INT page, POINT pt, double &x, double &y)
{
    RECT rc = PageRect(page);
    return TextOf(page) && FPDF_DeviceToPage(s_Texts[page].first, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                                             s_Turn, pt.x, pt.y, &x, &y);
}

/* near: also when the mouse is only close to a letter */
static BOOL CharAt(POINT pt, CSpot &spot, BOOL near_)
{
    INT page = PageAt(pt);
    double x, y;
    if (page < 0 || !ToPage(page, pt, x, y))
        return FALSE;
    FPDF_TEXTPAGE text = TextOf(page);
    double slack = near_ ? 14 : 3;
    INT at = FPDFText_GetCharIndexAtPos(text, x, y, slack, slack);
    if (at < 0)
        return FALSE;
    spot.Page = page;
    spot.Char = at;
    if (near_)
    {
        /* past the middle of a letter means after it */
        double left, right, bottom, top;
        if (FPDFText_GetCharBox(text, at, &left, &right, &bottom, &top) && x > (left + right) / 2)
            spot.Char++;
    }
    return TRUE;
}

static BOOL HasSelection() { return s_From.Page >= 0 && s_To.Page >= 0 && !(s_From == s_To); }

static void Selection(CSpot &from, CSpot &to)
{
    from = s_From < s_To ? s_From : s_To;
    to = s_From < s_To ? s_To : s_From;
}

static BOOL PartOf(INT page, INT &start, INT &count)
{
    if (!HasSelection())
        return FALSE;
    CSpot from, to;
    Selection(from, to);
    if (page < from.Page || page > to.Page)
        return FALSE;
    FPDF_TEXTPAGE text = TextOf(page);
    if (!text)
        return FALSE;
    INT all = FPDFText_CountChars(text);
    start = page == from.Page ? from.Char : 0;
    count = (page == to.Page ? min(all, to.Char) : all) - start;
    return count > 0;
}

static std::vector<RECT> SelectionRects(INT page)
{
    std::vector<RECT> rects;
    INT start, count;
    if (!PartOf(page, start, count))
        return rects;
    FPDF_TEXTPAGE text = TextOf(page);
    FPDF_PAGE handle = s_Texts[page].first;
    RECT rc = PageRect(page);
    INT n = FPDFText_CountRects(text, start, count);
    for (INT i = 0; i < n; i++)
    {
        double left, top, right, bottom;
        int x1, y1, x2, y2;
        if (!FPDFText_GetRect(text, i, &left, &top, &right, &bottom))
            continue;
        FPDF_PageToDevice(handle, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, s_Turn, left, top, &x1, &y1);
        FPDF_PageToDevice(handle, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, s_Turn, right, bottom, &x2, &y2);
        RECT box = { min(x1, x2), min(y1, y2), max(x1, x2), max(y1, y2) };
        rects.push_back(box);
    }
    return rects;
}

static void ToClipboard(const std::wstring &all)
{
    if (all.empty() || !OpenClipboard(s_hwnd))
        return;
    EmptyClipboard();
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (all.size() + 1) * sizeof(WCHAR));
    LPVOID to = memory ? GlobalLock(memory) : NULL;
    if (to)
    {
        CopyMemory(to, all.c_str(), (all.size() + 1) * sizeof(WCHAR));
        GlobalUnlock(memory);
        if (!SetClipboardData(CF_UNICODETEXT, memory))
            GlobalFree(memory);
    }
    CloseClipboard();
}

static void Copy()
{
    CLock lock(s_Lock);
    if (!s_Doc || !HasSelection())
        return;
    CSpot from, to;
    Selection(from, to);
    std::wstring all;
    for (INT page = from.Page; page <= to.Page && all.size() < 32 * 1024 * 1024; page++)
    {
        INT start, count;
        if (!PartOf(page, start, count))
            continue;
        std::vector<unsigned short> part(count + 1);
        INT got = FPDFText_GetText(TextOf(page), start, count, &part[0]);
        if (got > 1)
            all.append((LPCWSTR)&part[0], got - 1);
        if (page < to.Page)
            all += L"\r\n";
    }
    ToClipboard(all);
}

static void SelectAll()
{
    CLock lock(s_Lock);
    if (s_Pages.empty())
        return;
    INT last = (INT)s_Pages.size() - 1;
    FPDF_TEXTPAGE text = TextOf(last);
    s_From.Page = s_From.Char = 0;
    s_To.Page = last;
    s_To.Char = text ? FPDFText_CountChars(text) : 0;
    InvalidateRect(s_hwnd, NULL, FALSE);
}

/* Goes on from what was found last, or from the page on the screen, and once around the file */
static void Find(BOOL forward)
{
    WCHAR query[128];
    GetWindowTextW(s_hwndFind, query, _countof(query));
    if (!*query || s_Pages.empty())
        return;
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    INT count = (INT)s_Pages.size(), page = CurrentPage(), start = -1;
    BOOL found = FALSE;
    {
        CLock lock(s_Lock);
        if (s_Query == query && HasSelection())
        {
            CSpot from, to;
            Selection(from, to);
            page = from.Page;
            start = from.Char;
        }
        s_Query = query;
        for (INT i = 0; i <= count && !found; i++)
        {
            INT at = ((page + (forward ? i : -i)) % count + count) % count;
            FPDF_TEXTPAGE text = TextOf(at);
            INT chars = text ? FPDFText_CountChars(text) : 0;
            BOOL here = !i && start >= 0;
            if (chars <= 0 || (here && !forward && !start))
                continue;
            FPDF_SCHHANDLE search = FPDFText_FindStart(text, (FPDF_WIDESTRING)query, 0, here ? (forward ? min(start + 1, chars - 1) : start - 1) : (forward ? 0 : -1));
            if (!search)
                continue;
            if (forward ? FPDFText_FindNext(search) : FPDFText_FindPrev(search))
            {
                INT where = FPDFText_GetSchResultIndex(search);
                /* the last letter was tried again */
                if (!here || (forward ? where > start : where < start))
                {
                    found = TRUE;
                    s_From.Page = s_To.Page = at;
                    s_From.Char = where;
                    s_To.Char = where + FPDFText_GetSchCount(search);
                }
            }
            FPDFText_FindClose(search);
        }
        if (found)
        {
            RECT view = ViewRect();
            std::vector<RECT> rects = SelectionRects(s_From.Page);
            if (!rects.empty() && (rects[0].top < view.top + s_Bar.S(20) || rects[0].bottom > view.bottom - s_Bar.S(20) ||
                                   rects[0].left < view.left || rects[0].right > view.right))
                ScrollTo(s_X + rects[0].left - (view.right - view.left) / 3, s_Y + rects[0].top - view.top - (view.bottom - view.top) / 3);
        }
    }
    InvalidateRect(s_hwnd, NULL, FALSE);
    SetCursor(old);
    if (!found)
        Ask(MB_OK | MB_ICONINFORMATION, Format(IDS_R_NOTFOUND, query));
}

/***** filling in a form *****/

static BOOL FormPoint(INT page, POINT pt, FPDF_PAGE &handle, double &x, double &y)
{
    RECT rc = PageRect(page);
    handle = s_Form ? FormPageOf(page) : NULL;
    return handle && FPDF_DeviceToPage(handle, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, s_Turn, pt.x, pt.y, &x, &y);
}

static INT Modifiers()
{
    return (GetKeyState(VK_SHIFT) < 0 ? FWL_EVENTFLAG_ShiftKey : 0) | (GetKeyState(VK_CONTROL) < 0 ? FWL_EVENTFLAG_ControlKey : 0) |
           (GetKeyState(VK_MENU) < 0 ? FWL_EVENTFLAG_AltKey : 0) | (GetKeyState(VK_LBUTTON) < 0 ? FWL_EVENTFLAG_LeftButtonDown : 0);
}

/* TRUE: it was for the form */
static BOOL FormMouse(UINT message, POINT pt, INT wheel = 0)
{
    CLock lock(s_Lock);
    if (!s_Form)
        return FALSE;
    INT focus = FormFocusPage(), page = PageAt(pt);
    if (s_FormMouse && focus >= 0)
        page = focus;       /* the mouse may leave the page while text is being chosen */
    FPDF_PAGE handle;
    double x, y;
    if (page < 0 || !FormPoint(page, pt, handle, x, y))
    {
        if (message == WM_LBUTTONDOWN)
            FORM_ForceToKillFocus(s_Form);
        return FALSE;
    }
    switch (message)
    {
        case WM_LBUTTONDOWN:
            if (focus >= 0 && focus != page)
                FORM_ForceToKillFocus(s_Form);
            return s_FormMouse = FORM_OnLButtonDown(s_Form, handle, Modifiers(), x, y);
        case WM_LBUTTONDBLCLK:
            return FORM_OnLButtonDoubleClick(s_Form, handle, Modifiers(), x, y);
        case WM_LBUTTONUP:
            s_FormMouse = FALSE;
            return FORM_OnLButtonUp(s_Form, handle, Modifiers(), x, y);
        case WM_MOUSEMOVE:
            return FORM_OnMouseMove(s_Form, handle, Modifiers(), x, y);
        case WM_MOUSEWHEEL:
        {
            FS_POINTF at = { (float)x, (float)y };
            return focus == page && FORM_OnMouseWheel(s_Form, handle, Modifiers(), &at, 0, wheel);
        }
    }
    return FALSE;
}

/* Brings the field with the keyboard into view */
static void ShowField()
{
    INT page = -1;
    FPDF_ANNOTATION annot = NULL;
    FS_RECTF box;
    if (!FORM_GetFocusedAnnot(s_Form, &page, &annot) || !annot)
        return;
    BOOL known = FPDFAnnot_GetRect(annot, &box);
    FPDFPage_CloseAnnot(annot);
    FPDF_PAGE handle = FormPageOf(page);
    RECT rc = PageRect(page), view = ViewRect();
    int x1, y1, x2, y2;
    if (!known || !handle ||
        !FPDF_PageToDevice(handle, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, s_Turn, box.left, box.top, &x1, &y1) ||
        !FPDF_PageToDevice(handle, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, s_Turn, box.right, box.bottom, &x2, &y2))
        return;
    INT x = s_X, y = s_Y, edge = s_Bar.S(24);
    if (min(y1, y2) < view.top + edge || max(y1, y2) > view.bottom - edge)
        y += min(y1, y2) - view.top - (view.bottom - view.top) / 3;
    if (min(x1, x2) < view.left || max(x1, x2) > view.right)
        x += min(x1, x2) - view.left - edge;
    if (x != s_X || y != s_Y)
        ScrollTo(x, y);
}

/* To the next field, also on another page */
static BOOL NextField(BOOL back)
{
    CLock lock(s_Lock);
    if (!s_Form || FPDF_GetFormType(s_Doc) == FORMTYPE_NONE)
        return FALSE;
    INT focus = FormFocusPage(), count = (INT)s_Pages.size(), start = focus >= 0 ? focus : CurrentPage();
    for (INT i = 0; i <= count; i++)
    {
        INT page = ((start + (back ? -i : i)) % count + count) % count;
        FPDF_PAGE handle = FormPageOf(page);
        if (i && focus >= 0)
        {
            FORM_ForceToKillFocus(s_Form);
            focus = -1;
        }
        if (handle && FORM_OnKeyDown(s_Form, handle, FWL_VKEY_Tab, back ? FWL_EVENTFLAG_ShiftKey : 0))
        {
            ShowField();
            return TRUE;
        }
    }
    return FALSE;
}

static void FormCopy(FPDF_PAGE handle)
{
    unsigned long size = FORM_GetSelectedText(s_Form, handle, NULL, 0);
    if (size <= sizeof(WCHAR))
        return;
    std::vector<WCHAR> text(size / sizeof(WCHAR) + 1);
    FORM_GetSelectedText(s_Form, handle, &text[0], size);
    ToClipboard(&text[0]);
}

static void FormPaste(FPDF_PAGE handle)
{
    if (!OpenClipboard(s_hwnd))
        return;
    HANDLE memory = GetClipboardData(CF_UNICODETEXT);
    LPCWSTR text = memory ? (LPCWSTR)GlobalLock(memory) : NULL;
    if (text)
    {
        std::wstring copy(text, wcsnlen(text, GlobalSize(memory) / sizeof(WCHAR)));
        GlobalUnlock(memory);
        FORM_ReplaceSelection(s_Form, handle, (FPDF_WIDESTRING)copy.c_str());
        FormChanged(NULL);
    }
    CloseClipboard();
}

/* TRUE: it was for the field with the keyboard. key is a letter with WM_CHAR, else a key */
static BOOL FormKey(UINT message, WPARAM key)
{
    CLock lock(s_Lock);
    INT page = FormFocusPage();
    FPDF_PAGE handle = page >= 0 ? FormPageOf(page) : NULL;
    if (!handle)
        return FALSE;
    if (message == WM_CHAR)
    {
        if ((key >= 32 && key != 127) || key == VK_RETURN || key == VK_BACK)
        {
            if (FORM_OnChar(s_Form, handle, (int)key, Modifiers()) && key != VK_RETURN)
                FormChanged(NULL);
        }
        return TRUE;
    }
    if (GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0)
    {
        switch (key)
        {
            case 'A': FORM_SelectAllText(s_Form, handle); return TRUE;
            case 'C':
            case VK_INSERT: FormCopy(handle); return TRUE;
            case 'V': FormPaste(handle); return TRUE;
            case 'X':
                FormCopy(handle);
                FORM_ReplaceSelection(s_Form, handle, (FPDF_WIDESTRING)L"");
                FormChanged(NULL);
                return TRUE;
            case 'Z': FORM_Undo(s_Form, handle); return TRUE;
            case 'Y': FORM_Redo(s_Form, handle); return TRUE;
            case VK_LEFT:
            case VK_RIGHT:
            case VK_HOME:
            case VK_END:
                break;
            default:
                return FALSE;
        }
    }
    switch (key)
    {
        case VK_ESCAPE:
            FORM_ForceToKillFocus(s_Form);
            return TRUE;
        case VK_INSERT:
            if (GetKeyState(VK_SHIFT) < 0)
                FormPaste(handle);
            return TRUE;
        case VK_DELETE:
            if (FORM_OnKeyDown(s_Form, handle, (int)key, Modifiers()))
                FormChanged(NULL);
            return TRUE;
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_HOME:
        case VK_END:
            FORM_OnKeyDown(s_Form, handle, (int)key, Modifiers());
            return TRUE;
        case VK_SPACE:      /* comes again as a letter */
            return TRUE;
    }
    return FALSE;
}

/***** links *****/

static FPDF_LINK LinkAt(POINT pt)
{
    INT page = PageAt(pt);
    double x, y;
    if (page < 0 || !ToPage(page, pt, x, y))
        return NULL;
    return FPDFLink_GetLinkAtPoint(s_Texts[page].first, x, y);
}

static void OpenAddress(LPCSTR address)
{
    if (StrCmpNIA(address, "http://", 7) && StrCmpNIA(address, "https://", 8) && StrCmpNIA(address, "mailto:", 7))
        return;
    WCHAR wide[2048];
    MultiByteToWideChar(CP_UTF8, 0, address, -1, wide, _countof(wide));
    wide[_countof(wide) - 1] = 0;
    if (Ask(MB_YESNO | MB_ICONQUESTION, Format(IDS_R_LINK, wide)) == IDYES)
        ShellExecuteW(s_hwnd, L"open", wide, NULL, NULL, SW_SHOWNORMAL);
}

static BOOL FollowLink(POINT pt)
{
    char address[2048] = "";
    INT page = -1;
    {
        CLock lock(s_Lock);
        FPDF_LINK link = LinkAt(pt);
        if (!link)
            return FALSE;
        FPDF_DEST dest = FPDFLink_GetDest(s_Doc, link);
        FPDF_ACTION action = FPDFLink_GetAction(link);
        if (!dest && action && FPDFAction_GetType(action) == PDFACTION_GOTO)
            dest = FPDFAction_GetDest(s_Doc, action);
        if (dest)
            page = FPDFDest_GetDestPageIndex(s_Doc, dest);
        else if (action && FPDFAction_GetType(action) == PDFACTION_URI)
            FPDFAction_GetURIPath(s_Doc, action, address, sizeof(address) - 1);
    }
    if (page >= 0)
    {
        GoToPage(page);
    }
    else
    {
        OpenAddress(address);
    }
    return TRUE;
}

/***** printing *****/

static void Print()
{
    if (s_Pages.empty())
        return;
    LeaveField();
    PRINTDLGW pd = { sizeof(pd) };
    pd.hwndOwner = s_hwnd;
    pd.Flags = PD_RETURNDC | PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE;
    pd.nMinPage = pd.nFromPage = 1;
    pd.nMaxPage = pd.nToPage = (WORD)min((size_t)0xFFFF, s_Pages.size());
    if (!PrintDlgW(&pd) || !pd.hDC)
    {
        if (CommDlgExtendedError())
            Ask(MB_OK | MB_ICONINFORMATION, Str(IDS_R_PRINTFAIL));
        return;
    }
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    INT first = pd.Flags & PD_PAGENUMS ? pd.nFromPage - 1 : 0, last = pd.Flags & PD_PAGENUMS ? pd.nToPage - 1 : (INT)s_Pages.size() - 1;
    INT w = GetDeviceCaps(pd.hDC, HORZRES), h = GetDeviceCaps(pd.hDC, VERTRES);
    INT dx = max(1, GetDeviceCaps(pd.hDC, LOGPIXELSX)), dy = max(1, GetDeviceCaps(pd.hDC, LOGPIXELSY));
    DOCINFOW di = { sizeof(di), PathFindFileNameW(s_Path.c_str()) };
    BOOL done = w > 0 && h > 0 && StartDocW(pd.hDC, &di) > 0;
    for (INT i = max(0, first); done && i <= last && i < (INT)s_Pages.size(); i++)
    {
        /* its real size, smaller if the paper is, turned if it lies the other way */
        double pw = s_Pages[i].w / 72 * dx, ph = s_Pages[i].h / 72 * dy;
        INT turn = (pw > ph) != (w > h) ? 1 : 0;
        if (turn)
        {
            pw = s_Pages[i].h / 72 * dx;
            ph = s_Pages[i].w / 72 * dy;
        }
        double f = min(1.0, min(w / pw, h / ph));
        INT cx = max(1, (INT)(pw * f)), cy = max(1, (INT)(ph * f));
        /* 300 dots an inch is plenty, more only costs memory */
        double less = min(1.0, 300.0 / max(dx, dy));
        INT bx = max(1, (INT)(cx * less)), by = max(1, (INT)(cy * less));
        HBITMAP hbm;
        {
            CLock lock(s_Lock);
            hbm = DrawPage(i, bx, by, turn, FPDF_PRINTING);
        }
        done = hbm && StartPage(pd.hDC) > 0;
        if (done)
        {
            DIBSECTION ds;
            GetObjectW(hbm, sizeof(ds), &ds);
            /* GetObject doesn't tell that the first line is the top one */
            BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), bx, -by, 1, 32, BI_RGB } };
            SetStretchBltMode(pd.hDC, HALFTONE);
            done = StretchDIBits(pd.hDC, (w - cx) / 2, (h - cy) / 2, cx, cy, 0, 0, bx, by, ds.dsBm.bmBits,
                                 &bmi, DIB_RGB_COLORS, SRCCOPY) != (INT)GDI_ERROR && EndPage(pd.hDC) > 0;
        }
        if (hbm)
            DeleteObject(hbm);
    }
    if (done)
        EndDoc(pd.hDC);
    else
        AbortDoc(pd.hDC);
    DeleteDC(pd.hDC);
    if (pd.hDevMode)
        GlobalFree(pd.hDevMode);
    if (pd.hDevNames)
        GlobalFree(pd.hDevNames);
    SetCursor(old);
    if (!done)
        Ask(MB_OK | MB_ICONWARNING, Str(IDS_R_PRINTFAIL));
}

/***** the bar *****/

static INT BarX(INT which)      /* 0: the page box, 1: the zoom text, 2: the search box */
{
    return s_Bar.S(which == 0 ? 146 : which == 1 ? 304 : 518);
}

static RECT ButtonRect(Button button)
{
    CCanvas &c = s_Bar;
    static const INT x[] = { 28, 104, 284, 366, 404, 442, 480, 0, 0, 66 };
    INT middle = c.S(CY_BAR) / 2, half = c.S(16), at = c.S(x[button]);
    if (button == B_UP || button == B_DOWN)
        at = max(BarX(2) + c.S(80), c.cx - c.S(button == B_UP ? 66 : 28));
    RECT rc = { at - half, middle - half, at + half, middle + half };
    return rc;
}

static Button HitTest(POINT pt)
{
    for (INT i = 0; i < B_COUNT; i++)
    {
        RECT rc = ButtonRect((Button)i);
        if (PtInRect(&rc, pt))
            return (Button)i;
    }
    return B_NONE;
}

static void DrawBar()
{
    CCanvas &c = s_Bar;
    static const Icon icons[] = { ICON_OPEN, ICON_PRINT, ICON_MINUS, ICON_PLUS, ICON_WIDTH, ICON_PAGE, ICON_TURN, ICON_UP, ICON_DOWN, ICON_SAVE };
    c.Clear();
    for (INT i = 0; i < B_COUNT; i++)
    {
        RECT rc = ButtonRect((Button)i);
        if (s_Hot == i || s_Down == i)
            c.Plate(rc, c.S(9), c.Words, c.Words, s_Down == i ? 60 : 30, 0, 0);
        BOOL on = (i == B_SAVE && s_Changed) || (i == B_WIDTH && s_Fit == FIT_WIDTH) || (i == B_PAGE && s_Fit == FIT_PAGE);
        BOOL off = s_Pages.empty() && i != B_OPEN;
        DrawIcon(c, icons[i], (rc.left + rc.right) / 2.0f, (rc.top + rc.bottom) / 2.0f, (float)c.S(9), off ? c.Sub : on ? c.Accent : c.Words);
    }
    INT middle = c.S(CY_BAR) / 2;
    for (INT i = 0; i < 2; i++)
    {
        INT x = i ? BarX(2) : BarX(0), w = i ? ButtonRect(B_UP).left - c.S(8) - x : c.S(48);
        RECT box = { x, middle - c.S(14), x + w, middle + c.S(14) };
        c.Plate(box, c.S(7), c.Field(), c.Field(), 256, c.Sub, 90);
    }
    if (!s_Pages.empty())
    {
        RECT rc = { BarX(0) + c.S(54), 0, ButtonRect(B_MINUS).left, c.cy };
        c.Text(c.Font, c.Words, Format(IDS_R_PAGES, std::to_wstring(s_Pages.size()).c_str()).c_str(), rc);
        SetRect(&rc, ButtonRect(B_MINUS).right, 0, ButtonRect(B_PLUS).left, c.cy);
        c.Text(c.Font, c.Words, (std::to_wstring((INT)(s_Zoom * 100 + 0.5)) + L"%").c_str(), rc, DT_CENTER);
    }
}

static void Press(Button button)
{
    switch (button)
    {
        case B_OPEN:  AskForFile(); break;
        case B_PRINT: Print(); break;
        case B_SAVE:  Save(FALSE); break;
        case B_MINUS: SetZoom(s_Zoom / 1.2, FIT_NONE); break;
        case B_PLUS:  SetZoom(s_Zoom * 1.2, FIT_NONE); break;
        case B_WIDTH: SetZoom(0, FIT_WIDTH); break;
        case B_PAGE:  SetZoom(0, FIT_PAGE); break;
        case B_TURN:
        {
            {
                CLock lock(s_PageLock);
                s_Turn = (s_Turn + 1) % 4;
            }
            Arrange();
            break;
        }
        case B_UP:    Find(FALSE); break;
        case B_DOWN:  Find(TRUE); break;
        default: break;
    }
    RedrawBar();
}

/***** the window *****/

static void Tint(HDC hdc, const RECT &rc, COLORREF cr, BYTE strength)
{
    HDC one = CreateCompatibleDC(hdc);
    HBITMAP hbm = CreateCompatibleBitmap(hdc, 1, 1);
    HGDIOBJ old = SelectObject(one, hbm);
    SetPixel(one, 0, 0, cr);
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, strength, 0 };
    GdiAlphaBlend(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, one, 0, 0, 1, 1, blend);
    SelectObject(one, old);
    DeleteObject(hbm);
    DeleteDC(one);
}

static void PaintView(HDC hdc, const RECT &view)
{
    HBRUSH brush = CreateSolidBrush(s_Bar.Face);
    FillRect(hdc, &view, brush);
    DeleteObject(brush);
    if (s_Pages.empty())
    {
        RECT rc = view;
        InflateRect(&rc, -s_Bar.S(30), 0);
        rc.top += (view.bottom - view.top) / 2 - s_Bar.S(30);
        HGDIOBJ old = SelectObject(hdc, s_Bar.Font);
        SetTextColor(hdc, s_Bar.Words);
        SetBkMode(hdc, TRANSPARENT);
        DrawTextW(hdc, (s_Text.empty() ? Str(IDS_R_EMPTY) : s_Text).c_str(), -1, &rc, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(hdc, old);
        return;
    }
    INT first = max(0, s_First), last = min((INT)s_Pages.size() - 1, s_Last);
    {
        CLock lock(s_PageLock);
        for (INT i = first; i <= last; i++)
        {
            RECT rc = PageRect(i);
            const CPage &page = s_Pages[i];
            if (page.hbm && page.Turn == s_Turn)
            {
                HDC from = CreateCompatibleDC(hdc);
                HGDIOBJ old = SelectObject(from, page.hbm);
                if (page.cx == rc.right - rc.left && page.cy == rc.bottom - rc.top)
                {
                    BitBlt(hdc, rc.left, rc.top, page.cx, page.cy, from, 0, 0, SRCCOPY);
                }
                else
                {
                    SetStretchBltMode(hdc, COLORONCOLOR);
                    StretchBlt(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, from, 0, 0, page.cx, page.cy, SRCCOPY);
                }
                SelectObject(from, old);
                DeleteDC(from);
            }
            else
            {
                FillRect(hdc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
            }
            /* white paper on a light look needs an edge */
            HBRUSH line = CreateSolidBrush(s_Bar.LineColor);
            InflateRect(&rc, 1, 1);
            FrameRect(hdc, &rc, line);
            DeleteObject(line);
        }
    }
    if (HasSelection())
    {
        CLock lock(s_Lock);
        for (INT i = first; i <= last; i++)
        {
            std::vector<RECT> rects = SelectionRects(i);
            for (size_t j = 0; j < rects.size(); j++)
                Tint(hdc, rects[j], RGB(70, 110, 255), 90);
        }
    }
}

static void Paint(HDC hdc)
{
    RECT view = ViewRect();
    if (view.right > 0 && view.bottom > view.top)
    {
        HDC memory = CreateCompatibleDC(hdc);
        HBITMAP hbm = CreateCompatibleBitmap(hdc, view.right, view.bottom);
        HGDIOBJ old = SelectObject(memory, hbm);
        PaintView(memory, view);
        BitBlt(hdc, view.left, view.top, view.right - view.left, view.bottom - view.top, memory, view.left, view.top, SRCCOPY);
        SelectObject(memory, old);
        DeleteObject(hbm);
        DeleteDC(memory);
    }
    if (s_Bar.hdc)
    {
        DrawBar();
        s_Bar.Show(hdc);
    }
}

static void Layout()
{
    RECT rc;
    GetClientRect(s_hwnd, &rc);
    if (rc.right <= 0)
        return;
    CCanvas &c = s_Bar;
    if (c.cx != rc.right || !c.hdc)
        c.Plain(rc.right, c.S(CY_BAR), c.Face);
    INT middle = c.S(CY_BAR) / 2, high = c.S(18);
    MoveWindow(s_hwndPage, BarX(0) + c.S(6), middle - high / 2, c.S(36), high, TRUE);
    MoveWindow(s_hwndFind, BarX(2) + c.S(8), middle - high / 2, max((LONG)1, ButtonRect(B_UP).left - c.S(24) - BarX(2)), high, TRUE);
    for (INT i = 0; i < B_COUNT; i++)
    {
        TOOLINFOW ti = { TTTOOLINFOW_V1_SIZE, 0, s_hwnd, (UINT_PTR)i };
        ti.rect = ButtonRect((Button)i);
        SendMessageW(s_hwndTip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti);
    }
    Arrange();
    RedrawBar();
}

static void ScrollBar(INT bar, WPARAM wParam)
{
    SCROLLINFO si = { sizeof(si), SIF_ALL };
    GetScrollInfo(s_hwnd, bar, &si);
    INT at = bar == SB_VERT ? s_Y : s_X, line = s_Bar.S(48);
    switch (LOWORD(wParam))
    {
        case SB_LINEUP:        at -= line; break;
        case SB_LINEDOWN:      at += line; break;
        case SB_PAGEUP:        at -= max(line, (INT)si.nPage - line); break;
        case SB_PAGEDOWN:      at += max(line, (INT)si.nPage - line); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: at = si.nTrackPos; break;
        case SB_TOP:           at = 0; break;
        case SB_BOTTOM:        at = si.nMax; break;
    }
    ScrollTo(bar == SB_VERT ? s_X : at, bar == SB_VERT ? at : s_Y);
}

static BOOL Key(WPARAM key)
{
    BOOL ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    RECT view = ViewRect();
    INT h = view.bottom - view.top, line = s_Bar.S(48);
    if (ctrl)
    {
        switch (key)
        {
            case 'O': AskForFile(); return TRUE;
            case 'P': Print(); return TRUE;
            case 'S': Save(shift); return TRUE;
            case 'C': Copy(); return TRUE;
            case 'A': SelectAll(); return TRUE;
            case 'F':
                SetFocus(s_hwndFind);
                SendMessageW(s_hwndFind, EM_SETSEL, 0, -1);
                return TRUE;
            case VK_ADD:
            case VK_OEM_PLUS:  Press(B_PLUS); return TRUE;
            case VK_SUBTRACT:
            case VK_OEM_MINUS: Press(B_MINUS); return TRUE;
            case '0':          SetZoom(1, FIT_NONE); return TRUE;
            case VK_HOME:      GoToPage(0); return TRUE;
            case VK_END:       GoToPage((INT)s_Pages.size() - 1); return TRUE;
        }
        return FALSE;
    }
    switch (key)
    {
        case VK_UP:     ScrollTo(s_X, s_Y - line); return TRUE;
        case VK_DOWN:   ScrollTo(s_X, s_Y + line); return TRUE;
        case VK_LEFT:   ScrollTo(s_X - line, s_Y); return TRUE;
        case VK_RIGHT:  ScrollTo(s_X + line, s_Y); return TRUE;
        case VK_PRIOR:  ScrollTo(s_X, s_Y - h + line); return TRUE;
        case VK_NEXT:   ScrollTo(s_X, s_Y + h - line); return TRUE;
        case VK_SPACE:  ScrollTo(s_X, s_Y + (shift ? line - h : h - line)); return TRUE;
        case VK_HOME:   GoToPage(0); return TRUE;
        case VK_END:    GoToPage((INT)s_Pages.size() - 1); return TRUE;
        case VK_F3:     Find(!shift); return TRUE;
        case VK_TAB:    return NextField(shift);
        case VK_ESCAPE:
            s_From.Page = s_To.Page = -1;
            InvalidateRect(s_hwnd, NULL, FALSE);
            return TRUE;
    }
    return FALSE;
}

static LRESULT CALLBACK BoxProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    if (message == WM_KEYDOWN && wParam == VK_RETURN)
    {
        if (id == ID_FIND)
        {
            Find(GetKeyState(VK_SHIFT) >= 0);
        }
        else
        {
            INT page = (INT)GetDlgItemInt(s_hwnd, ID_PAGE, NULL, FALSE);
            SetFocus(s_hwnd);
            GoToPage(page - 1);
        }
        return 0;
    }
    if (message == WM_KEYDOWN && (wParam == VK_ESCAPE || wParam == VK_TAB))
    {
        SetFocus(s_hwnd);
        return 0;
    }
    if (message == WM_KEYDOWN && (wParam == VK_F3 || wParam == VK_PRIOR || wParam == VK_NEXT) && Key(wParam))
        return 0;
    /* these would only beep */
    if (message == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == VK_TAB))
        return 0;
    if (message == WM_SETFOCUS || message == WM_KILLFOCUS)
    {
        RedrawBar();
        InvalidateRect(hwnd, NULL, TRUE);
    }
    if (message == WM_PAINT && id == ID_FIND && !GetWindowTextLengthW(hwnd) && GetFocus() != hwnd)
    {
        /* the box covers the bar, so the hint goes on top of it */
        LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        HDC hdc = GetDC(hwnd);
        HGDIOBJ old = SelectObject(hdc, s_Bar.Font);
        RECT rc;
        GetClientRect(hwnd, &rc);
        SetTextColor(hdc, s_Bar.Sub);
        SetBkMode(hdc, TRANSPARENT);
        DrawTextW(hdc, Str(IDS_R_FIND).c_str(), -1, &rc, DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(hdc, old);
        ReleaseDC(hwnd, hdc);
        return result;
    }
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, BoxProc, id);
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

static LRESULT CALLBACK ReaderProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    static HBRUSH s_Field;
    static INT s_Wheel;
    switch (message)
    {
        case WM_ERASEBKGND:
            return 1;

        case WM_SIZE:
            if (s_hwnd && wParam != SIZE_MINIMIZED)
                Layout();
            return 0;

        case WM_GETMINMAXINFO:
            ((MINMAXINFO *)lParam)->ptMinTrackSize.x = s_Bar.S(700);
            ((MINMAXINFO *)lParam)->ptMinTrackSize.y = s_Bar.S(300);
            return 0;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s_hwnd)
                Paint(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_CTLCOLOREDIT:
            if (!s_Field)
                s_Field = CreateSolidBrush(s_Bar.Field());
            SetTextColor((HDC)wParam, s_Bar.Words);
            SetBkColor((HDC)wParam, s_Bar.Field());
            return (LRESULT)s_Field;

        case WM_SYSCOLORCHANGE:
        case WM_THEMECHANGED:
        case WM_SETTINGCHANGE:
            s_Bar.ReadColors();
            s_Bar.Free();
            if (s_Field)
                DeleteObject(s_Field);
            s_Field = NULL;
            SendMessageW(s_hwndPage, WM_SETFONT, (WPARAM)s_Bar.Font, TRUE);
            SendMessageW(s_hwndFind, WM_SETFONT, (WPARAM)s_Bar.Font, TRUE);
            Layout();
            return 0;

        case WM_PAGE_READY:
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_VSCROLL:
            ScrollBar(SB_VERT, wParam);
            return 0;

        case WM_HSCROLL:
            ScrollBar(SB_HORZ, wParam);
            return 0;

        case WM_MOUSEWHEEL:
        {
            INT delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL)
            {
                s_Wheel += delta;
                if (abs(s_Wheel) >= WHEEL_DELTA)
                {
                    Press(s_Wheel > 0 ? B_PLUS : B_MINUS);
                    s_Wheel = 0;
                }
                return 0;
            }
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hwnd, &pt);
            if (FormMouse(WM_MOUSEWHEEL, pt, delta))
                return 0;
            ScrollTo(s_X, s_Y - MulDiv(delta, s_Bar.S(120), WHEEL_DELTA));
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && (HWND)wParam == hwnd)
            {
                POINT pt;
                LPCWSTR cursor = (LPCWSTR)IDC_ARROW;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                /* don't wait for a page that is being drawn just to pick a mouse pointer */
                if (PageAt(pt) >= 0 && TryEnterCriticalSection(&s_Lock))
                {
                    CSpot spot;
                    FPDF_PAGE handle;
                    double x, y;
                    INT field = FormPoint(PageAt(pt), pt, handle, x, y) ? FPDFPage_HasFormFieldAtPoint(s_Form, handle, x, y) : -1;
                    if (field == FPDF_FORMFIELD_TEXTFIELD)
                        cursor = (LPCWSTR)IDC_IBEAM;
                    else if (field >= 0)
                        cursor = (LPCWSTR)IDC_HAND;
                    else if (LinkAt(pt))
                        cursor = (LPCWSTR)IDC_HAND;
                    else if (CharAt(pt, spot, FALSE))
                        cursor = (LPCWSTR)IDC_IBEAM;
                    LeaveCriticalSection(&s_Lock);
                }
                SetCursor(LoadCursorW(NULL, cursor));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            if (s_Selecting)
            {
                RECT view = ViewRect();
                if (pt.y < view.top || pt.y > view.bottom)
                    ScrollTo(s_X, s_Y + (pt.y < view.top ? -s_Bar.S(24) : s_Bar.S(24)));
                CLock lock(s_Lock);
                CSpot spot;
                if (CharAt(pt, spot, TRUE) && !(spot == s_To))
                {
                    s_To = spot;
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                return 0;
            }
            if (s_FormMouse || (s_Form && PageAt(pt) >= 0))
                FormMouse(WM_MOUSEMOVE, pt);
            Button hot = HitTest(pt);
            if (hot != s_Hot)
            {
                s_Hot = hot;
                RedrawBar();
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            s_Hot = B_NONE;
            RedrawBar();
            return 0;

        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            SetFocus(hwnd);
            s_Down = HitTest(pt);
            if (s_Down != B_NONE)
            {
                SetCapture(hwnd);
                RedrawBar();
                return 0;
            }
            if (s_Pages.empty() || pt.y < ViewRect().top)
                return 0;
            if (FormMouse(message, pt))
            {
                SetCapture(hwnd);
                s_From.Page = s_To.Page = -1;
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (FollowLink(pt))
                return 0;
            CLock lock(s_Lock);
            CSpot spot;
            s_From.Page = s_To.Page = -1;
            if (CharAt(pt, spot, TRUE))
            {
                s_From = s_To = spot;
                if (message == WM_LBUTTONDBLCLK)
                {
                    /* the whole word */
                    FPDF_TEXTPAGE text = TextOf(spot.Page);
                    INT all = FPDFText_CountChars(text);
                    while (s_From.Char > 0 && IsCharAlphaNumericW((WCHAR)FPDFText_GetUnicode(text, s_From.Char - 1)))
                        s_From.Char--;
                    while (s_To.Char < all && IsCharAlphaNumericW((WCHAR)FPDFText_GetUnicode(text, s_To.Char)))
                        s_To.Char++;
                }
                else
                {
                    s_Selecting = TRUE;
                    SetCapture(hwnd);
                }
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_LBUTTONUP:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            Button down = s_Down;
            s_Down = B_NONE;
            if (s_FormMouse)
                FormMouse(WM_LBUTTONUP, pt);
            s_Selecting = FALSE;
            if (GetCapture() == hwnd)
                ReleaseCapture();
            if (down != B_NONE)
            {
                RedrawBar();
                if (HitTest(pt) == down)
                    Press(down);
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            s_Down = B_NONE;
            s_Selecting = s_FormMouse = FALSE;
            return 0;

        case WM_KEYDOWN:
            if (FormKey(message, wParam) || Key(wParam))
                return 0;
            break;

        case WM_CHAR:
            FormKey(message, wParam);
            return 0;

        case WM_TIMER:
        {
            CLock lock(s_Lock);
            std::map<INT, TimerCallback>::iterator timer = s_Timers.find((INT)wParam);
            if (timer != s_Timers.end())
                timer->second((int)wParam);
            return 0;
        }

        case WM_FORM_ACTION:
            switch (wParam)
            {
                case FORM_CHANGED:  RedrawBar(); break;
                case FORM_PRINT:    Print(); break;
                case FORM_NEXT:     GoToPage(CurrentPage() + 1); break;
                case FORM_PREVIOUS: GoToPage(CurrentPage() - 1); break;
                case FORM_FIRST:    GoToPage(0); break;
                case FORM_LAST:     GoToPage((INT)s_Pages.size() - 1); break;
                case FORM_SAVE:     Save(TRUE); break;
                case FORM_ADDRESS:
                    OpenAddress((LPCSTR)lParam);
                    LocalFree((HLOCAL)lParam);
                    break;
            }
            return 0;

        case WM_CLOSE:
            if (!MayLeave())
                return 0;
            break;

        case WM_QUERYENDSESSION:
            return MayLeave();

        case WM_COMMAND:
            if (LOWORD(wParam) == ID_FIND && HIWORD(wParam) == EN_CHANGE)
                RedrawBar();
            return 0;

        case WM_DROPFILES:
        {
            WCHAR path[MAX_PATH * 4];
            if (DragQueryFileW((HDROP)wParam, 0, path, _countof(path)))
                OpenFile(path);
            DragFinish((HDROP)wParam);
            return 0;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void MakeChildren()
{
    s_hwndPage = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_CENTER | ES_NUMBER | ES_AUTOHSCROLL, 0, 0, 0, 0,
                                 s_hwnd, (HMENU)ID_PAGE, g_hInstance, NULL);
    s_hwndFind = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0,
                                 s_hwnd, (HMENU)ID_FIND, g_hInstance, NULL);
    SendMessageW(s_hwndPage, WM_SETFONT, (WPARAM)s_Bar.Font, 0);
    SendMessageW(s_hwndFind, WM_SETFONT, (WPARAM)s_Bar.Font, 0);
    SendMessageW(s_hwndFind, EM_LIMITTEXT, 120, 0);
    SetWindowSubclass(s_hwndPage, BoxProc, ID_PAGE, 0);
    SetWindowSubclass(s_hwndFind, BoxProc, ID_FIND, 0);
    s_hwndTip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                0, 0, 0, 0, s_hwnd, NULL, g_hInstance, NULL);
    for (INT i = 0; i < B_COUNT; i++)
    {
        std::wstring text = Str(IDS_R_TIP + i);
        TOOLINFOW ti = { TTTOOLINFOW_V1_SIZE, TTF_SUBCLASS, s_hwnd, (UINT_PTR)i };
        ti.lpszText = &text[0];
        SendMessageW(s_hwndTip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int show)
{
    g_hInstance = hInstance;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);
    InitializeCriticalSection(&s_Lock);
    InitializeCriticalSection(&s_PageLock);
    s_Work = CreateEventW(NULL, FALSE, FALSE, NULL);
    FPDF_LIBRARY_CONFIG config = { 2 };
    FPDF_InitLibraryWithConfig(&config);
    s_Bar.ReadColors();

    WNDCLASSEXW wc = { sizeof(wc), CS_DBLCLKS };
    wc.lpfnWndProc = ReaderProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_READER));
    wc.lpszClassName = READER_CLASS;
    RegisterClassExW(&wc);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    INT cx = min((INT)(work.right - work.left), s_Bar.S(940)), cy = (work.bottom - work.top) * 19 / 20;
    HWND hwnd = CreateWindowExW(WS_EX_ACCEPTFILES, READER_CLASS, Str(IDS_READER).c_str(),
                                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VSCROLL,
                                work.left + (work.right - work.left - cx) / 2, work.top + (work.bottom - work.top - cy) / 2,
                                cx, cy, NULL, NULL, hInstance, NULL);
    if (!hwnd)
        return 1;
    s_hwnd = hwnd;
    MakeChildren();
    HANDLE hThread = CreateThread(NULL, 8 * 1024 * 1024, DrawThread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    Layout();
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    if (argv && argc > 1)
        OpenFile(argv[1]);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    s_Quit = TRUE;
    SetEvent(s_Work);
    if (hThread)
        WaitForSingleObject(hThread, 5000);
    ExitProcess(0);
}
