/* deep [levels]: opens files while deep inside window messages that NT sends from the kernel, one inside the other */
#include <windows.h>
#include <stdio.h>
static int depth, most = 6, opened, deepest;
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
    if (m == WM_WINDOWPOSCHANGING && depth < most) {
        HANDLE h; WIN32_FIND_DATAA f; int i;
        depth++; if (depth > deepest) deepest = depth;
        for (i = 0; i < 3; i++) {
            h = CreateFileA("C:\\reactos\\system32\\A rather long name that is not there.txt", GENERIC_READ, 1, NULL, OPEN_EXISTING, 0, NULL); if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            h = CreateFileA("C:\\reactos\\system32\\kernel32.dll", GENERIC_READ, 1, NULL, OPEN_EXISTING, 0, NULL); if (h != INVALID_HANDLE_VALUE) { opened++; CloseHandle(h); }
            h = FindFirstFileA("C:\\reactos\\*.exe", &f); if (h != INVALID_HANDLE_VALUE) FindClose(h);
        }
        SetWindowPos(w, NULL, depth * 7, depth * 5, 200 + depth, 100 + depth, SWP_NOZORDER | SWP_NOACTIVATE);
        depth--;
    }
    return DefWindowProcA(w, m, a, b);
}
int main(int c, char **v)
{
    WNDCLASSA k = {0}; HWND w; int r;
    if (c > 1) most = atoi(v[1]);
    k.lpfnWndProc = proc; k.lpszClassName = "deep"; RegisterClassA(&k);
    w = CreateWindowA("deep", "deep", WS_POPUP, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
    for (r = 0; r < 50; r++) SetWindowPos(w, NULL, r, r, 100 + r, 100 + r, SWP_NOZORDER | SWP_NOACTIVATE);
    printf("deepest %d, %d files opened, %d expected\n", deepest, opened, 50 * deepest * 3);
    return 0;
}
