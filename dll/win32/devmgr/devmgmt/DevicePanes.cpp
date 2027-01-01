/*
 * PROJECT:     PawOS Device Manager
 * LICENSE:     GPL - See COPYING in the top level directory
 * PURPOSE:     "Everything is working" above the devices, and the details of the chosen one beside them
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include "devmgmt.h"
#include "DevicePanes.h"
#include "../properties/properties.h"

#define PANE_CLASS      L"PawDevicePane"
#define ICON_SECURITY   194     // the shield, IDI_SHELL_SECURITY in shell32

static const UINT ButtonIds[] = { IDM_UPDATE_DRV, IDM_DISABLE_DRV, IDM_PROPERTIES };

static CAtlStringW
Text(_In_ UINT Id)
{
    CAtlStringW String;
    String.LoadStringW(g_hThisInstance, Id);
    return String;
}

CDevicePanes::CDevicePanes() :
    m_hMainWnd(NULL),
    m_hTop(NULL),
    m_hSide(NULL),
    m_hTopIcon(NULL),
    m_hIcon(NULL),
    m_Loading(true),
    m_LoadingText(IDS_PAW_LOOKING),
    m_Rows(0)
{
    ZeroMemory(&m_Ui, sizeof(m_Ui));
    ZeroMemory(&m_Summary, sizeof(m_Summary));
    ZeroMemory(m_hButton, sizeof(m_hButton));
}

CDevicePanes::~CDevicePanes()
{
    if (m_hTopIcon)
        DestroyIcon(m_hTopIcon);
    if (m_hIcon)
        DestroyIcon(m_hIcon);
    PawUi_Free(&m_Ui);
}

bool
CDevicePanes::Create(_In_ HWND hMainWnd)
{
    WNDCLASSEXW wc = { sizeof(wc) };

    m_hMainWnd = hMainWnd;
    LoadLook();

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_hThisInstance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = PANE_CLASS;
    RegisterClassExW(&wc);

    m_hTop = CreateWindowExW(0, PANE_CLASS, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                             0, 0, 0, 0, hMainWnd, NULL, g_hThisInstance, this);
    m_hSide = CreateWindowExW(0, PANE_CLASS, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                              0, 0, 0, 0, hMainWnd, NULL, g_hThisInstance, this);
    if (!m_hTop || !m_hSide)
        return false;

    for (int i = 0; i < (int)_countof(m_hButton); i++)
    {
        m_hButton[i] = CreateWindowExW(0, WC_BUTTONW, NULL, WS_CHILD | WS_TABSTOP | BS_OWNERDRAW,
                                       0, 0, 0, 0, m_hSide, (HMENU)(UINT_PTR)ButtonIds[i], g_hThisInstance, NULL);
    }
    return true;
}

void
CDevicePanes::LoadLook()
{
    PawUi_Load(&m_Ui, m_hMainWnd);
    if (m_hTop)
        InvalidateRect(m_hTop, NULL, FALSE);
    if (m_hSide)
        RedrawWindow(m_hSide, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

int
CDevicePanes::TopHeight()
{
    return PawUi_Scale(&m_Ui, 68);
}

int
CDevicePanes::SideWidth(_In_ int Room)
{
    int Width = PawUi_Scale(&m_Ui, 300);

    // The devices come first when there isn't room for both
    return (Room < Width * 2) ? 0 : Width;
}

void
CDevicePanes::Move(_In_ int y, _In_ int cx, _In_ int cy)
{
    int Top = TopHeight(), Side = SideWidth(cx);

    MoveWindow(m_hTop, 0, y, cx, Top, TRUE);
    MoveWindow(m_hSide, cx - Side, y + Top, Side, max(cy - Top, 0), TRUE);
    PlaceButtons();
}

void
CDevicePanes::PlaceButtons()
{
    RECT Client;
    int Edge = PawUi_Scale(&m_Ui, 16), Height = PawUi_Scale(&m_Ui, 32), Gap = PawUi_Scale(&m_Ui, 8);

    GetClientRect(m_hSide, &Client);
    int y = Client.bottom - Edge - Height, Half = (Client.right - 2 * Edge - Gap) / 2;

    // The main one is as wide as the two below it
    MoveWindow(m_hButton[0], Edge, y - Gap - Height, Client.right - 2 * Edge, Height, TRUE);
    if (GetWindowLongPtrW(m_hButton[1], GWL_STYLE) & WS_VISIBLE)
    {
        MoveWindow(m_hButton[1], Edge, y, Half, Height, TRUE);
        MoveWindow(m_hButton[2], Client.right - Edge - Half, y, Half, Height, TRUE);
    }
    else
    {
        MoveWindow(m_hButton[2], Edge, y, Client.right - 2 * Edge, Height, TRUE);
    }
}

void
CDevicePanes::Loading()
{
    Loading(IDS_PAW_LOOKING);
}

void
CDevicePanes::Loading(_In_ UINT Name)
{
    // A device that comes while we look for drivers doesn't change what we're doing
    if (!m_Loading || Name != IDS_PAW_LOOKING)
        m_LoadingText = Name;
    m_Loading = true;
    // The devices are thrown away in the meantime
    m_Summary.First = NULL;
    InvalidateRect(m_hTop, NULL, FALSE);
}

void
CDevicePanes::Summary(_In_ const DEVICE_SUMMARY &Summary)
{
    int Size = PawUi_Scale(&m_Ui, 40);

    m_Loading = false;
    m_Summary = Summary;

    if (m_hTopIcon)
        DestroyIcon(m_hTopIcon);
    if (NeedsAttention())
    {
        m_hTopIcon = (HICON)LoadImageW(GetModuleHandleW(L"user32.dll"), MAKEINTRESOURCEW(101), IMAGE_ICON, Size, Size, 0);
    }
    else
    {
        m_hTopIcon = (HICON)LoadImageW(GetModuleHandleW(L"shell32.dll"), MAKEINTRESOURCEW(ICON_SECURITY), IMAGE_ICON, Size, Size, 0);
    }
    InvalidateRect(m_hTop, NULL, FALSE);
}

void
CDevicePanes::AddRow(_In_ UINT Name, _In_ LPCWSTR String, _In_ COLORREF Color)
{
    if (m_Rows < MaxRows && String[0])
    {
        m_Row[m_Rows].Name = Name;
        m_Row[m_Rows].Text = String;
        m_Row[m_Rows].Color = Color;
        m_Rows++;
    }
}

void
CDevicePanes::ShowDevice(_In_ CDeviceNode *Node)
{
    DEVINST DevInst = Node->GetDeviceInst();
    WCHAR Buffer[512];
    ULONG Status = 0, Problem = 0, Length;

    // How it is doing, short in the row and in full below
    CM_Get_DevNode_Status(&Status, &Problem, DevInst, 0);
    if (Node->IsDisabled())
    {
        AddRow(IDS_PAW_STATUS, Text(IDS_PAW_OFF), m_Ui.Dim);
    }
    else if (Node->HasProblem())
    {
        bool NoDriver = (Problem == CM_PROB_NOT_CONFIGURED || Problem == CM_PROB_FAILED_INSTALL);
        AddRow(IDS_PAW_STATUS, Text(NoDriver ? IDS_PAW_NODRIVER : IDS_PAW_BROKEN), m_Ui.Danger);
        if (GetDeviceStatusString(DevInst, NULL, Buffer, _countof(Buffer)))
            m_Note = Buffer;
    }
    else
    {
        AddRow(IDS_PAW_STATUS, Text(IDS_PAW_WORKING), m_Ui.Accent);
    }

    // The driver, and who it comes from
    Length = sizeof(Buffer);
    if (CM_Get_DevNode_Registry_PropertyW(DevInst, CM_DRP_SERVICE, NULL, Buffer, &Length, 0) == CR_SUCCESS)
        AddRow(IDS_PAW_DRIVER, Buffer, m_Ui.Text);

    Length = sizeof(Buffer);
    if (CM_Get_DevNode_Registry_PropertyW(DevInst, CM_DRP_DRIVER, NULL, Buffer, &Length, 0) == CR_SUCCESS)
    {
        CAtlStringW Key = CAtlStringW(REGSTR_PATH_CLASS_NT) + L"\\" + Buffer;

        Length = sizeof(Buffer);
        if (SHGetValueW(HKEY_LOCAL_MACHINE, Key, REGSTR_VAL_PROVIDER_NAME, NULL, Buffer, &Length) == ERROR_SUCCESS)
            AddRow(IDS_PAW_FROM, Buffer, m_Ui.Text);
        Length = sizeof(Buffer);
        if (SHGetValueW(HKEY_LOCAL_MACHINE, Key, L"DriverVersion", NULL, Buffer, &Length) == ERROR_SUCCESS &&
            wcscmp(Buffer, L"0.0.0.0") != 0)
            AddRow(IDS_PAW_VERSION, Buffer, m_Ui.Text);
    }

    Length = sizeof(Buffer);
    if (CM_Get_DevNode_Registry_PropertyW(DevInst, CM_DRP_MFG, NULL, Buffer, &Length, 0) == CR_SUCCESS)
        AddRow(IDS_PAW_MAKER, Buffer, m_Ui.Text);
}

void
CDevicePanes::Show(_In_opt_ CNode *Node)
{
    bool Device = Node && Node->GetNodeType() == DeviceNode;
    bool Off = false, CanTurn = false;

    m_Name = L"";
    m_Kind = L"";
    m_Note = L"";
    m_Rows = 0;
    if (m_hIcon)
        DestroyIcon(m_hIcon);
    m_hIcon = NULL;

    if (Device)
    {
        CDeviceNode *This = static_cast<CDeviceNode *>(Node);
        WCHAR Class[256];

        m_Name = Node->GetDisplayName();
        if (SetupDiGetClassDescriptionW(Node->GetClassGuid(), Class, _countof(Class), NULL))
            m_Kind = Class;
        SetupDiLoadClassIcon(Node->GetClassGuid(), &m_hIcon, NULL);
        ShowDevice(This);
        Off = This->IsDisabled();
        CanTurn = Off || This->CanDisable();
    }
    else if (Node)
    {
        m_Name = Node->GetDisplayName();
        if (Node->GetNodeType() == ClassNode)
            SetupDiLoadClassIcon(Node->GetClassGuid(), &m_hIcon, NULL);
        else
            m_hIcon = (HICON)LoadImageW(g_hThisInstance, MAKEINTRESOURCEW(IDI_MAIN_ICON), IMAGE_ICON, 32, 32, 0);
        m_Note = Text(IDS_PAW_CHOOSE);
    }

    SetWindowTextW(m_hButton[0], Text(IDS_PAW_UPDATE));
    SetWindowTextW(m_hButton[1], Text(Off ? IDS_PAW_TURNON : IDS_PAW_TURNOFF));
    SetWindowTextW(m_hButton[2], Text(IDS_PAW_PROPERTIES));
    SetWindowLongPtrW(m_hButton[1], GWLP_ID, Off ? IDM_ENABLE_DRV : IDM_DISABLE_DRV);
    ShowWindow(m_hButton[0], Device ? SW_SHOWNA : SW_HIDE);
    ShowWindow(m_hButton[1], CanTurn ? SW_SHOWNA : SW_HIDE);
    ShowWindow(m_hButton[2], Device && Node->HasProperties() ? SW_SHOWNA : SW_HIDE);
    PlaceButtons();
    RedrawWindow(m_hSide, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void
CDevicePanes::PaintTop(_In_ HDC hdc, _In_ const RECT &Client)
{
    CAtlStringW Title, Line, Part;
    int Edge = PawUi_Scale(&m_Ui, 16), Size = PawUi_Scale(&m_Ui, 40), Attention = m_Summary.Broken + m_Summary.NoDriver;
    RECT rc = Client;

    if (m_Loading)
    {
        Title = Text(m_LoadingText);
    }
    else if (!Attention)
    {
        Title = Text(IDS_PAW_ALLWORKING);
        Line.Format(Text(IDS_PAW_COUNT), m_Summary.Total);
    }
    else
    {
        if (Attention == 1)
            Title = Text(IDS_PAW_ONEPROBLEM);
        else
            Title.Format(Text(IDS_PAW_PROBLEMS), Attention);
        Line = Text(m_Summary.NoDriver ? IDS_PAW_HOWTOGET : IDS_PAW_SHOWME);
    }

    // Always say what came out of looking for drivers
    if (!m_Loading && m_Summary.Scanned)
    {
        if (m_Summary.Found == 1)
            Part = Text(IDS_PAW_FOUNDONE);
        else if (m_Summary.Found)
            Part.Format(Text(IDS_PAW_FOUND), m_Summary.Found);
        else
            Part = Text(IDS_PAW_FOUNDNONE);
        Title = Part + L" " + Title;
        // The scan is what they just did
        if (m_Summary.NoDriver)
            Line = Text(IDS_PAW_WEBSITE);
    }
    if (!m_Loading && m_Summary.Reboot)
        Line = Text(IDS_PAW_RESTART);

    if (!m_Loading && m_Summary.Off)
    {
        Part.Format(Text(IDS_PAW_COUNTOFF), m_Summary.Off);
        Line += Part;
    }

    if (m_hTopIcon)
        DrawIconEx(hdc, Edge, (Client.bottom - Size) / 2, m_hTopIcon, Size, Size, 0, NULL, DI_NORMAL);
    rc.left = Edge + Size + PawUi_Scale(&m_Ui, 12);
    rc.right -= Edge;
    rc.top = PawUi_Scale(&m_Ui, 9);
    rc.bottom = rc.top + PawUi_Scale(&m_Ui, 28);
    PawUi_Text(&m_Ui, hdc, m_Ui.Title, m_Ui.Text, Title, &rc, 0);
    rc.top = rc.bottom;
    rc.bottom = rc.top + PawUi_Scale(&m_Ui, 20);
    PawUi_Text(&m_Ui, hdc, m_Ui.Font, m_Ui.Dim, Line, &rc, 0);
}

void
CDevicePanes::PaintSide(_In_ HDC hdc, _In_ const RECT &Client)
{
    const UINT Wrap = DT_WORDBREAK | DT_NOPREFIX;
    int Edge = PawUi_Scale(&m_Ui, 16), Pitch = PawUi_Scale(&m_Ui, 24), Names = PawUi_Scale(&m_Ui, 68), Size = 32;
    RECT rc = Client, Measure;
    HGDIOBJ hOld;

    if (m_Name.IsEmpty())
        return;

    rc.left += Edge;
    rc.right -= Edge;
    rc.top += PawUi_Scale(&m_Ui, 4);
    if (m_hIcon)
    {
        if (m_Ui.Dpi >= 192)
            Size = 64;
        DrawIconEx(hdc, rc.left, rc.top, m_hIcon, Size, Size, 0, NULL, DI_NORMAL);
        rc.top += Size + PawUi_Scale(&m_Ui, 10);
    }

    // Names of devices can be long
    hOld = SelectObject(hdc, m_Ui.Bold);
    Measure = rc;
    DrawTextW(hdc, m_Name, -1, &Measure, Wrap | DT_CALCRECT);
    SelectObject(hdc, hOld);
    rc.bottom = Measure.bottom;
    PawUi_Text(&m_Ui, hdc, m_Ui.Bold, m_Ui.Text, m_Name, &rc, Wrap);
    rc.top = rc.bottom + PawUi_Scale(&m_Ui, 2);
    if (!m_Kind.IsEmpty())
    {
        rc.bottom = rc.top + PawUi_Scale(&m_Ui, 20);
        PawUi_Text(&m_Ui, hdc, m_Ui.Font, m_Ui.Dim, m_Kind, &rc, 0);
        rc.top = rc.bottom;
    }
    rc.top += PawUi_Scale(&m_Ui, 12);

    for (int i = 0; i < m_Rows; i++)
    {
        RECT Value;

        rc.bottom = rc.top + Pitch;
        PawUi_Text(&m_Ui, hdc, m_Ui.Font, m_Ui.Dim, Text(m_Row[i].Name), &rc, 0);
        Value = rc;
        Value.left += Names;
        PawUi_Text(&m_Ui, hdc, m_Ui.Bold, m_Row[i].Color, m_Row[i].Text, &Value,
                   DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        rc.top = rc.bottom;
    }

    if (!m_Note.IsEmpty())
    {
        rc.top += m_Rows ? PawUi_Scale(&m_Ui, 10) : 0;
        rc.bottom = Client.bottom - PawUi_Scale(&m_Ui, 96);
        if (rc.bottom > rc.top)
            PawUi_Text(&m_Ui, hdc, m_Ui.Font, m_Ui.Dim, m_Note, &rc, Wrap);
    }
}

LRESULT CALLBACK
CDevicePanes::WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    CDevicePanes *This = (CDevicePanes *)GetWindowLongPtrW(hWnd, GWLP_USERDATA);

    if (Msg == WM_NCCREATE)
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, (LONG_PTR)((LPCREATESTRUCTW)lParam)->lpCreateParams);
    if (!This)
        return DefWindowProcW(hWnd, Msg, wParam, lParam);

    switch (Msg)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            RECT Client;
            HDC hdc = BeginPaint(hWnd, &ps), hdcMem = CreateCompatibleDC(hdc);
            HBITMAP hBitmap;

            GetClientRect(hWnd, &Client);
            hBitmap = CreateCompatibleBitmap(hdc, max(Client.right, 1), max(Client.bottom, 1));
            HGDIOBJ hOld = SelectObject(hdcMem, hBitmap);
            FillRect(hdcMem, &Client, This->m_Ui.FaceBrush);
            if (hWnd == This->m_hTop)
                This->PaintTop(hdcMem, Client);
            else
                This->PaintSide(hdcMem, Client);
            BitBlt(hdc, 0, 0, Client.right, Client.bottom, hdcMem, 0, 0, SRCCOPY);
            SelectObject(hdcMem, hOld);
            DeleteObject(hBitmap);
            DeleteDC(hdcMem);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_SETCURSOR:
            if (hWnd == This->m_hTop && This->m_Summary.First)
            {
                SetCursor(LoadCursor(NULL, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_LBUTTONUP:
            if (hWnd == This->m_hTop && This->m_Summary.First)
                SendMessageW(This->m_hMainWnd, WM_COMMAND, IDM_PAW_SHOWPROBLEM, 0);
            return 0;

        case WM_DRAWITEM:
            PawUi_DrawItemButton(&This->m_Ui, (LPDRAWITEMSTRUCT)lParam, wParam == IDM_UPDATE_DRV ? PAWUI_DO : PAWUI_PLAIN);
            return TRUE;

        case WM_COMMAND:
            // The same as the buttons of the toolbar
            return SendMessageW(This->m_hMainWnd, WM_COMMAND, LOWORD(wParam), 0);
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}
