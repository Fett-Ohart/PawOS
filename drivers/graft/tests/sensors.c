/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads what a graphics card says about itself, the way Overpaw does
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 *   sensors.exe [TIMES [PAUSE-MS]]     reads every card TIMES times (1)
 *
 * x86_64-w64-mingw32-gcc -O2 -I../include sensors.c -o sensors.exe
 */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "graft/pawcard.h"

int main(int argc, char **argv)
{
    static const char *const names[] = { "hwmon/temp1_input", "hwmon/freq1_input", "hwmon/freq2_input", "gpu_busy_percent",
        "mem_busy_percent", "hwmon/power1_input", "hwmon/fan1_input" };
    int times = argc > 1 ? atoi(argv[1]) : 1, pause = argc > 2 ? atoi(argv[2]) : 1000, card, t, i, found = 0;

    setvbuf(stdout, NULL, _IONBF, 0);
    for (t = 0; t < times; t++)
    {
        if (t) Sleep(pause);
        for (card = 0; card < 4; card++)
        {
            char path[40];
            HANDLE h;
            for (i = 0; i < 2; i++) /* the entrance for looking, or the one for drawing */
            {
                sprintf(path, "\\\\.\\PawCard%d%s", card, i ? "" : "\\files");
                h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
                if (h != INVALID_HANDLE_VALUE) break;
            }
            if (h == INVALID_HANDLE_VALUE) continue;
            found = 1;
            printf("card %d:", card);
            for (i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
            {
                char out[64] = "";
                DWORD got = 0, start = GetTickCount();
                BOOL ok = DeviceIoControl(h, IOCTL_PAWCARD_READ, (void *)names[i], strlen(names[i]) + 1, out, sizeof(out) - 1, &got, NULL);
                DWORD error = GetLastError();
                const char *word = strchr(names[i], '/');
                out[ok ? got : 0] = 0;
                out[strcspn(out, "\n")] = 0;
                printf(" %s=", word ? word + 1 : names[i]);
                if (ok) printf("%s", out); else printf("error %lu", error);
                printf(" (%lu ms)", GetTickCount() - start);
            }
            printf("\n");
            CloseHandle(h);
        }
    }
    if (!found) printf("No card with an open driver here.\n");
    return !found;
}
