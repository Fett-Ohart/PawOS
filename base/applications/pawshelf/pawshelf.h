/*
 * PROJECT:     PawOS Games folder
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of pawshelf.exe share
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
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

#include "shelf.h"

#define PAW_KEY     L"Software\\Rune Paw\\PawOS"
#define TIDY_KEY    PAW_KEY L"\\Tidy"
#define SHELF_KEY   PAW_KEY L"\\Games"
#define PLACED_KEY  PAW_KEY L"\\Placed"      /* the Applications Manager reads it too */

using Shelf::Text;
using Shelf::Texts;

/* tidy.cpp */
Text ReadFileText(const Text &path);
Text RegText(HKEY root, const Text &key, LPCWSTR value, REGSAM view = 0);
Text KnownFolder(REFKNOWNFOLDERID id, bool create = false);
bool IsReally(const Text &path);
bool IsFolder(const Text &path);
std::vector<Shelf::TidyLine> TidyTable();
bool LoadRules();

/* games.cpp. False if some game has no folder of saves yet, so it is worth looking again */
bool SyncShelves(bool *lookAgain);
Texts ShopFolders();
std::vector<Shelf::Program> InstalledPrograms();

/* placed.cpp */
HANDLE WatchInstallers();
void SyncPlaced();
