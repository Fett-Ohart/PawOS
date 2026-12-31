/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tells what is odd about a program's name and place
 */

#pragma once

#define PG_ODD_NOT          0
#define PG_ODD_DISGUISE     1       /* photo.jpg.exe */
#define PG_ODD_SYSTEM       2       /* the name of a part of PawOS in the wrong folder */
#define PG_ODD_TEMP         3       /* in a folder for temporary files */
#define PG_ODD_HIDDEN       4       /* it or its folder is hidden */

ULONG PgWhyOdd(PCWSTR Win32Path);
/* The list ends with NULL */
BOOL PgIsOneOf(PCWSTR Name, const PCWSTR *List);
