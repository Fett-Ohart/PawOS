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

/* The engine lock is held for all of these, but not for DevicesInit and DevicesSave */

VOID DevicesInit(VOID);

/* Grows whenever a device comes or goes, or another one becomes the default */
extern ULONG DevicesGeneration;

/* Changes that DevicesSave has to write */
extern volatile BOOL DevicesUnsaved;
VOID DevicesSave(PCRITICAL_SECTION Lock);

extern PDEVICE Speakers, Microphone;

PDEVICE FindDevice(const GUID *Id);
PDEVICE DefaultDevice(ULONG Flow);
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

VOID GetDevice(PDEVICE Device, PAE_DEVICE_INFO Info);
PDEVICE NextDevice(ULONG Index);
HRESULT SetDevice(const AE_DEVICE_INFO *Info, ULONG Fields);
HRESULT DeleteDevice(const GUID *Id);
HRESULT SetDefaultDevice(const GUID *Id, ULONG Flow);
HRESULT GetRoute(ULONG Index, PAE_ROUTE_INFO Info);
HRESULT SetRoute(const AE_ROUTE_INFO *Info);
HRESULT DeleteRoute(const AE_ROUTE_INFO *Info);
