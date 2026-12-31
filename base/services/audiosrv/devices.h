/*
 * PROJECT:     PawOS Audio Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Made-up sound devices, and what is sent from one to another
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 */

#pragma once

#include <audiosrv/audioengine.h>

#define DEVICE_PERIOD       480     /* Frames mixed at a time */

typedef struct _DEVICE *PDEVICE;

/*
 * Somebody with an account on this PC. Everyone has made-up devices, routes and
 * defaults of their own. Nobody sees, hears or changes those of somebody else.
 */
typedef struct _OWNER *POWNER;

/* Made when there's none yet. NULL: no memory, or too many. */
POWNER GetOwner(PCWSTR User);

/* A program of this user connected */
VOID OwnerSeen(POWNER Owner);

/* It's this user's turn at the screen. Only then do their programs hear anything. */
BOOL OwnerAtScreen(POWNER Owner);

/* The same, and still signed in. Only then is their mixer given the microphone. */
BOOL OwnerPresent(POWNER Owner);

/* Follows who is at the screen. Doesn't return. */
DWORD WINAPI SeatThread(PVOID Lock);

/* Looks who signed out. Without the lock, it asks the registry. TRUE: look again later. */
BOOL OwnersCheck(PCRITICAL_SECTION Lock);

/* The engine lock is held for all of these, but not for DevicesInit and DevicesSave */

VOID DevicesInit(VOID);

/* Grows whenever a device comes or goes, or another one becomes the default */
extern ULONG DevicesGeneration;

/* Changes that DevicesSave has to write */
extern volatile BOOL DevicesUnsaved;
VOID DevicesSave(PCRITICAL_SECTION Lock);

extern PDEVICE Speakers, Microphone;

/* The real devices, and those of the owner */
PDEVICE FindDevice(POWNER Owner, const GUID *Id);
PDEVICE DefaultDevice(POWNER Owner, ULONG Flow);
const GUID *DeviceId(PDEVICE Device);
ULONG DeviceKind(PDEVICE Device);

/* One period: clear, let the programs add to DeviceMix, then run */
VOID DevicesClear(VOID);
float *DeviceMix(PDEVICE Device);

/* Brings the sound along all routes. Afterwards DeviceMix is what each device plays,
   and that of the speakers is what the made-up devices send there. */
VOID DevicesRun(VOID);

/* What the real microphone hears, any number of frames at any time. Its volume is applied. */
VOID DevicesHear(float *Data, ULONG Frames);
/* It was closed, so nothing old may be left for the next time */
VOID DevicesForget(VOID);

/* Whether the sound of From arrives at To, on any way that isn't muted */
BOOL DeviceReaches(PDEVICE From, PDEVICE To);

VOID GetDevice(POWNER Owner, PDEVICE Device, PAE_DEVICE_INFO Info);
PDEVICE NextDevice(POWNER Owner, ULONG Index);
HRESULT SetDevice(POWNER Owner, const AE_DEVICE_INFO *Info, ULONG Fields);
HRESULT DeleteDevice(POWNER Owner, const GUID *Id);
HRESULT SetDefaultDevice(POWNER Owner, const GUID *Id, ULONG Flow);
HRESULT GetRoute(POWNER Owner, ULONG Index, PAE_ROUTE_INFO Info);
HRESULT SetRoute(POWNER Owner, const AE_ROUTE_INFO *Info);
HRESULT DeleteRoute(POWNER Owner, const AE_ROUTE_INFO *Info);
