/*
 * PROJECT:     PawOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Space in a folder shows what is in the file
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

struct CPawPeek
{
    BOOL Open, Typing;
    DWORD TypedAt;
    CPawPeek() : Open(FALSE), Typing(FALSE), TypedAt(0) {}
};

BOOL PawKit_ArePictures(LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl);
BOOL PawKit_MakeSmaller(LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl);
BOOL PawKit_Rename(LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl);
BOOL PawTab_Can(IUnknown *site);        /* is this a folder window that has tabs? */
BOOL PawTab_Open(IUnknown *site, LPCITEMIDLIST pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl);
BOOL PawPeek_Key(CPawPeek *peek, HWND hwndOwner, LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD pidl, const MSG *msg);
void PawPeek_Selected(CPawPeek *peek, HWND hwndOwner, LPCITEMIDLIST pidlFolder, PCUITEMID_CHILD pidl);
