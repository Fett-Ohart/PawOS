/*
 * PROJECT:     PawOS Read Aloud
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later), as eSpeak NG
 * PURPOSE:     Shared declarations
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#pragma once

#define STRICT
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wingdi.h>
#include <winnls.h>
#include <winuser.h>
#include <commctrl.h>
#include <mmsystem.h>
#include <process.h>
#include <shlwapi.h>
#include <strsafe.h>

#include "resource.h"

#define SPEECH_MAX  2048    /* characters in one go */

extern HINSTANCE g_hInstance;
extern BOOL g_Pointer;      /* also read what the mouse rests on */
extern BOOL g_Letters;      /* say typed letters */

/* speak.c */
typedef enum { VoiceReady, VoiceNoData, VoiceNoSound } VOICE_STATE;

VOICE_STATE VoiceOpen(VOID);
VOID VoiceClose(VOID);
VOID VoiceSpeed(INT Percent);           /* 0 slowest, 100 fastest */
VOID Say(PCWSTR Text, BOOL Interrupt);
VOID Hush(VOID);

/* watch.c */
VOID Look(HWND hOwn);
