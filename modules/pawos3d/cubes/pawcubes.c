/* pawcubes.exe intel|nvidia : three spinning cubes (Vulkan, DirectX 11, 32-bit DirectX 9), drawn by the chip of that maker.
 *   x86_64-w64-mingw32-gcc -O2 -s -static pawcubes.c -o pawcubes.exe
 * Loading may take as long as it takes. The seconds count from a cube's first picture. Everything goes into CHIP-cubes.txt next to the
 * "Intel cubes" and "NVIDIA cubes" files, at the end also the driver's own log. In the PawOS folder itself (from PawOS Update): into PawGrafts there.
 * While a cube spins, the card is asked for its temperature, clock, load and power, too, if its driver knows them. GPL-2.0-or-later, Rune Paw. */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <string.h>
#include <conio.h>
#include "../pawdrm/include/pawdoor.h"
#define IOCTL_PAWCARD_READ CTL_CODE(FILE_DEVICE_VIDEO, 0x900, METHOD_BUFFERED, FILE_READ_ACCESS) /* drivers/graft/include/graft/pawcard.h */
typedef struct { const char *word, *title, *driver, *service, *name, *icd, *dll; } CHIP;
static const CHIP chips[] = {
    { "intel",  "Intel",  "i915",    "lxi915",    "Intel",  "intel_icd.json",   "vulkan_intel.dll" },
    { "nvidia", "NVIDIA", "nouveau", "lxnouveau", "NVIDIA", "nouveau_icd.json", "vulkan_nouveau.dll" } };
static const struct { const char *title, *folder, *exe; } cubes[] = {
    { "Vulkan", "3d", "vkcube.exe" }, { "DirectX 11", "3d", "d3d11cube.exe" }, { "DirectX 9, the way older games use it", "3d32", "d3d9cube.exe" } };
#define SPIN "15"
#define LONGEST 900     /* seconds without a first picture */
static char home[MAX_PATH], from[MAX_PATH], logname[MAX_PATH];
static HANDLE file = INVALID_HANDLE_VALUE, card = INVALID_HANDLE_VALUE; /* card: where it says how it's doing */
static int installed; /* came with PawOS, no stick */

static void note(const char *format, ...) /* into the log */
{
    char t[1200], l[1300]; SYSTEMTIME s; DWORD n; va_list a;
    va_start(a, format); vsnprintf(t, sizeof t, format, a); va_end(a); GetLocalTime(&s);
    snprintf(l, sizeof l, "%02d:%02d:%02d  %s\r\n", s.wHour, s.wMinute, s.wSecond, t);
    SetFilePointer(file, 0, NULL, FILE_END); WriteFile(file, l, strlen(l), &n, NULL);
}
static void tell(const char *format, ...) /* on the screen and into the log */
{
    char t[1200]; va_list a;
    va_start(a, format); vsnprintf(t, sizeof t, format, a); va_end(a);
    printf(" %s\n", t); note("%s", t);
}
static int key(const char *keys) { int k; while (_kbhit()) _getch(); for (;;) if ((k = toupper(_getch())) && strchr(keys, k)) return k; }
static int leave(int r) { printf("\n Press a key to close this window.\n"); while (_kbhit()) _getch(); _getch(); return r; }

