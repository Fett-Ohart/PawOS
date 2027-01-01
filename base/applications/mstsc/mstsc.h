/*
 * PROJECT:     PawOS Remote Desktop Connection
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared declarations
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <winnls.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <uxtheme.h>
#include <reactos/pawui.h>
#include "resource.h"

#define PAGE_COUNT  6
#define MAX_VALUE   1024

/* rdpfile.c: an .rdp file is a list of "name:type:value". Names we don't know are kept as they are. */
VOID Rdp_Clear(VOID);
BOOL Rdp_Load(PCWSTR File);
BOOL Rdp_Save(PCWSTR File);
INT Rdp_GetInt(PCWSTR Key, INT Default);
VOID Rdp_SetInt(PCWSTR Key, INT Value);
PCWSTR Rdp_GetString(PCWSTR Key);       /* never NULL */
VOID Rdp_SetString(PCWSTR Key, PCWSTR Value);

/* pages.c */
extern const UINT g_PageDialogs[PAGE_COUNT];
extern const UINT g_PageNames[PAGE_COUNT];
INT_PTR CALLBACK PageProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam);
VOID Pages_Load(HWND *Pages);           /* settings to windows */
VOID Pages_Store(HWND *Pages);          /* windows to settings */

/* mstsc.c */
extern HINSTANCE g_hInstance;
extern PAWUI g_Ui;
VOID FillComputers(HWND hCombo);
PCWSTR Text(UINT Id);
