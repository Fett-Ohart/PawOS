/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Page pictures as printers want them: PWG Raster and Apple Raster
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#ifndef _IPPMON_RASTER_H_
#define _IPPMON_RASTER_H_

#define PWG_HEADER_SIZE     1796

/* How the printer wants the back side of a sheet to be turned */
typedef enum _SHEET_BACK
{
    BackNormal,
    BackFlipped,
    BackRotated,
    BackManualTumble
} SHEET_BACK;

typedef struct _RASTER_JOB
{
    ULONG cPages;
    ULONG ulWidth;          /* All of these are from the first page */
    ULONG ulHeight;
    ULONG ulDpi;
    ULONG cCopies;
    BOOL bColor;
    BOOL bDuplex;
    BOOL bTumble;
    BOOL bCollate;
} RASTER_JOB, *PRASTER_JOB;

typedef struct _RASTER_TARGET
{
    BOOL bUrf;              /* Apple Raster instead of PWG Raster */
    ULONG ulDpi;            /* What the printer takes, a multiple of the resolution of the page */
    BOOL bGray;             /* The printer takes gray pictures */
    BOOL bColor;            /* The printer takes color pictures */
    SHEET_BACK Back;
} RASTER_TARGET, *PRASTER_TARGET;

typedef BOOL (*PRASTER_READ)(PVOID pContext, PVOID pBuffer, ULONG cb);
typedef BOOL (*PRASTER_WRITE)(PVOID pContext, const VOID *pBuffer, ULONG cb);

/* Looks at the header of a page. FALSE if it is not one of the kinds that we write */
BOOL RasterParseHeader(const BYTE *pjHeader, PRASTER_JOB pJob);

/* Rewrites a whole document (after its "RaS2") for the printer. pfnPatch is
 * called at the end for Apple Raster, whose number of pages is at the front */
BOOL RasterConvert(PRASTER_READ pfnRead, PRASTER_WRITE pfnWrite, PVOID pContext,
                   const RASTER_TARGET *pTarget, PULONG pcPages);

#endif /* _IPPMON_RASTER_H_ */
