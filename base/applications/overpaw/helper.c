/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The helper: changes real cards, and puts them back whatever crashes
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Two processes from one file. The service itself only watches. Its worker loads the driver's parts and runs the engine;
 * if it crashes, hangs or is killed, the service starts a new one, and the first thing that one does is to put the card
 * back, because the engine's mark is still in the registry. If the service is killed, the worker puts the card back and
 * ends. The service runs only while Overpaw is open or own settings are on, and at the start of the PC only if
 * somebody turned "Set on boot" on.
 */
#include "overpaw.h"
#include "helper.h"
#include "pawcard.h"
#include <winsvc.h>
#include <sddl.h>

#define BEAT_MISSING 20000 /* a driver may be busy for a while, but not this long */
#define NOTHING_TO_DO 60

/* driver.c is shared with the window and wants this. */
double seconds(void)
{
    static LARGE_INTEGER per;
    LARGE_INTEGER t;
    if (!per.QuadPart)
        QueryPerformanceFrequency(&per);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / per.QuadPart;
}

/* ==== the worker ==== */

typedef struct WARD
{
    WCHAR section[32], service[64]; /* service: of the open driver that runs this card */
    HANDLE device;
    HANDS *hands;
    FILES files;
    STORE store;
    ENGINE engine;
} WARD;

static WARD Wards[MAX_CARDS];
static int WardCount;

static HKEY book(const WCHAR *section)
{
    WCHAR path[128];
    HKEY k;
    wsprintfW(path, HELPER_BOOK L"\\%s", section);
    return RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS ? k : NULL;
}

static DWORD number_in(HKEY k, const WCHAR *name)
{
    DWORD v = 0, n = sizeof(v), type;
    return RegQueryValueExW(k, name, NULL, &type, (BYTE *)&v, &n) == ERROR_SUCCESS && type == REG_DWORD ? v : 0;
}

static BOOL number_out(HKEY k, const WCHAR *name, DWORD v)
{
    return RegSetValueExW(k, name, 0, REG_DWORD, (BYTE *)&v, sizeof(v)) == ERROR_SUCCESS;
}

static int marked(void *ctx)
{
    HKEY k = book(((WARD *)ctx)->section);
    DWORD v = k ? number_in(k, L"OwnSettingsAreOn") : 0;
    if (k)
        RegCloseKey(k);
    return v != 0;
}

static int mark(void *ctx, int on)
{
    HKEY k = book(((WARD *)ctx)->section);
    /* On the disk before the first change. */
    BOOL ok = k && number_out(k, L"OwnSettingsAreOn", on) && RegFlushKey(k) == ERROR_SUCCESS;
    if (k)
        RegCloseKey(k);
    return ok;
}

static int load(void *ctx, SAVED *s)
{
    HKEY k = book(((WARD *)ctx)->section);
    DWORD n = sizeof(s->s), type;
    ZeroMemory(s, sizeof(*s));
    if (!k)
        return 0;
    if (RegQueryValueExW(k, L"Settings", NULL, &type, (BYTE *)&s->s, &n) != ERROR_SUCCESS || type != REG_BINARY || n != sizeof(s->s) ||
        s->s.fan_n < 0 || s->s.fan_n > FAN_POINTS)
        ZeroMemory(&s->s, sizeof(s->s));
    else
        s->there = number_in(k, L"Saved") != 0;
    n = sizeof(s->start);
    if (RegQueryValueExW(k, L"StartSettings", NULL, &type, (BYTE *)&s->start, &n) != ERROR_SUCCESS || type != REG_BINARY || n != sizeof(s->start) ||
        s->start.fan_n < 0 || s->start.fan_n > FAN_POINTS)
        s->start = s->s; /* older versions had only one */
    s->at_start = number_in(k, L"AtStart") && !settings_stock(&s->start);
    s->held_back = number_in(k, L"HeldBack") != 0;
    RegCloseKey(k);
    return 1;
}

/* Is there any card, here now or not, whose settings are set on boot? */
static BOOL wanted_at_start(void)
{
    WCHAR name[64];
    BOOL any = FALSE;
    DWORD i;
    HKEY all, k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, HELPER_BOOK, 0, KEY_READ, &all) != ERROR_SUCCESS)
        return FALSE;
    for (i = 0; !any && RegEnumKeyW(all, i, name, ARRAYSIZE(name)) == ERROR_SUCCESS; i++)
        if (RegOpenKeyExW(all, name, 0, KEY_READ, &k) == ERROR_SUCCESS)
        {
            any = number_in(k, L"AtStart") || number_in(k, L"OwnSettingsAreOn");
            RegCloseKey(k);
        }
    RegCloseKey(all);
    return any;
}

