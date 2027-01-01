/*
 * PROJECT:     PawOS Remote Access windows
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared by the files of rasdlg
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define WIN32_NO_STATUS
#define COBJMACROS
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winreg.h>
#include <wingdi.h>
#include <winuser.h>
#include <objbase.h>
#include <commctrl.h>
#include <commdlg.h>
#include <prsht.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <raserror.h>
#include <reactos/pawras.h>
#include <../psdk/rasdlg.h>
#include "wgconf.h"
#include "resource.h"

/* A connection, and the owner of the windows about it */
typedef struct _ENTRYREF
{
    HWND hOwner;
    LPCWSTR Phonebook;          /* NULL: the usual ones */
    WCHAR Name[RAS_MaxEntryName + 1];
} ENTRYREF, *PENTRYREF;

extern HINSTANCE hDllInstance;

/* rasdlg.c */
/* Text of a string resource with its %1, %2; to be freed with LocalFree */
LPWSTR Say(UINT Id, ...);
void SetSaid(HWND hDlg, UINT Item, UINT Id, LPCWSTR One, LPCWSTR Two);
int Ask(HWND hOwner, LPCWSTR Title, LPCWSTR Text, UINT Type);
void ErrorWords(DWORD Error, LPWSTR Text, DWORD Size);
/* The connection's handle, or NULL while it isn't connected */
HRASCONN FindLink(LPCWSTR Phonebook, LPCWSTR Name);
/* Network Connections shows it anew */
void TellShell(void);
void Bold(HWND hDlg, UINT Item);
void Unbold(HWND hDlg, UINT Item);
void Place(HWND hDlg, HWND hOwner);

/* dial.c */
DWORD DialWindow(PENTRYREF Entry, LPCWSTR Number);
/* entry.c */
DWORD EntryWindow(PENTRYREF Entry);
/* A file from the file window, to be cleared and freed. NULL: none, the reason has been said */
LPSTR ChooseFile(HWND hOwner, DWORD *Size, WG_CONF *Conf, LPWSTR Path, DWORD PathSize);
/* What such a file does, in one or two sentences */
void DescribeFile(const WG_CONF *Conf, LPWSTR Text, DWORD Size);
/* status.c */
void StatusWindow(PENTRYREF Entry);
/* wizard.c */
DWORD Wizard(PENTRYREF Entry);
void MakeShortcut(LPCWSTR Name, LPCWSTR Phonebook);
/* phonebook.c */
DWORD PhonebookWindow(PENTRYREF Entry, LPRASPBDLGW Info);
BOOL RemoveAsked(PENTRYREF Entry);
