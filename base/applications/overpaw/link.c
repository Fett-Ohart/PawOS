/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window's side of the talk with the helper
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A real card's ENGINE in the window is only a copy of the one in the helper. The functions tune_* are what the pages
 * use: for a pretend card they run the engine right here, for a real one they ask.
 */
#include "overpaw.h"
#include "helper.h"
#include <winsvc.h>

static HANDLE Pipe = INVALID_HANDLE_VALUE, Done;
static double NextTry;
static BOOL Asked; /* to start, since the last answer */
static const char *Why = "The helper that changes the card is starting.";

void link_close(void)
{
    if (Pipe != INVALID_HANDLE_VALUE)
        CloseHandle(Pipe);
    Pipe = INVALID_HANDLE_VALUE;
}

static void start_helper(void)
{
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), s = all ? OpenServiceW(all, HELPER_SERVICE, SERVICE_START) : NULL;
    DWORD e = 0;
    if (!s || !StartServiceW(s, 0, NULL))
        e = GetLastError();
    if (e == ERROR_ACCESS_DENIED)
        Why = "Changing the card needs its helper, and only an administrator can start that. Watching works as always.";
    else if (e == ERROR_SERVICE_DOES_NOT_EXIST)
        Why = "The helper that changes the card isn't installed. Watching works as always.";
    else if (e && e != ERROR_SERVICE_ALREADY_RUNNING)
        Why = "The helper that changes the card doesn't start. Watching works as always.";
    else if (Asked)
        Why = "The helper that changes the card doesn't answer. Overpaw keeps trying.";
    Asked = TRUE;
    if (s)
        CloseServiceHandle(s);
    if (all)
        CloseServiceHandle(all);
}

static BOOL link_open(void)
{
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (Pipe != INVALID_HANDLE_VALUE)
        return TRUE;
    if (!Done)
        Done = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Done || seconds() < NextTry)
        return FALSE;
    /* The helper may know who asks, but never act in that person's name. */
    Pipe = CreateFileW(HELPER_PIPE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if (Pipe != INVALID_HANDLE_VALUE)
    {
        if (SetNamedPipeHandleState(Pipe, &mode, NULL, NULL))
            return TRUE;
        link_close();
    }
    else if (GetLastError() == ERROR_PIPE_BUSY)
        Why = "Overpaw is open for somebody else on this PC and holds the card there.";
    else
        start_helper();
    NextTry = seconds() + 3;
    return FALSE;
}

/* One step over the pipe, 2 seconds at most, so a stuck driver doesn't take the window along. */
static BOOL step(void *data, DWORD size, BOOL write)
{
    OVERLAPPED o = {0};
    DWORD n = 0;
    BOOL ok;
    o.hEvent = Done;
    ResetEvent(Done);
    ok = write ? WriteFile(Pipe, data, size, NULL, &o) : ReadFile(Pipe, data, size, NULL, &o);
    if (!ok && GetLastError() != ERROR_IO_PENDING)
        return FALSE;
    if (WaitForSingleObject(Done, 2000) != WAIT_OBJECT_0)
    {
        CancelIo(Pipe);
        GetOverlappedResult(Pipe, &o, &n, TRUE);
        return FALSE;
    }
    return GetOverlappedResult(Pipe, &o, &n, FALSE) && n == size;
}

static int ask(CARD *c, int what, const SETTINGS *s, int number)
{
    ENGINE *e = &c->engine;
    ASK q;
    ANSWER a;

    ZeroMemory(&q, sizeof(q));
    q.size = sizeof(q);
    q.talk = HELPER_TALK;
    q.what = what;
    q.number = number;
    lstrcpynW(q.card, c->section, ARRAYSIZE(q.card));
    if (s)
        q.s = *s;
    if (!link_open())
        ;
    else if (!step(&q, sizeof(q), TRUE) || !step(&a, sizeof(a), FALSE) || a.size != sizeof(a) || a.talk != HELPER_TALK)
    {
        link_close();
        NextTry = seconds() + 1;
        Why = "The helper that changes the card stopped answering. It puts the card back by itself, and Overpaw keeps trying to reach it.";
    }
    else
    {
        Asked = FALSE;
        c->helped = a.there;
        if (!a.there)
            Why = "This card's driver doesn't let programs change it.";
        e->limits = a.limits;
        e->now = a.now;
        e->saved = a.saved;
        e->before = a.before;
        e->pending = a.pending;
        e->pending_end = seconds() + a.left;
        e->in_game = a.in_game;
        e->trouble = a.trouble;
        CopyMemory(e->error, a.error, sizeof(e->error));
        CopyMemory(e->note, a.note, sizeof(e->note));
        e->error[sizeof(e->error) - 1] = e->note[sizeof(e->note) - 1] = 0;
        if (e->now.fan_n < 0 || e->now.fan_n > FAN_POINTS || e->saved.s.fan_n < 0 || e->saved.s.fan_n > FAN_POINTS ||
            e->saved.start.fan_n < 0 || e->saved.start.fan_n > FAN_POINTS)
            c->helped = FALSE;
        return a.there && a.ok;
    }
    c->helped = FALSE;
    ZeroMemory(&e->limits, sizeof(e->limits));
    ZeroMemory(&e->now, sizeof(e->now));
    ZeroMemory(&e->saved, sizeof(e->saved));
    e->pending = e->in_game = e->trouble = 0;
    e->note[0] = 0;
    lstrcpynA(e->error, Why, sizeof(e->error));
    return FALSE;
}

const char *link_why(void) { return Why; }

int tune_try(CARD *c, const SETTINGS *s, int length) { return c->pretend ? engine_try(&c->engine, s, length) : ask(c, ASK_TRY, s, length); }
int tune_keep(CARD *c, int at_start) { return c->pretend ? engine_keep(&c->engine, at_start) : ask(c, ASK_KEEP, NULL, at_start); }
int tune_at_start(CARD *c, int on) { return c->pretend ? engine_at_start(&c->engine, on) : ask(c, ASK_AT_START, NULL, on); }
int tune_use(CARD *c, const SETTINGS *s) { return c->pretend ? engine_use(&c->engine, s) : ask(c, ASK_USE, s, 0); }
int tune_start_with(CARD *c, const SETTINGS *s) { return c->pretend ? engine_start_with(&c->engine, s) : ask(c, ASK_START_WITH, s, 0); }
int tune_undo(CARD *c) { return c->pretend ? engine_undo(&c->engine) : ask(c, ASK_UNDO, NULL, 0); }
int tune_stock(CARD *c) { return c->pretend ? engine_stock(&c->engine) : ask(c, ASK_STOCK, NULL, 0); }
int tune_game(CARD *c, const SETTINGS *s) { return c->pretend ? engine_game(&c->engine, s) : ask(c, ASK_GAME, s, 0); }
int tune_game_over(CARD *c) { return c->pretend ? engine_game_over(&c->engine) : ask(c, ASK_GAME_OVER, NULL, 0); }
void tune_tick(CARD *c)
{
    if (c->pretend)
        engine_tick(&c->engine);
    else
        ask(c, ASK_STATE, NULL, 0);
}
