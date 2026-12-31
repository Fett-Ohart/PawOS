/*
 * PROJECT:     Test this PC
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared parts
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wingdi.h>
#include <winuser.h>

#include "hide.h"

/* How a check went. It says so itself, in the last line of its text: "#RESULT 0 Six processors" */
#define RESULT_FINE     0
#define RESULT_LOOK     1   /* somebody should look at this */
#define RESULT_NONE     2   /* this PC has nothing of the kind */

typedef struct _CHECK
{
    PCWSTR Name;            /* in the window and as a heading in the file */
    void (*Run)(void);
    BOOL ByHand;            /* starts with a button, not with the others */
    DWORD Seconds;          /* after that it is stopped, and the next one starts */
} CHECK;

extern const CHECK g_Checks[];
extern const int g_CheckCount;


/* Every line goes through HideLine, then straight to the disk, so a crash loses nothing */
void OutOpen(HANDLE hFile);
void Out(PCWSTR Format, ...);
void OutText(PCSTR Text, int Length);       /* many lines of UTF-8 */
void OutHex(const BYTE *Data, DWORD Size);
void Result(int Code, PCWSTR Format, ...);

/* parts.c */
void CheckParts(void);
void CheckDrivers(void);
void CheckCards(void);
void CheckUsb(void);
void CheckInput(void);
void CheckPad(void);

/* sound.c */
void CheckSound(void);
void CheckBeepOld(void);
void CheckBeepNew(void);
void CheckMicrophone(void);

/* system.c */
void CheckPc(void);
void CheckScreen(void);
void CheckNetwork(void);
void CheckDrives(void);
void CheckBattery(void);
void CheckTables(void);
void CheckStartLog(void);