/* Nobody pays for this service who doesn't use it. */
static BOOL start_with_pc(BOOL yes)
{
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), s = all ? OpenServiceW(all, HELPER_SERVICE, SERVICE_CHANGE_CONFIG) : NULL;
    BOOL ok = s && ChangeServiceConfigW(s, SERVICE_NO_CHANGE, yes ? SERVICE_AUTO_START : SERVICE_DEMAND_START, SERVICE_NO_CHANGE, NULL, NULL,
                                        NULL, NULL, NULL, NULL, NULL);
    if (s)
        CloseServiceHandle(s);
    if (all)
        CloseServiceHandle(all);
    return ok;
}

/*
 * Settings that only make the card steadier are wanted before anything uses it, and this service comes too late for
 * that. So the open driver finds them in its own key and writes them to itself as the last step of its start. Only
 * gentle ones are ever in there: all others wait for the safety net in here.
 */
static BOOL tell_driver(const WARD *w, const SAVED *s)
{
    WCHAR path[128], text[32];
    HKEY k;
    BOOL ok = TRUE;
#define PASS(name, ...) (wsprintfW(text, __VA_ARGS__), ok = RegSetValueExW(k, name, 0, REG_SZ, (BYTE *)text, (lstrlenW(text) + 1) * sizeof(WCHAR)) == ERROR_SUCCESS && ok)

    if (!w->service[0])
        return TRUE;
    wsprintfW(path, L"SYSTEM\\CurrentControlSet\\Services\\%s\\StartValues", w->service);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, path);
    if (!s->at_start || !settings_gentle(&s->start, &w->engine.limits))
        return TRUE;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS)
        return FALSE;
    if (s->start.power)
        PASS(L"hwmon/power1_cap", L"%d000000", s->start.power);
    if (s->start.awake)
        PASS(L"paw_idle_sleep", L"0");
    if (s->start.link)
        PASS(L"paw_pcie_gen", L"%d", s->start.link);
    ok = RegFlushKey(k) == ERROR_SUCCESS && ok;
    RegCloseKey(k);
    return ok;
}

static int save(void *ctx, const SAVED *s)
{
    HKEY k = book(((WARD *)ctx)->section);
    BOOL ok;
    if (!k)
        return 0;
    ok = RegSetValueExW(k, L"Settings", 0, REG_BINARY, (const BYTE *)&s->s, sizeof(s->s)) == ERROR_SUCCESS;
    ok = RegSetValueExW(k, L"StartSettings", 0, REG_BINARY, (const BYTE *)&s->start, sizeof(s->start)) == ERROR_SUCCESS && ok;
    ok = number_out(k, L"Saved", s->there) && ok;
    ok = number_out(k, L"AtStart", s->at_start) && ok;
    ok = number_out(k, L"HeldBack", s->held_back) && ok;
    ok = RegFlushKey(k) == ERROR_SUCCESS && ok;
    RegCloseKey(k);
    ok = tell_driver(ctx, s) && ok;
    return start_with_pc(wanted_at_start()) && ok;
}

/* ---- a card on the open driver (pawcard.h) ---- */

static int file_read(void *ctx, const char *name, char *buf, int size)
{
    DWORD n;
    return DeviceIoControl(((WARD *)ctx)->device, IOCTL_PAWCARD_READ, (void *)name, lstrlenA(name) + 1, buf, size, &n, NULL) ? (int)n : -1;
}

static int file_write(void *ctx, const char *name, const char *text)
{
    char both[160];
    DWORD n;
    int a = lstrlenA(name) + 1, b = lstrlenA(text) + 1;
    if (a + b > (int)sizeof(both))
        return 0;
    CopyMemory(both, name, a);
    CopyMemory(both + a, text, b);
    return DeviceIoControl(((WARD *)ctx)->device, IOCTL_PAWCARD_WRITE, both, a + b, NULL, 0, &n, NULL);
}

static void take(WARD *w)
{
    w->store.marked = marked;
    w->store.mark = mark;
    w->store.load = load;
    w->store.save = save;
    w->store.ctx = w;
    engine_start(&w->engine, &w->files, &w->store, seconds);
    WardCount++;
}

