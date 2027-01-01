/* cardfiles [card number] [file ["text"]]: reads what a card says about itself, or one file of it, or writes one (only a system service may).
 * Built like the other tests: x86_64-w64-mingw32-gcc -O2 -s -static -I../include cardfiles.c -o cardfiles.exe */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <graft/pawdoor.h>
#include <graft/pawcard.h>

static const char *const all[] = { "vendor", "device", "gpu_busy_percent", "pp_dpm_sclk", "hwmon/temp1_input", "hwmon/temp1_label", "hwmon/temp1_max", "hwmon/temp2_input", "hwmon/temp2_label",
    "hwmon/temp3_input", "hwmon/fan1_input", "hwmon/pwm1", "hwmon/pwm1_enable", "hwmon/freq1_input", "hwmon/in0_input", "hwmon/power1_average", "hwmon/power1_input", "hwmon/power1_cap",
    "hwmon/power1_max", "hwmon/energy1_input" };

static int ask(HANDLE h, const char *name)
{
    char b[4096] = ""; DWORD n = 0;
    if (!DeviceIoControl(h, IOCTL_PAWCARD_READ, (void *)name, strlen(name) + 1, b, sizeof(b) - 1, &n, NULL)) { printf("%-22s -- (%lu)\n", name, GetLastError()); return 0; }
    b[n] = 0; while (n && b[n - 1] == '\n') b[--n] = 0;
    printf("%-22s %s\n", name, b); return 1;
}
int main(int c, char **v)
{
    static const char *const doors[] = { "\\files", "" };
    char path[64]; int d, i, got;
    for (d = 0; d < 2; d++)
    {
        struct pawdoor_info info = { 0 }; struct pawdoor_ioctl io = { 0 }; DWORD n = 0; HANDLE h; BOOL can;
        sprintf(path, "\\\\.\\PawCard%d%s", c > 1 ? atoi(v[1]) : 0, doors[d]);
        h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) { printf("%s: doesn't open (%lu)\n", path, GetLastError()); continue; }
        can = DeviceIoControl(h, IOCTL_PAWDOOR_INFO, NULL, 0, &info, sizeof(info), &n, NULL);
        printf("%s: info %s, driver %s, %04x:%04x\n", path, can ? "yes" : "no", info.driver, info.vendor, info.device);
        printf("drawing through it: %s\n", DeviceIoControl(h, IOCTL_PAWDOOR_IOCTL, &io, sizeof(io), &io, sizeof(io), &n, NULL) ? "answers" : "refused");
        if (c > 3)
        {
            char b[300]; int len = sprintf(b, "%s%c%s", v[2], 0, v[3]) + 1;
            printf("write %s = %s: %s", v[2], v[3], DeviceIoControl(h, IOCTL_PAWCARD_WRITE, b, len, NULL, 0, &n, NULL) ? "done\n" : "refused");
            printf(" (%lu)\n", GetLastError());
        }
        if (c > 2) ask(h, v[2]);
        else { for (got = i = 0; i < (int)(sizeof(all) / sizeof(*all)); i++) got += ask(h, all[i]); printf("%d files answered\n\n", got); }
        CloseHandle(h);
    }
    return 0;
}
