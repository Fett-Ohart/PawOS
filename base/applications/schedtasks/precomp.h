/*
 * PROJECT:     PawOS Scheduled Tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define WIN32_NO_STATUS
#define COBJMACROS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winreg.h>
#include <winsvc.h>
#include <winuser.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <prsht.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <sddl.h>
#include <strsafe.h>
#include <pawtasks.h>
#include <pawtaskc.h>
#undef IDC_ICON     /* an old name for a mouse pointer */
#include "resource.h"

#define MAX_TASK_PATH 260
#define TITLE L"Scheduled Tasks"

/* TASK_LOGON_TYPE in taskschd.idl */
#define LOGON_NONE          0
#define LOGON_PASSWORD      1
#define LOGON_INTERACTIVE   3
#define LOGON_SERVICE       5

extern HINSTANCE g_hInstance;

/* util.c */
void ShowError(HWND Parent, PCWSTR What, HRESULT hr);
INT Ask(HWND Parent, UINT Flags, PCWSTR Format, ...);
void FormatWhen(TASKTIME Time, PWSTR Buffer, ULONG Size);
void UserName(PCWSTR Sid, PWSTR Buffer, ULONG Size);      /* a SID in words */
void SplitCommand(PCWSTR Line, PWSTR Program, ULONG Size, PCWSTR *Arguments);
BOOL BrowseProgram(HWND Parent, PWSTR Path, ULONG Size);
HICON ProgramIcon(PCWSTR Program, BOOL Small);            /* DestroyIcon it, NULL if it has none */
HRESULT LoadTask(PCWSTR Path, PTASKNODE *Root);
BOOL AskPassword(HWND Parent, PWSTR Buffer, ULONG Size);

/* when.c: the part that says when */
HWND When_Create(HWND Parent, INT Place);
void When_Show(HWND hWhen, const TASKTRIGGER *Trigger, ULONG IdleMinutes);
BOOL When_Read(HWND hWhen, PTASKTRIGGER Trigger, ULONG *IdleMinutes);     /* FALSE after telling what's wrong; without IdleMinutes it keeps quiet */
void When_Default(PTASKTRIGGER Trigger, TASKWHEN When);
BOOL When_Advanced(HWND Parent, PTASKTRIGGER Trigger);
#define WM_WHEN_CHANGED (WM_APP + 1)                      /* to the parent */

/* props.c and wizard.c. TRUE if something changed. */
BOOL ShowProperties(HWND Parent, PCWSTR Path);
BOOL ShowWizard(HWND Parent);
