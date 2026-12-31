/* setmode [rounds]: lists the screen sizes, then switches through all of them, draws in each and reads the picture back.
 * It draws in a window of its own that lies on top. Straight on the screen, the desktop sometimes paints over a square. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
int main(int c, char **v)
{
    DEVMODEA m, list[64]; int n = 0, i, r, bad = 0, covered = 0, mine = 0, rounds = c > 1 ? atoi(v[1]) : 1; DWORD t = GetTickCount();
    DISPLAY_DEVICEA d; memset(&d, 0, sizeof(d)); d.cb = sizeof(d);
    if (EnumDisplayDevicesA(NULL, 0, &d, 0)) printf("card: %s\n", d.DeviceString);
    memset(&m, 0, sizeof(m)); m.dmSize = sizeof(m);
    for (i = 0; EnumDisplaySettingsA(NULL, i, &m) && n < 64; i++) { list[n++] = m; printf("%lux%lux%lu ", m.dmPelsWidth, m.dmPelsHeight, m.dmBitsPerPel); }
    printf("\n%d sizes\n", n);
    for (r = 0; r < rounds; r++) for (i = 0; i < n; i++)
    {
        HDC dc; HWND wnd; MSG msg; int k, x, y, w = list[i].dmPelsWidth, h = list[i].dmPelsHeight, wrong = 0; LONG e;
        list[i].dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
        e = ChangeDisplaySettingsA(&list[i], 0);
        if (e || GetSystemMetrics(SM_CXSCREEN) != w || GetSystemMetrics(SM_CYSCREEN) != h) { printf("%dx%d: refused (%ld)\n", w, h, e); bad++; continue; }
        wnd = CreateWindowExA(WS_EX_TOPMOST, "STATIC", "", WS_POPUP | WS_VISIBLE, 0, 0, w, h, NULL, NULL, NULL, NULL);
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        UpdateWindow(wnd);
        dc = GetDC(wnd);
        for (k = 0; k < 40; k++)
        {
            RECT q; COLORREF col = RGB(rand() & 255, rand() & 255, rand() & 255); HBRUSH b = CreateSolidBrush(col); int again;
            x = rand() % (w - 8); y = rand() % (h - 8); if (k == 0) x = y = 0; if (k == 1) { x = w - 8; y = h - 8; }
            q.left = x; q.top = y; q.right = x + 8; q.bottom = y + 8;
            for (again = 0; again < 40; again++)
            {
                POINT p = { x, y }, o = { x + 7, y + 7 }; COLORREF one, two; BOOL ours;
                FillRect(dc, &q, b); GdiFlush();
                one = GetPixel(dc, x, y); two = GetPixel(dc, x + 7, y + 7);
                if (one == col && two == col) break;
                ours = WindowFromPoint(p) == wnd && WindowFromPoint(o) == wnd;
                if (ours && ++mine > 1) { printf("  %dx%d at %d,%d: drew %06lx, found %06lx %06lx\n", w, h, x, y, col, one, two); wrong++; break; }
                if (!ours) covered++; /* the taskbar or another window moved on top: go above it and draw again */
                SetWindowPos(wnd, HWND_TOPMOST, 0, 0, w, h, SWP_NOACTIVATE);
                while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
                Sleep(50);
            }
            if (again == 40) { printf("  %dx%d at %d,%d: always covered\n", w, h, x, y); wrong++; }
            DeleteObject(b); mine = 0;
        }
        ReleaseDC(wnd, dc);
        DestroyWindow(wnd);
        if (wrong) { printf("%dx%d: %d of 40 squares wrong\n", w, h, wrong); bad++; }
    }
    ChangeDisplaySettingsA(NULL, 0);
    printf("%d switches, %d bad, %d times covered by another window, %lu ms\n%s\n", n * rounds, bad, covered, GetTickCount() - t, bad || !n ? "FAIL" : "PASS");
    return bad;
}
