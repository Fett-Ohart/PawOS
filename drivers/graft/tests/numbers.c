/* numbers.exe [TIMES]: what each card on an open driver says about itself, once a second, the way Overpaw asks (\\.\PawCardN\files).
 *   x86_64-w64-mingw32-gcc -O2 -s -static -Iinclude/graft numbers.c -o numbers.exe
 * LGPL-2.1-or-later. PawOS driver graft. */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../include/graft/pawcard.h"
static const char *const names[] = { "vendor", "name", "gpu_busy_percent", "hwmon/freq1_input", "hwmon/temp1_input", "hwmon/power1_average", "hwmon/fan1_input", "no_such_file" };
int main(int c, char **v)
{
    int n = c > 1 ? atoi(v[1]) : 1, card, i;
    setvbuf(stdout, NULL, _IONBF, 0);
    while (n--)
    {
        for (card = 0; card < 4; card++)
        {
            char d[40]; HANDLE h;
            sprintf(d, "\\\\.\\PawCard%d\\files", card);
            h = CreateFileA(d, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (h == INVALID_HANDLE_VALUE) *strrchr(d, '\\') = 0; /* the entrance for games answers as well */
            if (h == INVALID_HANDLE_VALUE && (h = CreateFileA(d, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE) { if (!card) printf("%s: error %lu\n", d, GetLastError()); continue; }
            printf("card %d:", card);
            for (i = 0; i < (int)(sizeof names / sizeof *names); i++)
            {
                char b[200]; DWORD got = 0;
                if (DeviceIoControl(h, IOCTL_PAWCARD_READ, (void *)names[i], strlen(names[i]) + 1, b, sizeof b - 1, &got, NULL)) { b[got] = 0; b[strcspn(b, "\r\n")] = 0; printf(" %s=%s", names[i], b); }
                else printf(" %s:%lu", names[i], GetLastError());
            }
            printf("\n"); CloseHandle(h);
        }
        if (n) Sleep(1000);
    }
    return 0;
}
