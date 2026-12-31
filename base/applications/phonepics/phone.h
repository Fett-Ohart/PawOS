/*
 * PROJECT:     PawOS Phone Photos
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the window and the thread that talks to the phone share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define THUMB_CX    120         /* the biggest a small picture gets, in real pixels it is scaled */
#define THUMB_CY    90

/* Posted to the window: something below changed, look again */
#define WM_PHONE_CHANGED    (WM_APP + 1)
/* The phone let us in for the first time */
#define WM_PHONE_READY      (WM_APP + 2)
/* Nothing can be written where the pictures should go */
#define WM_PHONE_NO_FOLDER  (WM_APP + 3)

enum PHONESTATE
{
    PHONE_NONE,
    PHONE_LOCKED,       /* there, but it shows no storage yet */
    PHONE_BROKEN,
    PHONE_READING,
    PHONE_READY
};

enum COPYRESULT
{
    COPY_NOTHING,
    COPY_RUNNING,
    COPY_DONE,
    COPY_STOPPED,
    COPY_UNPLUGGED,
    COPY_NO_ROOM,
    COPY_NO_FOLDER
};

struct CPicture
{
    DWORD Object;
    ULONGLONG Size;
    SYSTEMTIME Taken;
    ULONGLONG Order;        /* the date as one number, 0 = none */
    WCHAR Name[128];
    BOOL Video;
    BOOL New;               /* not on this PC yet, as far as we know */
    BOOL Picked;
    BOOL Take;              /* to be copied now */
    BOOL Wanted;            /* is on the screen: get its small picture */
    BOOL Tried;
    HBITMAP Small;
    INT cx, cy;
    RECT Place;             /* belongs to the window */
};

/* Hold the lock to touch any of this */
struct CPhone
{
    CRITICAL_SECTION Lock;
    PHONESTATE State;
    WCHAR Name[128];
    CPicture **Pictures;    /* newest first */
    DWORD Count, Room;
    INT ThumbCx, ThumbCy;

    COPYRESULT Copy;
    DWORD CopyIndex, CopyCount, CopyGood, CopyBad;
    ULONGLONG CopyBytes, CopyTotal, CopyMissing;
    WCHAR CopyName[128];
    WCHAR Folder[MAX_PATH];     /* where they went, or would go */
};

extern CPhone g_Phone;

BOOL Phone_Start(HWND hwnd);
void Phone_Wake();                      /* something was plugged in or out, or is wanted */
void Phone_Copy(BOOL OnlyPicked);
void Phone_SetPlace(LPCWSTR Path);       /* another one than My Pictures, until the window is closed */
void Phone_Stop();                      /* the copying */
void Phone_Seen();
