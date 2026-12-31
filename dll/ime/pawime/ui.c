/*
 * PROJECT:     PawOS typing helper (IME)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The list of candidates, and the typed text for programs that don't show it themselves
 *
 * Nothing here ever gets the keyboard: all windows are shown without being activated.
 */

#include "pawime.h"
#include <pawui.h>

#define LIST_CLASS L"PawImeList"
#define TEXT_CLASS L"PawImeText"

#define WM_APP_MOVE (WM_APP + 1) /* the program has its characters now, so its caret moved */

typedef struct _UI
{
    HWND hUI, hList, hText;
    PAWUI Look;
    BOOL Loaded;
    HFONT Font, TextFont;   /* candidates, composition */
    LANGID FontLanguage;
    BOOL ShowText, ShowList;

    /* the page that the list shows */
    struct { WCHAR Text[ENGINE_MAX_TEXT], Note[ENGINE_MAX_TEXT]; } Rows[PAGE_SIZE];
    int cRows, Selected, First, Pages, Page;
    int RowHeight, NumberWidth, TextWidth, Hot;
} UI;

/* Han characters look different from country to country */
static const WCHAR *FaceName(LANGID Language)
{
    switch (PRIMARYLANGID(Language))
    {
        case LANG_JAPANESE: return L"Noto Sans CJK JP";
        case LANG_KOREAN:   return L"Noto Sans CJK KR";
    }
    if (SUBLANGID(Language) == SUBLANG_CHINESE_SIMPLIFIED || SUBLANGID(Language) == SUBLANG_CHINESE_SINGAPORE)
        return L"Noto Sans CJK SC";
    return L"Noto Sans CJK TC";
}

static void Look_Load(UI *Ui)
{
    LOGFONTW lf;

    if (Ui->Loaded && Ui->FontLanguage == CurrentLanguage())
        return;
    PawUi_Load(&Ui->Look, Ui->hUI);
    Ui->Loaded = TRUE;
    Ui->FontLanguage = CurrentLanguage();
    if (Ui->Font)
        DeleteObject(Ui->Font);
    GetObjectW(Ui->Look.Font, sizeof(lf), &lf);
    lf.lfHeight = MulDiv(lf.lfHeight, 4, 3);
    lf.lfCharSet = DEFAULT_CHARSET;
    StringCchCopyW(lf.lfFaceName, _countof(lf.lfFaceName), FaceName(Ui->FontLanguage));
    Ui->Font = CreateFontIndirectW(&lf);
}

/* Where the text is that is being typed, on the screen */
static void FindCaret(HIMC hIMC, INPUTCONTEXT *pIC, POINT *pt, int *Height)
{
    IMECHARPOSITION Pos = { sizeof(Pos) };
    GUITHREADINFO Info = { sizeof(Info) };
    HWND hWnd = pIC->hWnd;

    *Height = 0;
    if (ImmRequestMessageW(hIMC, IMR_QUERYCHARPOSITION, (LPARAM)&Pos) && Pos.cLineHeight && Pos.cLineHeight < 1000)
    {
        *pt = Pos.pt;
        *Height = Pos.cLineHeight;
        return;
    }
    if (pIC->cfCandForm[0].dwIndex == 0 && pIC->cfCandForm[0].dwStyle != CFS_DEFAULT)
    {
        *pt = pIC->cfCandForm[0].ptCurrentPos;
        if (pIC->cfCandForm[0].dwStyle == CFS_EXCLUDE)
        {
            pt->x = max(pt->x, pIC->cfCandForm[0].rcArea.left);
            pt->y = pIC->cfCandForm[0].rcArea.top;
            *Height = pIC->cfCandForm[0].rcArea.bottom - pIC->cfCandForm[0].rcArea.top;
        }
        ClientToScreen(hWnd, pt);
        return;
    }
    if (GetGUIThreadInfo(GetCurrentThreadId(), &Info) && Info.hwndCaret)
    {
        pt->x = Info.rcCaret.left;
        pt->y = Info.rcCaret.top;
        *Height = Info.rcCaret.bottom - Info.rcCaret.top;
        ClientToScreen(Info.hwndCaret, pt);
        return;
    }
    *pt = pIC->cfCompForm.ptCurrentPos;
    *Height = (pIC->fdwInit & INIT_LOGFONT) ? abs(pIC->lfFont.W.lfHeight) * 5 / 4 : 20;
    ClientToScreen(hWnd, pt);
}