/* Whoever switched the maker's app on gets it alone (makerapp.c writes this). */
static BOOL app_wanted(int vendor)
{
    HKEY k;
    DWORD v;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, vendor == VENDOR_NVIDIA ? L"SOFTWARE\\PawOS\\Graphics\\MakerApps\\NVIDIA" : L"SOFTWARE\\PawOS\\Graphics\\MakerApps\\AMD",
                      0, KEY_READ, &k) != ERROR_SUCCESS)
        return FALSE;
    v = number_in(k, L"Wanted");
    RegCloseKey(k);
    return v != 0;
}

static void look(void)
{
    int i, k;

    drivers_look();
    for (i = 0; i < MAX_CARDS && WardCount < MAX_CARDS; i++)
    {
        WARD *w = &Wards[WardCount];
        ZeroMemory(w, sizeof(*w));
        w->device = door_open(i, GENERIC_READ | GENERIC_WRITE);
        if (w->device == INVALID_HANDLE_VALUE)
            continue;
        w->files.read = file_read;
        w->files.write = file_write;
        w->files.ctx = w;
        if (!card_vendor(&w->files))
        {
            CloseHandle(w->device);
            continue;
        }
        card_section(w->section, &w->files, i);
        for (k = 0; k < FoundCount && !w->service[0]; k++)
            if (Found[k].driver == DRIVER_OURS && Found[k].vendor == card_vendor(&w->files))
                lstrcpynW(w->service, Found[k].service, ARRAYSIZE(w->service));
        take(w);
    }
    for (i = 0; i < FoundCount && WardCount < MAX_CARDS; i++)
    {
        WARD *w = &Wards[WardCount];
        if (Found[i].driver != DRIVER_MAKER || app_wanted(Found[i].vendor))
            continue;
        ZeroMemory(w, sizeof(*w));
        w->device = INVALID_HANDLE_VALUE;
        w->hands = hands_open(Found[i].vendor, Found[i].bus, &w->files);
        if (!w->hands)
            continue;
        wsprintfW(w->section, MAKER_SECTION, Found[i].vendor, Found[i].bus);
        take(w);
    }
}

static BOOL let_go(void)
{
    BOOL ok = TRUE;
    while (WardCount)
    {
        WARD *w = &Wards[--WardCount];
        int i;
        for (i = 0; i < 5 && !engine_finish(&w->engine); i++)
            Sleep(300);
        ok = ok && i < 5;
        hands_close(w->hands);
        if (w->device != INVALID_HANDLE_VALUE)
            CloseHandle(w->device);
    }
    return ok;
}

static void answer(const ASK *q, ANSWER *a)
{
    ENGINE *e;
    int i, ok = 1;

    ZeroMemory(a, sizeof(*a));
    a->size = sizeof(*a);
    a->talk = HELPER_TALK;
    for (i = 0; i < WardCount && lstrcmpW(Wards[i].section, q->card); i++)
        ;
    if (i == WardCount)
        return;
    e = &Wards[i].engine;
    if (q->s.fan_n < 0 || q->s.fan_n > FAN_POINTS)
        return;
    switch (q->what)
    {
        case ASK_TRY: ok = engine_try(e, &q->s, q->number); break;
        case ASK_KEEP: ok = engine_keep(e, q->number != 0); break;
        case ASK_AT_START: ok = engine_at_start(e, q->number != 0); break;
        case ASK_USE: ok = engine_use(e, &q->s); break;
        case ASK_START_WITH: ok = engine_start_with(e, &q->s); break;
        case ASK_UNDO: ok = engine_undo(e); break;
        case ASK_STOCK: ok = engine_stock(e); break;
        case ASK_GAME: ok = engine_game(e, &q->s); break;
        case ASK_GAME_OVER: ok = engine_game_over(e); break;
    }
    a->there = 1;
    a->ok = ok;
    a->pending = e->pending;
    a->in_game = e->in_game;
    a->trouble = e->trouble;
    a->left = e->pending ? e->pending_end - seconds() : 0;
    a->limits = e->limits;
    a->now = e->now;
    a->saved = e->saved;
    a->before = e->before;
    lstrcpynA(a->error, e->error, sizeof(a->error));
    lstrcpynA(a->note, e->note, sizeof(a->note));
}

static HANDLE pipe_open(void)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa)};
    HANDLE p;
    /* The system, administrators, and whoever sits at this PC. Nobody from the network. */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL))
        return INVALID_HANDLE_VALUE;
    p = CreateNamedPipeW(HELPER_PIPE, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                         PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, 1, sizeof(ANSWER) * 2, sizeof(ASK) * 2, 0, &sa);
    LocalFree(sa.lpSecurityDescriptor);
    return p;
}

