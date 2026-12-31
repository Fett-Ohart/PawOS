/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start and end, and the list of gadgets. "bthserv -console" runs it in a window and says what happens
 */
#include "bthserv.h"
#include <stdarg.h>

CRITICAL_SECTION Lock;
GADGET *Gadgets;
HANDLE Stop;
BOOL Talk;
static HANDLE LogFile;
static SERVICE_STATUS_HANDLE Handle;
static SERVICE_STATUS Status = { SERVICE_WIN32_OWN_PROCESS };

void Log(const char *Format, ...)
{
    char s[600];
    va_list a;
    DWORD n;
    if (!Talk && !LogFile) return;
    va_start(a, Format);
    n = _vsnprintf(s, sizeof(s) - 3, Format, a);
    va_end(a);
    if (n > sizeof(s) - 3) n = sizeof(s) - 3;
    strcpy(s + n, "\r\n");
    if (Talk) printf("%s", s);
    fflush(stdout);
    if (LogFile) WriteFile(LogFile, s, n + 2, &n, NULL);
}

const char *Text(const WHO *w)
{
    static char s[8][18]; /* a few, for more than one in a line and more than one thread */
    static LONG i;
    char *t = s[InterlockedIncrement(&i) & 7];
    const BYTE *a = w->Address;
    sprintf(t, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
    return t;
}

GADGET *Find(const WHO *w, BOOL Make)
{
    GADGET *g;
    for (g = Gadgets; g; g = g->Next) if (!memcmp(&g->Who, w, sizeof(*w))) return g;
    if (!Make || !(g = calloc(1, sizeof(*g)))) return NULL;
    g->Who = *w;
    g->Battery = -1;
    g->Seen = GetTickCount();
    g->Next = Gadgets;
    Gadgets = g;
    return g;
}

BOOL Run(LPTHREAD_START_ROUTINE f, void *p)
{
    HANDLE h = CreateThread(NULL, 0, f, p, 0, NULL);
    if (!h) return FALSE;
    CloseHandle(h);
    return TRUE;
}

DWORD WINAPI Expect_(void *p); /* mgmt.c */

void Arrange(GADGET *g)
{
    if (g->Quiet) return;
    if (g->Who.Type)
    {
        WHO *w = malloc(sizeof(*w));
        if (w) { *w = g->Who; if (!Run(Expect_, w)) free(w); }
    }
    if (g->Can & IS_HID || g->Who.Type) HidStart(g);
    else if (g->Can & IS_SINK) SoundStart(g);
}

static void OpenLog(const char *Name)
{
    LogFile = CreateFileA(Name, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
    if (LogFile == INVALID_HANDLE_VALUE) LogFile = NULL;
}

static void Begin(void)
{
    InitializeCriticalSection(&Lock);
    Stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    LoadAll();
    Run(PipeThread, NULL);
    Run(MgmtThread, NULL);
    Run(SdpServer, NULL);
    Run(HidListen, (void *)17);
    Run(HidListen, (void *)19);
    Run(SoundListen, NULL);
    Run(ButtonsListen, NULL);
    Run(HandsListen, NULL);
}

static DWORD WINAPI Control(DWORD Code, DWORD Type, void *Data, void *Context)
{
    if (Code == SERVICE_CONTROL_STOP || Code == SERVICE_CONTROL_SHUTDOWN)
    {
        Status.dwCurrentState = SERVICE_STOP_PENDING;
        SetServiceStatus(Handle, &Status);
        SetEvent(Stop);
    }
    else if (Code != SERVICE_CONTROL_INTERROGATE) return ERROR_CALL_NOT_IMPLEMENTED;
    return NO_ERROR;
}

static void WINAPI Main(DWORD argc, WCHAR **argv)
{
    GADGET *g;
    Handle = RegisterServiceCtrlHandlerExW(L"BthServ", Control, NULL);
    if (!Handle) return;
    /* For finding out what goes wrong: a text value LogFile in the service's Parameters names a file */
    {
        char Name[MAX_PATH];
        DWORD Size = sizeof(Name);
        if (!RegGetValueA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\BthServ\\Parameters", "LogFile", RRF_RT_REG_SZ, NULL, Name, &Size)) OpenLog(Name);
    }
    Begin();
    Status.dwCurrentState = SERVICE_RUNNING;
    Status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    SetServiceStatus(Handle, &Status);
    WaitForSingleObject(Stop, INFINITE);
    for (g = Gadgets; g; g = g->Next) { HidStop(g); SoundStop(g); }
    Status.dwCurrentState = SERVICE_STOPPED;
    Status.dwControlsAccepted = 0;
    SetServiceStatus(Handle, &Status);
}

int main(int argc, char **argv)
{
    SERVICE_TABLE_ENTRYW Table[] = { { L"BthServ", Main }, { NULL, NULL } };
    if (argc > 1 && !strcmp(argv[1], "-console"))
    {
        Talk = TRUE;
        if (argc > 2) OpenLog(argv[2]);
        Begin();
        WaitForSingleObject(Stop, INFINITE);
        return 0;
    }
    return !StartServiceCtrlDispatcherW(Table);
}
