/*
 * PROJECT:     PawOS Task Scheduler for old programs (mstask.dll)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <objbase.h>
#include <ole2.h>
#include <mstask.h>
#include <wine/debug.h>
