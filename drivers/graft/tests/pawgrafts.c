/* pawgrafts.exe: starts the grafted graphics drivers by itself after the desktop is up, one after the other.
 *   x86_64-w64-mingw32-gcc -O2 -s -static pawgrafts.c -o pawgrafts.exe -lsetupapi
 *   the same with -mwindows -o pawwatch.exe
 * Lies in a folder of its own, next to grafts.ini, lxwatch.sys and one folder for each graft. Everything is written to logs\.
 * Before a graft starts, a note goes onto the disk. Whoever finds it at the next start knows which graft stopped the PC: that one stays off
 * until somebody presses T. A PC start with /NOGRAFT starts none. A maker's own driver always wins.
 * LGPL-2.1-or-later. PawOS driver graft. */
#include <windows.h>
#include <setupapi.h>
#include <stdio.h>
#include <string.h>
#include <conio.h>

typedef struct { const char *name, *title, *vendor, *sys, *options, *only; } GRAFT;
/* NVIDIA before Intel: fixed, and programs then find the stronger card first */
static const GRAFT grafts[] = {
    { "nvidia", "NVIDIA graphics", "VEN_10DE", "lxnouveau", "firmware_class.path=HERE/nvidia/firmware nouveau.modeset=2 nouveau.runpm=0 nouveau.debug=info,bios=debug,gsp=debug", NULL },
    { "amd",    "AMD graphics",    "VEN_1002", "lxamdgpu",  "firmware_class.path=HERE/amd/firmware virtual_display=all runpm=0 aspm=0 gpu_recovery=0 ppfeaturemask=0xfff73fff vis_vramlimit=256 ip_block_mask=0xff", "DEV_15D8 DEV_15DD" },
    { "intel",  "Intel graphics",  "VEN_8086", "lxi915",    "graft.picture=0 enable_fbc=0 enable_psr=0 enable_panel_replay=0", NULL },
};
#define COUNT (sizeof grafts / sizeof *grafts)
static char here[MAX_PATH], slashed[MAX_PATH];
static const char *last; /* the graft that started last and runs */
static int seconds_left = 180;
static SC_HANDLE manager;

static const char *at(const char *format, const char *a)
{
    static char room[4][MAX_PATH + 80]; static int turn;
    char *t = room[turn++ & 3], tail[200];
    snprintf(tail, sizeof tail, format, a);
    snprintf(t, sizeof room[0], "%s\\%s", here, tail);
    return t;
}
/* All the way onto the disk: file first, then the drive */
static void sync_drive(void)
{
    char d[8]; HANDLE h;
    snprintf(d, sizeof d, "\\\\.\\%c:", *here);
    h = CreateFileA(d, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { FlushFileBuffers(h); CloseHandle(h); }
}
static int put(const char *file, const char *text, int add)
{
    DWORD n = 0;
    HANDLE h = CreateFileA(file, add ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ, NULL, add ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    WriteFile(h, text, strlen(text), &n, NULL);
    FlushFileBuffers(h);
    CloseHandle(h);
    return n == strlen(text);
}
static int there(const char *file) { return GetFileAttributesA(file) != INVALID_FILE_ATTRIBUTES; }
/* Breaks the line between words, not in the middle of one */
static void show(const char *t)
{
    CONSOLE_SCREEN_BUFFER_INFO c;
    int room = 78;

    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &c) && c.dwSize.X > 30) room = c.dwSize.X - 2;
    while ((int)strlen(t) > room)
    {
        int n = room;

        while (n > 0 && t[n] != ' ') n--;
        if (!n) break;
        printf(" %.*s\n", n, t);
        t += n + 1;
    }
    printf(" %s\n", t);
}