/* Returns 0 when there is nothing left to do, 1 when it was told to end, 2 when a card couldn't be put back. */
static int work(HANDLE stop, HANDLE beat, HANDLE service)
{
    enum { WAITING, READING, WRITING } state = WAITING;
    OVERLAPPED o = {0};
    HANDLE pipe = pipe_open(), all[3];
    ASK q;
    ANSWER a;
    double next = seconds(), busy = next, begun = next;
    DWORD n;
    int i, ticks = 0, end = 0;
    BOOL waiting = FALSE, again;

    o.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (pipe == INVALID_HANDLE_VALUE || !o.hEvent)
        return 3;
    all[0] = stop;
    all[1] = service;
    all[2] = o.hEvent;
    look();
    for (;;)
    {
        double now = seconds();
        BOOL idle = state == WAITING;

        if (now >= next)
        {
            next = now + 1;
            for (i = 0; i < WardCount; i++)
                engine_tick(&Wards[i].engine);
            SetEvent(beat);
            if (++ticks % 10 == 0)
            {
                again = drivers_look();
                for (i = 0; i < WardCount && !again; i++)
                    again = Wards[i].hands && app_wanted(card_vendor(&Wards[i].files));
                /* Drivers may come later than this service. */
                if (again || (!WardCount && ticks <= 180))
                {
                    let_go();
                    look();
                }
            }
            for (i = 0; i < WardCount; i++)
                idle = idle && settings_stock(&Wards[i].engine.now) && !Wards[i].engine.pending && !Wards[i].engine.trouble;
            if (!idle || (now - begun < 180 && !WardCount && wanted_at_start()))
                busy = now;
            if (now - busy > NOTHING_TO_DO)
                break;
        }

        if (!waiting)
        {
            BOOL ok;
            ResetEvent(o.hEvent);
            ok = state == WAITING ? ConnectNamedPipe(pipe, &o) : state == READING ? ReadFile(pipe, &q, sizeof(q), NULL, &o) : WriteFile(pipe, &a, sizeof(a), NULL, &o);
            if (!ok && GetLastError() == ERROR_PIPE_CONNECTED)
                SetEvent(o.hEvent);
            else if (!ok && GetLastError() != ERROR_IO_PENDING)
            {
                /* Whoever was there is gone, or talks nonsense. */
                DisconnectNamedPipe(pipe);
                for (i = 0; i < WardCount && state != WAITING; i++)
                    engine_game_over(&Wards[i].engine);
                if (state == WAITING)
                    Sleep(200);
                state = WAITING;
                continue;
            }
            waiting = TRUE;
        }
        n = WaitForMultipleObjects(3, all, FALSE, (DWORD)max(0, (next - seconds()) * 1000 + 1));
        if (n == WAIT_OBJECT_0 || n == WAIT_OBJECT_0 + 1)
        {
            end = 1;
            break;
        }
        if (n != WAIT_OBJECT_0 + 2)
            continue;
        waiting = FALSE;
        n = 0;
        if (state != WAITING && (!GetOverlappedResult(pipe, &o, &n, FALSE) || (state == READING && (n != sizeof(q) || q.size != sizeof(q) || q.talk != HELPER_TALK))))
        {
            DisconnectNamedPipe(pipe);
            for (i = 0; i < WardCount; i++)
                engine_game_over(&Wards[i].engine);
            state = WAITING;
            continue;
        }
        if (state == READING)
        {
            q.card[ARRAYSIZE(q.card) - 1] = 0;
            answer(&q, &a);
        }
        state = state == READING ? WRITING : READING;
    }
    if (!let_go())
        end = 2;
    start_with_pc(wanted_at_start());
    CancelIo(pipe);
    CloseHandle(pipe);
    return end;
}

/* ==== the service ==== */

static SERVICE_STATUS_HANDLE StatusHandle;
static SERVICE_STATUS Status = {SERVICE_WIN32_OWN_PROCESS};
static HANDLE Stop, Ended;

static void report(DWORD state, DWORD hint, DWORD error)
{
    static DWORD step;
    Status.dwCurrentState = state;
    Status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    Status.dwWaitHint = hint;
    Status.dwCheckPoint = hint ? ++step : 0;
    Status.dwWin32ExitCode = error;
    SetServiceStatus(StatusHandle, &Status);
}

