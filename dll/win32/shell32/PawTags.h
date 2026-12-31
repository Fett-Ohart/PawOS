/*
 * PROJECT:     PawOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Color tags for files and folders
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

/* The tags go along when the shell moves, renames, copies or deletes a file */
void PawTag_Moved(LPCWSTR from, LPCWSTR to, BOOL folder);
void PawTag_Copied(LPCWSTR from, LPCWSTR to);
void PawTag_Gone(LPCWSTR path);
void PawTag_Notified(LONG event, UINT flags, LPCVOID item1, LPCVOID item2);

/* The menu. The ids are first + IDM_PAWTAGS and the ones after it */
BOOL PawTag_AddMenu(HMENU hMenu, UINT first, LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl);
HRESULT PawTag_Command(UINT command, HWND hwnd, LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl);

/* The dots in the folder windows */
BOOL PawTag_Any();
void PawTag_Draw(HWND hwndList, HDC hdc, INT item, LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD pidl);