/* On the screen and into logs\grafts.txt */
static void say(const char *format, ...)
{
    char t[900], line[1000]; SYSTEMTIME s; va_list a;
    va_start(a, format); vsnprintf(t, sizeof t, format, a); va_end(a);
    show(t);
    GetLocalTime(&s);
    snprintf(line, sizeof line, "%04d-%02d-%02d %02d:%02d:%02d  %s\r\n", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond, t);
    put(at("logs\\%s", "grafts.txt"), line, 1);
}
/* Waits for one of the keys. 0: none came */
static int key(const char *keys, int seconds)
{
    int i, k;
    for (i = 0; i < seconds * 10; i++) { while (_kbhit()) if ((k = toupper(_getch())) && strchr(keys, k)) return k; Sleep(100); }
    return 0;
}
static int asked_for_none(void)
{
    char o[1024] = ""; DWORD n = sizeof o - 1; HKEY k;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control", 0, KEY_QUERY_VALUE, &k)) return 0;
    RegQueryValueExA(k, "SystemStartOptions", NULL, NULL, (BYTE *)o, &n);
    RegCloseKey(k);
    return strstr(o, "NOGRAFT") != NULL;
}
/* 1: a chip for this graft, nobody else has it. 2: the maker's own driver has it. 0: no such chip */
static int look(const GRAFT *g, char *id, int n, char *who, int m)
{
    static const char *plain[] = { "", "uefifb", "vga", "vgasave", "vbemp", "vbesmp", "genfbvmp", "framebuf", "basicdisplay", "genericfb", "efifb", NULL };
    HDEVINFO all = SetupDiGetClassDevsA(NULL, "PCI", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    SP_DEVINFO_DATA d = { sizeof d };
    char t[2048], one[64]; const char *p; int i, j, r = 0;
    for (i = 0; !r && SetupDiEnumDeviceInfo(all, i, &d); i++)
    {
        int graphics = 0;
        memset(t, 0, sizeof t);
        if (!SetupDiGetDeviceRegistryPropertyA(all, &d, SPDRP_HARDWAREID, NULL, (BYTE *)t, sizeof t - 2, NULL)) continue;
        snprintf(one, sizeof one, "%.21s", t);
        CharUpperA(one);
        for (p = t; *p; p += strlen(p) + 1) if (strstr(p, "CC_03")) graphics = 1;
        if (!graphics || !strstr(one, g->vendor)) continue;
        if (g->only && !strstr(g->only, one + 13)) { say("%s: %s is there, but its files aren't in this package yet.", g->title, one); continue; }
        snprintf(id, n, "%s", one);
        memset(t, 0, sizeof t);
        SetupDiGetDeviceRegistryPropertyA(all, &d, SPDRP_SERVICE, NULL, (BYTE *)t, sizeof t - 2, NULL);
        r = 2;
        for (j = 0; plain[j]; j++) if (!lstrcmpiA(t, plain[j])) r = 1;
        snprintf(who, m, "%s", t);
    }
    SetupDiDestroyDeviceInfoList(all);
    return r;
}
static SC_HANDLE service(const char *name, const char *file, const char *log, const char *options)
{
    char t[600]; SC_HANDLE s; HKEY k; const char *h = options;
    s = CreateServiceA(manager, name, name, SERVICE_ALL_ACCESS, SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, file, NULL, NULL, NULL, NULL, NULL);
    if (!s && (s = OpenServiceA(manager, name, SERVICE_ALL_ACCESS)))
        ChangeServiceConfigA(s, SERVICE_NO_CHANGE, SERVICE_DEMAND_START, SERVICE_NO_CHANGE, file, NULL, NULL, NULL, NULL, NULL, NULL);
    if (!s) { say("%s: PawOS doesn't take the service (%lu).", name, GetLastError()); return NULL; }
    snprintf(t, sizeof t, "SYSTEM\\CurrentControlSet\\Services\\%s", name);
    if (!RegOpenKeyExA(HKEY_LOCAL_MACHINE, t, 0, KEY_SET_VALUE, &k))
    {
        snprintf(t, sizeof t, "\\??\\%s", log);
        RegSetValueExA(k, "LogFile", 0, REG_SZ, (BYTE *)t, strlen(t) + 1);
        if ((h = strstr(options, "HERE/"))) snprintf(t, sizeof t, "%.*s%s%s", (int)(h - options), options, slashed, h + 4);
        else snprintf(t, sizeof t, "%s", options);
        RegSetValueExA(k, "Options", 0, REG_SZ, (BYTE *)t, strlen(t) + 1);
        RegCloseKey(k);
    }
    return s;
}
/* Does the last start's part of a log hold these words? */
static int log_has(const char *log, const char *words)
{
    static char t[262145]; DWORD n = 0; char *p, *last = NULL; LARGE_INTEGER end;
    HANDLE f = CreateFileA(log, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    GetFileSizeEx(f, &end);
    if (end.QuadPart > 262144) SetFilePointer(f, -262144, NULL, FILE_END);
    ReadFile(f, t, 262144, &n, NULL); CloseHandle(f); t[n] = 0;
    for (p = t; (p = strstr(p, "log opened")); p++) last = p;
    return strstr(last ? last : t, words) != NULL;
}
static DWORD WINAPI starter(void *s) { return StartServiceA(s, 0, NULL) ? 0 : GetLastError(); }

static void start(const GRAFT *g)
{
    char sys[MAX_PATH], log[MAX_PATH], watchlog[MAX_PATH], t[200], options[500]; SC_HANDLE s, w; SERVICE_STATUS st; HANDLE h; DWORD e = 0; int i, timer;
    snprintf(t, sizeof t, "%s\\%s.sys", g->name, g->sys);
    snprintf(sys, sizeof sys, "%s", at("%s", t));
    snprintf(t, sizeof t, "logs\\%s.txt", g->name);
    snprintf(log, sizeof log, "%s", at("%s", t));
    snprintf(watchlog, sizeof watchlog, "%s", at("%s", "logs\\restart-timer.txt"));
    if (!there(sys)) { say("%s: the driver isn't in this package.", g->title); return; }
    snprintf(t, sizeof t, "%s-options", g->name); /* grafts.ini may say it better */
    GetPrivateProfileStringA("grafts", t, g->options, options, sizeof options, at("%s", "grafts.ini"));
    if (!(s = service(g->sys, sys, log, options))) return;
    if (QueryServiceStatus(s, &st) && st.dwCurrentState == SERVICE_RUNNING) { say("%s: runs already.", g->title); CloseServiceHandle(s); return; }

    /* No note, no start: otherwise a freeze would come back every time */
    if (!put(at("%s", "starting.txt"), g->name, 0)) { say("%s: the note can't be written, so it isn't started.", g->title); CloseServiceHandle(s); return; }
    sync_drive();
    say("%s: starting. If the picture freezes: hold the power button. This graft then sits out the next start.", g->title);

    w = service("lxwatch", at("%s", "lxwatch.sys"), watchlog, "graft.seconds=300");
    timer = w && StartServiceA(w, 0, NULL) && log_has(watchlog, "RESTARTS BY ITSELF");
    if (timer) say("   This PC has a restart timer: after a freeze it restarts by itself within five minutes.");

    h = CreateThread(NULL, 0, starter, s, 0, NULL);
    for (i = 0; i < 240; i++) { if (WaitForSingleObject(h, 1000) == WAIT_OBJECT_0) break; putchar('.'); }
    printf("\n");
    if (i == 240)
    {
        put(at("off-%s.txt", g->name), "It never finished starting.\r\n", 0);
        say("%s: still not done after four minutes. It stays off from the next start on. Its log: logs\\%s.txt", g->title, g->name);
    }
    else
    {
        GetExitCodeThread(h, &e);
        Sleep(10000); /* most freezes come right after the start: the note stays until the PC has lived on for a while */
        if (e) say("%s: didn't start (%lu). The picture goes on as before. Its log: logs\\%s.txt", g->title, e, g->name);
        else if (log_has(log, " 0 for this driver")) say("%s: started, but it didn't take the chip. Its log: logs\\%s.txt", g->title, g->name);
        else { say("%s: RUNS.", g->title); last = g->name; }
    }
    if (w) { ControlService(w, SERVICE_CONTROL_STOP, &st); CloseServiceHandle(w); }
    CloseHandle(h);
    CloseServiceHandle(s);
    if (last) { char n[40]; snprintf(n, sizeof n, "%s+", last); put(at("%s", "starting.txt"), n, 0); } /* +: it runs, but for less than three minutes */ else DeleteFileA(at("%s", "starting.txt"));
    sync_drive();
}
static void all_well(const char *why)
{
    if (!last) return;
    last = NULL;
    DeleteFileA(at("%s", "starting.txt"));
    sync_drive();
    say("%s", why);
}
/* A driver can also make the picture stand still while the PC goes on. Whoever sits in front of that holds the power button.
 * So the last graft's note stays for three more minutes, or until PawOS is shut down the normal way. The lines in the log tell the two apart. */
static LRESULT CALLBACK watch(HWND w, UINT m, WPARAM a, LPARAM b)
{
    if (m == WM_TIMER)
    {
        seconds_left -= 10;
        if (seconds_left <= 0) { all_well("Three minutes later: all well."); PostQuitMessage(0); }
        else { put(at("logs\\%s", "grafts.txt"), "   PawOS is alive\r\n", 1); sync_drive(); }
        return 0;
    }
    if (m == WM_QUERYENDSESSION) { all_well("PawOS is shut down the normal way."); return TRUE; }
    if (m == WM_ENDSESSION && a) { all_well("PawOS is shut down the normal way."); return 0; }
    return DefWindowProcA(w, m, a, b);
}
static void stay(void)
{
    WNDCLASSA c = { 0 };
    MSG m;
    HWND w;
    c.lpfnWndProc = watch;
    c.hInstance = GetModuleHandleA(NULL);
    c.lpszClassName = "PawGrafts";
    RegisterClassA(&c);
    w = CreateWindowA("PawGrafts", "PawOS grafts", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, c.hInstance, NULL);
    SetTimer(w, 1, 10000, NULL);
    while (GetMessageA(&m, NULL, 0, 0) > 0) DispatchMessageA(&m);
}
/* Wi-Fi and cable grafts are started by PawOS itself. One that sat out leaves a file NAME.satout */
static void network(void)
{
    char t[MAX_PATH], b[MAX_PATH]; WIN32_FIND_DATAA f; HANDLE h;
    GetSystemDirectoryA(b, sizeof b);
    snprintf(t, sizeof t, "%.200s\\drivers\\*.satout", b);
    h = FindFirstFileA(t, &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do { *strrchr(f.cFileName, '.') = 0; say("The network driver %s was starting when PawOS stopped last time, so it sits out this start.", f.cFileName); } while (FindNextFileA(h, &f));
    FindClose(h);
}
int main(int c, char **v)
{
    char t[300], id[64], who[80]; DWORD n = 0; HANDLE h; int i, what, found = 0, off = 0;
    SetConsoleTitleA("PawOS grafts");
    setvbuf(stdout, NULL, _IONBF, 0);
    GetModuleFileNameA(NULL, here, sizeof here);
    *strrchr(here, '\\') = 0;
    strcpy(slashed, here);
    for (i = 0; slashed[i]; i++) if (slashed[i] == '\\') slashed[i] = '/';
    if (c > 1) { last = v[1]; stay(); return 0; } /* pawwatch.exe NAME */
    CreateDirectoryA(at("%s", "logs"), NULL);
    printf("\n PawOS grafts: drivers from Linux that fill the gaps\n\n");
    if (!put(at("%s", "logs\\grafts.txt"), "\r\n---- PawOS started ----\r\n", 1)) { printf(" Nothing can be written here, so nothing is started.\n"); key(" ", 15); return 1; }

    /* A note left from last time? */
    memset(t, 0, sizeof t);
    h = CreateFileA(at("%s", "starting.txt"), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { ReadFile(h, t, sizeof t - 1, &n, NULL); CloseHandle(h); }
    if (h != INVALID_HANDLE_VALUE)
    {
        char *plus = strchr(t, '+');
        if (plus) *plus = 0;
        for (i = 0; i < COUNT; i++) if (!strcmp(t, grafts[i].name)) put(at("off-%s.txt", grafts[i].name), "PawOS stopped with it.\r\n", 0);
        DeleteFileA(at("%s", "starting.txt"));
        sync_drive();
        if (plus) say("PawOS was switched off or restarted less than three minutes after the graft \"%s\" started. Maybe the picture stood still?", t);
        else say("PawOS stopped last time while a graft was starting: %s.", t);
    }
    if (asked_for_none()) { say("PawOS was started without grafts."); key(" ", 8); return 0; }
    network();
    manager = OpenSCManagerA(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!manager) { say("PawOS doesn't let this program start drivers (%lu).", GetLastError()); key(" ", 15); return 1; }

    for (i = 0; i < COUNT; i++)
    {
        const GRAFT *g = &grafts[i];
        if (!(what = look(g, id, sizeof id, who, sizeof who))) continue;
        found++;
        say("Found: %s, %s%s%s", g->title, id, *who ? ", now on " : "", who);
        if (what == 2) { say("%s: another driver has this chip, so the graft steps back.", g->title); continue; }
        GetPrivateProfileStringA("grafts", g->name, "on", t, sizeof t, at("%s", "grafts.ini"));
        if (lstrcmpiA(t, "on")) { say("%s: switched off in grafts.ini.", g->title); off++; continue; }
        if (there(at("off-%s.txt", g->name)))
        {
            say("%s: sits out, see above or the log. Was everything fine with it? Then press T.", g->title);
            printf(" T starts it, you have 15 seconds.\n");
            off++;
            if (key("T", 15) != 'T') continue;
            say("%s: you said try again.", g->title);
            DeleteFileA(at("off-%s.txt", g->name));
        }
        else
        {
            printf(" It starts in 8 seconds. Press N to leave it out this time.\n");
            if (key("N", 8) == 'N') { say("%s: left out this time.", g->title); continue; }
        }
        start(g);
    }
    if (!found) say("No graphics chip here that the grafts know.");
    printf("\n Everything is written down in %s\\logs\n This window closes by itself.\n", here);
    if (!last) { key(" ", off ? 40 : 20); return 0; }
    show("Please leave PawOS on for three minutes. Otherwise the last graft may sit out the next start.");
    key(" ", 15);
    {   /* PawOS ends console programs without a word, so a window program of ours goes on watching: this same file, built with -mwindows */
        STARTUPINFOA si = { sizeof si };
        PROCESS_INFORMATION pi;
        snprintf(t, sizeof t, "\"%s\\pawwatch.exe\" %s", here, last);
        if (CreateProcessA(NULL, t, NULL, NULL, FALSE, 0, NULL, here, &si, &pi)) return 0;
    }
    FreeConsole();
    stay();
    return 0;
}