static DWORD WINAPI control(DWORD what, DWORD type, void *data, void *ctx)
{
    if (what == SERVICE_CONTROL_STOP || what == SERVICE_CONTROL_SHUTDOWN)
    {
        report(SERVICE_STOP_PENDING, 15000, 0);
        SetEvent(Stop);
        /* PawOS doesn't wait for a service when the PC shuts down, only for this answer. The card has to be put back first. */
        if (what == SERVICE_CONTROL_SHUTDOWN)
            WaitForSingleObject(Ended, 10000);
        return NO_ERROR;
    }
    return what == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

static HANDLE worker_start(HANDLE stop, HANDLE beat)
{
    WCHAR file[MAX_PATH], line[MAX_PATH + 80];
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi;
    HANDLE me = NULL;
    BOOL ok;

    if (!GetModuleFileNameW(NULL, file, ARRAYSIZE(file)) ||
        !DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &me, SYNCHRONIZE, TRUE, 0))
        return NULL;
    wsprintfW(line, L"\"%s\" /worker %u %u %u", file, (UINT)(ULONG_PTR)stop, (UINT)(ULONG_PTR)beat, (UINT)(ULONG_PTR)me);
    ok = CreateProcessW(file, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(me);
    if (!ok)
        return NULL;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

static void WINAPI service(DWORD argc, WCHAR **argv)
{
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE beat = CreateEventW(&sa, FALSE, FALSE, NULL), worker, all[3];
    DWORD code = 0, error = 0, n;
    int crashes = 0;
    BOOL more = TRUE, stopping;
    double when = 0;

    Stop = CreateEventW(&sa, TRUE, FALSE, NULL);
    Ended = CreateEventW(NULL, TRUE, FALSE, NULL);
    StatusHandle = RegisterServiceCtrlHandlerExW(HELPER_SERVICE, control, NULL);
    if (!StatusHandle)
        return;
    if (!beat || !Stop || !Ended)
    {
        report(SERVICE_STOPPED, 0, ERROR_NOT_ENOUGH_MEMORY);
        return;
    }
    report(SERVICE_RUNNING, 0, 0);
    while (more)
    {
        worker = worker_start(Stop, beat);
        if (!worker)
        {
            error = GetLastError();
            break;
        }
        all[0] = worker;
        all[1] = beat;
        all[2] = Stop;
        for (stopping = FALSE;;)
        {
            n = WaitForMultipleObjects(stopping ? 1 : 3, all, FALSE, stopping ? 12000 : BEAT_MISSING);
            if (n == WAIT_OBJECT_0 + 1)
                continue;
            if (n == WAIT_OBJECT_0 + 2)
            {
                stopping = TRUE;
                continue;
            }
            break;
        }
        if (n != WAIT_OBJECT_0)
        {
            /* It hangs. */
            TerminateProcess(worker, 99);
            WaitForSingleObject(worker, 5000);
        }
        GetExitCodeProcess(worker, &code);
        CloseHandle(worker);
        if (code <= 1)
            break; /* finished properly */
        /*
         * A new worker puts the card back as its first act. Three crashes within a minute mean that the driver's part
         * itself is broken; the last worker has tried to put the card back by then.
         */
        if (seconds() - when > 60)
            crashes = 0;
        when = seconds();
        more = ++crashes < 4;
        if (!more)
            error = ERROR_PROCESS_ABORTED;
        /* Also when this service was told to stop: the card comes first. The new worker sees Stop at once. */
        Sleep(500);
    }
    SetEvent(Ended);
    report(SERVICE_STOPPED, 0, error);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE before, WCHAR *cmd, int show)
{
    static const SERVICE_TABLE_ENTRYW table[] = {{(WCHAR *)HELPER_SERVICE, service}, {NULL, NULL}};
    WCHAR *p = wcsstr(cmd, L"/worker ");
    /* Shutting down ends the programs with high numbers first. The services' own chief has 480 and must come before us. */
    SetProcessShutdownParameters(0x120, SHUTDOWN_NORETRY);
    if (p)
    {
        UINT h[3];
        int i;
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        for (p += 8, i = 0; i < 3; i++)
            h[i] = wcstoul(p, &p, 10);
        return work((HANDLE)(ULONG_PTR)h[0], (HANDLE)(ULONG_PTR)h[1], (HANDLE)(ULONG_PTR)h[2]);
    }
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
}