static HIMC GetContext(const UI *Ui)
{
    return (HIMC)GetWindowLongPtrW(Ui->hUI, IMMGWLP_IMC);
}

/* ---- The list ------------------------------------------------------------------------------ */

static void List_Read(UI *Ui, INPUTCONTEXT *pIC)
{
    DWORD cb = ImmGetIMCCSize(pIC->hCandInfo), i;
    CANDIDATEINFO *Info;
    CANDIDATELIST *List;
    const WCHAR *Text;

    Ui->cRows = 0;
    if (cb < sizeof(*Info) || !(Info = ImmLockIMCC(pIC->hCandInfo)))
        return;
    if (Info->dwCount && Info->dwOffset[0] + sizeof(*List) <= cb)
    {
        List = (CANDIDATELIST *)((BYTE *)Info + Info->dwOffset[0]);
        Ui->First = List->dwPageStart;
        Ui->Selected = List->dwSelection - List->dwPageStart;
        Ui->Pages = (List->dwCount + PAGE_SIZE - 1) / PAGE_SIZE;
        Ui->Page = List->dwPageStart / PAGE_SIZE + 1;
        for (i = List->dwPageStart; i < List->dwCount && Ui->cRows < PAGE_SIZE; i++)
        {
            Text = (const WCHAR *)((BYTE *)List + List->dwOffset[i]);
            StringCchCopyW(Ui->Rows[Ui->cRows].Text, ENGINE_MAX_TEXT, Text);
            StringCchCopyW(Ui->Rows[Ui->cRows].Note, ENGINE_MAX_TEXT, Text + lstrlenW(Text) + 1);
            Ui->cRows++;
        }
    }
    ImmUnlockIMCC(pIC->hCandInfo);
}

static void List_Update(UI *Ui)
{
    HIMC hIMC = GetContext(Ui);
    INPUTCONTEXT *pIC;
    MONITORINFO Monitor = { sizeof(Monitor) };
    POINT pt;
    SIZE Size;
    HDC hdc;
    HFONT hOld;
    int i, Height, cx, cy, Note = 0, Pad;

    if (!Ui->ShowList || !hIMC || !(pIC = ImmLockIMC(hIMC)))
    {
        if (Ui->hList)
            ShowWindow(Ui->hList, SW_HIDE);
        return;
    }
    List_Read(Ui, pIC);
    FindCaret(hIMC, pIC, &pt, &Height);
    ImmUnlockIMC(hIMC);
    if (!Ui->cRows)
    {
        if (Ui->hList)
            ShowWindow(Ui->hList, SW_HIDE);
        return;
    }
    Look_Load(Ui);
    if (!Ui->hList)
    {
        Ui->hList = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, LIST_CLASS, NULL, WS_POPUP,
                                    0, 0, 0, 0, Ui->hUI, NULL, g_hInst, Ui);
        if (!Ui->hList)
            return;
    }

    Pad = PawUi_Scale(&Ui->Look, 6);
    hdc = GetDC(Ui->hList);
    hOld = SelectObject(hdc, Ui->Font);
    GetTextExtentPoint32W(hdc, L"9", 1, &Size);
    Ui->NumberWidth = Size.cx + 2 * Pad;
    Ui->TextWidth = PawUi_Scale(&Ui->Look, 48);
    Ui->RowHeight = Size.cy + Pad;
    for (i = 0; i < Ui->cRows; i++)
    {
        GetTextExtentPoint32W(hdc, Ui->Rows[i].Text, lstrlenW(Ui->Rows[i].Text), &Size);
        Ui->TextWidth = max(Ui->TextWidth, Size.cx);
        Ui->RowHeight = max(Ui->RowHeight, Size.cy + Pad);
    }
    SelectObject(hdc, Ui->Look.Font);
    for (i = 0; i < Ui->cRows; i++)
    {
        GetTextExtentPoint32W(hdc, Ui->Rows[i].Note, lstrlenW(Ui->Rows[i].Note), &Size);
        if (Ui->Rows[i].Note[0])
            Note = max(Note, Size.cx + 2 * Pad);
    }
    SelectObject(hdc, hOld);
    ReleaseDC(Ui->hList, hdc);

    cx = Pad + Ui->NumberWidth + Ui->TextWidth + Note + 2 * Pad;
    cy = Ui->cRows * Ui->RowHeight + 2 * Pad + (Ui->Pages > 1 ? PawUi_Scale(&Ui->Look, 18) : 0);
    pt.x -= Pad + Ui->NumberWidth; /* so that the texts stand under what was typed */

    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &Monitor);
    if (pt.y + Height + 2 + cy > Monitor.rcWork.bottom)
        pt.y -= cy + 2;
    else
        pt.y += Height + 2;
    pt.x = max(min(pt.x, Monitor.rcWork.right - cx), Monitor.rcWork.left);
    pt.y = max(min(pt.y, Monitor.rcWork.bottom - cy), Monitor.rcWork.top);
    SetWindowPos(Ui->hList, HWND_TOPMOST, pt.x, pt.y, cx, cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(Ui->hList, NULL, FALSE);
    UpdateWindow(Ui->hList);
}

