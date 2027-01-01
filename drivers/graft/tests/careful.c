/*
 * careful NAME FILE LOG [WATCH.SYS ["OPTIONS" ["TIMER OPTIONS" [PROGRAM]]]]: a careful first start of a driver on a real PC.
 *   1. The driver's messages go to the file LOG (on a disk that is really written, such as E:\graft.txt).
 *   2. The restart timer (lxwatch.sys) starts. From here on the PC restarts by itself, whatever freezes.
 *   3. The driver starts. Every five seconds a line in LOG says that the PC is alive.
 *   4. PROGRAM, a test, runs while the timer still watches.
 *   5. Whoever sees this question on the screen presses Y, and the timer stops.
 * HERE/ in the options stands for this program's own folder. No timer chip: it says so, and goes on only after a G.
 */
#include <windows.h>
#include <stdio.h>
#include <conio.h>

static SC_HANDLE m;
/* One line in the log for every step, on the disk at once. If only the picture stands still, the log goes on and says so */
static const char *log_file;
static void note(const char *what)
{
    char t[300]; DWORD n; SYSTEMTIME now; HANDLE f = CreateFileA(log_file, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    GetLocalTime(&now);
    n = _snprintf(t, sizeof(t) - 1, "careful: %02d:%02d:%02d %s\r\n", now.wHour, now.wMinute, now.wSecond, what);
    WriteFile(f, t, n, &n, NULL); CloseHandle(f);
}
static DWORD WINAPI alive(void *unused)
{
    char t[120]; POINT p = { 0, 0 }; int i;
    for (i = 5; i <= 600; i += 5)
    {
        Sleep(5000);
        GetCursorPos(&p);
        sprintf(t, "the PC is alive, %d seconds after the start, mouse at %ld %ld", i, p.x, p.y);
        note(t);
    }
    return 0;
}
/* Linux's options know neither backslashes nor a folder of ours */
static const char *with_place(const char *options)
{
    static char out[1000]; char here[MAX_PATH], *p; const char *at = strstr(options, "HERE/");
    if (!at) return options;
    GetModuleFileNameA(NULL, here, sizeof(here));
    if ((p = strrchr(here, '\\'))) p[1] = 0;
    for (p = here; *p; p++) if (*p == '\\') *p = '/';
    if (strchr(here, ' ')) { printf("Please put this folder somewhere without spaces in its path, such as C:\\paw-amd.\n"); return NULL; }
    _snprintf(out, sizeof(out) - 1, "%.*s%s%s", (int)(at - options), options, here, at + 5);
    return out;
}
static SC_HANDLE service(const char *name, const char *file, const char *log, const char *options)
{
    char path[300], key[300]; SC_HANDLE s; HKEY k;
    sprintf(path, file[1] == ':' ? "%s" : "system32\\drivers\\%s", file);
    s = CreateServiceA(m, name, name, SERVICE_ALL_ACCESS, SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, path, NULL, NULL, NULL, NULL, NULL);
    /* There from an earlier try: the folder may have moved since, so say again where the driver is */
    if (!s && (s = OpenServiceA(m, name, SERVICE_ALL_ACCESS)))
        ChangeServiceConfigA(s, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, path, NULL, NULL, NULL, NULL, NULL, NULL);
    if (!s) { printf("No service %s: %lu\n", name, GetLastError()); return NULL; }
    sprintf(key, "SYSTEM\\CurrentControlSet\\Services\\%s", name);
    if (!RegOpenKeyExA(HKEY_LOCAL_MACHINE, key, 0, KEY_SET_VALUE, &k))
    {
        sprintf(path, "\\??\\%s", log);
        RegSetValueExA(k, "LogFile", 0, REG_SZ, (BYTE *)path, strlen(path) + 1);
        RegSetValueExA(k, "Options", 0, REG_SZ, (const BYTE *)options, strlen(options) + 1); /* as on Linux's command line */
        RegCloseKey(k);
    }
    return s;
}
/* The log's last lines say how it went. Reading it from the disk also proves that there is a log. */
static int log_has(const char *log, const char *words)
{
    static char t[65537]; DWORD n = 0; char *p, *last = NULL; LARGE_INTEGER end;
    HANDLE f = CreateFileA(log, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1;
    GetFileSizeEx(f, &end);
    if (end.QuadPart > 65536) SetFilePointer(f, -65536, NULL, FILE_END);
    ReadFile(f, t, 65536, &n, NULL); CloseHandle(f); t[n] = 0;
    for (p = t; (p = strstr(p, "log opened")); p++) last = p; /* only this start's part */
    return last && strstr(last, words) != NULL;
}
int main(int c, char **v)
{
    SC_HANDLE watch, s; SERVICE_STATUS st; DWORD why; int timer, key;
    const char *options = c > 5 ? with_place(v[5]) : "";
    if (!options) return 1;
    if (c < 4) { printf("careful NAME FILE LOG [WATCH.SYS [\"OPTIONS\"]]\n"); return 2; }
    m = OpenSCManagerA(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    log_file = v[3];
    watch = service("lxwatch", c > 4 ? v[4] : "lxwatch.sys", v[3], c > 6 ? v[6] : "");
    s = service(v[1], v[2], v[3], options);
    if (!m || !watch || !s) return 1;

    if (!StartServiceA(watch, 0, NULL)) printf("The restart timer doesn't start: %lu\n", GetLastError());
    timer = log_has(v[3], "RESTARTS BY ITSELF");
    if (timer < 0) { printf("The log %s can't be written, so nothing was started.\n", v[3]); ControlService(watch, SERVICE_CONTROL_STOP, &st); return 1; }
    if (timer) printf("The restart timer runs. If anything freezes now, just wait: this PC restarts by itself after a few minutes.\n");
    else
    {
        printf("This PC has no restart timer we know. If it freezes, hold the power button.\nPress G to go on, anything else to stop here. ");
        if (toupper(key = _getch()) != 'G') { printf("\nStopped, nothing was started.\n"); ControlService(watch, SERVICE_CONTROL_STOP, &st); return 1; }
        printf("\n");
    }
    printf("Starting %s...\n", v[1]);
    note("starting the driver");
    CloseHandle(CreateThread(NULL, 0, alive, NULL, 0, NULL));
    key = StartServiceA(s, 0, NULL); why = GetLastError();
    note(key ? "the driver is started, back in the window" : "the driver did not start");
    if (key)
        printf(log_has(v[3], " 0 for this driver") ? "%s runs, but no chip works with it. The log says why.\n" : "%s runs.\n", v[1]); else printf("%s doesn't start: %lu\n", v[1], why);

    note("the window shows it");
    if (c > 7) { printf("\n"); fflush(stdout); note("the test starts"); system(v[7]); note("the test is over"); }

    printf(timer ? "\\nCan you read this? Then press Y. Without a Y the PC restarts by itself.\\n" : "\\nCan you read this? Then press Y.\\n");
    while (toupper(key = _getch()) != 'Y') note("a key other than Y");
    note("Y pressed, so somebody can read the window");
    if (!timer || ControlService(watch, SERVICE_CONTROL_STOP, &st)) printf(timer ? "Good. The timer is off.\\n" : "Good.\\n");
    else printf("The timer can't be stopped (%lu), the PC will restart.\n", GetLastError());
    return 0;
}
