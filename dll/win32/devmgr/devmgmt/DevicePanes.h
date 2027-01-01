#pragma once
#include <reactos/pawui.h>
#include "DeviceView.h"

struct DEVICE_SUMMARY
{
    int Total;
    int Broken;         // has a driver, but doesn't work
    int NoDriver;
    int Off;            // turned off by the user
    bool Scanned;       // the user just had us look for drivers...
    int Found;          // ...and that many devices got one
    bool Reboot;        // something starts to work after a restart
    CDeviceNode *First; // the first one that needs attention
};

// The line at the top that says how things are, and the details at the right side
class CDevicePanes
{
    enum { MaxRows = 5 };
    struct ROW
    {
        UINT Name;
        CAtlStringW Text;
        COLORREF Color;
    };

    PAWUI m_Ui;
    HWND m_hMainWnd;
    HWND m_hTop;
    HWND m_hSide;
    HWND m_hButton[3];
    HICON m_hTopIcon;
    HICON m_hIcon;
    bool m_Loading;
    UINT m_LoadingText;
    DEVICE_SUMMARY m_Summary;

    CAtlStringW m_Name;
    CAtlStringW m_Kind;
    CAtlStringW m_Note;
    ROW m_Row[MaxRows];
    int m_Rows;

public:
    CDevicePanes();
    ~CDevicePanes();

    bool Create(_In_ HWND hMainWnd);
    void LoadLook();
    int TopHeight();
    int SideWidth(_In_ int Room);
    void Move(_In_ int y, _In_ int cx, _In_ int cy);

    void Loading();
    void Loading(_In_ UINT Name);
    void Summary(_In_ const DEVICE_SUMMARY &Summary);
    void Show(_In_opt_ CNode *Node);

private:
    static LRESULT CALLBACK WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
    void PaintTop(_In_ HDC hdc, _In_ const RECT &Client);
    void PaintSide(_In_ HDC hdc, _In_ const RECT &Client);
    void AddRow(_In_ UINT Name, _In_ LPCWSTR Text, _In_ COLORREF Color);
    void ShowDevice(_In_ CDeviceNode *Node);
    void PlaceButtons();
    bool NeedsAttention() { return m_Summary.Broken + m_Summary.NoDriver > 0; }
};
