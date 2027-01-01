/*
 * PROJECT:     PawOS AutoPlay
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds out what is on a stick or disc
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

/* The numbers are saved in the registry: add new ones at the end */
enum { KIND_PICTURES, KIND_MUSIC, KIND_VIDEO, KIND_MIXED, KIND_FILES, KIND_AUDIOCD, KIND_COUNT };

struct CLook
{
    INT Kind;
    /* The first of each, empty if there is none */
    WCHAR Picture[MAX_PATH], Music[MAX_PATH], Video[MAX_PATH], Track[MAX_PATH];
    /* What the autorun.inf of a disc wants to start, with what comes behind it */
    WCHAR Program[MAX_PATH], Arguments[MAX_PATH];
};

/* FALSE: nothing in there that can be read. Root is "E:\" */
BOOL Look(LPCWSTR Root, CLook *Found);