/* Which \\.\PawCardN belongs to this driver? They are numbered by who started first. -1: none */
static int door(const char *driver)
{
    int i, found = -1;
    for (i = 0; i < 8; i++)
    {
        char n[32]; struct pawdoor_info in = { 0 }; DWORD got = 0; OVERLAPPED o = { 0 }; HANDLE h;
        sprintf(n, "\\\\.\\PawCard%d", i);
        h = CreateFileA(n, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        o.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
        if (DeviceIoControl(h, IOCTL_PAWDOOR_INFO, NULL, 0, &in, sizeof in, &got, &o) || (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(h, &o, &got, TRUE)))
        {
            note("%s: driver %.32s, chip %04x:%04x", n, in.driver, in.vendor, in.device);
            if (!strcmp(in.driver, driver)) found = i;
        }
        CloseHandle(o.hEvent); CloseHandle(h);
    }
    return found;
}
static void numbers_open(int i)
{
    char n[40];
    sprintf(n, "\\\\.\\PawCard%d\\files", i);
    card = CreateFileA(n, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (card != INVALID_HANDLE_VALUE) return;
    *strrchr(n, '\\') = 0; /* an older driver has only the entrance for drawing */
    card = CreateFileA(n, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}
/* 0: this card doesn't say */
static int number(const char *name, double unit, double *v)
{
    char t[64] = ""; DWORD got = 0; double x;
    if (card == INVALID_HANDLE_VALUE || !DeviceIoControl(card, IOCTL_PAWCARD_READ, (void *)name, strlen(name) + 1, t, sizeof t - 1, &got, NULL)) return 0;
    t[got < sizeof t ? got : sizeof t - 1] = 0;
    if (sscanf(t, "%lf", &x) != 1) return 0;
    *v = x / unit; return 1;
}
static int numbers(char *out, int n)
{
    static const struct { const char *name, *word; double unit; } all[] = { { "hwmon/temp1_input", "%.0f degrees", 1e3 }, { "hwmon/freq1_input", "%.0f MHz", 1e6 },
        { "gpu_busy_percent", "%.0f%% busy", 1 }, { "hwmon/power1_input", "%.1f watts", 1e6 } };
    int i, len = 0; double v;
    for (*out = 0, i = 0; i < 4 && len < n - 40; i++)
        if (number(all[i].name, all[i].unit, &v)) { if (len) len += sprintf(out + len, ", "); len += sprintf(out + len, all[i].word, v); }
    return len;
}
static void wait_for_grafts(const CHIP *c)
{
    char t[MAX_PATH + 40], dir[MAX_PATH]; STARTUPINFOA s = { sizeof s }; PROCESS_INFORMATION p; int i;
    if (installed) /* PawOS starts them by itself, soon after the desktop is there */
    {
        printf("\n Waiting for the %s driver, for two minutes at most", c->title);
        for (i = 0; i < 24 && door(c->driver) < 0; i++) { printf("."); Sleep(5000); }
        printf("\n"); return;
    }
    /* the ones on the PC's own drive first, then the ones this folder lies in */
    GetWindowsDirectoryA(dir, sizeof dir); strcpy(dir + 2, "\\PawGrafts"); snprintf(t, sizeof t, "%s\\pawgrafts.exe", dir);
    if (GetFileAttributesA(t) == INVALID_FILE_ATTRIBUTES) { strcpy(dir, home); snprintf(t, sizeof t, "%s\\pawgrafts.exe", dir); }
    if (GetFileAttributesA(t) == INVALID_FILE_ATTRIBUTES) return;
    printf("\n The %s driver isn't running yet.\n Shall I start the PawOS grafts now? Press Y or N. ", c->title);
    if (key("YN") == 'N') { printf("N\n"); return; }
    printf("Y\n"); note("starting %s", t);
    if (!CreateProcessA(t, NULL, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, dir, &s, &p)) { tell("That didn't work (%lu).", GetLastError()); return; }
    printf(" The other window shows how far it is"); 
    for (i = 0; i < 150; i++) { int d; printf("."); d = WaitForSingleObject(p.hProcess, 2000) == WAIT_OBJECT_0; if (d || (i % 5 == 4 && door(c->driver) >= 0)) break; }
    printf("\n"); CloseHandle(p.hThread); CloseHandle(p.hProcess); Sleep(2000);
}
/* Tells Vulkan's loader about the driver in this folder, or forgets it again. Others stay as they are: the cubes pass over other chips */
static void enlist(const CHIP *c, int yes)
{
    static const char *keys[] = { "SOFTWARE\\Khronos\\Vulkan\\Drivers", "SOFTWARE\\WOW6432Node\\Khronos\\Vulkan\\Drivers" }, *dirs[] = { "3d", "3d32" };
    int i; DWORD zero = 0, e;
    for (i = 0; i < 2; i++)
    {
        char n[MAX_PATH + 60]; HKEY k;
        snprintf(n, sizeof n, "%s\\%s\\%s", from, dirs[i], c->icd);
        if ((e = RegCreateKeyExA(HKEY_LOCAL_MACHINE, keys[i], 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL))) { tell("The registry says no (%lu).", e); continue; }
        if (yes) RegSetValueExA(k, n, 0, REG_DWORD, (BYTE *)&zero, 4); else RegDeleteValueA(k, n);
        RegCloseKey(k);
    }
}
/* From a stick into the PC's own drive first, if that's another one: it then loads many times faster */
static void nearer(void)
{
    static const char *dirs[] = { "3d", "3d32" }; char sys[MAX_PATH], t[MAX_PATH], a[2 * MAX_PATH], b[2 * MAX_PATH]; WIN32_FIND_DATAA f; HANDLE h; int i, ok = 1; DWORD t0 = GetTickCount();
    GetWindowsDirectoryA(sys, sizeof sys);
    if (toupper(*sys) == toupper(*from)) return;
    printf("\n Copying the cubes onto the PC's drive first, so they load faster.\n A slow stick needs a few minutes");
    snprintf(t, sizeof t, "%c:\\PawCubes", *sys); CreateDirectoryA(t, NULL);
    for (i = 0; i < 2 && ok; i++)
    {
        snprintf(b, sizeof b, "%s\\%s", t, dirs[i]); CreateDirectoryA(b, NULL);
        snprintf(a, sizeof a, "%s\\%s\\*.*", from, dirs[i]);
        if ((h = FindFirstFileA(a, &f)) == INVALID_HANDLE_VALUE) { ok = 0; break; }
        do {
            if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            snprintf(a, sizeof a, "%s\\%s\\%s", from, dirs[i], f.cFileName); snprintf(b, sizeof b, "%s\\%s\\%s", t, dirs[i], f.cFileName);
            printf("."); if (!CopyFileA(a, b, FALSE)) { ok = 0; note("copying %s: error %lu", f.cFileName, GetLastError()); }
        } while (ok && FindNextFileA(h, &f));
        FindClose(h);
    }
    printf("\n"); note("copied to %s in %lu s: %s", t, (GetTickCount() - t0) / 1000, ok ? "all of it" : "NO, so they run from where they are");
    if (ok) strcpy(from, t);
}
static int fault; /* a call answered -14, see "Newer Intel driver" */
/* The line that says what went wrong, from the part of the log behind "start" */
static int why(DWORD start, char *out, int n)
{
    static char t[65536]; DWORD got = 0; char *p, *e;
    HANDLE h = CreateFileA(logname, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    *out = 0; if (h == INVALID_HANDLE_VALUE) return 0;
    SetFilePointer(h, start, NULL, FILE_BEGIN); ReadFile(h, t, sizeof t - 1, &got, NULL); CloseHandle(h); t[got] = 0;
    if (strstr(t, ": -14")) fault = 1;
    if (!(p = strstr(t, "FAILED")) && !(p = strstr(t, "CRASH"))) return 0;
    if ((e = strpbrk(p, "\r\n"))) *e = 0;
    snprintf(out, n, "%s", p); return 1;
}
static int spin(const CHIP *c, int i)
{
    char exe[MAX_PATH + 40], dir[MAX_PATH + 20], line[MAX_PATH + 60], r[400]; STARTUPINFOA s = { sizeof s }; PROCESS_INFORMATION p; HANDLE first; DWORD e = 0, t0 = GetTickCount(), seen = 0, start, last = 0, asked = 0; int k, box = 0, told = 0;
    snprintf(dir, sizeof dir, "%s\\%s", from, cubes[i].folder); snprintf(exe, sizeof exe, "%s\\%s", dir, cubes[i].exe); snprintf(line, sizeof line, "\"%s\" " SPIN, exe);
    printf("\n"); tell("Cube %d of 3: %s", i + 1, cubes[i].title);
    printf(" Loading. It gets all the time it needs. To skip it, close its window.\n");
    first = CreateEventA(NULL, TRUE, FALSE, "PawCubesFirstPicture"); ResetEvent(first);
    start = SetFilePointer(file, 0, NULL, FILE_END);
    s.dwFlags = STARTF_USESTDHANDLES; s.hStdInput = GetStdHandle(STD_INPUT_HANDLE); s.hStdOutput = s.hStdError = file;
    if (!CreateProcessA(exe, line, NULL, NULL, TRUE, 0, NULL, dir, &s, &p)) { tell("It can't be started (%lu).", GetLastError()); CloseHandle(first); return 0; }
    for (;;)
    {
        DWORD now;
        if (WaitForSingleObject(p.hProcess, 500) == WAIT_OBJECT_0) break;
        now = GetTickCount();
        if (!seen && WaitForSingleObject(first, 0) == WAIT_OBJECT_0) { seen = now; tell("The first picture is there after %lu seconds. It spins for " SPIN " seconds now.", (now - t0) / 1000); }
        if (seen && now - asked > 2000)
        {
            asked = now;
            if (numbers(r, sizeof r)) { note("the card says: %s", r); if (!told && now - seen > 8000) { told = 1; printf(" The card says: %s\n", r); } }
        }
        if (!box && (now - t0) / 10000 != last && why(start, r, sizeof r)) { box = 1; printf(" It stopped with a problem. \n Please press OK in its box. Maybe it's behind this window.\n"); }
        if (!box && !seen && (now - t0) / 10000 != last) { last = (now - t0) / 10000; printf(" ... %lu seconds\n", last * 10); if (last % 3 == 0) note("no picture yet after %lu seconds", last * 10); }
        if (!box && ((!seen && now - t0 > LONGEST * 1000) || (seen && now - seen > 120000)))
        {
            tell(seen ? "It stopped moving, so I ended it." : "No picture in 15 minutes, so I ended it."); TerminateProcess(p.hProcess, 99); WaitForSingleObject(p.hProcess, 5000); break;
        }
    }
    GetExitCodeProcess(p.hProcess, &e); CloseHandle(p.hThread); CloseHandle(p.hProcess); CloseHandle(first);
    note("it ended with code %lx after %lu seconds%s", e, (GetTickCount() - t0) / 1000, seen ? "" : ", without a picture");
    if (why(start, r, sizeof r)) tell("It stopped with a problem: %s", r);
    else if (e == 0xC0000135) tell("A file it needs is missing.");
    else if (e == 2) tell("You closed its window.");
    else if (e) tell("It stopped with a problem (%lx).", e);
    if (!seen) return 0;
    printf(" Did it spin, with six different colors? Press Y or N. "); k = key("YN"); printf("%c\n", k);
    note("the person says: %s", k == 'Y' ? "yes, it spun and looked right" : "no");
    return k == 'Y' && !e;
}
/* The driver's own log, its last part: the chip's complaints are only there */
static void drivers_log(const CHIP *c)
{
    char t[300] = "", *name = t; static char b[200000]; DWORD n = sizeof t - 1, got = 0, size; HKEY k; HANDLE h;
    snprintf(b, sizeof b, "SYSTEM\\CurrentControlSet\\Services\\%s", c->service);
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, b, 0, KEY_QUERY_VALUE, &k)) { note("PawOS doesn't know the driver %s", c->service); return; }
    RegQueryValueExA(k, "LogFile", NULL, NULL, (BYTE *)t, &n);
    memset(b, 0, 600); n = 599; RegQueryValueExA(k, "Options", NULL, NULL, (BYTE *)b, &n); RegCloseKey(k); note("the driver's options: %s", b);
    if (!strncmp(name, "\\??\\", 4)) name += 4;
    h = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { note("the driver's log %s can't be opened (%lu)", name, GetLastError()); return; }
    size = GetFileSize(h, NULL); if (size > sizeof b) SetFilePointer(h, size - sizeof b, NULL, FILE_BEGIN);
    ReadFile(h, b, sizeof b, &got, NULL); CloseHandle(h);
    note("---- the driver's own log, %s, last %lu of %lu bytes ----", name, got, size); WriteFile(file, b, got, &n, NULL); note("---- its end ----");
}
int main(int n, char **v)
{
    static const char *set[][2] = { { "PAWCUBES", "1" }, { "VK_LOADER_DEBUG", "error" }, { "PAWDRM_TRACE", "1" }, { "DXVK_LOG_PATH", "none" }, { "DXVK_LOG_LEVEL", "info" }, { "DXVK_HUD", "fps,devinfo" } };
    const CHIP *c = NULL; int i, good = 0; char t[MAX_PATH]; SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    setvbuf(stdout, NULL, _IONBF, 0);
    for (i = 0; n > 1 && i < 2; i++) if (!_stricmp(v[1], chips[i].word)) c = &chips[i];
    if (!c) { printf(" Please double-click \"Intel cubes\" or \"NVIDIA cubes\".\n"); return leave(1); }
    GetModuleFileNameA(NULL, from, sizeof from); *strrchr(from, '\\') = 0; /* ...\PawCubes */
    strcpy(home, from); if (strrchr(home, '\\')) *strrchr(home, '\\') = 0;
    GetWindowsDirectoryA(t, sizeof t); installed = !_stricmp(t, home);
    if (installed) { strcat(home, "\\PawGrafts"); CreateDirectoryA(home, NULL); }
    snprintf(t, sizeof t, "PawOS: %s cubes", c->title); SetConsoleTitleA(t);
    printf("\n Three spinning cubes, drawn by the %s chip:\n Vulkan, DirectX 11 and DirectX 9.\n Nothing goes on to the next cube until you've answered.\n", c->title);
    snprintf(logname, sizeof logname, "%s\\%s-cubes.txt", home, c->word);
    file = CreateFileA(logname, FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
    if (file == INVALID_HANDLE_VALUE) /* a disc, or a full stick */
    {
        GetWindowsDirectoryA(t, sizeof t); snprintf(logname, sizeof logname, "%c:\\%s-cubes.txt", *t, c->word);
        file = CreateFileA(logname, FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
    }
    if (file == INVALID_HANDLE_VALUE) printf(" The log can't be written (%lu), but I'll go on.\n", GetLastError());
    note("---- %s cubes, from %s ----", c->title, from);
    if (door(c->driver) < 0) { wait_for_grafts(c); i = door(c->driver); } else i = 0;
    if (i < 0)
    {
        printf("\n"); tell("The %s driver isn't running, so there's nothing to draw with.", c->title);
        if (installed) printf(" PawOS starts it by itself, about a minute after the desktop is there.\n If it still isn't there then, please send Claude the folder\n %s\n", home);
        else printf(" Start it first: double-click \"PawOS grafts\" in the folder PawGrafts,\n or 1-start-%s if you have the folder paw-%s.\n Wait for the word RUNS, then come back here.\n", c->word, c->word);
        drivers_log(c); return leave(1);
    }
    numbers_open(door(c->driver));
    if (numbers(t, sizeof t)) { printf("\n"); tell("The card says: %s", t); } else note("the card doesn't say how it's doing (%lu)", GetLastError());
    nearer(); enlist(c, 1);
    /* Only this driver. The maker's own one may be installed but not running, and it has a layer that gets in everywhere, too */
    SetEnvironmentVariableA("VK_LOADER_DRIVERS_SELECT", c->icd); SetEnvironmentVariableA("VK_LOADER_LAYERS_DISABLE", "~implicit~");
    for (i = 0; i < sizeof set / sizeof *set; i++) SetEnvironmentVariableA(set[i][0], set[i][1]);
    SetEnvironmentVariableA("DXVK_FILTER_DEVICE_NAME", c->name);
    if (GetTempPathA(sizeof t, t)) SetEnvironmentVariableA("MESA_SHADER_CACHE_DIR", t);
    for (i = 0; i < 3; i++) good += spin(c, i);
    enlist(c, 0);
    printf("\n"); tell("%d of 3 cubes worked.%s", good, good == 3 ? " That's a real graphics chip drawing in PawOS!" : "");
    drivers_log(c);
    printf("\n Please send Claude this one file, everything is in it:\n %s\n", logname);
    if (fault && !installed) printf("\n One thing to try: double-click \"Newer %s driver\",\n restart PawOS, then the cubes again.\n", c->title);
    if (good < 3) printf(" And a photo, if a cube looked odd.\n");
    return leave(0);
}