static void List_Paint(UI *Ui, HWND hWnd)
{
    PAINTSTRUCT ps;
    RECT rc, Row, Cell;
    HDC hdc = BeginPaint(hWnd, &ps), hdcMem;
    HBITMAP hbm;
    HGDIOBJ hOld;
    WCHAR Text[32];
    PAWUI *Look = &Ui->Look;
    int i, Pad = PawUi_Scale(Look, 6);

    GetClientRect(hWnd, &rc);
    hdcMem = CreateCompatibleDC(hdc);
    hbm = CreateCompatibleBitmap(hdc, max(rc.right, 1), max(rc.bottom, 1));
    hOld = SelectObject(hdcMem, hbm);
    FillRect(hdcMem, &rc, Look->PageBrush);

    for (i = 0; i < Ui->cRows; i++)
    {
        COLORREF Color = Look->Text, Dim = Look->Dim;

        SetRect(&Row, Pad / 2 + 1, Pad + i * Ui->RowHeight, rc.right - Pad / 2 - 1, Pad + (i + 1) * Ui->RowHeight);
        if (i == Ui->Selected)
        {
            PawUi_RoundRect(hdcMem, &Row, PawUi_Scale(Look, 4), Look->Pick, Look->Pick, 256, Look->Pick, 0);
            Color = Dim = Look->PickText;
        }
        StringCchPrintfW(Text, _countof(Text), L"%d", i + 1);
        SetRect(&Cell, Pad, Row.top, Pad + Ui->NumberWidth, Row.bottom);
        PawUi_Text(Look, hdcMem, Look->Font, Dim, Text, &Cell, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        Cell.left = Cell.right;
        Cell.right = Cell.left + Ui->TextWidth + Pad;
        PawUi_Text(Look, hdcMem, Ui->Font, Color, Ui->Rows[i].Text, &Cell,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        Cell.left = Cell.right + Pad;
        Cell.right = Row.right;
        if (Ui->Rows[i].Note[0])
            PawUi_Text(Look, hdcMem, Look->Font, Dim, Ui->Rows[i].Note, &Cell,
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    if (Ui->Pages > 1)
    {
        StringCchPrintfW(Text, _countof(Text), L"%d / %d", Ui->Page, Ui->Pages);
        SetRect(&Cell, Pad, Pad + Ui->cRows * Ui->RowHeight, rc.right - 2 * Pad, rc.bottom - Pad / 2);
        PawUi_Text(Look, hdcMem, Look->Small, Look->Dim, Text, &Cell, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(hdcMem, GetStockObject(NULL_BRUSH));
    {
        HPEN hPen = CreatePen(PS_SOLID, 1, Look->Line);
        HGDIOBJ hOldPen = SelectObject(hdcMem, hPen);
        Rectangle(hdcMem, 0, 0, rc.right, rc.bottom);
        SelectObject(hdcMem, hOldPen);
        DeleteObject(hPen);
    }
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
    SelectObject(hdcMem, hOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    EndPaint(hWnd, &ps);
}

static LRESULT CALLBACK List_Proc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    UI *Ui = (UI *)GetWindowLongPtrW(hWnd, 0);

    switch (Message)
    {
        case WM_NCCREATE:
            SetWindowLongPtrW(hWnd, 0, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams);
            break;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT:
            if (!Ui)
                break;
            List_Paint(Ui, hWnd);
            return 0;
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
            return TRUE;
        case WM_LBUTTONDOWN:
        {
            int i;
            if (!Ui || !Ui->RowHeight)
                break;
            i = ((short)HIWORD(lParam) - PawUi_Scale(&Ui->Look, 6)) / Ui->RowHeight;
            if (i >= 0 && i < Ui->cRows)
                ImmNotifyIME(GetContext(Ui), NI_SELECTCANDIDATESTR, 0, Ui->First + i);
            return 0;
        }
        case WM_MOUSEWHEEL:
        {
            int Page = Ui ? Ui->Page - 1 + ((short)HIWORD(wParam) < 0 ? 1 : -1) : -1;
            if (Page >= 0 && Page < Ui->Pages)
                ImmNotifyIME(GetContext(Ui), NI_SETCANDIDATE_PAGESTART, 0, Page * PAGE_SIZE);
            return 0;
        }
    }
    return DefWindowProcW(hWnd, Message, wParam, lParam);
}

/* ---- The typed text, on top of the program's own ------------------------------------------- */

static void Text_Update(UI *Ui)
{
    HIMC hIMC = GetContext(Ui);
    INPUTCONTEXT *pIC;
    WCHAR Text[ENGINE_MAX_INPUT * 4];
    LOGFONTW lf;
    POINT pt;
    SIZE Size;
    HDC hdc;
    HGDIOBJ hOld;
    int Height;
    LONG cch;

    cch = Ui->ShowText && hIMC ? ImmGetCompositionStringW(hIMC, GCS_COMPSTR, Text, sizeof(Text)) : 0;
    cch = cch > 0 ? cch / (LONG)sizeof(WCHAR) : 0;
    if (!cch || !(pIC = ImmLockIMC(hIMC)))
    {
        if (Ui->hText)
            ShowWindow(Ui->hText, SW_HIDE);
        return;
    }
    Look_Load(Ui);
    FindCaret(hIMC, pIC, &pt, &Height);
    /* In the letters of the program, so it looks as if it stood there already */
    if ((pIC->fdwInit & INIT_LOGFONT) && pIC->lfFont.W.lfHeight)
        lf = pIC->lfFont.W;
    else
    {
        HFONT hFont = (HFONT)SendMessageW(pIC->hWnd, WM_GETFONT, 0, 0);
        if (!hFont || !GetObjectW(hFont, sizeof(lf), &lf))
            GetObjectW(Ui->Look.Font, sizeof(lf), &lf);
    }
    ImmUnlockIMC(hIMC);

    if (!Ui->hText)
    {
        Ui->hText = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, TEXT_CLASS, NULL, WS_POPUP,
                                    0, 0, 0, 0, Ui->hUI, NULL, g_hInst, Ui);
        if (!Ui->hText)
            return;
    }
    if (Ui->TextFont)
        DeleteObject(Ui->TextFont);
    Ui->TextFont = CreateFontIndirectW(&lf);
    hdc = GetDC(Ui->hText);
    hOld = SelectObject(hdc, Ui->TextFont);
    GetTextExtentPoint32W(hdc, Text, cch, &Size);
    SelectObject(hdc, hOld);
    ReleaseDC(Ui->hText, hdc);
    SetWindowPos(Ui->hText, HWND_TOPMOST, pt.x, pt.y, Size.cx + 2, max(Size.cy, Height), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(Ui->hText, NULL, TRUE);
    UpdateWindow(Ui->hText);
}

static void Text_Paint(UI *Ui, HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hWnd, &ps);
    HIMC hIMC = GetContext(Ui);
    WCHAR Text[ENGINE_MAX_INPUT * 4];
    BYTE Attr[ENGINE_MAX_INPUT * 4];
    HGDIOBJ hOld, hOldPen;
    HPEN hPen;
    RECT rc, Part;
    SIZE Size;
    int cch, cAttr, i, j, x = 0, Caret;

    GetClientRect(hWnd, &rc);
    FillRect(hdc, &rc, Ui->Look.PageBrush);
    cch = max(ImmGetCompositionStringW(hIMC, GCS_COMPSTR, Text, sizeof(Text)), 0) / (int)sizeof(WCHAR);
    cAttr = max(ImmGetCompositionStringW(hIMC, GCS_COMPATTR, Attr, sizeof(Attr)), 0);
    Caret = ImmGetCompositionStringW(hIMC, GCS_CURSORPOS, NULL, 0);
    hOld = SelectObject(hdc, Ui->TextFont);
    hPen = CreatePen(PS_SOLID, 1, Ui->Look.Text);
    hOldPen = SelectObject(hdc, hPen);
    SetBkMode(hdc, TRANSPARENT);
    for (i = 0; i < cch; i = j)
    {
        BOOL Target = i < cAttr && Attr[i] == ATTR_TARGET_CONVERTED;
        for (j = i + 1; j < cch && (j < cAttr ? Attr[j] : 0) == (i < cAttr ? Attr[i] : 0); j++);
        GetTextExtentPoint32W(hdc, Text + i, j - i, &Size);
        SetRect(&Part, x, 0, x + Size.cx, rc.bottom);
        if (Target)
        {
            HBRUSH hBrush = CreateSolidBrush(Ui->Look.Pick);
            FillRect(hdc, &Part, hBrush);
            DeleteObject(hBrush);
        }
        SetTextColor(hdc, Target ? Ui->Look.PickText : Ui->Look.Text);
        TextOutW(hdc, x, 0, Text + i, j - i);
        MoveToEx(hdc, x + 1, rc.bottom - 1, NULL);
        LineTo(hdc, Part.right - 1, rc.bottom - 1);
        x = Part.right;
    }
    if (Caret >= 0 && Caret <= cch && !(cAttr && Attr[0] >= ATTR_TARGET_CONVERTED && Attr[0] <= ATTR_CONVERTED))
    {
        GetTextExtentPoint32W(hdc, Text, Caret, &Size);
        MoveToEx(hdc, Size.cx, 1, NULL);
        LineTo(hdc, Size.cx, rc.bottom - 2);
    }
    SelectObject(hdc, hOldPen);
    SelectObject(hdc, hOld);
    DeleteObject(hPen);
    EndPaint(hWnd, &ps);
}

static LRESULT CALLBACK Text_Proc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    UI *Ui = (UI *)GetWindowLongPtrW(hWnd, 0);

    switch (Message)
    {
        case WM_NCCREATE:
            SetWindowLongPtrW(hWnd, 0, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams);
            break;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT:
            if (!Ui)
                break;
            Text_Paint(Ui, hWnd);
            return 0;
    }
    return DefWindowProcW(hWnd, Message, wParam, lParam);
}

/* ---- The window that user32 makes for every thread with this keyboard ---------------------- */

static LRESULT CALLBACK UI_Proc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    UI *Ui = (UI *)GetWindowLongPtrW(hWnd, IMMGWLP_PRIVATE);

    if (Message == WM_CREATE)
    {
        Ui = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Ui));
        if (!Ui)
            return -1;
        Ui->hUI = hWnd;
        SetWindowLongPtrW(hWnd, IMMGWLP_PRIVATE, (LONG_PTR)Ui);
        return 0;
    }
    if (!Ui)
        return DefWindowProcW(hWnd, Message, wParam, lParam);

    switch (Message)
    {
        case WM_DESTROY:
            SetWindowLongPtrW(hWnd, IMMGWLP_PRIVATE, 0);
            if (Ui->hList)
                DestroyWindow(Ui->hList);
            if (Ui->hText)
                DestroyWindow(Ui->hText);
            if (Ui->Font)
                DeleteObject(Ui->Font);
            if (Ui->TextFont)
                DeleteObject(Ui->TextFont);
            if (Ui->Loaded)
                PawUi_Free(&Ui->Look);
            HeapFree(GetProcessHeap(), 0, Ui);
            return 0;

        case WM_IME_STARTCOMPOSITION:
            Ui->ShowText = TRUE;
            return 0;
        case WM_IME_COMPOSITION:
            /* A program that shows the text itself doesn't pass this on */
            Ui->ShowText = TRUE;
            if (lParam & GCS_RESULTSTR)
                PostMessageW(hWnd, WM_APP_MOVE, 0, 0); /* behind the WM_CHARs that wait already */
            else
                Text_Update(Ui);
            return 0;
        case WM_APP_MOVE:
            Text_Update(Ui);
            List_Update(Ui);
            return 0;
        case WM_IME_ENDCOMPOSITION:
            Ui->ShowText = FALSE;
            Text_Update(Ui);
            return 0;

        case WM_IME_NOTIFY:
            switch (wParam)
            {
                case IMN_OPENCANDIDATE:
                case IMN_CHANGECANDIDATE:
                    Ui->ShowList = TRUE;
                    List_Update(Ui);
                    break;
                case IMN_CLOSECANDIDATE:
                    Ui->ShowList = FALSE;
                    List_Update(Ui);
                    break;
                case IMN_SETCANDIDATEPOS:
                case IMN_SETCOMPOSITIONWINDOW:
                    if (Ui->ShowList)
                        List_Update(Ui);
                    if (Ui->ShowText)
                        Text_Update(Ui);
                    break;
            }
            return 0;

        case WM_IME_SETCONTEXT:
            if (!wParam)
            {
                /* somebody else's turn: nothing of ours stays on the screen */
                if (Ui->hList)
                    ShowWindow(Ui->hList, SW_HIDE);
                if (Ui->hText)
                    ShowWindow(Ui->hText, SW_HIDE);
            }
            else
            {
                List_Update(Ui);
                Text_Update(Ui);
            }
            return 0;

        case WM_IME_SELECT:
            Ui->ShowList = Ui->ShowText = FALSE;
            List_Update(Ui);
            Text_Update(Ui);
            return 0;

        case WM_IME_CONTROL:
        case WM_IME_COMPOSITIONFULL:
            return wParam == IMC_GETCANDIDATEPOS || wParam == IMC_GETCOMPOSITIONWINDOW; /* not known */

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            if (Ui->Loaded)
                PawUi_Free(&Ui->Look);
            ZeroMemory(&Ui->Look, sizeof(Ui->Look));
            Ui->Loaded = FALSE;
            break;
    }
    return DefWindowProcW(hWnd, Message, wParam, lParam);
}

static BOOL Register(const WCHAR *Class, WNDPROC Proc, UINT Style, int cbExtra)
{
    WNDCLASSEXW wc = { sizeof(wc) };

    wc.style = Style;
    wc.lpfnWndProc = Proc;
    wc.cbWndExtra = cbExtra;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = Class;
    return RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

BOOL UI_Register(void)
{
    return Register(UI_CLASS, UI_Proc, CS_IME, 2 * sizeof(LONG_PTR)) &&
           Register(LIST_CLASS, List_Proc, CS_IME | CS_DROPSHADOW | CS_SAVEBITS, sizeof(LONG_PTR)) &&
           Register(TEXT_CLASS, Text_Proc, CS_IME, sizeof(LONG_PTR));
}

void UI_Unregister(void)
{
    UnregisterClassW(UI_CLASS, g_hInst);
    UnregisterClassW(LIST_CLASS, g_hInst);
    UnregisterClassW(TEXT_CLASS, g_hInst);
}
